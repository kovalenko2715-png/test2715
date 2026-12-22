"""S96 WP-C (docs/specs/S96-physics-gaps.md REQ-18, REQ-20, REQ-24, AC-20, AC-23): edit_colliders
decompose turns a torus's Mesh collider into convex hulls (same pose and material, one undo step)
so the body can be dynamic and fall in Play; a capsule's half_height 0 is accepted (a sphere) and a
negative one refused naming the field; body attach_to_parent_body makes a child's collider part of
its parent's body (query_physics names the child, its body the parent).

#1041: a convex hull added without a source on a model whose variant nodes are switched off but
one takes that node (the physics reads every node of a model source), and with several active
keeps the model and says, in next, how many inactive nodes it includes and that source picks one; an
update naming other fields keeps the stored source.

#44: two Plays of the same physics scene (a pile of boxes and convex hulls) run the same, bit for
bit: each Play makes its bodies again in new worlds, not in the worlds the last Play left. A Play after
another whose script destroyed bodies runs as the session's first (2D and 3D), as a game's run in a
fresh process does."""

import json
import struct

import harness
from harness import Editor

CI = True
EDITOR = {"create": True, "name": "Physics Bodies"}


async def scene3d(ed: Editor, name: str) -> int:
    sid = (await ed.call("create_scene", name=name, type="3d", path=f"scenes/{name}"))["scene"]["id"]
    await ed.call("create_entity", scene=sid, name="Floor", type="box", position=[0, -0.5, 0], scale=[20, 1, 20])
    await ed.call("edit_colliders", scene=sid, entity="Floor", body_type="static", add=[{"shape": "box"}])
    await ed.call("create_entity", scene=sid, type="camera", name="Cam", position=[0, 3, 10])
    return sid


async def test_capsule_half_height_zero(ed: Editor):
    sid = await scene3d(ed, "Capsules")
    await ed.call("create_entity", scene=sid, name="Pill", type="sphere", position=[0, 2, 0])
    made = await ed.call("edit_colliders", scene=sid, entity="Pill", body_type="dynamic",
                         add=[{"shape": "capsule", "half_height": 0, "radius": 0.5, "fit": False}])
    ed.check_eq(made["colliders"][0].get("half_height"), 0, f"a capsule with no cylinder part: {made['colliders'][0]}")
    await ed.check_error("edit_colliders", scene=sid, entity="Pill", update=[{"index": 0, "half_height": -1}], contains="half_height")
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        # A sleeping dynamic body has settled. Keep the original three-second frame cap.
        await ed.call("wait", until="object('Pill', 'GameObject'):getRigidbody():isSleeping()", frames=180, poll_frames=5)
        live = await ed.call("get_runtime_entity", entity="Pill", include_script_state=False)
        y = live["components"]["transform"]["position"][1]
        # Jolt's penetration slop lets a resting body sink up to 0.02 m
        ed.check(abs(y - 0.5) < 0.02, f"rests on the floor at its radius: {live['components']['transform']}")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, render=True)


async def test_decompose_mesh_collider(ed: Editor):
    sid = await scene3d(ed, "Decompose")
    await ed.call("create_entity", scene=sid, name="Ring", type="torus", position=[0, 3, 0], rotation={"euler": [90, 0, 0]})
    made = await ed.call("edit_colliders", scene=sid, entity="Ring", body_type="static",
                         add=[{"shape": "mesh", "center": [0, 0.1, 0], "density": 500, "is_trigger": False}])
    ed.check_eq(made["colliders"][0]["shape"], "mesh", f"{made}")
    await ed.check_error("edit_colliders", scene=sid, entity="Ring", decompose={"index": 0, "max_hulls": 0}, contains="max_hulls")
    await ed.check_error("edit_colliders", scene=sid, entity="Floor", decompose={"index": 0}, contains="not a Mesh collider")

    got = await ed.call("edit_colliders", scene=sid, entity="Ring", decompose={"index": 0, "quality": "low", "max_hulls": 16})
    ed.check_eq(got["status"], "succeeded", f"{got}")
    hulls = got["colliders"]
    ed.check(2 <= len(hulls) <= 16, f"2 to 16 convex hulls: {len(hulls)}")
    ed.check(all(h["shape"] == "convex_hull" and h.get("vertices", 0) >= 4 for h in hulls), f"{hulls}")
    ed.check(all(abs(h["center"][1] - 0.1) < 1e-6 and h["density"] == 500 for h in hulls), f"the old pose and density: {hulls}")
    ed.check_eq(got["undo_name"], "Decompose Collider (Ring)", f"{got}")

    await ed.call("undo", scene=sid)
    listed = await ed.call("edit_colliders", scene=sid, entity="Ring")
    ed.check_eq([c["shape"] for c in listed["colliders"]], ["mesh"], "one undo brings the Mesh collider back")
    await ed.call("redo", scene=sid)
    listed = await ed.call("edit_colliders", scene=sid, entity="Ring")
    ed.check_eq(len(listed["colliders"]), len(hulls), "redo")

    await ed.call("edit_colliders", scene=sid, entity="Ring", body_type="dynamic")
    await ed.call("save_scene", scene=sid)
    await ed.console_since(None)
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        await ed.call("wait", frames=30)
        live = await ed.call("get_runtime_entity", entity="Ring", include_script_state=False)
        y = live["components"]["transform"]["position"][1]
        ed.check(y < 2.9, f"the decomposed ring is dynamic and falls: {live['components']['transform']}")
        errors = [e["message"] for e in await ed.console_since() if "static-only" in e["message"]]
        ed.check_eq(errors, [], "no static-only refusal")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, render=True)


def variants_gltf(folder) -> None:
    """Three 1 m cube nodes, VariantA at x -3, VariantB (2x) at x 3, VariantC (2x) at z 6."""
    folder.mkdir(parents=True, exist_ok=True)
    corners = [(x, y, z) for x in (-0.5, 0.5) for y in (-0.5, 0.5) for z in (-0.5, 0.5)]
    faces = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    indices = [i for a, b, c, d in faces for i in (a, b, c, a, c, d)]
    positions = struct.pack(f"<{len(corners) * 3}f", *[v for c in corners for v in c])
    normals = struct.pack(f"<{len(corners) * 3}f", *[v * 2 / 3 ** 0.5 for c in corners for v in c])
    index_bytes = struct.pack(f"<{len(indices)}H", *indices)
    (folder / "variants.bin").write_bytes(positions + normals + index_bytes)
    gltf = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1, 2]}],
        "nodes": [{"name": "VariantA", "mesh": 0, "translation": [-3, 0, 0]},
                  {"name": "VariantB", "mesh": 0, "translation": [3, 0, 0], "scale": [2, 2, 2]},
                  {"name": "VariantC", "mesh": 0, "translation": [0, 0, 6], "scale": [2, 2, 2]}],
        "meshes": [{"name": "Cube", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2}]}],
        "buffers": [{"uri": "variants.bin", "byteLength": len(positions) * 2 + len(index_bytes)}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "target": 34962},
                        {"buffer": 0, "byteOffset": len(positions), "byteLength": len(normals), "target": 34962},
                        {"buffer": 0, "byteOffset": len(positions) * 2, "byteLength": len(index_bytes), "target": 34963}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3",
                       "min": [-0.5, -0.5, -0.5], "max": [0.5, 0.5, 0.5]},
                      {"bufferView": 1, "componentType": 5126, "count": 8, "type": "VEC3"},
                      {"bufferView": 2, "componentType": 5123, "count": len(indices), "type": "SCALAR"}],
    }
    (folder / "variants.gltf").write_text(json.dumps(gltf))


async def test_convex_hull_of_a_model_with_inactive_variants(ed: Editor):
    sid = await scene3d(ed, "Variants")
    variants_gltf(ed.project / "assets" / "models")
    await ed.call("sync_files", paths=["assets/models/variants.gltf"])
    loaded = await ed.call("set_model", scene=sid, path="assets/models/variants.gltf", create={"name": "Iceberg"})
    ed.check(not loaded["loading"], f"{loaded}")
    await ed.call("set_entity_state", scene=sid, entities=["VariantB", "VariantC"], active=False)

    # one active node of three: the hull is that node's 1 m cube (1000 kg), not all three
    made = await ed.call("edit_colliders", scene=sid, entity="Iceberg", body_type="dynamic", add=[{"shape": "convex_hull"}])
    hull = made["colliders"][0]
    ed.check_eq((hull.get("source") or {}).get("name"), "VariantA", f"the active node is the source: {hull}")
    ed.check(abs(made["body"]["mass"] - 1000) < 20, f"the mass of the 1 m cube alone: {made['body']}")
    next_text = made.get("next", "")
    ed.check("2 inactive mesh node(s)" in next_text and "source" in next_text, f"next names the inactive nodes and source: {made}")
    # an update naming other fields keeps the stored source (it used to go back to the model)
    made = await ed.call("edit_colliders", scene=sid, entity="Iceberg", update=[{"index": 0, "density": 500}])
    ed.check_eq((made["colliders"][0].get("source") or {}).get("name"), "VariantA", f"the update kept the source: {made}")
    ed.check(abs(made["body"]["mass"] - 500) < 10, f"the 1 m cube at 500 kg/m3: {made['body']}")

    # two active of three: the model stays the source, and next says it includes the inactive one
    await ed.call("set_entity_state", scene=sid, entities=["VariantC"], active=True)
    made = await ed.call("edit_colliders", scene=sid, entity="Iceberg", clear=True, add=[{"shape": "convex_hull"}])
    hull = made["colliders"][0]
    ed.check_eq((hull.get("source") or {}).get("name"), "Iceberg", f"{hull}")
    ed.check_eq([hull.get("meshes"), hull.get("inactive_meshes")], [3, 1], f"{hull}")
    next_text = made.get("next", "")
    ed.check("1 inactive mesh node(s)" in next_text and "source" in next_text, f"{made}")

    # an explicit source wins, an inactive node included: the 2 m cube's hull (8000 kg)
    made = await ed.call("edit_colliders", scene=sid, entity="Iceberg", clear=True, add=[{"shape": "convex_hull", "source": "VariantB"}])
    ed.check_eq((made["colliders"][0].get("source") or {}).get("name"), "VariantB", f"{made}")
    ed.check(abs(made["body"]["mass"] - 8000) < 160, f"the mass of the 2 m cube: {made['body']}")
    ed.check("next" not in made, f"{made}")
    # and an update naming other fields keeps it (it went back to the model)
    made = await ed.call("edit_colliders", scene=sid, entity="Iceberg", update=[{"index": 0, "density": 500}])
    ed.check_eq((made["colliders"][0].get("source") or {}).get("name"), "VariantB", f"the update kept the source: {made}")


async def test_attach_to_parent_body(ed: Editor):
    sid = await scene3d(ed, "Compound")
    await ed.call("create_entity", scene=sid, name="Car", type="box", position=[0, 3, 0])
    await ed.call("edit_colliders", scene=sid, entity="Car", body_type="dynamic", add=[{"shape": "box"}])
    await ed.call("create_entity", scene=sid, name="Wheel", type="sphere", parent="Car", position=[2, 0, 0])
    made = await ed.call("edit_colliders", scene=sid, entity="Car/Wheel", body_type="static",
                         add=[{"shape": "sphere", "radius": 0.5, "fit": False}], body={"attach_to_parent_body": True})
    ed.check(made["body_added"] is True, f"{made}")
    got = await ed.call("get_entity", scene=sid, entity="Car/Wheel", components=["rigidbody"], properties=["attachToParentBody"])
    ed.check(got["components"]["rigidbody"]["attachToParentBody"] is True, f"{got['components']}")
    await ed.call("save_scene", scene=sid)
    await ed.call("tool_groups", enable=["physics"])
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        await ed.call("wait", frames=2)
        hit = await ed.call("query_physics", shape="ray", origin=[2, 10, 0], direction=[0, -1, 0], max_distance=20)
        first = hit["hits"][0]
        ed.check(first["name"].endswith("Wheel") and first["collider"] == 0 and first.get("body", "").endswith("Car"),
                 f"the child's collider, in its parent's body: {hit}")
        # the wheel moves with the car's body: both fall together
        await ed.call("wait", frames=30)
        car = (await ed.call("get_runtime_entity", entity="Car", include_script_state=False))["components"]["transform"]["position"]
        ed.check(car[1] < 2.95, f"the compound falls: {car}")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, render=True)


POSES = """local out = {}
for i = 0, 7 do
  local rb = object('Piece' .. i, 'GameObject'):getRigidbody()
  local p, q, v = rb.position, rb.rotation, rb.linearVelocity
  out[#out + 1] = string.format('%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g', p.x, p.y, p.z, q.w, q.x, q.y, q.z, v.x, v.y, v.z)
end
return table.concat(out, ';')"""


async def play_poses(ed: Editor, sid: int) -> list:
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        poses = []
        for _ in range(3):
            await ed.call("wait", frames=40)
            poses.append((await ed.call("eval_lua", code=POSES))["values"][0])
        return poses
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False, render=True)


async def pile_scene(ed: Editor, title: str, *, hulls: bool) -> int:
    sid = await scene3d(ed, title)
    pieces, colliders = [], []
    for i in range(8):
        name = f"Piece{i}"
        position = [(i % 3) * 0.7 - 0.7 + 0.05 * i, 1 + i * 0.9, (i % 2) * 0.3]
        pieces.append(("create_entity", {"scene": sid, "name": name, "type": "box", "position": position,
                                         "rotation": {"euler": [10 * i, 20 * i, 0]}}))
        shape = {"shape": "box"} if not hulls or i % 2 == 0 else {
            "shape": "convex_hull", "vertices": [[0.4 * ((k * 37) % 7 - 3) / 3, 0.4 * ((k * 11) % 5 - 2) / 2, 0.4 * ((k * 23) % 9 - 4) / 4]
                                                 for k in range(16)]}
        colliders.append(("edit_colliders", {"scene": sid, "entity": name, "body_type": "dynamic", "add": [shape]}))
    # Let the boxes get their mesh bounds before fitting their colliders.
    for calls in (pieces, colliders):
        result = await ed.batch(calls)
        ed.check_eq(result["succeeded"], len(calls), f"the whole pile was built: {result}")
    await ed.call("save_scene", scene=sid)
    return sid


async def test_two_plays_of_a_pile_are_identical(ed: Editor):
    sid = await pile_scene(ed, "Pile", hulls=True)
    first = await play_poses(ed, sid)
    second = await play_poses(ed, sid)
    ed.check(first[0] != first[2], f"the pile moved: {first[0][:120]}")
    ed.check_eq(second, first, "a second Play of the pile runs as the first, bit for bit")


async def other_level(ed: Editor, sid: int, prefix: str) -> None:
    # another level in the same editor session: a Play whose script tears half the pile down (the
    # Stop brings those pieces back, decoded after the others) and runs a while
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        await ed.call("wait", frames=5)
        await ed.call("eval_lua", code=f"for i = 0, 3 do GameObject.destroy(object('{prefix}' .. i)) end; return true")
        await ed.call("wait", frames=30)
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False, render=True)


async def test_a_3d_play_after_another_level_runs_as_a_fresh_one(ed: Editor):
    # #463: a level's result depended on what the same editor session played before (the arcade
    # port's level 37 failed after levels 1..36 and completed after 1, 2, 3, 12): a Play after one
    # whose script destroyed bodies runs as the first Play of the session, bit for bit (3D here)
    sid = await pile_scene(ed, "PileAfterLevel", hulls=False)
    fresh = await play_poses(ed, sid)
    await other_level(ed, sid, "Piece")
    again = await play_poses(ed, sid)
    ed.check(fresh[0] != fresh[2], f"the pile moved: {fresh[0][:120]}")
    ed.check_eq(again, fresh, "3D: the Play after another level runs as the session's first, bit for bit")


async def test_a_2d_play_after_another_level_runs_as_a_fresh_one(ed: Editor):
    # the same in 2D (Box2D): crates on a ground, half of them destroyed by the other level's script
    sid2 = (await ed.call("create_scene", name="Pile2DAfterLevel", type="2d", path="scenes/Pile2DAfterLevel"))["scene"]["id"]
    await ed.call("create_entity", scene=sid2, name="Ground", type="rigidbody2d", position=[0, -200, 0])
    await ed.call("edit_colliders", scene=sid2, entity="Ground", body_type="static", add=[{"shape": "box", "size": [2000, 40], "fit": False}])
    # Explicit sizes need no mesh bounds between creation and fitting.
    crates = []
    for i in range(8):
        crates.append(("create_entity", {"scene": sid2, "name": f"Crate{i}", "type": "rigidbody2d",
                                         "position": [(i % 3) * 30 - 30 + 3 * i, -150 + i * 45, 0]}))
        crates.append(("edit_colliders", {"scene": sid2, "entity": f"Crate{i}", "body_type": "dynamic",
                                          "add": [{"shape": "box", "size": [40, 40], "fit": False}]}))
    made = await ed.batch(crates)
    ed.check_eq(made["succeeded"], len(crates), f"the whole pile was built: {made}")
    await ed.call("save_scene", scene=sid2)
    fresh2 = await play_poses_2d(ed, sid2)
    await other_level(ed, sid2, "Crate")
    again2 = await play_poses_2d(ed, sid2)
    ed.check(fresh2[0] != fresh2[2], f"the crates moved: {fresh2[0][:120]}")
    ed.check_eq(again2, fresh2, "2D: the Play after another level runs as the session's first, bit for bit")


POSES_2D = """local out = {}
for i = 0, 7 do
  local rb = object('Crate' .. i):getRigidbody2D()
  local p, v = rb.position, rb.linearVelocity
  out[#out + 1] = string.format('%.9g %.9g %.9g %.9g %.9g', p.x, p.y, rb.angle or 0, v.x, v.y)
end
return table.concat(out, ';')"""


async def play_poses_2d(ed: Editor, sid: int) -> list:
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        poses = []
        for _ in range(3):
            await ed.call("wait", frames=40)
            poses.append((await ed.call("eval_lua", code=POSES_2D))["values"][0])
        return poses
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False, render=True)


CONSTRAINT_SHOTS = harness.REPO / "build" / "test-results" / "rigidbody-constraints"

RUNNER_POSE = """local rb = object('Runner', 'GameObject'):getRigidbody()
local p, q = rb.position, rb.rotation
return string.format('%.6f %.6f %.6f %.6f', p.x, p.y, p.z, q.w)"""


async def test_constraints_freeze_the_runners_axes(ed: Editor):
    # #1022: Unity's Rigidbody constraints set through the property tools (the Dou port's runners
    # froze Z and every rotation from Lua): read back by name, all six refused, and in Play a
    # frozen axis does not move while a free one does
    sid = await scene3d(ed, "Constraints")
    # no mesh: the Inspector's Rigidbody rows sit under the Transform, in the window
    await ed.call("create_entity", scene=sid, name="Runner", type="empty", position=[0, 3, 0])
    await ed.call("edit_colliders", scene=sid, entity="Runner", body_type="dynamic", add=[{"shape": "box", "fit": False}])
    frozen = ["freeze_position_z", "freeze_rotation_x", "freeze_rotation_y", "freeze_rotation_z"]
    # the Inspector's Constraints rows, kept as evidence
    await ed.call("select_entities", scene=sid, entities=["Runner"])
    await ed.screenshot(view="editor", path=CONSTRAINT_SHOTS / "inspector_before.png", max_width=0)
    await ed.call("set_properties", scene=sid, entity="Runner", values={"rigidbody": {"constraints": frozen}})
    await ed.screenshot(view="editor", path=CONSTRAINT_SHOTS / "inspector_after.png", max_width=0)
    got = await ed.call("get_entity", scene=sid, entity="Runner", components=["rigidbody"], properties=["constraints"])
    ed.check_eq(got["components"]["rigidbody"]["constraints"], frozen, f"{got}")
    await ed.check_error("set_properties", scene=sid, entity="Runner",
                         values={"rigidbody": {"constraints": frozen + ["freeze_position_x", "freeze_position_y"]}}, contains="static or kinematic")
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=60, auto_pause=True, render=False)
    try:
        await ed.call("wait", frames=2)
        await ed.call("eval_lua", code="local rb = object('Runner', 'GameObject'):getRigidbody(); "
                                       "rb.linearVelocity = Vector3(1, 0, 2); rb.angularVelocity = Vector3(1, 2, 3); return true")
        await ed.call("wait", frames=30)
        x, y, z, w = (float(v) for v in (await ed.call("eval_lua", code=RUNNER_POSE))["values"][0].split())
        ed.check(x > 0.3, f"X is free and moves: {x}")
        ed.check(abs(z) < 1e-4, f"Z is frozen: {z}")
        ed.check(abs(w) > 0.99999, f"no rotation: w {w}")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0, render=True)
