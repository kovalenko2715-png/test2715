"""Undo and redo of a mesh or model change free the GPU objects of the mesh they replace
(mesh-memory spec, Follow-ups 5): MeshChangeCmd (set_mesh_geometry) and ModelLoadCmd (set_model)
assign a decoded component over a loaded one, and before the fix its pipelines, buffers and
shaders stayed alive on every undo and redo. The device's alive counts (get_render_stats) come back
to what they were in the same state."""

import json
import struct

from harness import Editor

EDITOR = {"create": True, "name": "Mesh Undo Resources"}
CI = True

KINDS = ("pipelines", "buffers", "images", "shaders")


async def only_scene(ed: Editor, name: str) -> int:
    """Device counts include other open scenes. An undrawn scene can release its shadow atlas
    in the middle of the comparison (RenderSystem::tickUndrawn)."""
    # Draw the mesh with its own buffers. Unused shared batch buffers also retire mid-test.
    await ed.call("set_project_settings", values={"graphics.dynamic_batching": False})
    sid = (await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}"))["scene"]["id"]
    for scene in (await ed.call("list_scenes"))["scenes"]:
        if scene["opened"] and scene["id"] != sid:
            await ed.call("close_scene", scene=scene["id"], unsaved="discard")
    return sid


async def alive(ed: Editor, sid: int) -> dict:
    """The device's alive objects once the state is built: the Scene view drawn with its loads and
    shaders done (what a screenshot waits for), no shader or pipeline still being created, and two
    equal reads. A fixed number of frames is not enough: in a fresh editor the state's pipelines are
    still being built several frames after an undo, and a loaded runner can stall them longer."""
    shot = await ed.call("screenshot", view="scene", scene=sid, max_width=64)
    ed.check(not shot.get("assets_loading"), f"the Scene view drew the whole state: {shot}")
    last = None
    for _ in range(30):
        await ed.call("wait", frames=5)
        stats = await ed.call("get_render_stats")
        creation = stats["shader_creation"]
        now = {kind: stats["alive"][kind] for kind in KINDS}
        if creation["pending_shaders"] or creation["pending_pipelines"] or creation["pending_warm_draws"]:
            last = None
            continue
        if now == last:
            return now
        last = now
    ed.fail(f"the renderer never produced two equal idle reads: {last}, pending: {creation}")


def one_mesh_gltf(path, vertices: int) -> None:
    """A glTF of one mesh node (its geometry on the Model's own mesh): a fan of `vertices` points."""
    path.parent.mkdir(parents=True, exist_ok=True)
    points = [(0.0, 0.0, 0.0)] + [(float(i % 2), float(i // 2), 0.0) for i in range(1, vertices)]
    indices = []
    for i in range(1, vertices - 1):
        indices += [0, i, i + 1]
    if len(indices) % 2:
        indices.append(0)
    positions = b"".join(struct.pack("<3f", *p) for p in points)
    index_bytes = struct.pack(f"<{len(indices)}H", *indices)
    path.with_suffix(".bin").write_bytes(positions + index_bytes)
    gltf = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": path.stem, "mesh": 0}],
        "meshes": [{"name": path.stem, "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
        "buffers": [{"uri": path.with_suffix(".bin").name, "byteLength": len(positions) + len(index_bytes)}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "target": 34962},
                        {"buffer": 0, "byteOffset": len(positions), "byteLength": len(index_bytes), "target": 34963}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": vertices, "type": "VEC3",
                       "min": [0, 0, 0], "max": [1, float((vertices - 1) // 2), 0]},
                      {"bufferView": 1, "componentType": 5123, "count": (vertices - 2) * 3, "type": "SCALAR"}],
    }
    path.write_text(json.dumps(gltf))


async def settled(ed: Editor, sid: int) -> tuple[dict, dict]:
    """The counts of the state before the change and after it (undo, redo), once each was drawn again
    after an undo or redo: a state's first draws make what stays with it, such as a cube's shadow-pass
    index buffer ("Shadow indices", made at its first shadow draw, which the cube a create made may not
    have had yet), a depth program variant, or a model file's thumbnail (get_vram_report names them).
    A leak grows on every round after that."""
    await ed.call("undo", scene=sid)
    await alive(ed, sid)
    await ed.call("redo", scene=sid)
    await alive(ed, sid)
    await ed.call("undo", scene=sid)
    before = await alive(ed, sid)
    await ed.call("redo", scene=sid)
    return before, await alive(ed, sid)


async def cycle(ed: Editor, sid: int, before: dict, after: dict, what: str) -> None:
    """Three undo/redo rounds: each lands on the counts of its state."""
    seen = []
    for _ in range(3):
        await ed.call("undo", scene=sid)
        undone = await alive(ed, sid)
        await ed.call("redo", scene=sid)
        seen.append((undone, await alive(ed, sid)))
    rounds = f"before {before}, after {after}, (undo, redo) rounds {seen}"
    for round_, (undone, redone) in enumerate(seen, 1):
        ed.check_eq(undone, before, f"{what}: alive after undo {round_} (as before the change; {rounds})")
        ed.check_eq(redone, after, f"{what}: alive after redo {round_} (as after the change; {rounds})")


async def test_mesh_change_undo_frees_the_replaced_mesh(ed: Editor):
    sid = await only_scene(ed, "MeshUndo")
    shape = (await ed.call("create_entity", scene=sid, type="cube", name="Shape"))["entity_id"]
    await ed.call("set_mesh_geometry", scene=sid, entity=shape, shape="sphere", radius=1)
    before, after = await settled(ed, sid)
    ed.check(after["buffers"] > 0 and after["pipelines"] > 0, f"the sphere is drawn: {after}")
    await cycle(ed, sid, before, after, "set_mesh_geometry")


async def test_model_load_undo_frees_the_replaced_model_mesh(ed: Editor):
    models = ed.project / "assets" / "models"
    one_mesh_gltf(models / "Fan5.gltf", 5)
    one_mesh_gltf(models / "Fan9.gltf", 9)
    await ed.call("sync_files", paths=["assets/models/Fan5.gltf", "assets/models/Fan9.gltf"])
    sid = await only_scene(ed, "ModelUndo")
    loaded = await ed.call("set_model", scene=sid, path="assets/models/Fan5.gltf", create={"name": "Fan"})
    model = loaded["model"]
    entity = model.get("id", model.get("entity_id")) if isinstance(model, dict) else model
    ed.check(entity is not None and not loaded["loading"], loaded)
    changed = await ed.call("set_model", scene=sid, entity=entity, path="assets/models/Fan9.gltf")
    ed.check(not changed["loading"], changed)
    # (a model file's thumbnail is one image of what a state's first draws keep)
    before, after = await settled(ed, sid)
    await cycle(ed, sid, before, after, "set_model")
