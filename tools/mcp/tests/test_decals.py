"""Runtime decals through MCP (docs/specs/scene-rendering-controls.md AC19, R44-R46): Project Settings >
Graphics > Decals > Max Decals through get/set_project_settings (project.yaml, one undo step, range
errors); edit_decals in Play: spawn where a ray lands and at a point, the list, remove, clear, the
refusals (a ray that hits nothing, a box nothing receives; a spawn refused after a clear reported as
spawn_error), the play_mode error outside Play only; get_render_stats' decals block and its next
once a script fills the pool every frame; a scene loaded again in Play drops the old copy's decals."""

from __future__ import annotations

import pngdiff
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Runtime Decals"}

TEXTURE = "assets/textures/hole.png"
S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    sid = (await ed.call("create_scene", name="Decals", type="3d", path="scenes/Decals"))["scene"]["id"]
    S["scene"] = sid
    camera = (await ed.call("create_entity", scene=sid, type="camera", name="Main Camera", position=[0, 4, 8]))["entity_id"]
    await ed.call("set_main_camera", scene=sid, entity=camera)
    await ed.call("create_entity", scene=sid, name="Floor", type="box", position=[0, -0.5, 0], scale=[20, 1, 20])
    await ed.call("edit_colliders", scene=sid, entity="Floor", body_type="static", add=[{"shape": "box"}])
    (ed.project / "assets" / "textures").mkdir(parents=True, exist_ok=True)
    (ed.project / TEXTURE).write_bytes(pngdiff.encode(8, 8, bytes([20, 20, 20, 255]) * 64))
    await ed.call("sync_files")
    await ed.call("save_scene", scene=sid)
    return S


async def settings_of(ed: Editor, *keys: str) -> dict:
    got = await ed.call("get_project_settings", keys=list(keys))
    return got.get("settings", got)


def close(a, b, tolerance=1e-3) -> bool:
    return all(abs(x - y) <= tolerance for x, y in zip(a, b))


async def test_a_outside_play_names_play_mode(ed: Editor):
    ed.require_tools("edit_decals", "get_render_stats", "set_project_settings")
    await setup(ed)
    await ed.check_error("edit_decals", spawn={"material": TEXTURE, "point": [0, 0, 0], "size": 1}, contains="play_mode")
    await ed.check_error("edit_decals", contains="play_mode")


async def test_b_max_decals_setting(ed: Editor):
    await setup(ed)
    key = "decals.max_decals"
    ed.check_eq((await settings_of(ed, key))[key], 256, "the default pool")
    yaml = ed.project / "project.yaml"
    ed.check("maxDecals" not in yaml.read_text(), "a default project saves no maxDecals")
    await ed.call("set_project_settings", values={key: 3})
    ed.check_eq((await settings_of(ed, key))[key], 3)
    ed.check("maxDecals: 3" in yaml.read_text(), "saved to project.yaml")
    await ed.call("undo", scope="project")
    ed.check_eq((await settings_of(ed, key))[key], 256, "one undo step")
    await ed.call("redo", scope="project")
    ed.check_eq((await settings_of(ed, key))[key], 3, "redo")
    await ed.check_error("set_project_settings", values={key: 0}, contains=key)
    await ed.check_error("set_project_settings", values={key: 5000}, contains=key)
    # the Device Tiers table has the cell (Low caps it at 64 by default)
    low = (await settings_of(ed, "quality.device_tiers.desktop.low"))["quality.device_tiers.desktop.low"]
    ed.check_eq(low["max_decals"], 64, f"the Low tier's Max Decals: {low}")


async def test_c_edit_decals_in_play(ed: Editor):
    s = await setup(ed)
    # its own pool of 3, whatever ran before it
    await ed.call("set_project_settings", values={"decals.max_decals": 3})
    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    await ed.call("play", action="start", scene=s["scene"], fixed_fps=60, auto_pause=True)
    try:
        await ed.call("wait", frames=3)
        listed = await ed.call("edit_decals")
        ed.check_eq((listed["count"], listed["decals"]), (0, []), f"no decal yet: {listed}")
        ed.check_eq(listed["max"], 3, "Max Decals from the project")
        stats = await ed.call("get_render_stats")
        ed.check("decals" not in stats, "no decals block without a decal")

        # a ray down onto the floor: the point and the normal are the surface's
        got = await ed.call("edit_decals", spawn={"material": TEXTURE, "ray": {"origin": [0, 5, 0], "direction": [0, -1, 0]},
                                                  "size": 1, "lifetime": 20})
        first = got["spawned"]
        ed.check_eq(got["count"], 1, f"one decal: {got}")
        decal = got["decals"][0]
        ed.check_eq(decal["handle"], first)
        ed.check(close(decal["point"], [0, 0, 0], 1e-2), f"on the floor's top: {decal}")
        ed.check(close(decal["normal"], [0, 1, 0], 1e-3), f"facing up: {decal}")
        ed.check(decal["vertices"] > 0, f"clipped onto the floor: {decal}")
        ed.check_eq((decal["lifetime"], decal["permanent"], decal["material"]), (20, False, TEXTURE))

        got = await ed.call("edit_decals", spawn={"material": TEXTURE, "point": [3, 0, 0], "normal": [0, 1, 0], "size": [0.5, 0.5, 0.4],
                                                  "rotation": 30, "permanent": True})
        second = got["spawned"]
        ed.check_eq(got["count"], 2)
        ed.check(any(d["handle"] == second and d["permanent"] for d in got["decals"]), f"the permanent one: {got['decals']}")

        await ed.call("wait", frames=2)
        stats = await ed.call("get_render_stats")
        ed.check("decals" in stats, f"the decals block: {sorted(stats)}")
        block = stats["decals"]
        ed.check_eq((block["max"], block["used"], block["recycled"]), (3, 2, 0), f"{block}")
        ed.check_eq(len(block["by_material"]), 1, f"one material, one mesh: {block}")
        ed.check_eq((block["by_material"][0]["material"], block["by_material"][0]["count"]), (TEXTURE, 2))
        ed.check(block["by_material"][0]["vertices"] > 0, f"{block}")

        # refusals name the cause and change nothing
        await ed.check_error("edit_decals", spawn={"material": TEXTURE, "ray": {"origin": [100, 5, 100], "direction": [0, -1, 0]}, "size": 1},
                             contains="hit no collider")
        await ed.check_error("edit_decals", spawn={"material": TEXTURE, "point": [50, 50, 50], "size": 1}, contains="receive")
        await ed.check_error("edit_decals", spawn={"material": TEXTURE, "point": [0, 0, 0]}, contains="size")
        ed.check_eq((await ed.call("edit_decals"))["count"], 2, "the refusals left the decals")
        # a scene the game does not run is the ref's error, not Play's
        msg = await ed.check_error("edit_decals", scene="NoSuchScene", contains="not running")
        ed.check("play_mode" not in msg, f"the game is playing: {msg}")

        got = await ed.call("edit_decals", remove=[first])
        ed.check_eq((got["removed"], got["count"]), ([first], 1), f"{got}")
        got = await ed.call("edit_decals", remove=[first])
        ed.check_eq(got["not_found"], [first], f"a removed handle is not alive: {got}")
        # the clear runs before the spawn is tried: a refused spawn reports beside it, not as an error
        got = await ed.call("edit_decals", clear=True, spawn={"material": TEXTURE, "point": [50, 50, 50], "size": 1})
        ed.check_eq((got["cleared"], got["count"]), (1, 0), f"{got}")
        ed.check("spawned" not in got and "receive" in got.get("spawn_error", ""), f"the refused spawn: {got}")
        await ed.call("wait", frames=2)
        ed.check("decals" not in await ed.call("get_render_stats"), "no block once cleared")

        # R44: a script fills the pool of 3 every frame: recycled each frame, and the next names the fix
        values = (await ed.call("eval_lua", code=(
            "Engine.onUpdate:add('decal_test', function() "
            f"Decals.spawn('{TEXTURE}', Vector3(1, 0, 1), Vector3(0, 1, 0), 0.5) end) "
            "return Decals.max()")))["values"]
        ed.check_eq(values, [3], "Lua's Decals.max() is the pool")
        await ed.call("wait", frames=40)
        stats = await ed.call("get_render_stats")
        block = stats.get("decals", {})
        ed.check_eq(block.get("used"), 3, f"the pool stays full: {block}")
        ed.check(block.get("recycled", 0) >= 30 and block.get("recycled_last_frame", 0) >= 1, f"recycled every frame: {block}")
        ed.check_in("decals.max_decals", stats.get("next", ""), "next names Max Decals")
        await ed.call("eval_lua", code="Engine.onUpdate:remove('decal_test') return true")

        # R39: the scene loaded again: the old copy's decals go with it, before Stop
        await ed.call("wait", frames=2)
        live = (await ed.call("edit_decals"))["decals"]
        ed.check(live, f"the pool still holds decals: {live}")
        handle = live[0]["handle"]
        await ed.call("eval_lua", code="SceneManager.loadScene(SceneManager.currentSceneName)")
        await ed.call("wait", frames=3)
        alive = await ed.call("eval_lua", code=f"return Decals.isAlive({handle})")
        ed.check_eq(alive["values"], [False], "the unloaded scene's decal")
        ed.check_eq((await ed.call("edit_decals"))["count"], 0, "the new copy starts without decals")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
    await ed.check_error("edit_decals", contains="play_mode")
    errors = (await ed.call("read_console", since=cursor, types=["error"]))["entries"]
    ed.check(not errors, f"unexpected errors: {errors}")
    await ed.call("set_project_settings", values={"decals.max_decals": 256})
