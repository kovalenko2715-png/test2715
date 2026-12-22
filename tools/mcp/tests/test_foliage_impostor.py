"""T5 AC15, AC35, AC38: Bake Impostor, by op: a job over frames, atlases on the prototype, a silhouette
like the mesh's, out of date when the mesh changes, refused in Play."""

from __future__ import annotations

import sys
from pathlib import Path

from harness import Editor
from job_result import job_reply

sys.path.insert(0, str(Path(__file__).parent))
import test_foliage as common  # noqa: E402

CI = True
EDITOR = {"create": True, "name": "Foliage Impostor"}


async def bake(ed: Editor, sid: int, terrain: int, views: int) -> None:
    # These cases only use prototype zero. The job test covers a whole-Terrain bake.
    started = await ed.call("edit_terrain", scene=sid, entity=terrain, wait=False, ops=[
        {"op": "bake_impostors", "prototypes": [0], "views": views, "resolution": 128}])
    done = (await job_reply(ed, started["job_id"])).structured
    ed.check_eq(done.get("status"), "succeeded", f"the bake: {done}")


def coverage(png: bytes) -> tuple[set, tuple[float, float, float]]:
    import pngdiff
    width, height, rgba = pngdiff.decode(png)
    background = rgba[0:3]
    pixels = set()
    totals = [0, 0, 0]
    for y in range(height):
        for x in range(width):
            at = (y * width + x) * 4
            if max(abs(rgba[at + c] - background[c]) for c in range(3)) > 24:
                pixels.add((x, y))
                for c in range(3):
                    totals[c] += rgba[at + c]
    count = max(len(pixels), 1)
    return pixels, (totals[0] / count, totals[1] / count, totals[2] / count)


async def test_bake_op_job_and_refuses_in_play(ed: Editor):
    sid, terrain = await common.terrain_scene(ed, "Bake")
    started = await ed.call("edit_terrain", scene=sid, entity=terrain, ops=[{"op": "bake_impostors", "views": 4, "resolution": 128}], wait=False)
    ed.check("job_id" in started, f"{started}")
    # S99 R13, R14: an estimate at submit (one impostor's two 2x2 atlases), a report at the end
    estimate = started.get("estimate") or {}
    ed.check(estimate.get("seconds", 0) > 0 and estimate.get("bytes", 0) > 0, f"an estimate: {started}")
    job = (await job_reply(ed, started["job_id"])).structured
    ed.check_eq(job["status"], "succeeded", f"{job}")
    report = job["result"].get("report") or {}
    ed.check(report.get("estimated_seconds") == estimate.get("seconds") and report.get("fallbacks") == [], f"a report: {job['result']}")
    got = await ed.call("sample_terrain", scene=sid, entity=terrain, foliage=True, grid=0)
    ed.check_eq(got["foliage"]["trees"][0]["impostor_state"], "baked", f"{got['foliage']}")

    await ed.check_error("edit_terrain", {"scene": sid, "entity": terrain, "ops": [
        {"op": "bake_impostors"}, {"op": "clear_foliage", "target": "trees"}]}, contains="alone")

    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=60)
    try:
        await ed.check_error("edit_terrain", {"scene": sid, "entity": terrain, "ops": [{"op": "bake_impostors"}]}, contains="Play")
    finally:
        await ed.call("play", action="stop")


async def test_panel_state_goes_out_of_date(ed: Editor):
    sid, terrain = await common.terrain_scene(ed, "OutOfDate")
    await bake(ed, sid, terrain, views=4)
    got = await ed.call("sample_terrain", scene=sid, entity=terrain, foliage=True, grid=0)
    ed.check_eq(got["foliage"]["trees"][0]["impostor_state"], "baked", f"{got['foliage']}")
    (ed.project / "assets" / "tree.obj").write_text(common.CROSS + "v 0 9 0\nf 1//1 2//1 9//1\n")
    got = await ed.call("sample_terrain", scene=sid, entity=terrain, foliage=True, grid=0)
    ed.check_eq(got["foliage"]["trees"][0]["impostor_state"], "out_of_date", f"{got['foliage']}")


async def test_silhouette_matches_mesh(ed: Editor):
    sid, terrain = await common.terrain_scene(ed, "Silhouette")
    await bake(ed, sid, terrain, views=8)
    await ed.call("edit_terrain", scene=sid, entity=terrain, space="local", ops=[{"op": "place_trees", "prototype": 0, "points": [[0, 0]]}])
    await ed.call("set_properties", scene=sid, entity=terrain, values={"terrain": {"billboardStart": 5000, "fadeLength": 0.1}})
    await ed.call("set_scene_camera", scene=sid, position=[20, 15, 20], target=[0, 3, 0])
    for _ in range(30):
        sample = await ed.call("sample_terrain", scene=sid, entity=terrain, foliage=True, grid=0)
        if sample["foliage"]["totals"]["resident"] > 0:
            break
        await ed.call("wait", frames=1)
    ed.check(sample["foliage"]["totals"]["resident"] > 0, f"the tree is resident: {sample}")
    mesh = await ed.screenshot("scene", scene=sid)
    await ed.call("set_properties", scene=sid, entity=terrain, values={"terrain": {"billboardStart": 0.5, "fadeLength": 0.1, "maxMeshTrees": 0}})
    impostor = await ed.screenshot("scene", scene=sid)
    a, colour_a = coverage(mesh)
    b, colour_b = coverage(impostor)
    union = len(a | b)
    iou = len(a & b) / union if union else 0.0
    ed.check(iou >= 0.85, f"coverage IoU {iou:.3f}")
    ed.check(max(abs(colour_a[c] - colour_b[c]) for c in range(3)) <= 20, f"mean colours {colour_a} {colour_b}")
