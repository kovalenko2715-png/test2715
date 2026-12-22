"""#104: 10,000 GameObjects moved every frame from Lua, the issue's scene, as a benchmark.

A 100 x 100 grid of cylinders ("coins") made from a prefab at Play start, seen whole by a fixed camera,
a directional light with shadows (redrawn every frame in every cascade: no cache decides what a frame
draws) or without. Modes:
- object: each coin's own script, onUpdate calls setRotation and assigns position (the issue's coin);
- bulk: one script moves every coin with Scene:setPositions / setRotations (docs/specs/lua-bulk-transforms.md);
- static: nothing moves.
The motion is a function of game time only, and Play runs at a fixed step (fixed_fps 30: every frame
advances 1/30 s however long it takes) with vsync off and no frame-rate cap, so each run simulates the
same frames. Each variant runs in three editors one after another: the change on, off
(JASPER_BENCH_OFF_ENV="NAME=value,...", the change's switch; unset: on three times, the drift alone), on
again. Each measures 300 frames after a warm-up: the frame times (mean, p5, p50, p95, FPS), then a
300-frame profile capture, per stage the main thread's mean, p50 and p95. The numbers are a benchmark
([bench] lines): the checks only hold what every renderer must give (the coins exist and move).

That is the benchmark run: JASPER_MCP_PERF_SLACK set (the benchmark run's marker, docs/testing.md) or any
JASPER_BENCH_* variable, on a quiet machine, for example
  JASPER_MCP_PERF_SLACK=1 MCP_SUITE=all tools/build.sh mcp-tests tools/mcp/tests/test_many_moving_objects.py
(the GPU lane for a GPU's numbers). Any other run (the nightly's full suite, on a software renderer) is a smoke
run of the same scene and scripts: 300 coins, a few frames, one phase in the file's editor; the checks are
the same.
"""

from __future__ import annotations

import os
import statistics

import harness
from harness import Editor

EDITOR = {"create": True}
CI_EXCLUDED = ("a benchmark of 10,000 GameObjects in three editors per variant (an hour) when JASPER_MCP_PERF_SLACK or a "
               "JASPER_BENCH_* variable is set; else a smoke run of 300 (the nightly's full suite)")
TIMEOUT = 5400

# the benchmark run (the module docstring), else a smoke run of the same code
BENCH_VARIABLES = ("JASPER_BENCH_OBJECTS", "JASPER_BENCH_FRAMES", "JASPER_BENCH_WARMUP", "JASPER_BENCH_OFF_ENV")
BENCHMARK = harness.perf_slack() > 0 or any(os.environ.get(name) for name in BENCH_VARIABLES)
COUNT = int(os.environ.get("JASPER_BENCH_OBJECTS", "10000" if BENCHMARK else "300"))
FRAMES = int(os.environ.get("JASPER_BENCH_FRAMES", "300" if BENCHMARK else "10"))
WARMUP = int(os.environ.get("JASPER_BENCH_WARMUP", "120" if BENCHMARK else "5"))
# the stages reported (the main thread's time per frame, scopes included in their parents)
STAGES = ("Engine onUpdate", "Lua", "Render Transforms", "Render Objects", "Render Object Scan", "Render Frame Lights", "Render Shadow Casters",
          "Render Instance Views", "Render Instance Buffers", "Render Shadow Maps", "Render Shadow Caster List",
          "Render Shadow Slot Queue", "Render Shadow Visible Queue", "Render Shadow Depth Draws", "Render Frame Passes",
          "Render Cameras", "Render Pass Queue", "Render Opaque Draws")
S: dict = {}

COIN = """
local Coin = {}

function Coin:init()
    self.go = GameObject(self.scene, self.entity)
    local p = self.go.position
    self.x, self.z = p.x, p.z
    self.phase = (p.x + p.z) * 0.1
    RegisterEngineEvent(self, "onUpdate")
end

function Coin:onUpdate()
    local t = Time.time
    self.go:setRotation(0, t * 90, 0)
    self.go.position = Vector3(self.x, math.sin(t * 2 + self.phase) * 0.5, self.z)
end

return Coin
"""

SPAWNER = """
local Spawner = {
    properties = {
        { name = "mode", type = "string", default = "object" },
        { name = "count", type = "int", default = 10000 },
        -- prefab properties: a prefab a script names is in the build (a path string is not loaded)
        { name = "coin", type = "prefab" },
        { name = "plain", type = "prefab" },
    }
}

function Spawner:init()
    self.side = math.ceil(math.sqrt(self.count))
    self.prefab = self.mode == "object" and self.coin or self.plain
    self.ids, self.pos, self.rot, self.phase = {}, {}, {}, {}
    _G.BenchSpawned = 0
    RegisterEngineEvent(self, "onUpdate")
end

-- 1,000 a frame: 10,000 instantiations in init would run past the hang watchdog
function Spawner:spawn()
    local side = self.side
    local from = #self.ids
    for i = from, math.min(from + 999, self.count - 1) do
        local x = (i % side) * 1.5 - side * 0.75
        local z = math.floor(i / side) * 1.5 - side * 0.75
        local go = GameObject.instantiate(self.prefab, Vector3(x, 0, z), Quaternion.IDENTITY)
        local k = 3 * i
        self.ids[i + 1] = go.entity
        self.pos[k + 1], self.pos[k + 2], self.pos[k + 3] = x, 0, z
        self.rot[k + 1], self.rot[k + 2], self.rot[k + 3] = 0, 0, 0
        self.phase[i + 1] = (x + z) * 0.1
    end
    _G.BenchSpawned = #self.ids
    if _G.BenchSpawned == self.count then
        _G.BenchFirst = GameObject(self.scene, self.ids[1])
    end
end

function Spawner:onUpdate()
    if #self.ids < self.count then
        self:spawn()
        return
    end
    if self.mode ~= "bulk" then return end
    local t = Time.time
    local pos, rot, phase = self.pos, self.rot, self.phase
    local turn = t * 90
    for i = 1, #self.ids do
        local k = 3 * i
        pos[k - 1] = math.sin(t * 2 + phase[i]) * 0.5
        rot[k - 1] = turn
    end
    self.scene:setPositions(self.ids, pos)
    self.scene:setRotations(self.ids, rot)
end

return Spawner
"""


async def bench_scene(ed: Editor) -> int:
    if "scene" in S:
        return S["scene"]
    scene = (await ed.call("create_scene", name="ManyMoving", type="3D", path="scenes/ManyMoving", overwrite=True))["scene"]["id"]
    await ed.call("create_script", kind="lua", name="Coin", content=COIN)
    await ed.call("create_script", kind="lua", name="Spawner", content=SPAWNER)
    for name, script in (("Coin", "Coin.lua"), ("CoinPlain", None)):
        made = await ed.call("create_entity", scene=scene, type="cylinder", name=name, position=[0, 0, 0],
                             scale=[0.5, 0.1, 0.5], select=False)
        entity = made["entity_id"]
        if script:
            await ed.call("attach_script", scene=scene, entity=entity, path=script)
        await ed.call("create_prefab", scene=scene, entity=entity, path=f"prefabs/{name}.prefab")
        await ed.call("delete_entities", scene=scene, entities=[entity])
    spawner = (await ed.call("create_entity", scene=scene, type="empty", name="Spawner", select=False))["entity_id"]
    await ed.call("attach_script", scene=scene, entity=spawner, path="Spawner.lua")
    light = (await ed.call("find_entities", scene=scene, component="Light"))["entities"]
    if not light:
        light = [{"id": (await ed.call("create_entity", scene=scene, type="directional_light", name="Directional Light",
                                         rotation={"euler": [50, 30, 0]}, select=False))["entity_id"]}]
    side = (COUNT ** 0.5) * 1.5
    await ed.call("create_entity", scene=scene, type="camera", name="BenchCamera", position=[0, side * 0.9, side * 0.9],
                  rotation={"euler": [-45, 0, 0]}, select=False)
    await ed.call("set_main_camera", scene=scene, entity="BenchCamera")
    S.update(scene=scene, spawner=spawner, light=light[0]["id"])
    # (each phase's editor opens a copy of this project: scenes/ManyMoving.scene)
    await ed.call("set_properties", scene=scene, entity=S["light"], values={"Light": {"shadowUpdateMode": "every_frame"}})
    await ed.call("save_scene", scene=scene)
    return scene


def spread(values: list[float]) -> dict:
    if not values:
        return {"mean": None, "p5": None, "p50": None, "p95": None}
    ordered = sorted(values)
    pick = lambda q: ordered[min(len(ordered) - 1, int(q * (len(ordered) - 1) + 0.5))]
    return {"mean": round(statistics.fmean(ordered), 3), "p5": round(pick(0.05), 3), "p50": round(pick(0.5), 3),
            "p95": round(pick(0.95), 3)}


def main_thread_ms(row: dict) -> float:
    for name, ms in (row.get("threads") or {}).items():
        if "main" in name.lower():
            return ms
    return row["total_ms"]


async def measure_one(ed: Editor, scene: int, mode: str) -> dict:
    """One Play of the saved scene: the frame times of FRAMES frames, then a FRAMES-frame capture's stages."""
    try:
        await ed.call("play", action="start", scene=scene, fixed_fps=30, auto_pause=False, timeout=900)
        await ed.call("eval_lua", code="Engine.vSyncCount = 0; Engine.targetFrameRate = -1; return true")
        spawned = None
        for _ in range(200):
            spawned = ((await ed.call("eval_lua", code="return _G.BenchSpawned", timeout=600)).get("values") or [None])[0]
            if spawned == COUNT:
                break
            await ed.call("wait", frames=1, timeout=600)
        ed.check_eq(spawned, COUNT, f"{mode}: the spawner made every coin")
        await ed.call("wait", frames=WARMUP, timeout=1800)
        first = (await ed.call("eval_lua", code="return _G.BenchFirst:getWorldPosition().y"))["values"][0]
        await ed.call("wait", frames=5, timeout=600)
        second = (await ed.call("eval_lua", code="return _G.BenchFirst:getWorldPosition().y"))["values"][0]
        ed.check((first != second) == (mode != "static"), f"{mode}: the coins {'move' if mode != 'static' else 'stand still'} ({first} -> {second})")
        state = (await ed.call("get_play_state"))["platform"]
        await ed.call("wait", frames=FRAMES, timeout=3600)
        times = await ed.call("get_frame_times", window=FRAMES, frames=FRAMES)
        stats = await ed.call("get_render_stats", view="game", samples=10)
        capture = await ed.call("capture_profile", frames=FRAMES, gpu=False, timeout=3600)
        per_stage: dict[str, list[float]] = {name: [] for name in STAGES}
        frame = capture.get("first_frame", 0)
        for index in range(frame, frame + capture.get("frames", 0)):
            try:
                flat = await ed.call("get_cpu_profile", capture_id=capture["capture_id"], view="flat", frame=index, max_rows=200)
            except Exception:  # noqa: BLE001  (a frame the capture skipped)
                continue
            rows = {row["name"]: main_thread_ms(row) for row in flat.get("rows", [])}
            for name in STAGES:
                per_stage[name].append(rows.get(name, 0.0))
    finally:
        await ed.call("play", action="stop", timeout=600)
    samples = [f for f in (times.get("newest") or times.get("frames") or []) if not f.get("tool")]
    frame_ms = [f["frame_ms"] for f in samples]
    cpu_ms = [f["cpu_ms"] for f in samples]
    result = {"frame_ms": spread(frame_ms), "cpu_ms": spread(cpu_ms), "samples": len(samples),
              "fps": round(1000.0 / statistics.fmean(frame_ms), 2) if frame_ms else None,
              "stages": {name: spread(values) for name, values in per_stage.items() if any(values)},
              "profiled_frames": len(next(iter(per_stage.values()))),
              "vsync_count": state.get("vsync_count"), "target_frame_rate": state.get("target_frame_rate"),
              "draws": stats.get("draw_calls"), "batched_instances": stats.get("batched_instances")}
    return result


def phase_env() -> list[tuple[str, dict]]:
    off: dict[str, str] = {}
    for item in os.environ.get("JASPER_BENCH_OFF_ENV", "").split(","):
        if "=" in item:
            name, value = item.split("=", 1)
            off[name.strip()] = value.strip()
    if not BENCHMARK:
        return [("smoke", {})]
    return [("on", {}), ("off" if off else "on (no switch)", off), ("on again", {})]


async def measure(ed: Editor, mode: str, shadows: bool) -> dict:
    """The variant in three editors in a row (on, off, on again) on copies of the benchmark project."""
    scene = await bench_scene(ed)
    await ed.call("set_script_properties", scene=scene, entity=S["spawner"], script="Spawner",
                  values={"mode": mode, "count": COUNT, "coin": "prefabs/Coin.prefab", "plain": "prefabs/CoinPlain.prefab"})
    await ed.call("set_properties", scene=scene, entity=S["light"], values={"Light": {"shadows": shadows}})
    await ed.call("save_scene", scene=scene)
    label = f"{mode}, shadows {'on' if shadows else 'off'}"
    results = []
    for phase, env in phase_env():
        load = os.getloadavg()
        if BENCHMARK:
            async with Editor(project=ed.project, env=env, label=f"bench-{mode}-{phase.replace(' ', '-')}") as run:
                opened = (await run.call("open_scene", scene="scenes/ManyMoving.scene"))["scene"]["id"]
                result = await measure_one(run, opened, mode)
        else:
            # (the smoke run: the file's editor, which made the scene)
            result = await measure_one(ed, scene, mode)
        result.update(phase=phase, env=env, load=[round(x, 2) for x in load])
        results.append(result)
        f, c = result["frame_ms"], result["cpu_ms"]
        print(f"     [bench] {COUNT} coins, {label}, {phase} {env or ''}: {result['samples']} frames, frame ms mean {f['mean']} "
              f"p5 {f['p5']} p50 {f['p50']} p95 {f['p95']}, FPS {result['fps']}; main-thread cpu ms mean {c['mean']} p50 {c['p50']} "
              f"p95 {c['p95']}; vsync {result['vsync_count']}, target {result['target_frame_rate']}; load {result['load']}; "
              f"draws {result['draws']}, batched instances {result['batched_instances']}; {result['profiled_frames']} profiled frames")
    print(f"     [bench] {label}: main-thread ms per frame, mean (p50 / p95), {' | '.join(r['phase'] for r in results)}")
    for name in STAGES:
        cells = []
        for r in results:
            st = r["stages"].get(name)
            cells.append(f"{st['mean']} ({st['p50']} / {st['p95']})" if st else "-")
        if any(c != "-" for c in cells):
            print(f"     [bench]   {label}: {name}: {' | '.join(cells)}")
    return {"label": label, "phases": results}


async def test_object_scripts_shadows(ed: Editor):
    await measure(ed, "object", True)


async def test_object_scripts_no_shadows(ed: Editor):
    await measure(ed, "object", False)


async def test_bulk_shadows(ed: Editor):
    await measure(ed, "bulk", True)


async def test_bulk_no_shadows(ed: Editor):
    await measure(ed, "bulk", False)


async def test_static_shadows(ed: Editor):
    await measure(ed, "static", True)


async def test_static_no_shadows(ed: Editor):
    await measure(ed, "static", False)
