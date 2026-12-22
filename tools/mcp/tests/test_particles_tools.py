"""S20 particles through MCP (docs/specs/S20-particles.md R30, AC15): every tool of the particles group, their
error paths (an invalid patch comes back with its diagnostics, an unknown module, a playing scene),
create_particles on the new component, a capture at a seeked time against its golden
(golden/particles/capture_t2.png; JASPER_PARTICLES_UPDATE_GOLDEN=1 writes it).

Runs in one new empty project; tests run in order and share the editor.

create_particles costs the same in a big scene (S98 REQ-25, REQ-42, AC23): 300 calls into a scene
of 1,000 GameObjects, the mean of the last 50 at most 1.5 times the mean of the first 50 (a wall-clock
budget, reported through harness.over_budget).
"""

from __future__ import annotations

import json
import os
import re
import shutil
import statistics
import time

import yaml

import harness
import pngdiff
import ui_input
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Particles CI"}
TIMEOUT = 1200

HERO = harness.REPO / "tools" / "fixtures" / "pose-animation" / "assets" / "models" / "hero_animated.gltf"
GOLDEN_DIR = harness.REPO / "tools" / "mcp" / "tests" / "golden" / "particles"
UPDATE_GOLDEN = os.environ.get("JASPER_PARTICLES_UPDATE_GOLDEN") == "1"
GOLDEN_SIZE = (320, 180)

S: dict = {}


async def setup(ed: Editor) -> dict:
    """A 3D scene with a camera looking at a fire Particle System, the particles group enabled."""
    if S.get("ed") is ed:
        await ed.call("select_scene", scene=S["scene"])
        return S
    S.clear()
    S["ed"] = ed
    await ed.call("tool_groups", enable=["particles"])
    made = await ed.call("create_scene", name="ParticleLab", type="3D", path="scenes/ParticleLab")
    S["scene"] = made["scene"]["id"]
    await ed.call("select_scene", scene=S["scene"])
    fire = await ed.call("create_particles", scene=S["scene"], name="Fire", preset="fire", position=[0, 0, 0])
    S["fire"] = fire["particle_system"]["id"]
    return S


async def test_create_particles(ed: Editor):
    """create_particles makes one GameObject with the component and an inline effect (the presets kept)."""
    s = await setup(ed)
    got = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    ed.check_eq(got["source"], "inline")
    modules = got["effect"]["modules"]
    ed.check("emission" in modules and "colorOverLifetime" in modules, f"fire's modules: {list(modules)}")
    ed.check_eq(modules["emission"]["rateOverTime"], 60, "the fire preset's rate")
    ed.check_eq(got["diagnostics"], [], "a preset has no diagnostics")


async def test_edit_and_undo(ed: Editor):
    """A merge patch is one undo step; undo gives the JSON back exactly; an invalid one is refused."""
    s = await setup(ed)
    before = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    edited = await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"],
                           patch={"duration": 3, "modules": {"emission": {"rateOverTime": {"mode": "twoConstants", "constant": 5, "constantMax": 9}}}})
    ed.check_eq(edited["changed"], True)
    after = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    ed.check_eq(after["effect"]["duration"], 3)
    ed.check_eq(after["effect"]["modules"]["emission"]["rateOverTime"]["constantMax"], 9)
    await ed.call("undo", scene=s["scene"])
    undone = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    ed.check_eq(undone["effect"], before["effect"], "undo restores the effect exactly")
    await ed.call("redo", scene=s["scene"])
    redone = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    ed.check_eq(redone["effect"], after["effect"], "redo restores the edit exactly")
    await ed.call("undo", scene=s["scene"])

    err = await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"],
                        patch={"modules": {"emission": {"rateOverTime": "lots"}}}, expect_error=True)
    ed.check_in("rateOverTime", err)
    err = await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"], patch={"modules": {"sparkles": {}}}, expect_error=True)
    ed.check_in("sparkles", err)
    err = await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"], patch="nope", expect_error=True)
    ed.check_in("merge patch", err)


async def test_modules(ed: Editor):
    s = await setup(ed)
    added = await ed.call("add_particle_module", scene=s["scene"], entity=s["fire"], module="noise", fields={"strength": 0.5})
    ed.check_in("noise", added["modules"])
    got = await ed.call("get_particle_effect", scene=s["scene"], entity=s["fire"])
    ed.check_eq(got["effect"]["modules"]["noise"]["strength"], 0.5)
    removed = await ed.call("remove_particle_module", scene=s["scene"], entity=s["fire"], module="noise")
    ed.check("noise" not in removed["modules"], f"removed: {removed['modules']}")
    err = await ed.call("add_particle_module", scene=s["scene"], entity=s["fire"], module="glitter", expect_error=True)
    ed.check_in("Unknown module", err)
    err = await ed.call("remove_particle_module", scene=s["scene"], entity=s["fire"], module="renderer", expect_error=True)
    ed.check_in("cannot be removed", err)


async def test_assets_and_assign(ed: Editor):
    """An asset effect: created from a preset, assigned, edited through the GameObject (the asset changes)."""
    s = await setup(ed)
    made = await ed.call("create_particle_effect", path="assets/fx/smoke.particles", preset="smoke")
    ed.check_eq(made["path"], "assets/fx/smoke.particles", "paths are the project's asset paths")
    ed.check(len(made["guid"]) == 32, f"guid: {made['guid']}")
    err = await ed.call("create_particle_effect", path="assets/fx/smoke.particles", preset="smoke", expect_error=True)
    ed.check_in("exists", err)
    err = await ed.call("create_particle_effect", path="assets/fx/bad.particles", effect={"duration": -1}, expect_error=True)
    ed.check_in("duration", err)

    smoke = await ed.call("create_particles", scene=s["scene"], name="Smoke", preset="none", position=[3, 0, 0])
    entity = smoke["particle_system"]["id"]
    assigned = await ed.call("set_particle_effect", scene=s["scene"], entity=entity, effect="assets/fx/smoke.particles")
    ed.check_eq(assigned["source"], "asset")
    ed.check_eq(assigned["path"], "assets/fx/smoke.particles")
    await ed.call("edit_particle_effect", scene=s["scene"], entity=entity, patch={"modules": {"main": {"startSpeed": 2}}})
    by_path = await ed.call("get_particle_effect", path="assets/fx/smoke.particles")
    ed.check_eq(by_path["effect"]["modules"]["main"]["startSpeed"], 2, "the GameObject's edit changed the asset")
    text = (ed.project / "assets" / "fx" / "smoke.particles").read_text()
    ed.check_in('"startSpeed": 2', text)
    inline = await ed.call("set_particle_effect", scene=s["scene"], entity=entity, effect="inline")
    ed.check_eq(inline["source"], "inline")
    copied = await ed.call("get_particle_effect", scene=s["scene"], entity=entity)
    ed.check_eq(copied["effect"]["modules"]["main"]["startSpeed"], 2, "copy_to_inline kept the asset's effect")


async def test_control_and_stats(ed: Editor):
    """Edit-mode playback through the Scene view's preview: play advances time, seek lands on it, emit adds."""
    s = await setup(ed)
    await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"], patch={"seed": 7})
    played = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="play")
    ed.check_eq(played["edit_mode"], True)
    for _ in range(10):
        await ed.call("wait", frames=3)
        stats = await ed.call("get_particle_stats", scene=s["scene"], entity=s["fire"])
        system = stats["systems"][0]
        if system["time"] > 0 and system["particle_count"] > 0:
            break
    ed.check(system["time"] > 0 and system["particle_count"] > 0, f"the preview played: {system}")
    sought = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="seek", time=1.5)
    ed.check(abs(sought["stats"]["time"] - 1.5) < 0.05, f"seek: {sought['stats']}")
    await ui_input.frames(ed, 10)
    held = await ed.call("get_particle_stats", scene=s["scene"], entity=s["fire"])
    ed.check(abs(held["systems"][0]["time"] - 1.5) < 0.05, f"a seek holds the preview: {held['systems'][0]}")
    cleared = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="clear")
    ed.check_eq(cleared["stats"]["particle_count"], 0)
    # emitted particles are born at the system's next tick; a cleared (stopped) system emits only them
    await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="emit", count=10)
    one = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="step", ticks=1)
    ed.check_eq(one["stats"]["particle_count"], 10, f"emit: {one['stats']}")
    stepped = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="step", ticks=30)
    ed.check(stepped["stats"]["tick_count"] >= 30, f"step: {stepped['stats']}")
    everything = await ed.call("get_particle_stats", scene=s["scene"])
    ed.check(len(everything["systems"]) >= 1 and "world" in everything, f"stats: {everything}")
    err = await ed.call("control_particles", scene=s["scene"], entity=s["fire"], action="dance", expect_error=True)
    ed.check_in("action must be", err)


async def test_capture_golden(ed: Editor):
    """The fire at 2 s through a game camera, against its golden."""
    s = await setup(ed)
    await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"], patch={"seed": 11})
    camera = await ed.call("create_entity", scene=s["scene"], type="camera", name="ParticleCamera")
    await ed.call("set_transform", scene=s["scene"], entity=camera["entity_id"], position=[0, 1, 6])
    await ed.call("set_main_camera", scene=s["scene"], entity=camera["entity_id"])
    await ed.call("configure_game_view", aspect="16:9")
    r = await ed.call_raw("capture_particles", {"scene": s["scene"], "entity": s["fire"], "time": 2.0, "camera": "game", "max_width": 0})
    ed.check(not r.is_error and r.images, f"capture: {r.text[:300]}")
    ed.check(abs(r.value["time"] - 2.0) < 1e-6 and r.value["stats"]["particle_count"] > 0, f"capture: {r.value}")
    png = r.images[0][0]
    (ed.scratch.root / "capture_t2.png").write_bytes(png)
    image = pngdiff.decode(png)
    if "canvas_rect_in_image" in r.value:
        rect = r.value["canvas_rect_in_image"]
        image = pngdiff.crop(image, round(rect["x"]), round(rect["y"]), round(rect["width"]), round(rect["height"]))
    image = pngdiff.downscale(image, *GOLDEN_SIZE)
    path = GOLDEN_DIR / "capture_t2.png"
    if UPDATE_GOLDEN:
        GOLDEN_DIR.mkdir(parents=True, exist_ok=True)
        path.write_bytes(pngdiff.encode(image))
        copy = harness.REPO / "build" / "particles_golden" / path.name
        copy.parent.mkdir(parents=True, exist_ok=True)
        copy.write_bytes(path.read_bytes())
        print(f"     [golden] wrote {path.relative_to(harness.REPO)}: look at it")
        return
    ed.check(path.is_file(), f"no golden {path} (JASPER_PARTICLES_UPDATE_GOLDEN=1 writes it)")
    ok, fraction, diff = pngdiff.compare(image, pngdiff.load(path), 24, 0.01)
    if not ok:
        (ed.scratch.root / "capture_t2.actual.png").write_bytes(pngdiff.encode(image))
        (ed.scratch.root / "capture_t2.diff.png").write_bytes(diff or b"")
        ed.keep = True
    ed.check(ok, f"capture_t2: {fraction * 100:.3f}% of the pixels differ from the golden")


async def test_instance_limit(ed: Editor):
    """docs/specs/particle-limits-paths-skinned-shape.md AC4: Max Instances, When Limited and Fallback Effect patch and
    undo; Use Fallback without a fallback and a fallback chain that comes back are refused; three plays of an effect
    limited to 2 send the third to its fallback, and get_particle_stats says so."""
    s = await setup(ed)
    boom = (await ed.call("create_particle_effect", path="assets/fx/boom.particles", preset="fire"))["path"]
    lite = (await ed.call("create_particle_effect", path="assets/fx/boom_lite.particles", preset="sparks"))["path"]
    # the Inspector's order (When Limited before Fallback Effect): the file still loads, with a warning
    half = await ed.call("edit_particle_effect", path=boom, patch={"maxInstances": 2, "whenLimited": "useFallback"})
    ed.check([d for d in half["diagnostics"] if d.get("code") == "fallback_missing" and d["severity"] == "warning"], f"{half['diagnostics']}")
    ed.check_eq((await ed.call("get_particle_effect", path=boom))["effect"]["whenLimited"], "useFallback", "the file reads back")
    edited = await ed.call("edit_particle_effect", path=boom, patch={"maxInstances": 2, "whenLimited": "useFallback", "fallbackEffect": lite})
    ed.check_eq(edited["changed"], True)
    got = await ed.call("get_particle_effect", path=boom)
    ed.check_eq((got["effect"]["maxInstances"], got["effect"]["whenLimited"], got["effect"]["fallbackEffect"]), (2, "useFallback", lite))
    err = await ed.call("edit_particle_effect", path=lite, patch={"maxInstances": 1, "whenLimited": "useFallback", "fallbackEffect": boom},
                        expect_error=True)
    ed.check_in("comes back", err)
    ed.check("fallbackEffect" not in (await ed.call("get_particle_effect", path=lite))["effect"], "the refused edit changed nothing")

    ids = []
    for i in range(3):
        made = await ed.call("create_particles", scene=s["scene"], name=f"Boom{i}", preset="none", position=[2 * i, 0, -6])
        ids.append(made["particle_system"]["id"])
        await ed.call("set_particle_effect", scene=s["scene"], entity=ids[-1], effect=boom)
    try:
        for entity in ids:
            await ed.call("control_particles", scene=s["scene"], entity=entity, action="play")
        stats = await ed.call("get_particle_stats", scene=s["scene"])
        rows = {row["path"]: row for row in stats["instances_by_effect"]}
        ed.check(boom in rows, f"instances_by_effect: {stats['instances_by_effect']}")
        ed.check_eq((rows[boom]["live"], rows[boom]["max_instances"], rows[boom]["when_limited"], rows[boom]["fell_back"]),
                    (2, 2, "useFallback", 1))
        ed.check_eq(rows[lite]["live"], 1, "the third plays the fallback")
        # (which one depends on the order they started: the Scene view's preview plays the selected one too)
        each = [(await ed.call("get_particle_stats", scene=s["scene"], entity=e))["systems"][0] for e in ids]
        fallbacks = [(x["effect_playing"], x["fallback"]) for x in each if x["fallback"]]
        ed.check_eq(fallbacks, [(lite, True)], "one of the three plays the fallback")
    finally:
        for entity in ids:
            await ed.call("control_particles", scene=s["scene"], entity=entity, action="stop")
    await ed.call("undo", scope="project")
    ed.check_eq((await ed.call("get_particle_effect", path=boom))["effect"].get("fallbackEffect"), None, "undo the fallback")
    await ed.call("undo", scope="project")
    ed.check("maxInstances" not in (await ed.call("get_particle_effect", path=boom))["effect"], "undo removes the limit")


async def test_bindings(ed: Editor):
    """AC8, AC14: a Path shape without a binding warns path_unbound with its Inspector row; path_binding (a GameObject
    and a point) and skinned_mesh_renderer set the component in one undo step; a GameObject without a skinned Mesh is
    an error naming skinned_mesh_renderer."""
    s = await setup(ed)
    (ed.project / "assets" / "models").mkdir(parents=True, exist_ok=True)
    shutil.copy(HERO, ed.project / "assets" / "models" / "hero_animated.gltf")
    await ed.call("sync_files")
    beam = (await ed.call("create_particles", scene=s["scene"], name="Beam", preset="none", position=[0, 0, 4]))["particle_system"]["id"]
    hand = (await ed.call("create_entity", scene=s["scene"], type="empty", name="Hand", position=[1, 1, 4], select=False))["entity_id"]
    got = await ed.call("edit_particle_effect", scene=s["scene"], entity=beam, patch={"modules": {"shape": {"shape": "path", "radius": 0}}})
    unbound = [d for d in got["diagnostics"] if "Inspector > Particle System > Path" in d.get("fix", "") or "Path is Authored" in d["message"]]
    ed.check(unbound, f"path_unbound: {got['diagnostics']}")

    bound = await ed.call("edit_particle_effect", scene=s["scene"], entity=beam, path_binding={"mode": "endpoints", "from": hand, "to": [0, 5, 4]})
    ed.check_eq(bound["changed"], True)
    ed.check_eq(bound["path_binding"]["mode"], "endpoints")
    ed.check_eq(bound["path_binding"]["to"], [0, 5, 4])
    ed.check(isinstance(bound["path_binding"]["from"], dict), f"from follows the GameObject: {bound['path_binding']}")
    ed.check(not [d for d in bound["diagnostics"] if "Path is Authored" in d["message"]], f"bound: {bound['diagnostics']}")
    await ed.call("undo", scene=s["scene"])
    undone = await ed.call("get_particle_effect", scene=s["scene"], entity=beam)
    ed.check([d for d in undone["diagnostics"] if "Path is Authored" in d["message"]], "undo unbinds the path")
    # the Inspector's rows set the nested properties (path.mode, path.to): one undo step each
    await ed.call("set_properties", scene=s["scene"], entity=beam, values={"particlesystem": {"path.mode": "endpoints"}})
    await ed.call("set_properties", scene=s["scene"], entity=beam, values={"particlesystem": {"path.to": [0, 2, 4]}})
    rows = await ed.call("get_particle_effect", scene=s["scene"], entity=beam)
    ed.check(not [d for d in rows["diagnostics"] if "Path is Authored" in d["message"]], f"rows bound it: {rows['diagnostics']}")
    await ed.call("undo", scene=s["scene"])
    await ed.call("undo", scene=s["scene"])
    rows = await ed.call("get_particle_effect", scene=s["scene"], entity=beam)
    ed.check([d for d in rows["diagnostics"] if "Path is Authored" in d["message"]], "two undos put the rows back")
    err = await ed.call("edit_particle_effect", path="assets/fx/boom.particles", path_binding=None, expect_error=True)
    ed.check_in("entity", err)

    err = await ed.call("edit_particle_effect", scene=s["scene"], entity=beam, skinned_mesh_renderer=hand, expect_error=True)
    ed.check_in("skinned_mesh_renderer", err)
    ed.check_in("no skinned Mesh", err)
    hero = (await ed.call("create_entity", scene=s["scene"], type="model", name="Hero", model="assets/models/hero_animated.gltf",
                          position=[0, 0, 8], select=False))["entity_id"]
    await ed.call("wait", frames=5)
    skinned = await ed.call("edit_particle_effect", scene=s["scene"], entity=beam, skinned_mesh_renderer=hero,
                            patch={"modules": {"shape": {"shape": "skinnedMeshRenderer", "emitFrom": "triangle", "followBone": True}}})
    ed.check_eq(skinned["changed"], True)
    ed.check(isinstance(skinned["skinned_mesh_renderer"], dict), f"skinned: {skinned}")
    ed.check(not [d for d in skinned["diagnostics"] if d["message"].startswith("the Skinned Mesh Renderer shape has no")],
             f"bound: {skinned['diagnostics']}")
    await ed.call("undo", scene=s["scene"])
    again = await ed.call("get_particle_effect", scene=s["scene"], entity=beam)
    ed.check_eq(again["effect"]["modules"]["shape"]["shape"], "path", "the patch and the binding are one undo step")
    err = await ed.call("edit_particle_effect", scene=s["scene"], entity=beam, path_binding={"mode": "loop"}, expect_error=True)
    ed.check_in("path_binding.mode", err)


async def test_playing_scene_refuses_edits(ed: Editor):
    s = await setup(ed)
    await ed.call("play", action="start")
    try:
        await ed.call("wait", frames=10)
        stats = await ed.call("get_particle_stats", scene=s["scene"])
        ed.check(any(item["playing"] for item in stats["systems"]), f"Play On Awake systems play: {stats['systems']}")
        err = await ed.call("edit_particle_effect", scene=s["scene"], entity=s["fire"], patch={"duration": 2}, expect_error=True)
        ed.check_in("playing", err)
    finally:
        await ed.call("play", action="stop")


KEPT_TINY = ('{"version": 1, "modules": [{"type": "main", "startLifetime": {"mode": "twoConstants", "constant": 0.0001, '
             '"constantMax": 2}}, {"type": "emission", "rateOverTime": 7}, {"type": "noise", "strength": 3}]}')
KEPT_BROKEN = ('{"version": 1, "modules": [{"type": "main", "startSize": -1}, {"type": "emission", "rateOverTime": 7}, '
               '{"type": "noise", "strength": 3}]}')


async def test_unreadable_inline_effect_is_not_edited(ed: Editor):
    """#1136: an inline effect whose scene file holds a value it does not read. Unity's sub-millisecond
    Start Lifetime reads raised (#1102), so its edit keeps every module; one that still does not read
    (Start Size -1) is refused by every edit, which names the value and the file, rather than edited from
    the default effect the GameObject holds (that wrote over the effect and lost its modules), and a
    save keeps the authored effect."""
    await ed.call("tool_groups", enable=["particles"])
    made = await ed.call("create_scene", name="Kept", type="3D", path="scenes/Kept")
    scene = made["scene"]["id"]
    for name in ("Tiny", "Broken"):
        await ed.call("create_particles", scene=scene, name=name, preset="fire", position=[0, 0, 0])
    saved = await ed.call("save_scene", scene=scene)
    path = saved["scene"]["path"]
    file = ed.project / path
    text = file.read_text()
    for name, effect in (("Tiny", KEPT_TINY), ("Broken", KEPT_BROKEN)):
        at = text.index(f"name: {name}\n")
        found = re.compile(r'inlineEffect: "(?:[^"\\]|\\.)*"').search(text, at)
        ed.check(found is not None, f"{name}'s inline effect in the saved scene")
        text = text[:found.start()] + "inlineEffect: '" + effect + "'" + text[found.end():]
    file.write_text(text)
    await ed.call("close_scene", scene=scene)
    await ed.call("open_scene", scene=path)
    tiny = (await ed.call("find_entities", scene=scene, name="Tiny"))["entities"][0]["id"]
    broken = (await ed.call("find_entities", scene=scene, name="Broken"))["entities"][0]["id"]

    # the reporter's effect: read raised, edited with its modules
    await ed.call("edit_particle_effect", scene=scene, entity=tiny, patch={"duration": 3})
    effect = (await ed.call("get_particle_effect", scene=scene, entity=tiny))["effect"]
    ed.check_eq(effect["duration"], 3)
    ed.check_eq(effect["modules"]["emission"]["rateOverTime"], 7, "the edit kept the emission module")
    ed.check_eq(effect["modules"]["noise"]["strength"], 3, "the edit kept the noise module")

    # one that does not read: refused, the value and the file named, nothing changed
    for tool, args in (("edit_particle_effect", {"patch": {"duration": 3}}),
                       ("edit_particle_effect", {"patch": {"duration": 3}, "dry_run": True}),
                       ("add_particle_module", {"module": "orbit"}),
                       ("remove_particle_module", {"module": "noise"}),
                       ("get_particle_effect", {})):
        err = await ed.call(tool, scene=scene, entity=broken, expect_error=True, **args)
        ed.check_in("main.startSize: must be within 0 and", err)
        ed.check_in("Kept.scene", err)
        ed.check_in("open_scene", err)
    await ed.call("save_scene", scene=scene)
    stored = {}
    for node in yaml.safe_load(file.read_text())["entities"]:
        if node.get("name") in ("Tiny", "Broken"):
            stored[node["name"]] = json.loads(node["components"]["particlesystem"]["inlineEffect"])
    ed.check_eq(stored["Broken"], json.loads(KEPT_BROKEN), "the save kept the authored effect")
    ed.check_eq(stored["Tiny"]["duration"], 3)
    kinds = {m["type"] for m in stored["Tiny"]["modules"]}
    ed.check({"emission", "noise"} <= kinds and "shape" not in kinds, f"the edited effect's modules: {sorted(kinds)}")


async def test_migration_report(ed: Editor):
    report = await ed.call("get_particle_migration_report")
    ed.check_eq(report["count"], 0, "a new project converted nothing")


# ---- create_particles in a big scene (S98 REQ-25) ----

PERF_GAMEOBJECTS = 1000
PERF_CALLS = 300
PERF_WINDOW = 50


async def test_create_particles_flat_cost(ed: Editor):
    sid = (await ed.call("create_scene", name="Big", type="3D", path="scenes/Big"))["scene"]["id"]
    for start in range(0, PERF_GAMEOBJECTS, 200):
        await ed.batch([("create_entity", {"scene": sid, "type": "cube", "name": f"Box {i}", "position": [i % 40, 0, i // 40]})
                        for i in range(start, min(start + 200, PERF_GAMEOBJECTS))])
    made = await ed.call("batch", calls=[{"tool": "find_entities", "arguments": {"scene": sid, "name": "Box 999"}}])
    ed.check("Box 999" in str(made), "the scene holds its GameObjects")

    times: list[float] = []
    for i in range(PERF_CALLS):
        t0 = time.perf_counter()
        made = await ed.call("create_particles", scene=sid, preset="fire", name=f"Fire {i}", position=[i % 30, 2, i // 30])
        times.append(time.perf_counter() - t0)
        ed.check(made["created"], f"call {i} made a system")
    first, last = statistics.mean(times[:PERF_WINDOW]), statistics.mean(times[-PERF_WINDOW:])
    ratio = last / first
    print(f"     [bench] create_particles: first {PERF_WINDOW} mean {first * 1000:.1f} ms, last {PERF_WINDOW} mean {last * 1000:.1f} ms, "
          f"ratio {ratio:.2f}", flush=True)
    over = harness.over_budget("create_particles last/first mean", {"ratio": ratio}, 1.5, unit="x")
    ed.check(not over, f"the cost grows with the scene: {over}")
