#!/usr/bin/env python3
# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Writes the baked lighting fixtures of docs/specs/S105-baked-dynamic-lighting.md, each an editor-made
project built only through the feature's own MCP tools (create_entity, set_properties,
apply_light_preset, bake_lighting, save_scene; tools/mcp/harness.py), so making them is an end-to-end
run of the feature too:

- tools/fixtures/lighting/room (AC18, AC24, AC25, AC27): one scene, Room. A floor, four walls and a
  dividing wall with a doorway and a pillar (built-in primitives that contribute), a Mixed Point light with the
  `candle` preset on one side and a Mixed Spot light with bounce on the other, two balls that do not
  contribute (the moving-object path; one behind the pillar, in its depth-tile shadow from the candle), a camera, and its committed final bake at a low texel
  density. The candle's Effect Speed is 0, so it holds the level it has at time 0 and the game's
  frame is the editor's at any time (recorded at Device Tier Low, the tier the smoke test's software-rendered player
  detects). A Lua script on the camera logs once both lights are BAKED in
  the game (smoke-expect.txt); smoke-shaders-expect.txt names the baked variants the export must generate;
  smoke-golden.json holds the editor's frame of the scene (record_game)
  that the game's own frame must match (SMOKE_PLAY=1); runtimeShaders is off, so a baked lighting
  variant the build lacks is an error, not a run-time compile.
- tools/fixtures/lighting/bench (AC20, the spec's Performance section): bench.scene, 32 Mixed point
  and spot lights on a 10 m grid (range 9: at most 4 reach a texel), 4 of them with bounce, 200
  contributors (a floor, spheres, tori and boxes: about 99,000 occluder triangles), 10 skinned
  columns (tools/fixtures/shader-library's skinned_column.gltf) that do not contribute, and a
  texel density tuned so a bake covers about 1,000,000 receiver texels. Its bake is not committed
  (tens of MB): tools/performance/baked_lighting_bench.py bakes it.

    uv run --no-project --with-requirements tools/mcp/requirements.txt python tools/fixtures/make_lighting_fixtures.py [--only room|bench]
    SMOKE_METHOD=compile SMOKE_PLAY=1 tools/smoke-test.sh <a copy of tools/fixtures/lighting/room>
"""

from __future__ import annotations

import argparse
import asyncio
import json
import math
import shutil
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "mcp"))

from harness import Editor  # noqa: E402

FIXTURES = REPO / "tools" / "fixtures" / "lighting"
IGNORE_PATTERNS = (".jasperengine", "build", ".clangd", ".vscode", ".luarc.json", "AGENTS.md", "CLAUDE.md", "CMakeLists.txt",
                   ".gitignore", ".gitattributes", "*.lock", "lock")
WIDTH, HEIGHT = 640, 360
# the committed room bake stays small: lower densities are tried until it fits
ROOM_DENSITIES = (8, 6, 4)
ROOM_MAX_BYTES = 300 * 1024
SKINNED = REPO / "tools" / "fixtures" / "shader-library" / "assets" / "models" / "skinned_column.gltf"
BENCH_TEXELS = 1_000_000

ROOM_CHECK = """---@class BakedRoomCheck : ScriptInstance
-- On the camera: logs once both Mixed lights are BAKED in the game (the scene's .lightbake loaded)
local BakedRoomCheck = { properties = {} }

local LIGHTS = { "Candle Light", "Spot Light" }

function BakedRoomCheck:init()
    self.frames = 0
    self.done = false
    RegisterEngineEvent(self, "onUpdate")
end

function BakedRoomCheck:onUpdate()
    if self.done then return end
    self.frames = self.frames + 1
    local baked, states = 0, {}
    for _, name in ipairs(LIGHTS) do
        local light = Light(self.scene, self.scene:findEntity(name))
        local state = light.bakeState
        states[#states + 1] = name .. "=" .. tostring(state)
        if LightBakeState ~= nil and state == LightBakeState.BAKED then baked = baked + 1 end
    end
    if baked == #LIGHTS then
        self.done = true
        Log.print("[gate] baked room: Candle Light and Spot Light are BAKED")
    elseif self.frames >= 90 then
        self.done = true
        Log.error("[gate] baked room: not baked after 90 frames: " .. table.concat(states, ", "))
    end
end

return BakedRoomCheck
"""

ROOM_SHADERS = """# tools/smoke-test.sh: text the names of the shaders the export generates must hold (make_lighting_fixtures.py):
# the baked variants ship, so the game compiles none at run time. A name ends in its last bit before " (":
# "Bk1 (" ends a depth-tile variant (MESH field 1: the balls, which do not contribute), "Bk1Bk2 (" a variant of
# masks with bounce (field 3: the receivers, lit by the Spot light's bounce)
Bk1 (
Bk1Bk2 (
"""

ROOM_EXPECT = """# tools/smoke-test.sh: lines the exported game logs (tools/fixtures/make_lighting_fixtures.py)
[gate] baked room: Candle Light and Spot Light are BAKED
"""


async def bake(ed: Editor, scene, timeout: float = 1800, **args) -> dict:
    """bake_lighting as a job, polled (a long bake outlives one call's timeout); the job's report"""
    started = await ed.call("bake_lighting", scene=scene, wait=False, **args)
    if "job_id" not in started:
        return started
    deadline = time.monotonic() + timeout
    while True:
        job = await ed.call("get_job", job_id=started["job_id"])
        if job["status"] != "running":
            break
        if time.monotonic() > deadline:
            await ed.call("cancel_job", job_id=started["job_id"])
            raise RuntimeError(f"bake_lighting {args}: still running after {timeout} s")
        await asyncio.sleep(0.5)
    if job["status"] != "succeeded":
        raise RuntimeError(f"bake_lighting {args}: {json.dumps(job)[:3000]}")
    return job.get("result", job)


def check_report(report: dict, lights: int, what: str) -> None:
    if report["lights"]["baked"] != lights or report["lights"]["overflowed"]:
        raise RuntimeError(f"{what}: {lights} lights should bake, none overflow: {json.dumps(report)[:3000]}")


async def delete_suns(ed: Editor, scene) -> None:
    """a new 3D scene's Directional Light and sky would light the whole fixture: the Mixed lights and a dim
    ambient stay"""
    for found in (await ed.call("find_entities", scene=scene, component="light"))["entities"]:
        got = await ed.call("get_entity", scene=scene, entity=found["id"], components=["light"])
        if got["components"]["light"].get("type") == "directional":
            await ed.call("delete_entities", scene=scene, entities=[found["id"]])
    skies = [found["id"] for found in (await ed.call("find_entities", scene=scene, component="skybox"))["entities"]]
    if skies:
        await ed.call("delete_entities", scene=scene, entities=skies)
    await ed.call("set_scene_settings", scene=scene, settings={"global_illumination_intensity": 0.08})


async def contribute(ed: Editor, scene, entities: list) -> None:
    await ed.call("set_properties", scene=scene, entities=entities, values={"mesh": {"contributeBakedLighting": True}})


async def camera(ed: Editor, scene, name: str, position: list, target: list) -> int:
    made = (await ed.call("create_entity", scene=scene, type="camera", name=name, position=position, select=False))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=made, values={"camera": {"type": "perspective", "target": target, "farClip": 500}})
    await ed.call("set_main_camera", scene=scene, entity=made)
    return made


def copy_project(ed: Editor, target: Path, skip: tuple = ()) -> None:
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(ed.project, target, ignore=shutil.ignore_patterns(*IGNORE_PATTERNS, *skip))


async def make_room() -> None:
    target = FIXTURES / "room"
    async with Editor(create=True, name="Baked Lighting Room", label="fixture-lighting-room") as ed:
        await ed.call("tool_groups", enable=["lighting"])
        await ed.call("set_project_settings", values={"graphics.canvas_width": WIDTH, "graphics.canvas_height": HEIGHT,
                                                        "player.window_width": WIDTH, "player.window_height": HEIGHT})
        made = await ed.call("create_scene", name="Room", type="3D", path="scenes/Room", close_previous=True, unsaved="discard", in_build=True)
        sid = made["scene"]["id"]
        await ed.call("select_scene", scene=sid)
        await ed.call("edit_build_scenes", action="set_start", scene=sid)
        await delete_suns(ed, sid)

        # a 10 x 8 m room, 3 m high, split by a wall with a 2 m doorway at its north end
        meshes = [(await ed.call("create_entity", scene=sid, type="plane", name="Floor", scale=[1, 1, 0.8], select=False))["entity_id"]]
        for name, position, scale in (("North Wall", [0, 1.5, -4.1], [10.4, 3, 0.2]), ("South Wall", [0, 1.5, 4.1], [10.4, 3, 0.2]),
                                      ("East Wall", [5.1, 1.5, 0], [0.2, 3, 8]), ("West Wall", [-5.1, 1.5, 0], [0.2, 3, 8]),
                                      ("Dividing Wall", [0, 1.5, 1], [0.2, 3, 6])):
            meshes.append((await ed.call("create_entity", scene=sid, type="cube", name=name, position=position, scale=scale,
                                         select=False))["entity_id"])
        # a pillar between the candle and a ball that does not contribute: the ball takes the pillar's shadow from the
        # candle's depth tile, the moving-object path (dark in a game that lacks the depth-tile variant)
        meshes.append((await ed.call("create_entity", scene=sid, type="cube", name="Pillar", position=[-2.5, 1, 0.2],
                                     scale=[2, 2, 0.4], select=False))["entity_id"])
        await contribute(ed, sid, meshes)
        await ed.call("create_entity", scene=sid, type="sphere", name="Hidden Ball", position=[-2.5, 0.8, -1.6], scale=[0.8, 0.8, 0.8],
                      select=False)
        # in the spot's cone, lit and shadowed as a moving object (it does not contribute)
        await ed.call("create_entity", scene=sid, type="sphere", name="Moving Ball", position=[2.5, 0.5, 0.5], scale=[0.5, 0.5, 0.5],
                      select=False)

        candle = await ed.call("apply_light_preset", scene=sid, preset="candle", position=[-2.5, 1.2, 1.5])
        candle_id = candle["entity"]["id"]
        # Effect Speed 0: the candle holds its time-0 level, so the editor's and the game's frames agree
        await ed.call("set_properties", scene=sid, entity=candle_id,
                      values={"light": {"bakeMode": "mixed", "range": 7, "intensity": 6, "effectSpeed": 0}})
        spot = (await ed.call("create_entity", scene=sid, type="spot_light", name="Spot Light", position=[2.5, 2.8, 2.5],
                              select=False))["entity_id"]
        await ed.call("set_properties", scene=sid, entity=spot,
                      values={"light": {"bakeMode": "mixed", "bakeBounce": True, "range": 8, "intensity": 6,
                                        "direction": [0, -1, -0.6], "shadows": True}})
        # steep enough to see the floor over the south wall
        await camera(ed, sid, "Main Camera", [0, 13, 7], [0, 0, -0.5])
        await ed.call("create_script", kind="lua", name="BakedRoomCheck", content=ROOM_CHECK, scene=sid, entity="Main Camera")

        await ed.call("save_scene", scene=sid)
        for density in ROOM_DENSITIES:
            report = await bake(ed, sid, mode="full", quality="final",
                                settings={"texels_per_meter": density, "mask_channels": 4, "bounce_channels": 4})
            check_report(report, 2, "the room")
            print(f"[fixture] room at {density} texels/m: {report['texels']} texels, {report['pages']} x {report['page_size']}^2, "
                  f"{report['disk_bytes']} bytes on disk, {report['seconds']} s")
            if report["disk_bytes"] <= ROOM_MAX_BYTES:
                break
        else:
            raise RuntimeError(f"the room's bake is over {ROOM_MAX_BYTES} bytes at {ROOM_DENSITIES[-1]} texels/m")
        info = await ed.call("get_lighting_info", scene=sid)
        states = {item["entity"]["name"]: item["bake_state"] for item in info["lights"]}
        if set(states.values()) != {"baked"}:
            raise RuntimeError(f"the room's lights after the bake: {states}; findings {info['findings']}")
        print(f"[fixture] room lights {states}, findings {[f['code'] for f in info['findings']]}")

        await ed.call("save_scene", scene=sid)
        await ed.call("save_project")
        frames = ed.scratch.root / "golden"
        # the smoke test's player renders with llvmpipe, which it detects as Device Tier Low (Device::detect); the editor
        # applies no detected tier, so the frame is recorded at the tier the game gets
        await ed.call("set_device_simulation", tier="low", platform="desktop")
        try:
            await ed.call("record_game", frames=1, format="png", width=WIDTH, height=HEIGHT, output=str(frames), timeout_seconds=900)
        finally:
            await ed.call("set_device_simulation", tier="auto", platform="auto")
        golden = sorted(frames.rglob("*.png"))
        if not golden:
            raise RuntimeError("record_game wrote no frame")
        copy_project(ed, target)
        shutil.copyfile(golden[-1], target / "smoke-golden.png")
    # a variant the build lacks is then an error the smoke test sees, never a run-time compile (AC24)
    yaml = (target / "project.yaml").read_text()
    if "runtimeShaders:" not in yaml:
        (target / "project.yaml").write_text(yaml.rstrip("\n") + "\nruntimeShaders: false\n")
    (target / "smoke-expect.txt").write_text(ROOM_EXPECT)
    (target / "smoke-shaders-expect.txt").write_text(ROOM_SHADERS)
    (target / "smoke-golden.json").write_text(json.dumps(
        {"image": "smoke-golden.png", "tolerance": 24, "max_fraction": 0.002,
         "about": "the editor's frame of the start scene (record_game) at Device Tier Low, the tier the software-rendered game "
                  "detects; the game's own frame (SMOKE_PLAY=1) must match it: the game loads the cooked bake and its two Mixed "
                  "lights shade as in the editor (S105 AC27; measured 0.00 % over the tolerance, and the ball behind the pillar, lit, would be more than 0.2 %)"},
        indent=1) + "\n")
    print(f"[fixture] wrote {target}: {sorted(str(p.relative_to(target)) for p in target.rglob('*') if p.is_file())}")


async def make_bench() -> None:
    target = FIXTURES / "bench"
    async with Editor(create=True, name="Baked Lighting Bench", label="fixture-lighting-bench") as ed:
        await ed.call("tool_groups", enable=["lighting"])
        (ed.project / "assets" / "models").mkdir(parents=True, exist_ok=True)
        shutil.copy(SKINNED, ed.project / "assets" / "models" / "skinned_column.gltf")
        await ed.call("sync_files", paths=["assets/models/skinned_column.gltf"])
        made = await ed.call("create_scene", name="BakedLightingBench", type="3D", path="bench", close_previous=True, unsaved="discard", in_build=True)
        sid = made["scene"]["id"]
        await ed.call("select_scene", scene=sid)
        await ed.call("edit_build_scenes", action="set_start", scene=sid)
        await delete_suns(ed, sid)

        # 80 x 40 m of floor; 199 objects on a 4 m grid between the lights
        contributors = [(await ed.call("create_entity", scene=sid, type="plane", name="Floor", scale=[8, 1, 4], select=False))["entity_id"]]
        spots = [(-38 + 4 * a, -18 + 4 * b) for b in range(10) for a in range(20)]
        for k, (x, z) in enumerate(spots[:199]):
            if k % 20 < 7:   # 70 spheres
                kind, name, position, scale = "sphere", f"Sphere{k}", [x, 0.6, z], [0.6, 0.6, 0.6]
            elif k % 20 == 7:   # 10 tori
                kind, name, position, scale = "torus", f"Torus{k}", [x, 0.3, z], [0.6, 0.6, 0.6]
            else:   # 119 boxes
                kind, name, position, scale = "cube", f"Box{k}", [x, 1, z], [1.2, 2, 1.2]
            contributors.append((await ed.call("create_entity", scene=sid, type=kind, name=name, position=position, scale=scale,
                                               select=False))["entity_id"])
        await contribute(ed, sid, contributors)

        # 32 Mixed lights on a 10 m grid, range 9: a texel is in reach of 4 at most; points and spots alternate
        lights = []
        for j in range(4):
            for i in range(8):
                spot = (i + j) % 2 == 1
                made = await ed.call("create_entity", scene=sid, type="spot_light" if spot else "point_light",
                                     name=f"{'Spot' if spot else 'Point'}{j}{i}", position=[-35 + 10 * i, 4 if spot else 3, -15 + 10 * j],
                                     select=False)
                lights.append(made["entity_id"])
        await ed.call("set_properties", scene=sid, entities=lights,
                      values={"light": {"bakeMode": "mixed", "range": 9, "intensity": 4, "direction": [0, -1, 0]}})
        bounce = [lights[0], lights[10], lights[21], lights[31]]   # two points and two spots, far apart
        await ed.call("set_properties", scene=sid, entities=bounce, values={"light": {"bakeBounce": True}})

        # 10 skinned columns in a cluster before the camera, inside the reach of four lights
        for k in range(10):
            await ed.call("create_entity", scene=sid, type="model", name=f"Character{k}", model="assets/models/skinned_column.gltf",
                          position=[-1.8 + 0.9 * (k % 5), 0, 8 + 1.0 * (k // 5)], scale=[1.5, 1.5, 1.5], select=False)
        await camera(ed, sid, "Main Camera", [0, 16, 30], [0, 0, 0])

        await ed.call("save_scene", scene=sid)
        # the density whose bake covers about BENCH_TEXELS receiver texels (texels grow with its square)
        density = 16.0
        for _ in range(3):
            report = await bake(ed, sid, mode="full", quality="preview", settings={"texels_per_meter": density})
            check_report(report, 32, "the bench")
            print(f"[fixture] bench at {density} texels/m: {report['texels']} texels, {report['pages']} x {report['page_size']}^2, "
                  f"channels {report['channels']}, {report['seconds']} s")
            if abs(report["texels"] - BENCH_TEXELS) <= 0.05 * BENCH_TEXELS:
                break
            density = round(density * math.sqrt(BENCH_TEXELS / report["texels"]), 2)
        else:
            report = await bake(ed, sid, mode="full", quality="preview", settings={"texels_per_meter": density})
            print(f"[fixture] bench at {density} texels/m: {report['texels']} texels")
        # the bake is the bench's to make: the fixture keeps its settings, not its file
        await bake(ed, sid, mode="clear")
        await ed.call("save_scene", scene=sid)
        await ed.call("save_project")
        copy_project(ed, target, skip=("*.lightbake", "*.lightbake.meta"))
    print(f"[fixture] wrote {target}: {sorted(str(p.relative_to(target)) for p in target.rglob('*') if p.is_file())}")


async def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", choices=("room", "bench"))
    args = ap.parse_args()
    if args.only in (None, "room"):
        await make_room()
    if args.only in (None, "bench"):
        await make_bench()
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
