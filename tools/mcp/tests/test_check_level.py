"""check_level (docs/specs/S106-level-design.md R123, R124, R126, R127, R128, R129, §6.7, AC23;
editor/mcp/tools/LevelCheckTools.cpp, editor/tilemap/LevelCheck.cpp): listed by default (the Scene Check moved
it to core, docs/specs/scene-check-presets-build-content.md R18, AC4, with its scene rules, scopes and fixes); on a Level World built through MCP each rule's finding (references, fields, bounds,
coverage, collision, seams, limits) and PASS once fixed; `reachable` only when named, on a platformer
and a top-down fixture; the typed errors; the same call gives the same result; `place` results point
at check_level; the command line exits non-zero on a FAIL verdict and 0 on PASS.

Values are written with the TilemapLayer Lua API through eval_lua in Edit mode (the edit_tilemap
`values` op is another workstream's).
"""

from __future__ import annotations

import asyncio
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

import harness
import pngdiff
from harness import Editor, free_port

CI = True
PORT = free_port()
TOKEN = "s106-check-level-token"
EDITOR = {"create": True, "name": "CheckLevel", "extra_args": ["--http-port", str(PORT)],
          "settings": {"mcp": {"http_token": TOKEN}}}
ATTACH = ["--port", str(PORT), "--token", TOKEN]

TILES_PNG = "assets/art/check_tiles.png"
TILESET = "assets/art/check_tiles.tileset"
RULES = "assets/art/check.tilerules"
CELL = 16

GUARD = """local Guard = {
    properties = {
        { name = "door", type = "entity", required = true },
        { name = "speed", type = "float", default = 2, min = 0, max = 10 },
        { name = "kind", type = "enum", options = { "Key", "Coin" } },
    }
}
return Guard
"""

S: dict = {}


def touch_write(path: Path, text: str) -> None:
    """An external edit, its stamp past the last MCP write's window."""
    previous = path.stat().st_mtime_ns if path.exists() else 0
    path.write_text(text)
    stamp = path.stat()
    os.utime(path, ns=(stamp.st_atime_ns, max(previous, stamp.st_mtime_ns) + 2_000_000_000))


def add_placement(ed: Editor, prefab: str, block: str) -> None:
    """A prefab file's placement block written on disk (what the Objects tab writes)"""
    path = ed.project / prefab
    touch_write(path, path.read_text().rstrip("\n") + "\nplacement:\n" + block)


async def assets(ed: Editor) -> None:
    if S.get("assets") is ed:
        return
    S.clear()
    S["assets"] = ed
    data = bytearray()
    for y in range(64):
        for x in range(64):
            data.extend([(x // 16) * 60, (y // 16) * 60, 100, 255])
    path = ed.project / TILES_PNG
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pngdiff.encode(64, 64, bytes(data)))
    await ed.call("edit_tileset", path=TILESET, output=True, sources=[{"texture": TILES_PNG, "tile_size": [16, 16], "skip_empty": False}])
    # Solid draws tile 1; Water has no rule (coverage); Platform is a one-way platform
    document = {
        "version": 1, "name": "Check", "next_value": 4, "next_id": 1,
        "values": [{"value": 1, "name": "Solid", "color": "#8a6a3f", "collision": "solid"},
                   {"value": 2, "name": "Water", "color": "#3a6fd8", "collision": "sensor"},
                   {"value": 3, "name": "Platform", "color": "#c0a050", "collision": "one_way"}],
        "layers": [{"name": "Walls", "groups": [{"name": "Ground", "rules": [
            {"id": 0, "salt": 12345, "pattern": ["Solid"], "tiles": [1]}]}]}]}
    (ed.project / RULES).write_text(json.dumps(document, indent=1), encoding="utf-8")


async def object_prefab(ed: Editor, sid: int, name: str) -> str:
    """A prefab of one GameObject, its scene source deleted again"""
    entity = (await ed.call("create_entity", scene=sid, name=name))["entity_id"]
    path = f"prefabs/{name}.prefab"
    await ed.call("create_prefab", scene=sid, entity=entity, path=path)
    await ed.call("delete_entities", scene=sid, entities=[entity])
    return path


async def values(ed: Editor, sid: int, code: str) -> list:
    """Lua on the scene in Edit mode, with `layer(name)` the TilemapLayer of a GameObject"""
    head = "local function layer(name) return TilemapLayer(scene, scene:findEntity(name)) end\n"
    return (await ed.call("eval_lua", scene=sid, allow_edit_mode=True, code=head + code))["values"]


async def values_layer(ed: Editor, sid: int, name: str, grid: str, collider: bool) -> None:
    components = ["tilemaplayer"] + (["rigidbody2d", "tilemapcollider2d"] if collider else [])
    initial = {"tilemaplayer": {"tileRules": RULES, "chunkSize": 8}}
    if collider:
        initial.update({"rigidbody2d": {"type": "static"}, "tilemapcollider2d": {"source": "values"}})
    await ed.call("create_entity", scene=sid, type="empty", name=name, parent=grid, select=False, components=components, values=initial)


async def check(ed: Editor, sid: int, **args) -> dict:
    return await ed.call("check_level", scene=sid, **args)


def kinds(result: dict) -> list:
    return [f"{f['rule']}/{f['kind']}" for f in result["findings"]]


async def world(ed: Editor) -> int:
    """Level World "World" with Levels A (0, 0) and B (64, 0), 4 x 4 cells of 16 each: Grid "GridA"
    (its Tilemap Layer, Values layer "LogicA" without a collider, Rule layer "WallsA") and "GridB"
    (Values layer "LogicB" with its collider); LogicA's row 0 and (3, 1) Solid, (1, 2) Water; LogicB's
    row 0 Solid. A Guard at the scene's root with an unset required door."""
    await assets(ed)
    if "world" in S:
        return S["world"]
    sid = (await ed.call("create_scene", name="Checks", type="2d", path="scenes/Checks"))["scene"]["id"]
    await ed.call("create_entity", scene=sid, type="empty", name="World", components=["levelworld"])
    for name, x in (("A", 0), ("B", 4 * CELL)):
        await ed.call("create_entity", scene=sid, type="empty", name=name, parent="World", components=["level"],
                      values={"level": {"size": [4 * CELL, 4 * CELL]}})
        await ed.call("set_properties", scene=sid, entity=name, values={"transform": {"position": [x, 0, 0]}})
    await ed.call("edit_tilemap", scene=sid, create={"name": "GridA", "parent": "A"}, tileset=TILESET, cell_size=[CELL, CELL])
    await ed.call("edit_tilemap", scene=sid, create={"name": "GridB", "parent": "B"}, tileset=TILESET, cell_size=[CELL, CELL])
    await values_layer(ed, sid, "LogicA", "GridA", False)
    await values_layer(ed, sid, "LogicB", "GridB", True)
    await ed.call("create_entity", scene=sid, type="empty", name="WallsA", parent="GridA", select=False, components=["tilemaplayer"],
                  values={"tilemaplayer": {"tileset": TILESET, "tileRules": RULES, "ruleLayer": "Walls", "valueSource": "LogicA", "chunkSize": 8}})
    got = await values(ed, sid, """
local a, b = layer('LogicA'), layer('LogicB')
for x = 0, 3 do a:setValue(x, 0, 'Solid'); b:setValue(x, 0, 'Solid') end
a:setValue(3, 1, 'Solid')
a:setValue(1, 2, 'Water')
return {a:getValue(3, 1), a:getValue(1, 2), b:getValue(0, 1)}
""")
    assert got == [[1, 2, 0]], got
    await ed.call("create_entity", scene=sid, type="empty", name="Guard")
    made = await ed.call("create_script", scene=sid, kind="lua", name="Guard", content=GUARD, entity="Guard")
    S["guard_script"] = made["path"]
    S["world"] = sid
    return sid


async def test_errors_are_typed(ed: Editor):
    sid = await world(ed)

    async def error(args: dict) -> dict:
        result = await ed.call_raw("check_level", {"scene": sid, **args}, timeout=120)
        ed.check(result.is_error, f"check_level {args} should fail: {result.text[:400]}")
        errors = (result.structured or {}).get("errors") or []
        ed.check(bool(errors) and all(e.get("fix") for e in errors), f"typed errors with their fix: {result.text[:400]}")
        return errors[0]

    missing = await error({"entity": "Nowhere"})
    ed.check_eq([missing["kind"], missing["field"]], ["unknown_level", "entity"])
    ed.check_in("World", missing["fix"], "the fix lists the scene's Level Worlds, Levels and Grids")
    plain = await error({"entity": "Guard"})
    ed.check_eq(plain["kind"], "unknown_level", "a GameObject that is no Level World, Level or Grid")
    rule = await error({"rules": ["nope"]})
    ed.check_eq([rule["kind"], rule["field"]], ["invalid_value", "rules"])
    movement = await error({"movement": {"mode": "platformer"}})
    ed.check_eq([movement["kind"], movement["field"]], ["invalid_value", "movement"])
    ed.check_in("reachable", movement["fix"])
    start = await error({"rules": ["reachable"], "entity": "World"})
    ed.check_eq([start["kind"], start["field"]], ["unresolved_reference", "start"])


async def test_each_rule_finds_its_problem_and_passes_once_fixed(ed: Editor):
    sid = await world(ed)

    # collision: LogicA's Solid and Platform values, no Tilemap Collider 2D reading them
    found = await check(ed, sid, entity="World", rules=["collision"])
    ed.check_eq(kinds(found), ["collision/no_values_collider"])
    ed.check_eq([found["verdict"], found["findings"][0]["status"], found["findings"][0]["entity"]["name"]], ["FAIL", "FAIL", "LogicA"])
    ed.check_eq(found.get("cli_exit"), 1, "a FAIL verdict sets the command line's exit code")
    ed.check_in("tilemapcollider2d", found["next"], "next names the worst finding's fix")
    await ed.call("add_component", scene=sid, entity="LogicA", component=["rigidbody2d", "tilemapcollider2d"],
                  values={"rigidbody2d": {"type": "static"}, "tilemapcollider2d": {"source": "values"}})
    fixed = await check(ed, sid, entity="World", rules=["collision"])
    ed.check_eq([fixed["verdict"], fixed["findings"], fixed.get("next"), fixed.get("cli_exit")], ["PASS", [], None, None])

    # coverage: the Water cell no rule draws
    found = await check(ed, sid, entity="A", rules=["coverage"])
    ed.check_eq(kinds(found), ["coverage/no_tile_for_value"])
    finding = found["findings"][0]
    ed.check_eq([finding["status"], finding["layer"]["name"], finding["cells"], finding["cell_count"]], ["WARN", "WallsA", [[1, 2]], 1])
    ed.check_in("edit_tile_rules", finding["fix"])
    await values(ed, sid, "layer('LogicA'):setValue(1, 2, 0)\nreturn 0")
    ed.check_eq((await check(ed, sid, entity="A", rules=["coverage"]))["verdict"], "PASS")

    # seams: A's east column is Solid on rows 0 and 1, B's west column on row 0 only
    found = await check(ed, sid, entity="World", rules=["seams"])
    ed.check_eq(kinds(found), ["seams/seam_mismatch"])
    seam = found["findings"][0]
    ed.check_eq([seam["status"], seam["entity"]["name"], seam["cells"], seam["other"]["cells"]], ["WARN", "A", [[3, 1]], [[0, 1]]])
    await values(ed, sid, "layer('LogicB'):setValue(0, 1, 'Solid')\nreturn 0")
    ed.check_eq((await check(ed, sid, entity="World", rules=["seams"]))["verdict"], "PASS")

    # references: Guard's required door is unset
    found = await check(ed, sid, rules=["references"])
    ed.check_eq(kinds(found), ["references/required_unset"])
    ed.check_eq([found["findings"][0]["entity"]["name"], found["findings"][0]["property"]], ["Guard", "Guard.door"])
    ed.check_in("set_script_properties", found["next"])
    await ed.call("set_script_properties", scene=sid, entity="Guard", values={"door": "WallsA"})
    ed.check_eq((await check(ed, sid, rules=["references"]))["verdict"], "PASS")

    # fields: values the script's new range and list no longer allow are kept and flagged
    await ed.call("set_script_properties", scene=sid, entity="Guard", values={"speed": 8, "kind": "Coin"})
    touch_write(ed.project / S["guard_script"], GUARD.replace("max = 10", "max = 5").replace('{ "Key", "Coin" }', '{ "Key", "Gem" }'))
    await ed.call("list_scripts", scene=sid, entity="Guard")
    found = await check(ed, sid, rules=["fields"])
    ed.check_eq(kinds(found), ["fields/out_of_range", "fields/invalid_enum"])
    ed.check_eq(found["verdict"], "FAIL")
    await ed.call("set_script_properties", scene=sid, entity="Guard", values={"speed": 4, "kind": "Gem"})
    ed.check_eq((await check(ed, sid, rules=["fields"]))["verdict"], "PASS")

    # bounds and limits: objects placed on GridA; the place result points at check_level (R127)
    gem = await object_prefab(ed, sid, "Gem")
    key = await object_prefab(ed, sid, "Key")
    placed = await ed.call("edit_tilemap", scene=sid, entity="GridA", ops=[
        {"op": "place", "layer": "Objects", "at": [0, 0], "legend": {"G": gem, "K": key, "R": {"prefab": gem, "name": "Rock"}},
         "grid": ["..G.", "KK..", "R..."]}])
    ed.check_eq(len(placed["objects"]), 4, f"placed: {placed['objects']}")
    ed.check_in("check_level", placed.get("next", ""), "a place that wrote names check_level in next")
    found = await check(ed, sid, entity="A", rules=["bounds"])
    ed.check_eq(kinds(found), ["bounds/object_in_solid"], "the Rock stands on a Solid cell")
    ed.check_eq(found["findings"][0]["entity"]["name"], "Rock")
    # A shrinks to two cells wide: the Gem at (2, 2) and LogicA's values at x 2 and 3 are left outside (R59: kept)
    await ed.call("set_properties", scene=sid, entity="A", values={"level": {"size": [2 * CELL, 4 * CELL]}})
    found = await check(ed, sid, entity="A", rules=["bounds"])
    ed.check_eq(kinds(found), ["bounds/object_outside_level", "bounds/object_in_solid", "bounds/value_outside_level"])
    ed.check_eq(found["findings"][0]["cells"], [[2, 2]])
    ed.check_eq(found["findings"][2]["cells"], [[2, 0], [3, 0], [3, 1]])
    ed.check_eq(found["verdict"], "WARN")
    await ed.call("set_properties", scene=sid, entity="A", values={"level": {"size": [4 * CELL, 4 * CELL]}})
    await ed.call("delete_entities", scene=sid, entities=["Rock"])
    ed.check_eq((await check(ed, sid, entity="A", rules=["bounds"]))["verdict"], "PASS")

    add_placement(ed, key, "  maxPerLevel: 1\n  limit: prevent\n")
    found = await check(ed, sid, entity="A", rules=["limits"])
    ed.check_eq(kinds(found), ["limits/limit_exceeded"])
    ed.check_eq(found["verdict"], "FAIL")
    extra = found["findings"][0]["entity"]["id"]
    await ed.call("delete_entities", scene=sid, entities=[extra])
    ed.check_eq((await check(ed, sid, entity="A", rules=["limits"]))["verdict"], "PASS")

    # everything fixed: the default rules pass on the scene, and the same call answers the same (R129)
    final = await check(ed, sid)
    ed.check_eq([final["verdict"], kinds(final)], ["PASS", []])
    ed.check_eq([r["rule"] for r in final["rules"]], ["references", "fields", "bounds", "coverage", "collision", "seams", "limits",
                                                      "missing_asset", "stacked_duplicates", "zero_scale"],
                "every rule but empty_objects and reachable by default")
    ed.check_eq(await check(ed, sid), final, "the same call, the same result")


class Cli:
    def __init__(self):
        self.root = Path(tempfile.mkdtemp(prefix="jasper-check-level-cli-"))
        (self.root / "home").mkdir()
        (self.root / "cwd").mkdir()

    def run(self, *args: str) -> subprocess.CompletedProcess:
        env = {k: v for k, v in os.environ.items() if k not in ("JASPER_MCP_URL", "JASPER_MCP_TOKEN", "DISPLAY", "WAYLAND_DISPLAY")}
        env["HOME"] = str(self.root / "home")
        return subprocess.run(harness.editor_command() + list(args), cwd=str(self.root / "cwd"), env=env,
                              capture_output=True, text=True, timeout=600)


async def test_cli_exits_non_zero_on_fail(ed: Editor):
    sid = await world(ed)
    await ed.call("create_entity", scene=sid, type="empty", name="Sentry")
    await ed.call("create_script", scene=sid, kind="lua", name="Sentry", content=GUARD.replace("Guard", "Sentry"), entity="Sentry")
    cli = Cli()
    try:
        with ed.busy():
            failing = await asyncio.to_thread(cli.run, "call", *ATTACH, "check_level", json.dumps({"scene": sid, "rules": ["references"]}))
            ed.check_eq(failing.returncode, 1, f"FAIL: exit 1\n{failing.stdout[-600:]}\n{failing.stderr[-400:]}")
            ed.check_in("FAIL", failing.stdout)
            await ed.call("set_script_properties", scene=sid, entity="Sentry", values={"door": "WallsA"})
            passing = await asyncio.to_thread(cli.run, "call", *ATTACH, "check_level", json.dumps({"scene": sid, "rules": ["references"]}))
            ed.check_eq(passing.returncode, 0, f"PASS: exit 0\n{passing.stdout[-600:]}\n{passing.stderr[-400:]}")
            ed.check_in("PASS", passing.stdout)
    finally:
        shutil.rmtree(cli.root, ignore_errors=True)


async def reach_scene(ed: Editor, name: str, grid: str, lua: str, objects: list) -> int:
    """A Grid with a Values layer (and its collider) whose values the Lua writes, and objects placed
    from prefabs by name at cells"""
    await assets(ed)
    sid = (await ed.call("create_scene", name=name, type="2d", path=f"scenes/{name}"))["scene"]["id"]
    await ed.call("edit_tilemap", scene=sid, create={"name": grid}, tileset=TILESET, cell_size=[CELL, CELL])
    await values_layer(ed, sid, grid + "Logic", grid, True)
    await values(ed, sid, lua.replace("LOGIC", grid + "Logic"))
    prefabs = {}
    for object_name, _cell in objects:
        if object_name not in prefabs:
            prefabs[object_name] = await object_prefab(ed, sid, f"{name}{object_name}")
    await ed.call("edit_tilemap", scene=sid, entity=grid, ops=[
        {"op": "place", "layer": "Objects", "prefab": prefabs[object_name], "name": object_name, "at": cell} for object_name, cell in objects])
    return sid


async def test_reachable_platformer(ed: Editor):
    # a floor on row 0 and a wall at x 6 from row 1 to 5: the Star beyond it is out of reach
    sid = await reach_scene(ed, "Platformer", "Plat", """
local v = layer('LOGIC')
v:fillValue(0, 0, 11, 0, 'Solid')
v:fillValue(6, 1, 6, 5, 'Solid')
return 0
""", [("Player", [1, 1]), ("Gem", [4, 1]), ("Star", [9, 1])])
    ed.check_eq((await check(ed, sid, entity="Plat"))["verdict"], "PASS", "reachable runs only when named")
    found = await check(ed, sid, entity="Plat", rules=["reachable"], movement={"mode": "platformer", "jump_height": 3, "jump_distance": 4})
    ed.check_eq(kinds(found), ["reachable/unreachable"])
    star = found["findings"][0]
    ed.check_eq([star["entity"]["name"], star["status"], star["cells"], star["nearest"]], ["Star", "WARN", [[9, 1]], [5, 1]])
    ed.check_eq([found["verdict"], found.get("cli_exit")], ["WARN", None], "reachable only warns")
    ed.check_eq([found["start"]["name"], found["start"]["cell"]], ["Player", [1, 1]], "the Player starts")
    near = await check(ed, sid, entity="Plat", rules=["reachable"], start="Player", targets=["Gem"])
    ed.check_eq(near["verdict"], "PASS", "the Gem on the near side is reached")
    # a jump height of six clears the five-row wall: the Star is reached
    higher = await check(ed, sid, entity="Plat", rules=["reachable"], movement={"jump_height": 6})
    ed.check_eq(higher["verdict"], "PASS", f"over the wall: {kinds(higher)}")


async def test_reachable_top_down(ed: Editor):
    # a wall at x 3 from row 0 to 4 splits the room
    sid = await reach_scene(ed, "TopDown", "Room", """
local v = layer('LOGIC')
v:fillValue(3, 0, 3, 4, 'Solid')
return 0
""", [("Player", [1, 2]), ("Star", [5, 2])])
    found = await check(ed, sid, entity="Room", rules=["reachable"], movement={"mode": "top_down"})
    ed.check_eq(kinds(found), ["reachable/unreachable"])
    ed.check_eq([found["findings"][0]["entity"]["name"], found["findings"][0]["nearest"]], ["Star", [2, 2]])
    await values(ed, sid, "layer('RoomLogic'):setValue(3, 2, 0)\nreturn 0")
    ed.check_eq((await check(ed, sid, entity="Room", rules=["reachable"], movement={"mode": "top_down"}))["verdict"], "PASS",
                "through the one-wide gap")


async def test_scene_check_fixes_in_one_undo_step(ed: Editor):
    """scene-check-presets-build-content R1-R4, R18, AC4: on a scene of its own, a stacked copy, a zero
    scale and a dead reference are found; fix: ["all"] previews (nothing changes); output: true fixes
    them as one undo step and checks again; undo brings them back; only: "selection" narrows; an
    unknown id names this check's ids"""
    sid = (await ed.call("create_scene", name="SceneCheck", type="3D"))["scene"]["id"]
    for name in ("Crate", "Crate Copy"):
        await ed.call("create_entity", scene=sid, type="cube", name=name, select=False, position=[1, 0, 1])
    await ed.call("create_entity", scene=sid, type="cube", name="Flat", select=False, position=[5, 0, 0])
    await ed.call("set_transform", scene=sid, entity="Flat", scale=[1, 0, 1])
    await ed.call("create_entity", scene=sid, type="empty", name="Watcher", select=False)
    await ed.call("create_script", scene=sid, kind="lua", name="Watcher", content=GUARD, entity="Watcher")
    await ed.call("create_entity", scene=sid, type="empty", name="Doomed", select=False)
    await ed.call("set_script_properties", scene=sid, entity="Watcher", values={"door": "Doomed"})
    await ed.call("eval_lua", scene=sid, allow_edit_mode=True, code="scene:destroyEntity(scene:findEntity('Doomed'))\nreturn 1")

    rules = ["references", "stacked_duplicates", "zero_scale"]
    found = await ed.call("check_level", scene=sid, rules=rules)
    ed.check_eq(kinds(found), ["references/destroyed_reference", "stacked_duplicates/duplicate", "zero_scale/axis"], f"{found['findings']}")
    ed.check(all(f["fixable"] for f in found["findings"]), "all three can be fixed")
    ed.check_in('fix: ["all"]', found["next"], "next offers the fixes")
    ed.check_eq(found["findings"][1]["entity"]["name"], "Crate Copy", "the later copy is the duplicate")

    await ed.call("select_entities", scene=sid, entities=["Flat"])
    narrowed = await ed.call("check_level", scene=sid, rules=rules, only="selection")
    ed.check_eq(kinds(narrowed), ["zero_scale/axis"], "only the selection")

    preview = await ed.call("check_level", scene=sid, rules=rules, fix=["all"])
    ed.check_eq(len(preview["fix_plan"]), 3, f"the plan: {preview.get('fix_plan')}")
    ed.check_eq(kinds(preview), kinds(found), "a preview changes nothing")

    bad = await ed.call_raw("check_level", {"scene": sid, "rules": rules, "fix": ["zero_scale/axis/Nope"]}, timeout=120)
    ed.check(bad.is_error, "an unknown id fails")
    ed.check_in("stacked_duplicates/duplicate/Crate Copy", bad.text, "and names this check's ids")

    applied = await ed.call("check_level", scene=sid, rules=rules, fix=["all"], output=True)
    ed.check_eq(applied["applied"]["undo_step"], "Scene Check: Fix 3 problems")
    # the cleared door is a required reference now unset: a person picks one (not fixable)
    ed.check_eq(kinds(applied), ["references/required_unset"], "checked again after the fix")
    ed.check(not applied["findings"][0]["fixable"] and applied["findings"][0]["cant_fix"], f"{applied['findings'][0]}")
    names = {e["name"] for e in (await ed.call("find_entities", scene=sid, name="Crate*"))["entities"]}
    ed.check("Crate Copy" not in names and "Crate" in names, f"the copy is deleted, the first stays: {names}")

    await ed.call("undo", scene=sid)
    ed.check_eq(kinds(await ed.call("check_level", scene=sid, rules=rules)), kinds(found), "one undo brings all three back")

    # only: "visible": a GameObject far outside the Scene view's camera is left out
    await ed.call("create_entity", scene=sid, type="cube", name="Far", select=False, position=[100000, 0, 0])
    await ed.call("set_transform", scene=sid, entity="Far", scale=[1, 0, 1])
    await ed.call("frame_entity", scene=sid, entity="Flat")
    await ed.call("wait", frames=4)
    everywhere = [f["entity"]["name"] for f in (await ed.call("check_level", scene=sid, rules=["zero_scale"]))["findings"]]
    visible = [f["entity"]["name"] for f in (await ed.call("check_level", scene=sid, rules=["zero_scale"], only="visible"))["findings"]]
    ed.check("Far" in everywhere and "Far" not in visible, f"visible leaves out what the camera does not see: {everywhere} / {visible}")
    ed.check("Flat" in visible, f"and keeps what it sees: {visible}")
