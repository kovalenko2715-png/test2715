# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""Model import over MCP (spec S94, P7: docs/specs/S94-rendering-anim-gaps.md F39-F47).

- F44/F45: a new project places models with Preserve Hierarchy (every glTF node its own GameObject);
  get_model_info lists what draws each mesh node (drawn_by); a material or mesh value sent to a node
  whose mesh the model's root draws fails naming the root and preserveHierarchy; a write of
  model.preserveHierarchy reloads the model in the same undo step.
- F47: create_entity applies animationEntities before the load (no per-clip GameObjects are made),
  set_properties reloads in one undo step, and in Auto an Animator suppresses them.
- F40: get_model_info reports the root translations a take starts away from (first_frame_differs)
  with a next naming rest_pose; set_model_import_settings rest_pose: first_frame imports that pose.
- F39: a clip-only FBX (a skeleton and a take, Unity's Model@Clip.fbx) imports, and an Animation
  Player on the rigged model plays its take.
- F51: Collapse Single Root (#992): a new project collapses an FBX's one top node into the Model, so a
  Model created at a Unity scene's transform draws there; turning it on for a placed model reports what
  moved and which paths no longer resolve, and one undo restores the full hierarchy where it was.
- #1138: a model whose import Scale Factor its cook applies waits for that cook, so opening and saving
  its scene leaves the file as it was.
- A reimport of an FBX keeps the Transform a scene set on a part of a placed model and leaves the saved
  scene saved (the arcade port's report: no issue).
- #1061: model.removedParts and delete_entities on a part leave parts out of one instance (no
  GameObject), kept through a reopen, listed by get_model_info; a prefab instance refuses it.
- OBJ materials: set_model keeps a submesh's .material link (its values, reported truthfully) when
  the file changes, and needs a Mesh (#567); a value written into a linked material says it unlinked
  it and how to keep the link (#568); create_entity's material values survive the async OBJ load
  (#48); get_model_info names each OBJ submesh's .mtl material, as they are not in usemtl order (#569).

The models are variants of editor/tests/fixtures/rigged_cube.fbx written here.
"""

from __future__ import annotations

import json
import re
import time

import harness
from harness import Editor, REPO
from job_result import job_reply

CI = True
EDITOR = {"create": True, "name": "Model Import"}

FIXTURE = REPO / "editor" / "tests" / "fixtures" / "rigged_cube.fbx"
BOX = REPO / "tools" / "fixtures" / "shader-library-export" / "assets" / "models" / "box.gltf"
S: dict = {}


def without_block(text: str, header: str) -> str:
    start = text.index("\t" + header)
    end = text.index("\n\t}\n", start) + 4
    return text[:start] + text[end:]


def without_connections(text: str, ids: set[str]) -> str:
    kept = []
    for line in text.split("\n"):
        m = re.match(r'\s*C: "O[OP]",(\d+),(\d+)', line)
        if m and (m.group(1) in ids or m.group(2) in ids):
            continue
        kept.append(line)
    return "\n".join(kept)


def without_take(text: str) -> str:
    for block in ("AnimationStack: 800,", "AnimationLayer: 801,", "AnimationCurveNode: 802,", "AnimationCurve: 803,",
                  "AnimationCurveNode: 804,", "AnimationCurve: 805,"):
        text = without_block(text, block)
    return without_connections(text, {"800", "801", "802", "803", "804", "805"})


def with_objects(text: str, objects: str, connections: str) -> str:
    return text.replace("\n}\nConnections:  {\n", "\n" + objects + "}\nConnections:  {\n" + connections, 1)


ROOT_TAKE = (
    '\tAnimationCurveNode: 806, "AnimCurveNode::T", "" {\n\t\tProperties70:  {\n'
    '\t\t\tP: "d|X", "Number", "", "A",0\n\t\t\tP: "d|Y", "Number", "", "A",-1\n\t\t\tP: "d|Z", "Number", "", "A",0\n'
    '\t\t}\n\t}\n'
    '\tAnimationCurve: 807, "AnimCurve::", "" {\n\t\tDefault: 0\n\t\tKeyVer: 4009\n'
    '\t\tKeyTime: *2 {\n\t\t\ta: 0,46186158000\n\t\t}\n\t\tKeyValueFloat: *2 {\n\t\t\ta: -3,-3\n\t\t}\n'
    '\t\tKeyAttrFlags: *1 {\n\t\t\ta: 4\n\t\t}\n\t\tKeyAttrDataFloat: *4 {\n\t\t\ta: 0,0,0,0\n\t\t}\n'
    '\t\tKeyAttrRefCount: *1 {\n\t\t\ta: 2\n\t\t}\n\t}\n')
ROOT_TAKE_CONNECTIONS = '\tC: "OO",806,801\n\tC: "OP",806,400, "Lcl Translation"\n\tC: "OP",807,806, "d|Y"\n'


async def wait_until(ed: Editor, what: str, probe):
    for _ in range(600):
        value = await probe()
        if value:
            return value
        await ed.call("wait", frames=2)
    ed.fail(f"the editor did not report {what}")


async def model_info(ed: Editor, entity, **where) -> dict:
    async def loaded():
        info = await ed.call("get_model_info", entity=entity, **where)
        return info if not info["loading"] else None
    return await wait_until(ed, "the model to load", loaded)


async def test_setup(ed: Editor):
    ed.require_tools("import_files", "create_entity", "get_model_info", "set_properties", "set_model_import_settings")
    # a new project collapses an FBX's single top node (F51): the cases below pin the full hierarchy,
    # test_collapse_single_root the collapsed one
    key = "mesh.collapse_single_root"
    got = await ed.call("get_project_settings", keys=[key])
    ed.check_eq(got["settings"][key], True, "a new project's Collapse Single Root")
    await ed.call("set_project_settings", values={key: False})
    incoming = ed.scratch.root / "incoming"
    incoming.mkdir(parents=True, exist_ok=True)
    text = FIXTURE.read_text()
    files = {
        "rigged.fbx": text,
        # one skinned mesh and no take: the root draws it; the Cube node is the bones' parent, so a joint
        "shark.fbx": without_take(text).replace('\tC: "OO",400,0\n', '\tC: "OO",400,200\n'),
        "offset.fbx": with_objects(text, ROOT_TAKE, ROOT_TAKE_CONNECTIONS),
    }
    clip = text
    for block in ("Geometry: 100,", "Geometry: 702,", "Model: 200,", "Material: 300,", "Texture: 310,", "Deformer: 600,",
                  "Deformer: 601,", "Deformer: 602,", "Deformer: 700,", "Deformer: 701,", "AnimationCurveNode: 804,",
                  "AnimationCurve: 805,"):
        clip = without_block(clip, block)
    files["rigged@Turn.fbx"] = without_connections(clip, {"100", "702", "200", "300", "310", "600", "601", "602", "700", "701",
                                                          "804", "805"})
    for name, body in files.items():
        (incoming / name).write_text(body)
    (incoming / "box.gltf").write_bytes(BOX.read_bytes())
    r = await ed.call("import_files", sources=[str(incoming / name) for name in [*files, "box.gltf"]], to_dir="assets/models")
    ed.check("fbx_import_failed" not in r, f"every FBX imports: {r!r}")
    ed.check_eq(sorted(r.get("fbx_imports", [])), sorted(f"assets/models/{name}" for name in files), f"{r!r}")


async def test_new_project_preserves_hierarchy(ed: Editor):
    key = "mesh.preserve_hierarchy_for_new_models"
    got = await ed.call("get_project_settings", keys=[key])
    ed.check_eq(got["settings"][key], True, "a new project's Preserve Hierarchy for New Models")
    box = (await ed.call("create_entity", type="model", name="Box", model="assets/models/box.gltf"))["entity_id"]
    info = await model_info(ed, box)
    ed.check_eq(info["preserve_hierarchy"], True, f"{info!r}")
    ed.check(info["mesh_nodes"], f"the file's mesh nodes are listed: {info!r}")
    drawn = harness.find_key(info["mesh_nodes"][0]["drawn_by"], "id", "entity_id")
    ed.check(drawn != box, f"a child GameObject draws the lone mesh: {info['mesh_nodes']!r}")
    ed.check_eq(harness.find_key(info["mesh_nodes"][0]["entity"], "id", "entity_id"), drawn, "the node's own GameObject")

    # off: the loader bakes it into the Model's own GameObject, in one undo step with the reload
    await ed.call("set_properties", entity=box, values={"model": {"preserveHierarchy": False}})
    info = await model_info(ed, box)
    ed.check_eq(harness.find_key(info["mesh_nodes"][0]["drawn_by"], "id", "entity_id"), box, f"{info['mesh_nodes']!r}")
    await ed.call("undo")
    info = await model_info(ed, box)
    ed.check_eq(info["preserve_hierarchy"], True, "one undo restores the value")
    ed.check(harness.find_key(info["mesh_nodes"][0]["drawn_by"], "id", "entity_id") != box, "... and the layout")


async def test_model_bounds_in_edit_mode(ed: Editor):
    """#510: get_model_info and get_entity give the size of a model's meshes in edit mode, in its own
    space (local) and in the scene (world, its scale and position applied); the box is 1 x 1 x 1."""
    box = (await ed.call("create_entity", type="model", name="SizedBox", model="assets/models/box.gltf"))["entity_id"]
    await model_info(ed, box)
    await ed.call("set_transform", entity=box, position=[10, 0, 0], scale=[2, 3, 4])

    def near(got, want, what):
        ed.check(all(abs(g - w) < 0.01 for g, w in zip(got, want)), f"{what}: {got} (want {want})")

    info = await ed.call("get_model_info", entity=box)
    bounds = info.get("bounds")
    ed.check(isinstance(bounds, dict), f"get_model_info has bounds: {info!r}")
    near(bounds["local"]["size"], [1, 1, 1], "local size")
    near(bounds["world"]["size"], [2, 3, 4], "world size")
    near(bounds["world"]["center"], [10, 0, 0], "world centre")
    entity = await ed.call("get_entity", entity=box, detail="summary")
    near(entity["bounds"]["world"]["size"], [2, 3, 4], "get_entity's world size")
    await ed.call("delete_entities", entities=[box])


async def test_scale_factor_model_waits_for_its_cook(ed: Editor):
    """#1138: a model's import Scale Factor is its cook's, and the editor loaded the uncooked file until
    that cook landed: drawn and measured 1/Scale Factor its size, and a save meanwhile rewrote its meshes'
    bounds. It waits for its cook now. In a fresh editor (its cook queue empty, as when a project opens)
    the model has no size until its cook lands, then the cooked one, never the source's; opening the scene marks nothing
    unsaved; an edit undone and two saves leave the file as it was."""
    def near(got, want, what):
        ed.check(all(abs(g - w) < 0.01 * abs(w) for g, w in zip(got, want)), f"{what}: {got} (want {want})")

    incoming = ed.scratch.root / "incoming-scaled"
    incoming.mkdir(parents=True, exist_ok=True)
    (incoming / "scaled.gltf").write_bytes(BOX.read_bytes())
    await ed.call("import_files", sources=[str(incoming / "scaled.gltf")], to_dir="assets/models")
    await ed.call("set_model_import_settings", paths=["assets/models/scaled.gltf"], settings={"scale_factor": 100}, timeout=600)
    sid = (await ed.call("create_scene", name="Scaled", type="3D", path="scenes/Scaled"))["scene"]["id"]
    model = (await ed.call("create_entity", scene=sid, type="model", name="Scaled", model="assets/models/scaled.gltf"))["entity_id"]
    near((await model_info(ed, model, scene=sid))["bounds"]["local"]["size"], [100, 100, 100], "the cooked size")
    await ed.call("save_scene", scene=sid)
    await ed.call("close_scene", scene=sid, unsaved="discard")
    rel = next(p.relative_to(ed.project) for p in ed.project.rglob("Scaled.scene") if ".jasperengine" not in p.parts)
    saved = (ed.project / rel).read_text(encoding="utf-8")

    async with Editor(project=ed.project) as fresh:
        fid = (await fresh.call("open_scene", scene=rel.as_posix()))["scene"]["id"]
        # until its cook lands the model has no meshes (no bounds); the first bounds it has are the cooked ones
        deadline = time.monotonic() + 120
        while True:
            info = await fresh.call("get_model_info", scene=fid, entity="Scaled")
            if info.get("bounds"):
                near(info["bounds"]["local"]["size"], [100, 100, 100], "the first size it reports")
                break
            ed.check(time.monotonic() < deadline, "the model loads once its cook lands")
            await fresh.call("wait", frames=2)
        status = await fresh.call("editor_status")
        ed.check(fid not in status["unsaved"]["scene_ids"], f"opening the scene changes nothing: {status['unsaved']}")
        made = (await fresh.call("create_entity", scene=fid, type="empty", name="Scratch"))["entity_id"]
        await fresh.call("delete_entities", scene=fid, entities=[made])
        await fresh.call("save_scene", scene=fid, allow_data_loss=True)
        path = fresh.project / rel
        ed.check_eq(path.read_text(encoding="utf-8"), saved, "an edit undone and a save leave the scene as it was")
        await fresh.call("save_scene", scene=fid, allow_data_loss=True)
        ed.check_eq(path.read_text(encoding="utf-8"), saved, "and a second save")


def bounds_lines(text: str) -> list[str]:
    """The scene's bounds values (aabb / verticesAABB min and max), in order"""
    return [line.strip() for line in text.splitlines() if line.strip().startswith(("min: [", "max: ["))]


async def test_reimport_of_a_scale_factor_model_keeps_its_cooked_size(ed: Editor):
    """#1138 by the reimport door: after a reimport of a model whose Scale Factor its cook applies, its
    placed copy keeps the previous cook until the new one lands, so a save right
    after the reimport and one after the cook landed write the bounds the scene had, and the size the
    model reports is the cooked one throughout, with wait=false and with wait=true."""
    def near(got, want, what):
        ed.check(all(abs(g - w) < 0.01 * max(abs(w), 1e-3) for g, w in zip(got, want)), f"{what}: {got} (want {want})")

    incoming = ed.scratch.root / "incoming-scaled-fbx"
    incoming.mkdir(parents=True, exist_ok=True)
    text = FIXTURE.read_text()
    (incoming / "scaled.fbx").write_text(text)
    await ed.call("import_files", sources=[str(incoming / "scaled.fbx")], to_dir="assets/models")
    await ed.call("set_model_import_settings", paths=["assets/models/scaled.fbx"], settings={"scale_factor": 100}, timeout=600)
    sid = (await ed.call("create_scene", name="ScaledFbx", type="3D", path="scenes/ScaledFbx"))["scene"]["id"]
    model = (await ed.call("create_entity", scene=sid, type="model", name="ScaledFbx", model="assets/models/scaled.fbx"))["entity_id"]
    size = (await model_info(ed, model, scene=sid))["bounds"]["local"]["size"]
    await ed.call("save_scene", scene=sid)
    path = next(p for p in ed.project.rglob("ScaledFbx.scene") if ".jasperengine" not in p.parts)
    before = bounds_lines(path.read_text(encoding="utf-8"))
    ed.check(before, "the saved scene has its model's bounds")

    fbx = next(p for p in ed.project.rglob("scaled.fbx") if ".jasperengine" not in p.parts)
    # (sync_files: the editor takes the write now, not when its watcher delivers it, which may be after
    # the reimport ended and would reload the copies again)
    fbx.write_text(text + "\n; touched\n")
    await ed.call("sync_files", paths=[fbx.relative_to(ed.project).as_posix()])
    started = await ed.call("reimport_models", paths=[fbx.relative_to(ed.project).as_posix()], wait=False)
    ed.check(started.get("job_id") and started.get("status") == "running", f"wait false returns a running job: {started!r}")
    info = await ed.call("get_model_info", scene=sid, entity=model)
    if info.get("bounds"):
        near(info["bounds"]["local"]["size"], size, "the size right after the reimport")
    await ed.call("save_scene", scene=sid, allow_data_loss=True)
    ed.check_eq(sorted(bounds_lines(path.read_text(encoding="utf-8"))), sorted(before), "a save right after the reimport")

    async def finished():
        job = await ed.call("get_job", job_id=started["job_id"])
        return job if job["status"] != "running" else None
    job = await wait_until(ed, "the reimport job to finish", finished)
    ed.check_eq(job["status"], "succeeded", f"the reimport job: {job!r}")
    near((await model_info(ed, model, scene=sid))["bounds"]["local"]["size"], size, "the size once the new cook landed")
    await ed.call("wait", frames=10)
    await ed.call("save_scene", scene=sid, allow_data_loss=True)
    ed.check_eq(sorted(bounds_lines(path.read_text(encoding="utf-8"))), sorted(before), "a save once the new cook landed")

    # reimport_models(wait=true): the size and the saved bounds stay the cooked ones
    # (sync_files: a write in the same clock tick as the call, or one the file watcher has not delivered
    # yet, is picked up by the settle after the call, and reloads the copy after the reimport ended)
    fbx.write_text(text + "\n; touched again\n")
    await ed.call("sync_files", paths=[fbx.relative_to(ed.project).as_posix()])
    await ed.call("reimport_models", paths=[fbx.relative_to(ed.project).as_posix()], wait=True, timeout=600)
    info = await ed.call("get_model_info", scene=sid, entity=model)
    ed.check(not info["loading"], f"reimport_models(wait=true) returns with the model loaded: {info!r}")
    near(info["bounds"]["local"]["size"], size, "the size when reimport_models(wait=true) returns")
    await ed.call("save_scene", scene=sid, allow_data_loss=True)
    ed.check_eq(sorted(bounds_lines(path.read_text(encoding="utf-8"))), sorted(before), "a save right after reimport_models(wait=true)")

    # a setting its cook reads, changed on the placed model: set_model_import_settings (wait=true by
    # default) returns with the copy loaded from the new cook, at its size
    await ed.call("set_model_import_settings", paths=["assets/models/scaled.fbx"], settings={"weld_vertices": False}, timeout=600)
    info = await ed.call("get_model_info", scene=sid, entity=model)
    ed.check(not info["loading"], f"set_model_import_settings returns with the model loaded: {info!r}")
    near(info["bounds"]["local"]["size"], size, "the size when set_model_import_settings returns")
    await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_node_material_error_names_root(ed: Editor):
    shark = (await ed.call("create_entity", type="model", name="Shark", model="assets/models/shark.fbx",
                           values={"model": {"preserveHierarchy": False}}))["entity_id"]
    info = await model_info(ed, shark)
    nodes = info["mesh_nodes"]
    ed.check_eq(len(nodes), 1, f"{info!r}")
    ed.check_eq(harness.find_key(nodes[0]["drawn_by"], "id", "entity_id"), shark, f"the root draws the skinned mesh: {nodes!r}")
    node = harness.find_key(nodes[0]["entity"], "id", "entity_id")
    ed.check(node is not None, f"the mesh node has a GameObject (a joint): {nodes!r}")
    msg = await ed.check_error("set_properties", entity=node, values={"mesh": {"castShadows": False}}, contains="preserveHierarchy")
    ed.check_in("Shark", msg, "the error names the root")

    await ed.call("set_properties", entity=shark, values={"model": {"preserveHierarchy": True}})
    info = await model_info(ed, shark)
    drawn = harness.find_key(info["mesh_nodes"][0]["drawn_by"], "id", "entity_id")
    ed.check(drawn != shark, f"each node draws its own mesh: {info['mesh_nodes']!r}")
    await ed.call("set_properties", entity=drawn, values={"mesh": {"castShadows": False}})


async def test_delete_model_part_names_the_model(ed: Editor):
    """#1061: delete_entities on the only mesh part of a model fails naming the model and what works:
    the part made inactive (kept when the scene is saved and reopened), or the whole model deleted."""
    sid = (await ed.call("create_scene", name="Parts", type="3D", path="scenes/Parts"))["scene"]["id"]
    crate = (await ed.call("create_entity", scene=sid, type="model", name="Crate", model="assets/models/box.gltf"))["entity_id"]
    info = await model_info(ed, crate, scene=sid)
    part = harness.find_key(info["mesh_nodes"][0]["drawn_by"], "id", "entity_id")
    ed.check(part not in (None, crate), f"a child GameObject draws the mesh: {info['mesh_nodes']!r}")
    msg = await ed.check_error("delete_entities", scene=sid, entities=[part], contains="\"Crate\"")
    ed.check_in("set_entity_state", msg, "the error names the way to hide the part")
    ed.check("locked child of another component" not in msg, f"not the generic refusal: {msg}")

    await ed.call("set_entity_state", scene=sid, entity=part, active=False)
    await ed.call("save_scene", scene=sid)
    await ed.call("close_scene", scene=sid, unsaved="discard")
    sid = (await ed.call("open_scene", scene="scenes/Parts.scene"))["scene"]["id"]
    await model_info(ed, "Crate", scene=sid)
    hidden = await ed.call("find_entities", scene=sid, under="Crate", active=False)
    ed.check(hidden["count"] >= 1, f"the part stays inactive after a reopen: {hidden}")
    await ed.call("delete_entities", scene=sid, entities=["Crate"])
    await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_create_entity_animation_entities_false(ed: Editor):
    rig = (await ed.call("create_entity", type="model", name="Quiet", model="assets/models/rigged.fbx",
                         values={"model": {"animationEntities": False}}))["entity_id"]
    info = await model_info(ed, rig)
    ed.check_eq(info["animations"], [], f"no per-clip GameObject was ever made: {info!r}")
    found = harness.find_entities(await ed.call("find_entities", component="animation"))
    ed.check_eq(found, [], "no Animation GameObject exists in the scene (none made, then removed)")
    # a later write reloads the model in the same undo step
    await ed.call("set_properties", entity=rig, values={"model": {"animationEntities": True}})
    info = await model_info(ed, rig)
    ed.check_eq(len(info["animations"]), 1, f"the reload made the take's: {info!r}")
    await ed.call("undo")
    info = await model_info(ed, rig)
    ed.check_eq(info["animations"], [], "one undo")
    # Auto (a new project's): an Animator on the model plays its clips, so none are made
    driven = (await ed.call("create_entity", type="model", name="Driven", model="assets/models/rigged.fbx",
                            components=["animator"]))["entity_id"]
    info = await model_info(ed, driven)
    ed.check_eq(info["animations"], [], f"an Animator suppresses them: {info!r}")
    plain = (await ed.call("create_entity", type="model", name="Plain", model="assets/models/rigged.fbx"))["entity_id"]
    ed.check_eq(len((await model_info(ed, plain))["animations"]), 1, "one clip and no Animator: as before")


async def test_rest_pose_first_frame(ed: Editor):
    offset = (await ed.call("create_entity", type="model", name="Offset", model="assets/models/offset.fbx"))["entity_id"]
    info = await model_info(ed, offset)
    differs = info.get("first_frame_differs") or []
    ed.check([d for d in differs if d["node"] == "Root"], f"the take starts with Root away from its node: {info!r}")
    ed.check_in("rest_pose", info.get("next", ""), "next names the setting")

    await ed.call("set_model_import_settings", paths=["assets/models/offset.fbx"], settings={"rest_pose": "first_frame"})

    async def reposed():
        got = await ed.call("get_model_info", entity=offset)
        return got if not got["loading"] and not got.get("first_frame_differs") else None
    info = await wait_until(ed, "the model to reload in the first frame's pose", reposed)
    ed.check("next" not in info, f"nothing left to suggest: {info!r}")
    root = next(b for b in info["bones"] if b["name"] == "Root")
    position = harness.find_key(await ed.call("get_entity", entity=root["id"], components=["transform"]), "position")
    ed.check(abs(position[1] + 3.0) < 1e-3, f"Root stands where the take starts: {position!r}")


async def test_clip_only_fbx_plays_on_the_rig(ed: Editor):
    sampled = await ed.call("get_animation", clip="assets/models/rigged@Turn.fbx#Take 001", times=[0, 1])
    paths = {t["path"] for t in sampled["samples"]["tracks"]}
    ed.check(any(p.endswith("Bone") for p in paths), f"the take animates Bone: {paths!r}")

    rig = (await ed.call("create_entity", type="model", name="Turner", model="assets/models/rigged.fbx"))["entity_id"]
    await model_info(ed, rig)
    await ed.call("add_component", entity=rig, component="animationplayer",
                  values={"animationplayer": {"clips": [{"clip": "assets/models/rigged@Turn.fbx#Take 001"}]}})
    players = (await ed.call("get_animation", entity=rig))["players"]
    ed.check(players and players[0]["bindings"][0]["resolved"] >= 1, f"the clip binds to the rig: {players!r}")
    r = await ed.call_raw("preview_animation", {"animation": rig, "action": "seek", "time": 1.0})
    ed.check(not r.is_error, r.text)
    bone = next((b for b in r.structured["bound"] if b["path"].endswith("Bone")), None)
    ed.check(bone is not None, f"Bone is bound: {r.structured['bound']!r}")
    await ed.call_raw("preview_animation", {"animation": rig, "action": "stop"})


# Three triangles, their usemtl order (Panel, Frame, Floor) neither the .mtl's nor its reverse
PARTS_OBJ = ("mtllib parts.mtl\n"
             "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 2 0 0\nv 3 0 0\nv 2 1 0\nv 4 0 0\nv 5 0 0\nv 4 1 0\nvn 0 0 1\n"
             "usemtl Panel\nf 1//1 2//1 3//1\nusemtl Frame\nf 4//1 5//1 6//1\nusemtl Floor\nf 7//1 8//1 9//1\n")
PARTS_MTL = {"Floor": [0.0, 1.0, 0.0], "Frame": [1.0, 0.0, 0.0], "Panel": [0.0, 0.0, 1.0]}
PLAIN_OBJ = "mtllib plain.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl Plain\nf 1//1 2//1 3//1\n"
WATER = [0.2, 0.4, 0.6, 1.0]


async def obj_models(ed: Editor):
    if S.get("objs"):
        return
    incoming = ed.scratch.root / "incoming-obj"
    incoming.mkdir(parents=True, exist_ok=True)
    (incoming / "parts.obj").write_text(PARTS_OBJ)
    (incoming / "parts.mtl").write_text("".join(f"newmtl {name}\nKd {r} {g} {b}\n" for name, (r, g, b) in PARTS_MTL.items()))
    (incoming / "plain.obj").write_text(PLAIN_OBJ)
    (incoming / "plain.mtl").write_text("newmtl Plain\nKd 1 1 1\n")
    await ed.call("import_files", sources=[str(incoming / n) for n in ("parts.obj", "parts.mtl", "plain.obj", "plain.mtl")],
                  to_dir="assets/models")
    await ed.call("create_material", path="materials/water.material", values={"baseColorFactor": WATER})
    S["objs"] = True


async def submesh_material(ed: Editor, entity, index: int) -> dict:
    got = await ed.call("get_entity", entity=entity, components=["mesh"], properties=[f"submeshes[{index}].material"])
    return harness.find_key(got, f"submeshes[{index}].material") or {}


def close(a, b) -> bool:
    return len(a) == len(b) and all(abs(x - y) < 1e-3 for x, y in zip(a, b))


async def test_set_model_keeps_the_material_link(ed: Editor):
    await obj_models(ed)
    model = (await ed.call("create_entity", type="model", name="Water", model="assets/models/plain.obj"))["entity_id"]
    await model_info(ed, model)
    await ed.call("link_material", entity=model, submesh=0, material="materials/water.material")

    # #567: another file keeps submesh 0's link, its values with it; the others take the file's
    await ed.call("set_model", entity=model, path="assets/models/parts.obj")
    linked = await submesh_material(ed, model, 0)
    ed.check_eq(linked.get("file"), "materials/water.material", f"the link is kept: {linked!r}")
    ed.check(close(linked["baseColorFactor"], WATER), f"... with the .material's values, not the .mtl's: {linked!r}")
    for index in (1, 2):
        other = await submesh_material(ed, model, index)
        ed.check("file" not in other, f"submesh {index} was never linked: {other!r}")
    await ed.call("undo")
    linked = await submesh_material(ed, model, 0)
    ed.check_eq(linked.get("file"), "materials/water.material", "one undo")
    ed.check(close(linked["baseColorFactor"], WATER), f"{linked!r}")

    # a link whose submesh the new file does not have is gone, not reported on a later submesh 2
    await ed.call("set_model", entity=model, path="assets/models/parts.obj")
    await ed.call("link_material", entity=model, submesh=2, material="materials/water.material")
    await ed.call("set_model", entity=model, path="assets/models/plain.obj")
    await ed.call("set_model", entity=model, path="assets/models/parts.obj")
    stale = await submesh_material(ed, model, 2)
    ed.check("file" not in stale, f"the dropped link is not reported: {stale!r}")
    ed.check(not close(stale["baseColorFactor"], WATER), f"{stale!r}")

    # set_model needs the Mesh it loads into
    bare = (await ed.call("create_entity", type="empty", name="Bare"))["entity_id"]
    await ed.call("add_component", entity=bare, component="model")
    await ed.check_error("set_model", entity=bare, path="assets/models/plain.obj", contains="add_component mesh")


async def test_set_properties_says_it_unlinked(ed: Editor):
    await obj_models(ed)
    cube = (await ed.call("create_entity", type="cube", name="Tinted"))["entity_id"]
    await ed.call("link_material", entity=cube, material="materials/water.material")
    r = await ed.call("set_properties", entity=cube, values={"mesh": {"submeshes[0].material.baseColorFactor": [1, 1, 1, 1]}})
    ed.check_in("materials/water.material", r.get("next", ""), f"#568: the unlink is said: {r!r}")
    ed.check_in("override: true", r.get("next", ""), "... with the way that keeps the link")
    r = await ed.call("set_properties", entity=cube, values={"mesh": {"submeshes[0].material.baseColorFactor": [1, 0, 1, 1]}})
    ed.check("next" not in r, f"an unlinked material's edit says nothing: {r!r}")


async def test_create_entity_values_survive_the_obj_load(ed: Editor):
    await obj_models(ed)
    for name, values in (("Indexed", {"mesh": {"submeshes[0].material.shader": "library:unlit"}}),
                         ("Listed", {"mesh": {"submeshes": [{"material": {"shader": "library:unlit"}}]}})):
        model = (await ed.call("create_entity", type="model", name=name, model="assets/models/plain.obj", values=values))["entity_id"]
        await model_info(ed, model)
        await ed.call("wait", frames=5)
        material = await submesh_material(ed, model, 0)
        ed.check_in("unlit", json.dumps(material.get("shader")), f"#48 ({name}): the value passed at creation is kept: {material!r}")


async def test_obj_submeshes_name_their_materials(ed: Editor):
    await obj_models(ed)
    model = (await ed.call("create_entity", type="model", name="Parts", model="assets/models/parts.obj"))["entity_id"]
    info = await model_info(ed, model)
    names = info["meshes"][0].get("submesh_materials")
    ed.check(names and sorted(names) == sorted(PARTS_MTL), f"#569: each submesh's .mtl material: {info['meshes']!r}")
    for index, name in enumerate(names):
        material = await submesh_material(ed, model, index)
        ed.check(close(material["baseColorFactor"][:3], PARTS_MTL[name]), f"submesh {index} is {name}: {material!r}")


def toilet_fbx(name: str = "Toilet", translation: str = "0,0.9,0", rotation: str = "0,90,0", scale: str = "1.5,1.5,1.5") -> str:
    """The Dou toilet: one FBX node, 0.9 m up, a quarter turn about y and 1.5 times, drawing a 2 m cube
    (the AK-47 of #992's last comment: its node -90 degrees about x and 100 times)"""
    return (
        "; FBX 7.4.0 project file\n"
        "FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
        "GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
        '\t\tP: "UpAxis", "int", "Integer", "",1\n\t\tP: "UpAxisSign", "int", "Integer", "",1\n'
        '\t\tP: "FrontAxis", "int", "Integer", "",2\n\t\tP: "FrontAxisSign", "int", "Integer", "",1\n'
        '\t\tP: "CoordAxis", "int", "Integer", "",0\n\t\tP: "CoordAxisSign", "int", "Integer", "",1\n'
        '\t\tP: "UnitScaleFactor", "double", "Number", "",100\n\t}\n}\n'
        'Documents:  {\n\tCount: 1\n\tDocument: 1000, "", "Scene" {\n\t\tRootNode: 0\n\t}\n}\n'
        "Objects:  {\n"
        '\tGeometry: 100, "Geometry::Cube", "Mesh" {\n'
        "\t\tVertices: *24 {\n\t\t\ta: -1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1\n\t\t}\n"
        "\t\tPolygonVertexIndex: *24 {\n\t\t\ta: 0,3,2,-2,4,5,6,-8,0,1,5,-5,3,7,6,-3,0,4,7,-4,1,2,6,-6\n\t\t}\n"
        "\t\tGeometryVersion: 124\n\t}\n"
        f'\tModel: 200, "Model::{name}", "Mesh" {{\n\t\tVersion: 232\n\t\tProperties70:  {{\n'
        f'\t\t\tP: "Lcl Translation", "Lcl Translation", "", "A",{translation}\n'
        f'\t\t\tP: "Lcl Rotation", "Lcl Rotation", "", "A",{rotation}\n'
        f'\t\t\tP: "Lcl Scaling", "Lcl Scaling", "", "A",{scale}\n\t\t}}\n\t}}\n'
        "}\nConnections:  {\n"
        '\tC: "OO",200,0\n\tC: "OO",100,200\n'
        "}\n")


def arcade_fbx(note: str) -> str:
    """the arcade port's ArcadeScene.fbx in small: Arcades (x 2.99) and Plane, each drawing a 2 m cube"""
    head, _, rest = toilet_fbx("Arcades", "2.99241874,8.39878,11.51492", "0,0,0", "1,1,1").partition("}\nConnections:")
    plane = ('\tModel: 201, "Model::Plane", "Mesh" {\n\t\tVersion: 232\n\t\tProperties70:  {\n'
             '\t\t\tP: "Lcl Translation", "Lcl Translation", "", "A",0,7.7743487,0\n\t\t}\n\t}\n')
    text = head + plane + "}\nConnections:" + rest.replace("}\n", '\tC: "OO",201,0\n\tC: "OO",100,201\n}\n', 1)
    return text.replace("; FBX 7.4.0 project file\n", "; FBX 7.4.0 project file\n; " + note + "\n", 1)


async def test_reimport_keeps_a_placed_part(ed: Editor):
    """The arcade port: Menu.scene placed the part Arcades of ArcadeScene.fbx at x 4.8 (the file says 2.99) and was
    saved; reimport_models put it back at 2.99 in the open scene, marked it unsaved, and the export shipped 2.99."""
    models = ed.project / "assets" / "models"
    models.mkdir(parents=True, exist_ok=True)   # (run alone, without test_setup)
    (models / "arcade.fbx").write_text(arcade_fbx("first"))
    await ed.call("sync_files", paths=["assets/models/arcade.fbx"])
    sid = (await ed.call("create_scene", name="Arcade", type="3D", path="scenes/Arcade"))["scene"]["id"]
    model = (await ed.call("create_entity", scene=sid, type="model", name="ArcadeScene", model="assets/models/arcade.fbx",
                           values={"model": {"preserveHierarchy": False}}))["entity_id"]
    await model_info(ed, model, scene=sid)
    children = (await ed.call("get_entity", scene=sid, entity=model, detail="summary"))["children"]
    part = next((c["id"] for c in children if c["name"] == "Arcades"), None)
    ed.check(part is not None, f"the part Arcades: {children!r}")

    async def part_position():
        got = await ed.call("get_entity", scene=sid, entity=part, components=["transform"])
        return harness.find_key(got, "position")

    file_position = await part_position()
    ed.check(abs(file_position[0] - 2.9924) < 1e-3, f"the file's x: {file_position!r}")
    await ed.call("set_transform", scene=sid, entity=part, position=[4.8, file_position[1], file_position[2]])
    await ed.call("save_scene", scene=sid)

    async def modified():
        scenes = harness.find_key(await ed.call("list_scenes"), "scenes")
        return bool(next(s for s in scenes if s["name"] == "Arcade")["modified"])

    ed.check(not await modified(), "saved")

    # The cook can finish before the open scene gets its reload. It is the only
    # edit after the save and has its own undo step, even when the scene stays saved.
    async def last_step():
        history = await ed.call("get_undo_history", scene=sid, scope="scene", limit=1, include_redo=False)
        return history["entries"][0]["id"]

    before = await last_step()
    (models / "arcade.fbx").write_text(arcade_fbx("second: the same nodes"))
    job = await ed.call("reimport_models", paths=["assets/models/arcade.fbx"], platforms=["desktop", "mobile"], wait=False)
    cooked = await job_reply(ed, job["job_id"])
    ed.check_eq(cooked.structured["status"], "succeeded", cooked.text)

    async def reimported():
        return await last_step() != before

    await wait_until(ed, "the scene to reload ArcadeScene", reimported)
    await model_info(ed, model, scene=sid)
    position = await part_position()
    ed.check(abs(position[0] - 4.8) < 1e-3, f"the x the scene set stays after the reimport: {position!r}")
    ed.check(not await modified(), "nothing the scene stores changed: it stays saved")
    await ed.call("close_scene", scene=sid, unsaved="discard")


async def test_model_removed_parts(ed: Editor):
    """#1061: a model's Removed Parts (model.removedParts) leave a part out of one instance: no GameObject, the file
    unchanged, kept through a save and reopen; get_model_info lists them, a path the file lacks is kept and said,
    [] brings the part back; delete_entities on a part names the route; a prefab instance refuses with the way on."""
    models = ed.project / "assets" / "models"
    models.mkdir(parents=True, exist_ok=True)   # (run alone, without test_setup)
    (models / "parts.fbx").write_text(arcade_fbx("parts"))
    await ed.call("sync_files", paths=["assets/models/parts.fbx"])
    sid = (await ed.call("create_scene", name="Parts", type="3D", path="scenes/RemovedParts"))["scene"]["id"]
    model = (await ed.call("create_entity", scene=sid, type="model", name="Arcade", model="assets/models/parts.fbx",
                           values={"model": {"preserveHierarchy": False}}))["entity_id"]
    await model_info(ed, model, scene=sid)

    async def part_names():
        children = (await ed.call("get_entity", scene=sid, entity=model, detail="summary"))["children"]
        return {c["name"]: c["id"] for c in children}

    parts = await part_names()
    ed.check("Plane" in parts and "Arcades" in parts, f"both parts: {parts!r}")
    info = await model_info(ed, model, scene=sid)
    plane = next(n for n in info["mesh_nodes"] if n["name"] == "Plane")
    path = plane["path"]
    ed.check(path.endswith("Plane"), f"mesh_nodes[].path names the node: {plane!r}")

    # Delete on a part leaves it out of its model, one undo step
    got = await ed.call("delete_entities", scene=sid, entities=[parts["Plane"]])
    ed.check_eq([p["path"] for p in got.get("removed_parts", [])], [path], f"{got!r}")
    ed.check_eq(got.get("deleted"), [], "nothing else was deleted")
    ed.check_in("removedParts", got.get("next", ""), "the next names the way back")
    ed.check("Plane" not in await part_names(), "the part has no GameObject")
    await ed.call("undo")
    ed.check("Plane" in await part_names(), "one undo brings it back")
    ed.check("removed_parts" not in await model_info(ed, model, scene=sid), "and empties the list")

    await ed.call("set_properties", scene=sid, entity=model, values={"model": {"removedParts": [path]}})
    ed.check("Plane" not in await part_names(), "the part has no GameObject")
    info = await model_info(ed, model, scene=sid)
    ed.check_eq(info.get("removed_parts"), [{"path": path, "in_file": True}], f"{info!r}")
    ed.check(next(n for n in info["mesh_nodes"] if n["name"] == "Plane").get("removed") is True, f"{info['mesh_nodes']!r}")

    await ed.call("save_scene", scene=sid)
    await ed.call("close_scene", scene=sid, unsaved="discard")
    sid = (await ed.call("open_scene", scene="scenes/RemovedParts.scene"))["scene"]["id"]
    await model_info(ed, model, scene=sid)
    ed.check("Plane" not in await part_names(), "still out after a reopen")
    ed.check("Arcades" in await part_names(), "the other part is there")

    got = await ed.call("set_properties", scene=sid, entity=model, values={"model": {"removedParts": [path, "Nope"]}})
    ed.check(any("\"Nope\"" in w for w in got.get("warnings", [])), f"a path the file lacks is said: {got!r}")
    info = await model_info(ed, model, scene=sid)
    ed.check_eq(info.get("removed_parts"), [{"path": path, "in_file": True}, {"path": "Nope", "in_file": False}], "and kept")

    await ed.call("set_properties", scene=sid, entity=model, values={"model": {"removedParts": []}})
    ed.check("Plane" in await part_names(), "[] brings the part back")
    await ed.call("undo")
    ed.check("Plane" not in await part_names(), "one undo")

    await ed.call("create_prefab", scene=sid, entity=model, path="prefabs/PartsArcade.prefab")
    msg = await ed.check_error("set_properties", scene=sid, entity=model, values={"model": {"removedParts": []}},
                               contains="prefab_mode")
    ed.check_in("instance of the prefab", msg)
    await ed.call("close_scene", scene=sid, unsaved="discard")


async def hierarchy(ed: Editor, entity) -> list:
    """the GameObjects under a model: depth, name and world position, depth first"""
    out = []

    async def visit(node, depth):
        got = await ed.call("get_entity", entity=node, detail="summary")
        for child in got.get("children", []):
            info = await ed.call("get_entity", entity=child["id"], detail="summary")
            out.append((depth, info["name"], [round(v, 3) for v in info["world"]["position"]]))
            await visit(child["id"], depth + 1)

    await visit(entity, 0)
    return out


async def test_collapse_single_root(ed: Editor):
    """#992: the reporter's flow. With Collapse Single Root off the toilet stands 0.9 m above its
    Transform (RootNode/Toilet); a model placed at a Unity scene's transform must stand at it."""
    models = ed.project / "assets" / "models"
    (models / "toilet.fbx").write_text(toilet_fbx())
    await ed.call("sync_files", paths=["assets/models/toilet.fbx"])
    await ed.call("set_model_import_settings", paths=["assets/models/toilet.fbx"], settings={"collapse_single_root": False}, timeout=600)
    report = (await ed.call("inspect_models", paths=["assets/models/toilet.fbx"]))["models"][0]
    ed.check_eq(report["settings"]["resolved"]["collapse_single_root"], False, f"{report['settings']!r}")

    def near(got, want, what):
        ed.check(all(abs(g - w) < 0.01 for g, w in zip(got, want)), f"{what}: {got} (want {want})")

    async def centre(entity):
        await model_info(ed, entity)
        return (await ed.call("get_entity", entity=entity, detail="summary"))["bounds"]["world"]["center"]

    toilet = (await ed.call("create_entity", type="model", name="Toilet", model="assets/models/toilet.fbx",
                            position=[2, 0, 3]))["entity_id"]
    near(await centre(toilet), [2, 0.9, 3], "uncollapsed, the node's own 0.9 m adds to the Transform")
    before = await hierarchy(ed, toilet)
    ed.check(any(name == "RootNode" for _, name, _ in before), f"RootNode/Toilet: {before!r}")

    # a clip extracted before the change addresses the old paths
    clip = ed.project / "assets" / "toilet_lid.anim"
    clip.write_text(json.dumps({"format": "jasperengine.anim", "version": 1, "frame_rate": 30,
                                "tracks": [{"path": "RootNode/Toilet", "channel": "position", "keys": [[0, [0, 0.9, 0]], [1, [0, 1.2, 0]]]}]}))
    await ed.call("sync_files", paths=["assets/toilet_lid.anim"])

    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    r = await ed.call("set_model_import_settings", paths=["assets/models/toilet.fbx"], settings={"collapse_single_root": True}, timeout=600)
    relayout = (r.get("relayout") or [{}])[0]
    ed.check_eq(relayout.get("collapsed"), True, f"the result says what moved: {r!r}")
    ed.check_eq(relayout.get("root"), "Toilet", f"{relayout!r}")
    ed.check({"old": "RootNode/Toilet", "new": ""} in relayout.get("paths", []), f"the old path and the new: {relayout!r}")
    ed.check(any(i.get("entity") == "Toilet" for i in relayout.get("open_instances", [])), f"the placed model is listed: {relayout!r}")
    ed.check(any(u.get("file", "").endswith("toilet_lid.anim") and u.get("new") == "" for u in relayout.get("unresolved", [])),
             f"the clip's path is listed with its new one: {relayout!r}")
    ed.check("relayout" in json.dumps(r.get("next", "")), f"next points at it: {r!r}")

    async def said():
        return (await ed.call("read_console", since=cursor, contains="Collapse Single Root is on", limit=50))["entries"]

    await wait_until(ed, "the Console to say it too (once the scene's model reloads)", said)

    async def collapsed():
        info = await model_info(ed, toilet)
        c = (await ed.call("get_entity", entity=toilet, detail="summary"))["bounds"]["world"]["center"]
        return c if abs(c[1]) < 0.01 else None

    near(await wait_until(ed, "the placed model to reload collapsed", collapsed), [2, 0, 3], "collapsed: it stands at its Transform")
    # the one rule (F51): its position was the scene's and stays; its rotation and scale were at their
    # defaults and take the node's quarter turn and 1.5 (Unity: an instance stores only its overrides)
    fields = next((i.get("fields") for i in relayout.get("open_instances", []) if i.get("entity") == "Toilet"), None)
    ed.check_eq(fields, {"position": "kept (the scene's)", "rotation": "taken from the node", "scale": "taken from the node"},
                f"per instance: {relayout!r}")
    placed = await ed.call("get_entity", entity=toilet, detail="summary")
    near(placed["world"]["scale"], [1.5, 1.5, 1.5], "the node's scale is the model's now")
    near((await ed.call("get_entity", entity=toilet, detail="summary"))["bounds"]["world"]["size"], [3, 3, 3], "with the node's 1.5")
    after = await hierarchy(ed, toilet)
    ed.check(not any(name == "RootNode" for _, name, _ in after), f"no RootNode: {after!r}")
    created = (await ed.call("create_entity", type="model", name="Placed", model="assets/models/toilet.fbx", position=[-4, 0, 1]))["entity_id"]
    near(await centre(created), [-4, 0, 1], "a model created at a Unity transform stands at it")
    origin = (await ed.call("create_entity", type="model", name="AtOrigin", model="assets/models/toilet.fbx",
                            position=[0, 0, 0]))["entity_id"]
    near(await centre(origin), [0, 0, 0], "the origin given is kept too, not the node's 0.9 m")
    await ed.call("delete_entities", entities=[created, origin])

    # one undo: the full hierarchy, where it was
    undone = await ed.call("undo", scope="project")
    meta = (models / "toilet.fbx.meta").read_text()
    ed.check("collapseSingleRoot: false" in meta, f"the undo writes the sidecar back: {undone!r}\n{meta}")
    await ed.call("reimport_models", paths=["assets/models/toilet.fbx"], timeout=600)
    async def reimported():
        for glb in (ed.project / ".jasperengine" / "imported").rglob("toilet.fbx.glb"):
            data = glb.read_bytes()
            doc = json.loads(data[20:20 + int.from_bytes(data[12:16], "little")])
            return any(n.get("name") == "RootNode" for n in doc.get("nodes", []))
        return False

    await wait_until(ed, "the import to have its RootNode again", reimported)

    async def restored():
        c = await centre(toilet)
        return c if abs(c[1] - 0.9) < 0.01 else None

    try:
        back = await wait_until(ed, "the undo to reload the full hierarchy", restored)
    except harness.TestFailure:
        console = await ed.call("read_console", contains="toilet", limit=30)
        ed.fail(f"not reloaded: {await hierarchy(ed, toilet)!r}\n{[e['message'] for e in console['entries']]!r}")
    near(back, [2, 0.9, 3], "undo puts it back")
    near((await ed.call("get_entity", entity=toilet, detail="summary"))["world"]["scale"], [1, 1, 1], "the taken scale is given back")
    ed.check_eq(await hierarchy(ed, toilet), before, "the same GameObjects with the same values")

    await ed.check_error("set_model_import_settings", paths=["assets/models/box.gltf"], settings={"collapse_single_root": True},
                         contains="FBX")

    # #992's AK-47: its one node is the unit conversion (-90 degrees about x, 100 times). A copy placed
    # with nothing set takes it and keeps its size; one the scene scaled 2 times keeps its 2, and says so
    (models / "ak47.fbx").write_text(toilet_fbx("AK47", "0,0,0", "-90,0,0", "100,100,100"))
    await ed.call("sync_files", paths=["assets/models/ak47.fbx"])
    await ed.call("set_model_import_settings", paths=["assets/models/ak47.fbx"], settings={"collapse_single_root": False}, timeout=600)
    ak = (await ed.call("create_entity", type="model", name="AK", model="assets/models/ak47.fbx"))["entity_id"]
    scaled = (await ed.call("create_entity", type="model", name="AK2", model="assets/models/ak47.fbx", position=[10, 0, 0],
                            scale=[2, 2, 2]))["entity_id"]
    await model_info(ed, ak)
    await model_info(ed, scaled)
    before_box = (await ed.call("get_entity", entity=ak, detail="summary"))["bounds"]["world"]
    near(before_box["size"], [200, 200, 200], "the AK at its real size before")
    cursor = (await ed.call("read_console", limit=1))["next_cursor"]
    await ed.call("set_model_import_settings", paths=["assets/models/ak47.fbx"], settings={"collapse_single_root": True}, timeout=600)

    async def ak_collapsed():
        info = await ed.call("get_entity", entity=ak, detail="summary")
        return info if not any(c["name"] == "RootNode" for c in info["children"]) and abs(info["world"]["scale"][0] - 100) < 0.01 else None

    after = await wait_until(ed, "the AK to reload collapsed", ak_collapsed)
    near(after["bounds"]["world"]["size"], before_box["size"], "the same size after: the node's x100 is the model's")
    near(after["bounds"]["world"]["center"], before_box["center"], "and the same place")
    two = await ed.call("get_entity", entity=scaled, detail="summary")
    near(two["world"]["scale"], [2, 2, 2], "a scale the scene set stays")

    async def said_not_taken():
        entries = (await ed.call("read_console", since=cursor, contains="AK2", limit=50))["entries"]
        return [e["message"] for e in entries if "not taken" in e["message"]]

    lines = await wait_until(ed, "the Console to say the AK2 kept its scale", said_not_taken)
    ed.check("scale (100, 100, 100) not taken" in lines[0], f"{lines!r}")

