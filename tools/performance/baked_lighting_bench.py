#!/usr/bin/env python3
"""Baked lighting's performance rows (docs/specs/S105-baked-dynamic-lighting.md R60-R63, AC20).

    uv run --no-project --with-requirements tools/mcp/requirements.txt \\
        python tools/performance/baked_lighting_bench.py [--frames 60] [--json out.json] [--skip-gpu]

Opens a copy of tools/fixtures/lighting/bench (bench.scene: 32 Mixed point and spot lights, at most
4 reaching a texel, 4 with bounce, 200 contributors, about 1,000,000 receiver texels and 99,000
occluder triangles, 10 skinned columns that do not contribute; tools/fixtures/make_lighting_fixtures.py)
in the editor (MCP) and prints, with the machine it ran on:

- R63, the bake: wall time of a preview bake, a final bake without bounce (the 4 lights' Bake Bounce
  off), a final bake with bounce (32 samples) and a dirty bake after moving one light 0.5 m; the
  editor process's peak resident memory over the bake's start, and the editor's frame times while the
  final bake with bounce runs (its own frames, not those that ran a tool call).
- R60, the GPU in Play at each Device Tier (set_device_simulation): the Game view's GPU time (S15
  timers; the frame time where the device has none) of masks (8 channels), masks and bounce, 4
  patterned lights and the depth tiles of the columns in reach of 4 Mixed lights, each over the same
  scene with its lights Realtime and unshadowed (the scene before any bake, where they are
  NOT_BAKED). The depth tile row is the columns' cost with the bake less the receivers' (masks and
  bounce), so it is the tiles' compares alone. Shadows are off on every light throughout.
- R61, the CPU per frame in Play: the effect step for 256 lights with an effect (the profiler scope
  Lighting.Effects, 224 Realtime lights added for it) and the light selection's scope
  (Lighting.ObjectLights) on the Low tier (Per Object) with the lights baked and Realtime.
- R62, load: opening bench.scene until get_lighting_info sees its bake, less the same open without
  the bake (the editor's load; the player's runs off the main thread too).

The spec's budgets are printed beside each row; a missed budget is reported, not a failure (they are
estimates of reference machines, R60-R63). The exit code is 1 only when a row is broken: a bake
that fails or leaves a light not baked or overflowed, a dirty bake that runs full, or a measurement
that errors. On a machine that renders in software (llvmpipe) the GPU rows say so: their
milliseconds are that renderer's, not a GPU's.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import platform
import shutil
import statistics
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mcp"))
from harness import Editor  # noqa: E402

FIXTURE = ROOT / "tools" / "fixtures" / "lighting" / "bench"
SCENE = "bench.scene"
BOUNCE_LIGHTS = ("Point00", "Spot12", "Spot25", "Point37")
TIERS = (("low", "mobile"), ("medium", "web"), ("high", "desktop"))

# the spec's estimates: R60 (ms of GPU per tier), R61 and R62 (ms), R63 (s, GB, ms)
GPU_BUDGETS = {"masks": (0.15, 0.15, 0.05), "masks_bounce": (0.25, 0.25, 0.08), "patterns": (0.10, 0.10, 0.04),
               "depth_tiles": (0.30, 0.40, 0.10)}
CPU_BUDGETS = {"effects_256": 0.02, "selection": 0.02}
LOAD_BUDGET_MS = 60
BAKE_BUDGETS = {"preview": 5, "final_no_bounce": 30, "final_bounce": 90, "dirty_one_light": 3}
MEMORY_BUDGET_GB = 2
EDITOR_FRAME_BUDGET_MS = 33


def find_key(value, key: str):
    """the first value of a key anywhere in a JSON value"""
    if isinstance(value, dict):
        if key in value:
            return value[key]
        value = list(value.values())
    if isinstance(value, list):
        for item in value:
            found = find_key(item, key)
            if found is not None:
                return found
    return None


class Broken(Exception):
    """a row that cannot be right whatever the machine"""


def machine() -> dict:
    cpu = ""
    try:
        cpu = next(line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines() if line.startswith("model name"))
    except (OSError, StopIteration):
        cpu = platform.processor()
    return {"host": platform.node(), "os": f"{platform.system()} {platform.release()}", "cpu": cpu,
            "cores": len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else os.cpu_count()}


def editor_pid(project: Path) -> int | None:
    """the editor process holding the copy (its command line names the project)"""
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            cmdline = (entry / "cmdline").read_bytes().split(b"\0")
        except OSError:
            continue
        if cmdline and b"jasperengine-editor" in cmdline[0] and str(project).encode() in cmdline:
            return int(entry.name)
    return None


def rss_bytes(pid: int | None) -> int:
    if not pid:
        return 0
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmRSS:"):
                return int(line.split()[1]) * 1024
    except OSError:
        pass
    return 0


async def bake(ed: Editor, scene, pid: int | None = None, watch: bool = False, **args) -> dict:
    """bake_lighting as a job, polled; with watch, the process's peak RSS and the editor's own frames meanwhile"""
    before = rss_bytes(pid)
    peak = before
    frames: dict[int, float] = {}
    # with watch: a CPU capture across the bake, to show where a slow editor frame's time goes
    capture = asyncio.ensure_future(ed.call("capture_profile", frames=90, gpu=False)) if watch else None
    start = time.perf_counter()
    started = await ed.call("bake_lighting", scene=scene, wait=False, **args)
    job = started
    if "job_id" in started:
        while True:
            job = await ed.call("get_job", job_id=started["job_id"])
            peak = max(peak, rss_bytes(pid))
            if watch:
                times = await ed.call("get_frame_times", window=120, frames=120)
                for sample in times.get("newest", []):
                    if not sample.get("tool"):
                        frames[sample["frame"]] = sample["frame_ms"]
            if job["status"] != "running":
                break
            await asyncio.sleep(0.25)
        if job["status"] != "succeeded":
            raise Broken(f"bake_lighting {args}: {json.dumps(job)[:2000]}")
        job = job.get("result", job)
    wall = time.perf_counter() - start
    worst = None
    if capture is not None:
        captured = await capture
        tree = await ed.call("get_cpu_profile", capture_id=captured["capture_id"], frame="worst", view="tree", max_rows=30)
        worst = {"frame_ms": tree.get("frame_ms"), "rows": [{k: r.get(k) for k in ("name", "depth", "total_ms", "self_ms")}
                                                           for r in tree.get("rows", [])]}
    return {"worst_frame": worst, "report": job, "wall_s": wall, "rss_before": before, "rss_peak": peak, "editor_frames_ms": list(frames.values())}


def check_baked(report: dict, lights: int, what: str) -> None:
    if report["lights"]["baked"] != lights or report["lights"]["overflowed"]:
        raise Broken(f"{what}: {lights} lights should be baked and none overflowed: {json.dumps(report)[:2000]}")


async def gpu_frame(ed: Editor, frames: int) -> dict:
    """the Game view's GPU ms per frame (median, S15 timers; gpu_view.gpu_passes' choice of view), else the frame's ms"""
    capture = await ed.call("capture_profile", frames=frames, gpu=True)
    best = {}
    for tag in (2, -1):
        got = await ed.call("get_gpu_passes", view=tag, capture_id=capture["capture_id"])
        passes = {p["label"]: float((p.get("gpu_ms") or {}).get("median") or 0.0) for p in got.get("passes", []) if p["label"] != "pass"}
        if tag == 2 and not any(label.startswith("camera") for label in passes):
            continue
        best = passes
        break
    gpu = sum(best.values())
    if gpu > 0:
        return {"ms": gpu, "source": "gpu"}
    return {"ms": float((capture.get("frame_ms") or {}).get("median") or 0.0), "source": "frame"}


async def zone_ms(ed: Editor, frames: int, name: str) -> float:
    """the median over a capture's frames of a CPU profiler scope's total ms (0 in a frame without it)"""
    capture = await ed.call("capture_profile", frames=frames, gpu=False)
    values = []
    first = int(capture.get("first_frame", 0))
    for index in range(first, first + int(capture.get("frames", 0))):
        rows = (await ed.call("get_cpu_profile", capture_id=capture["capture_id"], frame=index, view="flat", filter=name)).get("rows", [])
        values.append(sum(row["total_ms"] for row in rows if row["name"] == name))
    if not values:
        raise Broken(f"no frame captured for {name}")
    return statistics.median(values)


class Bench:
    def __init__(self, ed: Editor, frames: int):
        self.ed = ed
        self.frames = frames
        self.scene = None
        self.lights: list[int] = []
        self.characters: list[int] = []
        self.rows: dict = {}
        self.notes: list[str] = []
        self.broken: list[str] = []

    async def setup(self) -> None:
        ed = self.ed
        await ed.call("tool_groups", enable=["lighting"])
        await ed.call("configure_game_view", aspect="project", maximize_on_play=False)
        idle = await ed.call("create_scene", name="Idle", type="3D", path="idle")
        await ed.call("save_scene", scene=idle["scene"]["id"])
        self.scene = (await ed.call("open_scene", scene=SCENE, close_previous=True))["scene"]["id"]
        self.lights = [e["id"] for e in (await ed.call("find_entities", scene=self.scene, component="light"))["entities"]]
        self.characters = [e["id"] for e in (await ed.call("find_entities", scene=self.scene, name="Character*"))["entities"]]
        if len(self.lights) != 32 or len(self.characters) != 10:
            raise Broken(f"the bench scene has {len(self.lights)} lights and {len(self.characters)} characters, not 32 and 10")
        await self.lights_set({"shadows": False})

    async def lights_set(self, values: dict, lights: list | None = None) -> None:
        await self.ed.call("set_properties", scene=self.scene, entities=lights or self.lights, values={"light": values})

    async def characters_on(self, on: bool) -> None:
        for entity in self.characters:
            await self.ed.call("set_entity_state", scene=self.scene, entity=entity, active=on)

    async def play_gpu(self, label: str) -> None:
        """one GPU measurement per tier, in Play"""
        for tier, family in TIERS:
            await self.ed.call("set_device_simulation", tier=tier, platform=family)
            await self.ed.call("play", action="start", scene=self.scene)
            try:
                await self.ed.call("wait", frames=30)
                got = await gpu_frame(self.ed, self.frames)
                stats = await self.ed.call("get_render_stats")
            finally:
                await self.ed.call("play", action="stop")
            got["light_mode"] = find_key(stats, "light_mode")
            self.rows.setdefault("gpu_raw", {}).setdefault(label, {})[tier] = got
            print(f"  gpu {label:22s} {tier:6s} {got['ms']:8.3f} ms ({got['source']})")
        await self.ed.call("set_device_simulation", tier="auto", platform="auto")

    async def step(self, name: str, fn) -> None:
        try:
            await fn()
        except Exception as error:  # noqa: BLE001 - every row is reported, a broken one fails the run
            self.broken.append(f"{name}: {error}")
            print(f"BROKEN {name}: {error}")

    async def run(self, skip_gpu: bool) -> None:
        ed = self.ed
        pid = editor_pid(Path(ed.project))
        if not pid:
            self.notes.append("the editor's process was not found: no memory row")
        device = (await ed.call("get_render_stats")).get("gpu", {})
        self.rows["device"] = {k: device.get(k, "") for k in ("backend", "device", "semantics")}

        async def baselines():
            await self.characters_on(False)
            await self.play_gpu("realtime")
            await self.characters_on(True)
            await self.play_gpu("realtime_characters")
            await self.characters_on(False)
            patterned = self.lights[12:16]
            await self.lights_set({"pattern": "wave"}, patterned)
            await self.play_gpu("realtime_patterns")
            await self.lights_set({"pattern": "none"}, patterned)

        async def preview():
            got = await bake(ed, self.scene, pid, mode="full", quality="preview")
            check_baked(got["report"], 32, "preview")
            self.rows["bake_preview"] = got

        async def final_no_bounce():
            await self.lights_set({"bakeBounce": False})
            got = await bake(ed, self.scene, pid, mode="full", quality="final")
            check_baked(got["report"], 32, "final without bounce")
            self.rows["bake_final_no_bounce"] = got
            if not skip_gpu:
                await self.play_gpu("masks")

        async def final_bounce():
            # the fixture's bounce lights (make_lighting_fixtures.py): two points and two spots, far apart
            names = {e["id"]: e["name"] for e in (await ed.call("find_entities", scene=self.scene, component="light"))["entities"]}
            chosen = [entity for entity, name in names.items() if name in BOUNCE_LIGHTS]
            if len(chosen) != 4:
                raise Broken(f"the bench's 4 bounce lights are not found: {sorted(names.values())}")
            await self.lights_set({"bakeBounce": True}, chosen)
            # the editor's own frames without a bake, the baseline of the frames during one
            await ed.call("wait", frames=90)
            idle = await ed.call("get_frame_times", window=90, frames=90)
            self.rows["editor_idle_frames_ms"] = [f["frame_ms"] for f in idle.get("newest", []) if not f.get("tool")]
            got = await bake(ed, self.scene, pid, watch=True, mode="full", quality="final")
            check_baked(got["report"], 32, "final with bounce")
            if got["report"]["bounce_channels"]["used"] < 1:
                raise Broken(f"a final bake with 4 bounce lights used no bounce channel: {got['report']}")
            self.rows["bake_final_bounce"] = got
            if not skip_gpu:
                await self.play_gpu("masks_bounce")
                await self.characters_on(True)
                await self.play_gpu("baked_characters")
                await self.characters_on(False)

        async def dirty():
            moved = self.lights[5]
            got_entity = await ed.call("get_entity", scene=self.scene, entity=moved, components=["transform"])
            x, y, z = got_entity["components"]["transform"]["position"]
            await ed.call("set_properties", scene=self.scene, entity=moved, values={"transform": {"position": [x + 0.5, y, z]}})
            got = await bake(ed, self.scene, pid, mode="dirty", quality="final")
            if got["report"].get("ran") != "dirty":
                raise Broken(f"moving one light ran a {got['report'].get('ran')} bake: {got['report'].get('reason')}")
            check_baked(got["report"], 32, "dirty")
            self.rows["bake_dirty"] = got

        async def cpu():
            # R61: 256 lights with an effect (224 added, Realtime, out of the way)
            extra = []
            for k in range(224):
                made = await ed.call("create_entity", scene=self.scene, type="point_light", name=f"EffectLight{k}",
                                     position=[-40 + (k % 28) * 3, 12, -20 + (k // 28) * 5], select=False)
                extra.append(made["entity_id"])
            await ed.call("set_properties", scene=self.scene, entities=extra, values={"light": {"effect": "candle", "range": 2}})
            await self.lights_set({"effect": "candle"})
            await ed.call("play", action="start", scene=self.scene)
            try:
                await ed.call("wait", frames=30)
                self.rows["cpu_effects_256_ms"] = await zone_ms(ed, self.frames, "Lighting.Effects")
            finally:
                await ed.call("play", action="stop")
            await ed.call("delete_entities", scene=self.scene, entities=extra)
            await self.lights_set({"effect": "none"})
            # the light selection, Per Object (Low): the bake's lists against none (Realtime)
            await ed.call("set_device_simulation", tier="low", platform="mobile")
            for label, mode in (("selection_baked_ms", "mixed"), ("selection_realtime_ms", "realtime")):
                await self.lights_set({"bakeMode": mode, "effect": "candle"})
                await ed.call("play", action="start", scene=self.scene)
                try:
                    await ed.call("wait", frames=30)
                    self.rows[label] = await zone_ms(ed, self.frames, "Lighting.ObjectLights")
                finally:
                    await ed.call("play", action="stop")
            await self.lights_set({"bakeMode": "mixed", "effect": "none"})
            await ed.call("set_device_simulation", tier="auto", platform="auto")

        async def load():
            await ed.call("save_scene", scene=self.scene)

            async def open_ms(expect_baked: bool) -> float:
                times = []
                for _ in range(3):
                    await ed.call("open_scene", scene="idle.scene", close_previous=True, unsaved="save")
                    start = time.perf_counter()
                    self.scene = (await ed.call("open_scene", scene=SCENE, close_previous=True, unsaved="save"))["scene"]["id"]
                    while True:
                        info = await ed.call("get_lighting_info", scene=self.scene)
                        if info["scene"]["baked"] == expect_baked or time.perf_counter() - start > 60:
                            break
                    if info["scene"]["baked"] != expect_baked:
                        raise Broken(f"bench.scene opened {'without' if expect_baked else 'with'} its bake")
                    times.append((time.perf_counter() - start) * 1000.0)
                return statistics.median(times)

            with_bake = await open_ms(True)
            await bake(ed, self.scene, mode="clear")
            await ed.call("save_scene", scene=self.scene)
            without = await open_ms(False)
            self.rows["load"] = {"with_ms": with_bake, "without_ms": without, "added_ms": with_bake - without}

        if not skip_gpu:
            await self.step("baselines", baselines)
        await self.step("preview bake", preview)
        await self.step("final bake without bounce", final_no_bounce)
        await self.step("final bake with bounce", final_bounce)
        await self.step("dirty bake", dirty)
        await self.step("cpu", cpu)
        await self.step("load", load)


def report(rows: dict, host: dict, broken: list, notes: list) -> None:
    device = rows.get("device", {})
    software = "llvmpipe" in device.get("device", "").lower() or "softpipe" in device.get("device", "").lower()
    print(f"\nmachine: {host['host']}, {host['os']}, {host['cpu']}, {host['cores']} cores; "
          f"GPU: {device.get('backend', '?')} {device.get('device', '?')}" + (" (software rendering)" if software else ""))
    print("\n| Row | Measured | Budget | |\n|---|---|---|---|")

    def line(name: str, value, budget, unit: str) -> None:
        if value is None:
            print(f"| {name} | n/a | {budget} {unit} | not measured |")
            return
        print(f"| {name} | {value:.3f} {unit} | {budget} {unit} | {'' if value <= budget else 'over the estimate'} |")

    raw = rows.get("gpu_raw", {})
    for row, base, label in (("masks", "realtime", "R60 masks, 8 channels"), ("masks_bounce", "realtime", "R60 masks and 4 bounce channels"),
                             ("patterns", "realtime", "R60 4 patterned lights")):
        for index, (tier, _) in enumerate(TIERS):
            measured = {"patterns": "realtime_patterns"}.get(row, row)
            try:
                value = raw[measured][tier]["ms"] - raw[base][tier]["ms"]
            except KeyError:
                value = None
            line(f"{label}, {tier}", value, GPU_BUDGETS[row][index], "ms")
    for index, (tier, _) in enumerate(TIERS):
        try:
            value = (raw["baked_characters"][tier]["ms"] - raw["realtime_characters"][tier]["ms"]) - \
                    (raw["masks_bounce"][tier]["ms"] - raw["realtime"][tier]["ms"])
        except KeyError:
            value = None
        line(f"R60 depth tiles, 10 columns, 4 Mixed lights, {tier}", value, GPU_BUDGETS["depth_tiles"][index], "ms")

    line("R61 effects, 256 lights (CPU per frame)", rows.get("cpu_effects_256_ms"), CPU_BUDGETS["effects_256"], "ms")
    selection = None
    if "selection_baked_ms" in rows and "selection_realtime_ms" in rows:
        selection = rows["selection_baked_ms"] - rows["selection_realtime_ms"]
        print(f"| R61 light selection, Low tier: baked {rows['selection_baked_ms']:.3f} ms, Realtime {rows['selection_realtime_ms']:.3f} ms "
              f"(the bench's 211 meshes, not 2,000) | | | |")
    line("R61 baked data's share of the light selection", selection, CPU_BUDGETS["selection"], "ms")
    print("| R61 guards in a still frame | BakedLightingCore.NoGuardWorkInAStillFrame (unit test) | 0 | |")
    load = rows.get("load")
    line("R62 load of the bake (editor: open until the bake is in)", load["added_ms"] if load else None, LOAD_BUDGET_MS, "ms")

    for key, label in (("bake_preview", "preview"), ("bake_final_no_bounce", "final_no_bounce"), ("bake_final_bounce", "final_bounce"),
                       ("bake_dirty", "dirty_one_light")):
        got = rows.get(key)
        line(f"R63 bake wall time, {label.replace('_', ' ')}", got["wall_s"] if got else None, BAKE_BUDGETS[label], "s")
    peaks = [rows[k]["rss_peak"] - rows[k]["rss_before"] for k in ("bake_preview", "bake_final_no_bounce", "bake_final_bounce", "bake_dirty")
             if k in rows and rows[k]["rss_peak"]]
    line("R63 peak memory of a bake (editor RSS over its start)", max(peaks) / 2 ** 30 if peaks else None, MEMORY_BUDGET_GB, "GB")
    editor = (rows.get("bake_final_bounce") or {}).get("editor_frames_ms") or []
    if editor:
        ordered = sorted(editor)
        p95 = ordered[min(len(ordered) - 1, int(0.95 * len(ordered)))]
        print(f"| R63 editor frames during the final bake: {len(editor)} frames, median {statistics.median(editor):.1f} ms, "
              f"p95 {p95:.1f} ms | | | |")
        idle = rows.get("editor_idle_frames_ms") or []
        if idle:
            print(f"| R63 editor frames without a bake (baseline): {len(idle)} frames, median {statistics.median(idle):.1f} ms, "
                  f"max {max(idle):.1f} ms | | | |")
        line("R63 editor frame time during a bake (max)", max(editor), EDITOR_FRAME_BUDGET_MS, "ms")
        worst = (rows.get("bake_final_bounce") or {}).get("worst_frame")
        if worst:
            print(f"\nthe slowest editor frame of a CPU capture across the final bake: {worst['frame_ms']} ms; its main-thread scopes:")
            for row in worst["rows"]:
                if (row.get("total_ms") or 0) >= 0.5:
                    print(f"  {'  ' * (row.get('depth') or 0)}{row['name']}: {row['total_ms']} ms (self {row['self_ms']})")
    else:
        line("R63 editor frame time during a bake (max)", None, EDITOR_FRAME_BUDGET_MS, "ms")
    final = (rows.get("bake_final_bounce") or {}).get("report")
    if final:
        print(f"\nthe bench's bake: {final['receivers']} receivers, {final['texels']} texels, {final['pages']} x {final['page_size']}^2, "
              f"channels {final['channels']}, bounce channels {final['bounce_channels']}, {final['depth_tiles']} depth tiles, "
              f"{final['rays']} rays, memory {final['memory']}, {final['disk_bytes']} bytes on disk, phases {final['phase_seconds']}")
    for note in notes:
        print(f"note: {note}")
    for item in broken:
        print(f"broken: {item}")


async def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--frames", type=int, default=60, help="frames per GPU or CPU measurement")
    ap.add_argument("--json", help="also write the measurements here")
    ap.add_argument("--skip-gpu", action="store_true", help="the bake, CPU and load rows only")
    args = ap.parse_args()
    if not (FIXTURE / SCENE).is_file():
        print(f"no {FIXTURE / SCENE}: tools/fixtures/make_lighting_fixtures.py --only bench writes it", file=sys.stderr)
        return 2
    host = machine()
    with tempfile.TemporaryDirectory() as tmp:
        project = Path(tmp) / "bench"
        shutil.copytree(FIXTURE, project)
        async with Editor(project=project, settings={"editor": {"vsync": False}}, call_timeout=900) as ed:
            await ed.call("set_project_settings", values={"quality.vsync": False})
            bench = Bench(ed, args.frames)
            try:
                await bench.setup()
                await bench.run(args.skip_gpu)
            except Broken as error:
                bench.broken.append(str(error))
    report(bench.rows, host, bench.broken, bench.notes)
    if args.json:
        Path(args.json).write_text(json.dumps({"machine": host, "rows": bench.rows, "broken": bench.broken, "notes": bench.notes},
                                              indent=2, default=str))
    return 1 if bench.broken else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
