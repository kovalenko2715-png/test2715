"""Authored scene state survives model undo and Play copies.

ProjectSaveTest.cpp owns atomic file replacement, newline conversion and child-cycle command logic.
These cases keep writer policy, command integration and actual Play-copy persistence.

The build list is Unity's Build Settings (S98 REQ-28, D6): project.yaml `scenes:` lists the
scenes in the build, and opening a scene file leaves it alone (test_open_unlisted_scene_stays_out):
- open_scene on a file project.yaml does not list opens it out of the build, and neither the open
  nor a save of it writes project.yaml; edit_build_scenes list names it as open, not in the build;
  get_build_info leaves it out; the workspace reopens it with the project, still out of the build;
- edit_build_scenes add puts it in; a listed scene that takes an unlisted one as a child scene
  brings it into the build; closing an unlisted scene takes it out of the editor;
- create_scene makes a scene out of the build unless in_build is true, and its result says how to put
  it in (#575, owner decision 2026-12-08; test_build_list_is_not_the_project); build_project with no
  scene in the build names edit_build_scenes add (test_open_unlisted_scene_stays_out);
- edit_build_scenes remove takes a scene out of the build only: an open one stays open with its
  unsaved changes, a closed one leaves the editor and open_scene brings it back.

create_scene overwrite replaces a scene file keeping its GUID and scene id, one project undo step
(test_create_scene_overwrite_keeps_identity); save_scene all migrated writes the scenes and prefabs
read in an older format, which a migration does not mark modified (test_save_all_migrated).
"""

import re
import shutil

import yaml

from harness import Editor, REPO

EDITOR = {"create": True}
CI = True


# -- helpers --------------------------------------------------------------------


def shader_keys_block(text: str) -> str:
    match = re.search(r"^shaderKeys:\n(?:[ ]+.*\n|-.*\n)*", text, re.M)
    return match.group(0) if match else ""


def without_shader_keys(text: str) -> str:
    block = shader_keys_block(text)
    return text.replace(block, "") if block else text


def parent_id(got: dict):
    parent = got.get("parent")
    if isinstance(parent, dict):
        return parent.get("id")
    return parent


async def scene_ids(ed: Editor) -> dict:
    return {s["name"]: s for s in (await ed.call("list_scenes"))["scenes"]}


async def children_of(ed: Editor, scene_id) -> list:
    listed = {s["id"]: s for s in (await ed.call("list_scenes"))["scenes"]}
    return [c["id"] for c in listed[scene_id].get("child_scenes") or []]




# -- model load undo -----------------------------------------------------------------------


async def test_model_load_undo_keeps_parent(ed: Editor):
    scene = (await ed.call("create_scene", name="Models", type="3D", path="scenes/Models"))["scene"]["id"]
    models = ed.project / "assets" / "models"
    models.mkdir(parents=True, exist_ok=True)
    (models / "tri.obj").write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")
    (models / "quad.obj").write_text("v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1 2 3\nf 1 3 4\n")

    holder = (await ed.call("create_entity", scene=scene, type="empty", name="Holder", position=[3, 0, 0]))["entity_id"]
    model = (await ed.call("create_entity", scene=scene, type="model", name="Tri", parent=holder,
                           model="assets/models/tri.obj", position=[0, 1, 0]))["entity_id"]
    got = await ed.call("get_entity", scene=scene, entity=model, components=["transform"], properties=["position"])
    ed.check_eq(parent_id(got), holder, f"created under Holder: {got.get('parent')}")

    await ed.call("set_model", scene=scene, entity=model, path="assets/models/quad.obj")
    await ed.call("undo", scene=scene)
    got = await ed.call("get_entity", scene=scene, entity=model, components=["model", "transform"],
                        properties=["filename", "position"])
    ed.check_eq(got["components"]["model"]["filename"], "assets/models/tri.obj", "the old model is back")
    ed.check_eq(parent_id(got), holder, f"undo detached the model from its parent: {got.get('parent')}")
    position = got["components"]["transform"]["position"]
    ed.check(all(abs(x - y) < 1e-3 for x, y in zip(position, [0, 1, 0])), f"authored local position kept: {position}")




async def test_save_keeps_crlf_of_existing_files(ed: Editor):
    """The scene/project writers opt into existing Windows line endings."""
    sid = (await ed.call("create_scene", name="Endings", type="3D", path="scenes/Endings"))["scene"]["id"]
    scene_file = ed.project / "scenes/Endings.scene"
    await ed.call("save_scene", scene=sid)
    project_file = ed.project / "project.yaml"
    for path in (scene_file, project_file):
        path.write_bytes(path.read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"))
    await ed.call("create_entity", scene=sid, type="box", name="SavedAfterCrlf")
    await ed.call("save_scene", scene=sid)
    ed.check_in("SavedAfterCrlf", [node["name"] for node in
                                  (await ed.call("get_scene_tree", scene=sid, format="json"))["nodes"]])
    for path in (scene_file, project_file):
        data = path.read_bytes()
        ed.check(data.count(b"\n") == data.count(b"\r\n") > 0,
                 f"{path.name}: every persisted line retains CRLF")


# -- Stop and the scenes that ran as Play copies -------------------------------------------


async def test_stop_keeps_child_scene_file():
    """Stop preserves authored child state; legacy on-disk cycles remain safe to play."""
    first = Editor(create=True, keep=True, label="save-stop-setup")
    second = None
    third = None
    try:
        async with first as ed:
            main = (await ed.call("create_scene", name="Main", type="3D", path="scenes/Main", in_build=True))["scene"]["id"]
            await ed.call("create_entity", scene=main, type="camera", name="Main Camera", position=[0, 2, 8])
            await ed.call("set_main_camera", scene=main, entity="Main Camera")
            await ed.call("create_entity", scene=main, type="cube", name="Floor", scale=[4, 0.2, 4])
            hud = (await ed.call("create_scene", name="Hud", type="3D", path="scenes/Hud", in_build=True))["scene"]["id"]
            await ed.call("create_entity", scene=hud, type="camera", name="Hud Camera", position=[0, 0, 8])
            await ed.call("set_main_camera", scene=hud, entity="Hud Camera")
            await ed.call("create_entity", scene=hud, type="cube", name="Box", position=[1, 2, 3])
            await ed.call("set_child_scene", scene=main, child=hud, start_active=False)
            await ed.call("set_child_scene", scene=main, child=hud, start_active=True)
            await ed.call("undo", scene=main)
            listed = {s["id"]: s for s in (await ed.call("list_scenes"))["scenes"]}
            ed.check_eq(listed[main]["child_scenes"][0]["start_active"], False)
            await ed.call("redo", scene=main)
            await ed.check_error("set_child_scene", scene=hud, child=main, contains="cycle")
            ed.check_eq(await children_of(ed, hud), [], "a refused cycle leaves the graph unchanged")
            await ed.call("save_scene", all=True)
            project = ed.project

        # Without its saved keys, the Play copy finds keys its file lacks: Stop once wrote them into
        # it, and now writes no scene file (S98 REQ-27; the keys go to ShaderWarmup.json)
        hud_file = project / "scenes" / "Hud.scene"
        authored = without_shader_keys(hud_file.read_text())
        hud_file.write_text(authored)
        authored_bytes = hud_file.read_bytes()

        second = Editor(project=project, keep=True, label="save-stop-play")
        async with second as ed:
            hud_file = ed.project / "scenes" / "Hud.scene"
            await ed.call_raw("open_scene", {"scene": "scenes/Main.scene"})
            await ed.call("select_scene", scene="Main")
            started = await ed.call("play", action="start", scene="Main")
            ed.check_eq(started["state"], "playing", f"play start: {started}")
            await ed.call("set_runtime_property", scene="Hud", entity="Box", component="transform",
                          values={"position": [50, 60, 70]})
            await ed.call("wait", frames=2)
            stopped = await ed.call("play", action="stop")
            ed.check_eq(stopped["state"], "stopped", "stop")

            # what Stop queues runs on the editor's main thread after the call returns
            for _ in range(5):
                await ed.call("editor_status")
            ed.check(hud_file.read_bytes() == authored_bytes, "Stop left Hud.scene as it was, shader keys included")

            opened = await ed.call("open_scene", scene="scenes/Hud.scene")
            box = await ed.call("get_entity", scene=opened["scene"]["id"], entity="Box",
                                components=["transform"], properties=["position"])
            position = box["components"]["transform"]["position"]
            ed.check(all(abs(x - y) < 1e-3 for x, y in zip(position, [1, 2, 3])),
                     f"Hud.scene holds the played position: {position}")

            # a cycle on disk, as a hand edit or an older editor could leave it
            main_id = (await scene_ids(ed))["Main"]["id"]
            cyclic = yaml.safe_load(hud_file.read_text())
            cyclic["childScenes"] = [{"id": main_id, "startActive": True}]
            hud_file.write_text(yaml.safe_dump(cyclic, sort_keys=False))
            cycle_project = ed.project

        third = Editor(project=cycle_project, keep=True, label="save-stop-cycle")
        async with third as ed:
            await ed.call_raw("open_scene", {"scene": "scenes/Main.scene"})
            await ed.call("select_scene", scene="Main")
            started = await ed.call("play", action="start", scene="Main")
            ed.check_eq(started["state"], "playing", f"a child scene cycle on disk keeps Play working: {started}")
            stopped = await ed.call("play", action="stop")
            ed.check_eq(stopped["state"], "stopped", "stop")
            await ed.check_alive()
    finally:
        for editor in (first, second, third):
            if editor and editor.scratch:
                shutil.rmtree(editor.scratch.root, ignore_errors=True)


# -- the build list (S98 REQ-28) ---------------------------------------------------


def build_list_names(listed: dict) -> list:
    return [s["name"] for s in listed["scenes_in_build"]]


def open_list_names(listed: dict) -> list:
    return [s["name"] for s in listed.get("open_not_in_build", [])]


async def test_open_unlisted_scene_stays_out():
    """AC28: open_scene an unlisted file and save it: project.yaml is unchanged, edit_build_scenes
    list shows it as not in the build, add puts it in."""
    first = Editor(create=True, keep=True, label="build-scenes-open")
    second = None
    try:
        async with first as ed:
            # two scene files project.yaml does not list (create_scene's default, #575)
            for name in ("Extra", "Other"):
                made = (await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}"))["scene"]["id"]
                await ed.call("create_entity", scene=made, type="cube", name=f"{name}Box")
                await ed.call("save_scene", scene=made)
            ed.check("Extra.scene" not in (ed.project / "project.yaml").read_text(), "project.yaml does not list them")
            # nothing in the build: the refusal names the fix and the open scenes it could take
            refused = await ed.check_error("build_project", contains="edit_build_scenes add")
            ed.check("Extra" in refused and "Other" in refused, f"it names the open scenes out of the build: {refused}")
            main = (await ed.call("create_scene", name="Main", type="3D", path="scenes/Main", in_build=True))["scene"]["id"]
            await ed.call("create_entity", scene=main, type="cube", name="Floor")
            await ed.call("save_scene", all=True)
            project_file = ed.project / "project.yaml"
            listed_bytes = project_file.read_bytes()
            ed.check("Extra.scene" not in listed_bytes.decode(), f"Extra is off the list: {listed_bytes.decode()}")

            opened = await ed.call("open_scene", scene="scenes/Extra.scene")
            extra = opened["scene"]["id"]
            ed.check(project_file.read_bytes() == listed_bytes, "opening an unlisted scene does not write project.yaml")
            await ed.call("create_entity", scene=extra, type="sphere", name="Added")
            await ed.call("save_scene", scene=extra)
            ed.check("Added" in (ed.project / "scenes" / "Extra.scene").read_text(), "the scene file saved")
            ed.check(project_file.read_bytes() == listed_bytes, "saving it does not write project.yaml either")

            listed = await ed.call("edit_build_scenes")
            ed.check("Extra" not in build_list_names(listed), f"not in the build: {listed}")
            # remove left both open, out of the build (#602)
            ed.check_eq(open_list_names(listed), ["Extra", "Other"], f"listed as open, not in the build: {listed}")
            ed.check("not in the build" in (await ed.call_raw("edit_build_scenes", {})).text, "the text says so")
            info = await ed.call("get_build_info")
            ed.check("Extra" not in [s["name"] for s in info["scenes"]], f"no build has it: {info['scenes']}")
            await ed.check_error("edit_build_scenes", action="set_start", scene=extra, contains="edit_build_scenes add")

            # closing an unlisted scene takes it out of the editor, project.yaml untouched
            other = (await ed.call("open_scene", scene="scenes/Other.scene"))["scene"]["id"]
            await ed.call("close_scene", scene=other)
            ids = [s["id"] for s in (await ed.call("list_scenes"))["scenes"]]
            ed.check(other not in ids, f"the closed unlisted scene left the editor: {ids}")
            ed.check(project_file.read_bytes() == listed_bytes, "closing it did not write project.yaml")
            await ed.call("select_scene", scene=extra)
            project = ed.project

        # the workspace reopens it, still out of the build
        second = Editor(project=project, keep=True, label="build-scenes-reopen")
        async with second as ed:
            project_file = ed.project / "project.yaml"
            listed_bytes = project_file.read_bytes()
            scenes = {s["name"]: s for s in (await ed.call("list_scenes"))["scenes"]}
            ed.check("Extra" in scenes and scenes["Extra"].get("opened"), f"the workspace reopened Extra: {scenes}")
            ed.check_eq(open_list_names(await ed.call("edit_build_scenes")), ["Extra"], "still out of the build")
            ed.check(project_file.read_bytes() == listed_bytes, "reopening the project did not list it")

            # a listed scene using an unlisted one as a child scene brings it into the build
            child = (await ed.call("open_scene", scene="scenes/Other.scene"))["scene"]["id"]
            await ed.call("set_child_scene", scene="Main", child=child)
            listed = await ed.call("edit_build_scenes")
            ed.check("Other" in build_list_names(listed), f"a listed scene's child scene is in the build: {listed}")
            ed.check("Other.scene" in project_file.read_text(), "project.yaml lists it")

            # add puts the opened one in
            added = await ed.call("edit_build_scenes", action="add", scene="Extra")
            ed.check("Extra" in build_list_names(added), f"add puts it in: {added}")
            ed.check_eq(open_list_names(added), [], "nothing is left out")
            ed.check("scenes/Extra.scene" in project_file.read_text(), "project.yaml lists it")

            # create_scene leaves the new scene out of the build (#575), in_build: true puts it in
            await ed.call("create_scene", name="Fresh", type="3D", path="scenes/Fresh")
            ed.check("scenes/Fresh.scene" not in project_file.read_text(), "create_scene does not list the new scene")
            ed.check("Fresh" in open_list_names(await ed.call("edit_build_scenes")), "it is open, out of the build")
            await ed.call("create_scene", name="Shipped", type="3D", path="scenes/Shipped", in_build=True)
            ed.check("scenes/Shipped.scene" in project_file.read_text(), "in_build: true lists it")
    finally:
        for editor in (first, second):
            if editor and editor.scratch:
                shutil.rmtree(editor.scratch.root, ignore_errors=True)


def unsaved_scene_warnings(job: dict) -> list:
    return [w.get("message", "") for w in job.get("result", {}).get("warnings", [])
            if isinstance(w, dict) and w.get("code") == "W-SCENE-UNSAVED"]


async def source_build(ed: Editor, name: str) -> dict:
    out = ed.scratch.root / name
    job = await ed.call("build_project", mode="source", output_dir=str(out), platform="linux", backends=["opengl"],
                        overwrite=True, timeout_seconds=900)
    ed.check_eq(job["status"], "succeeded", f"{str(job)[:1500]}")
    job["out"] = out
    return job


async def test_untouched_untitled_scene_stays_off_disk():
    """#970, the reporter's sequence: with a saved scene in the build, save_project leaves a new
    project's untouched untitled "New Scene" unsaved and out of the build, as save_scene all leaves
    it: no "New Scene.scene" is written, the build list and a build hold only Boot, and no
    unsaved-scene warning names it (red before: save_project wrote <root>/New Scene.scene and listed
    it in the build); its next says how to keep one. An untitled scene with changes is still saved,
    and the result names its file and that it joined the build. Discarding the untouched one and
    reopening the project leaves no file either."""
    first = Editor(create=True, keep=True, label="untitled-off-disk")
    second = None
    try:
        async with first as ed:
            project = ed.project
            untitled = [s for s in (await scene_ids(ed)).values() if not s.get("path")]
            ed.check_eq([s["name"] for s in untitled], ["New Scene"], "the new project opens with one untitled scene")
            pristine = untitled[0]["id"]

            boot = (await ed.call("create_scene", name="Boot", type="3D", path="scenes/Boot", in_build=True,
                                  unsaved="discard"))["scene"]["id"]
            await ed.call("edit_build_scenes", action="set_start", scene="Boot")
            all_saved = await ed.call_raw("save_scene", {"all": True})
            ed.check("skipped 1 untitled" in all_saved.text, f"save_scene all skips it: {all_saved.text}")

            saved_raw = await ed.call_raw("save_project", {})
            ed.check(not saved_raw.is_error, saved_raw.text)
            saved = saved_raw.structured
            ed.check_eq(build_list_names(saved), ["Boot"], "the build keeps only Boot")
            ed.check_eq(list(project.rglob("New Scene*.scene")), [], "no New Scene file is written")
            ed.check("New Scene" not in (project / "project.yaml").read_text(), "project.yaml does not name it")
            ed.check_eq([s["name"] for s in saved["saved"].get("skipped", [])], ["New Scene"], f"save_project skips it too: {saved['saved']}")
            ed.check("Skipped 1 untitled" in saved_raw.text, f"in save_scene all's words: {saved_raw.text}")
            ed.check("save_scene {scene, path}" in saved.get("next", ""), f"next says how to keep one: {saved.get('next')}")

            # a build ships Boot only, and names no unsaved scene
            job = await source_build(ed, "untitled-skipped-build")
            ed.check_eq(unsaved_scene_warnings(job), [], "no unsaved-scene warning for the untouched scene")
            cooked = sorted(f.name for f in (job["out"] / "project" / "content" / "scenes").glob("*.jscn"))
            ed.check_eq(cooked, [f"{boot}.jscn"], f"the build holds Boot only: {cooked}")

            # an untitled scene with changes is still saved, and the result says where and that it is in the build
            sketch = (await ed.call("create_scene", name="Sketch", type="3D", in_build=True))["scene"]["id"]
            await ed.call("create_entity", scene=sketch, type="cube", name="SketchBox")
            saved_raw = await ed.call_raw("save_project", {"untitled_scene_dir": "scenes"})
            ed.check(not saved_raw.is_error, saved_raw.text)
            saved = saved_raw.structured
            written = [s for s in saved["saved"]["scenes"] if s.get("untitled")]
            ed.check_eq([(s["name"], s["path"], s["in_build"]) for s in written], [("Sketch", "scenes/Sketch.scene", True)],
                        f"the untitled scene with changes is saved: {saved['saved']}")
            ed.check('Untitled scene "Sketch" written to scenes/Sketch.scene and added to the build' in saved_raw.text,
                     f"the text names the file and the build: {saved_raw.text}")
            ed.check("SketchBox" in (project / "scenes" / "Sketch.scene").read_text(), "its file holds the change")
            ed.check_eq(build_list_names(saved), ["Boot", "Sketch"], "it joined the build")
            ed.check_eq([s["name"] for s in saved["saved"]["skipped"]], ["New Scene"], "the untouched one is still skipped")

            # discarding the untouched one writes nothing, nor does a later save
            await ed.call("close_scene", scene=pristine, unsaved="discard")
            ed.check(pristine not in [s["id"] for s in (await scene_ids(ed)).values()], "it left the editor")
            saved = await ed.call("save_project")
            ed.check_eq(saved["saved"]["skipped"], [], "nothing untitled is left")
            ed.check_eq(list(project.rglob("New Scene*.scene")), [], "no New Scene file after the discard")

        # the editor exits and the project opens again: the same build, still no file
        second = Editor(project=project, keep=True, label="untitled-off-disk-reopen")
        async with second as ed:
            ed.check_eq(build_list_names(await ed.call("edit_build_scenes")), ["Boot", "Sketch"], "the build list after reopening")
            ed.check("New Scene" not in await scene_ids(ed), "no New Scene comes back")
            ed.check_eq(list(project.rglob("New Scene*.scene")), [], "no New Scene file after reopening")
    finally:
        for editor in (first, second):
            if editor and editor.scratch:
                shutil.rmtree(editor.scratch.root, ignore_errors=True)


async def test_new_project_scene_reaches_the_build():
    """#970's kept rule: while no saved scene is in the build, save_project saves a new project's
    untouched untitled scene into it (create, save, build), and says which file it wrote."""
    async with Editor(create=True, label="untitled-new-project") as ed:
        saved_raw = await ed.call_raw("save_project", {})
        ed.check(not saved_raw.is_error, saved_raw.text)
        saved = saved_raw.structured
        written = [s for s in saved["saved"]["scenes"] if s.get("untitled")]
        ed.check_eq([(s["name"], s["path"], s["in_build"]) for s in written], [("New Scene", "New Scene.scene", True)],
                    f"the default scene is saved: {saved['saved']}")
        ed.check('Untitled scene "New Scene" written to New Scene.scene and added to the build' in saved_raw.text,
                 f"the text names the file and the build: {saved_raw.text}")
        ed.check_eq(saved["saved"]["skipped"], [], "nothing is skipped")
        ed.check_eq(build_list_names(saved), ["New Scene"], "it is the build's scene")
        ed.check((ed.project / "New Scene.scene").is_file(), "its file")
        job = await source_build(ed, "new-project-build")
        ed.check_eq(unsaved_scene_warnings(job), [], "the build names no unsaved scene")


# -- the build list and the project's scenes ------------------------------------------------


def file_identity(path) -> tuple:
    text = path.read_text()
    guid = re.search(r"^guid: (\w+)$", text, re.M)
    sid = re.search(r"^id: (\d+)$", text, re.M)
    return (guid.group(1) if guid else None, int(sid.group(1)) if sid else None)


async def test_build_list_is_not_the_project(ed: Editor):
    """#575: create_scene keeps a dev scene out of Scenes in Build by default (owner decision 2026-12-08;
    red before: the default listed it) and its next says how to put it in; in_build true lists it. #602: edit_build_scenes
    remove leaves an open scene open with its unsaved changes (red before: the scene left the editor, or
    remove was refused for the changes); a closed one leaves the editor and open_scene brings it back."""
    project_file = ed.project / "project.yaml"
    await ed.call("create_scene", name="BuildMain", type="3D", path="scenes/BuildMain", in_build=True)
    dev = await ed.call("create_scene", name="DevOnly", type="3D", path="scenes/DevOnly")
    ed.check_eq(dev["in_build"], False, f"the result says it is out of the build: {dev}")
    ed.check("edit_build_scenes add" in dev.get("next", ""), f"and how to put it in: {dev}")
    ed.check("scenes/DevOnly.scene" not in project_file.read_text(), "project.yaml does not list the dev scene")
    listed = await ed.call("edit_build_scenes")
    ed.check("DevOnly" not in build_list_names(listed) and "DevOnly" in open_list_names(listed), f"open, not in the build: {listed}")

    level = (await ed.call("create_scene", name="BuildLevel", type="3D", path="scenes/BuildLevel", in_build=True))["scene"]["id"]
    ed.check("scenes/BuildLevel.scene" in project_file.read_text(), "in_build: true lists the scene")
    await ed.call("create_entity", scene=level, type="cube", name="Unsaved")
    removed = await ed.call("edit_build_scenes", action="remove", scene=level)
    ed.check("BuildLevel" not in build_list_names(removed), f"out of the build: {removed}")
    ed.check("scenes/BuildLevel.scene" not in project_file.read_text(), "project.yaml no longer lists it")
    scenes = await scene_ids(ed)
    ed.check("BuildLevel" in scenes and scenes["BuildLevel"].get("opened"), f"still open in the editor: {scenes.get('BuildLevel')}")
    names = [n["name"] for n in (await ed.call("get_scene_tree", scene=level, format="json"))["nodes"]]
    ed.check("Unsaved" in names, f"its unsaved change is kept: {names}")
    await ed.call("save_scene", scene=level)
    ed.check("Unsaved" in (ed.project / "scenes/BuildLevel.scene").read_text(), "it saves to its file")
    ed.check("scenes/BuildLevel.scene" not in project_file.read_text(), "and stays out of the build")

    closed = (await ed.call("create_scene", name="BuildClosed", type="3D", path="scenes/BuildClosed", in_build=True))["scene"]["id"]
    await ed.call("select_scene", scene="BuildMain")
    await ed.call("close_scene", scene=closed)
    await ed.call("edit_build_scenes", action="remove", scene="BuildClosed")
    ed.check("BuildClosed" not in await scene_ids(ed), "a closed scene leaves the editor")
    ed.check((ed.project / "scenes/BuildClosed.scene").is_file(), "its file is kept")
    reopened = await ed.call("open_scene", scene="scenes/BuildClosed.scene")
    ed.check_eq(reopened["scene"]["id"], closed, "open_scene brings it back with its id")
    ed.check("BuildClosed" in open_list_names(await ed.call("edit_build_scenes")), "out of the build")


async def test_create_scene_overwrite_keeps_identity(ed: Editor):
    """#59: create_scene on a file delete_scene kept names the way out (red before: "exists already; open
    it with open_scene"). #520: overwrite replaces the file keeping its GUID and scene id, in its place in
    the build list (red before: no overwrite, and a recreated file had a new GUID)."""
    project_file = ed.project / "project.yaml"
    first = (await ed.call("create_scene", name="Again", type="3D", path="scenes/Again", in_build=True))["scene"]["id"]
    await ed.call("create_entity", scene=first, type="cube", name="OldContent")
    await ed.call("save_scene", scene=first)
    scene_file = ed.project / "scenes/Again.scene"
    guid, sid = file_identity(scene_file)
    ed.check(guid and sid == first, f"the file carries a GUID and the id: {guid} {sid}")

    await ed.check_error("create_scene", path="scenes/Again", contains="overwrite")
    deleted = await ed.call("delete_scene", scene=first)
    ed.check("overwrite" in deleted.get("next", ""), f"delete_scene says how to reuse the kept file: {deleted}")
    message = await ed.check_error("create_scene", path="scenes/Again", contains="not in the project")
    ed.check("overwrite" in message and "delete_scene" in message, f"the error names the kept file and overwrite: {message}")

    made = await ed.call("create_scene", path="scenes/Again", type="2D", overwrite=True, in_build=True)
    ed.check(made.get("overwritten"), f"the result says it overwrote: {made}")
    ed.check_eq(file_identity(scene_file), (guid, sid), "the file keeps its GUID and scene id")
    ed.check("OldContent" not in scene_file.read_text() and "scene_2d" in scene_file.read_text(), "a new 2D scene")
    ed.check(guid in project_file.read_text(), "project.yaml's filepathGuid is the same GUID")
    await ed.call("undo", scope="project")
    ed.check("OldContent" in scene_file.read_text(), "project undo puts the old file back")
    ed.check(sid not in [s["id"] for s in (await ed.call("list_scenes"))["scenes"]], "and the scene out of the project again")
    # an unlisted file's new scene is out of the build by default, as a new one (#575)
    unlisted = await ed.call("create_scene", path="scenes/Again", overwrite=True)
    ed.check_eq(unlisted["in_build"], False, f"out of the build: {unlisted}")
    ed.check("scenes/Again.scene" not in project_file.read_text(), "project.yaml does not list it")

    # a project scene: replaced where it stands in the build list, start scene kept
    order = ["OverA", "OverB", "OverC"]
    for name in order:
        await ed.call("create_scene", name=name, type="3D", path=f"scenes/{name}", in_build=True)
    await ed.call("create_entity", scene="OverB", type="cube", name="BContent")
    await ed.call("save_scene", scene="OverB")
    await ed.call("edit_build_scenes", action="set_start", scene="OverB")
    before = build_list_names(await ed.call("edit_build_scenes"))
    b_file = ed.project / "scenes/OverB.scene"
    b_identity = file_identity(b_file)
    replaced = await ed.call("create_scene", path="scenes/OverB", overwrite=True)
    ed.check_eq(replaced["scene"]["id"], b_identity[1], "the same scene id")
    ed.check_eq(replaced["scene"]["name"], "OverB", "the replaced scene's name by default")
    ed.check_eq(file_identity(b_file), b_identity, "the same GUID")
    ed.check_eq(build_list_names(await ed.call("edit_build_scenes")), before, "the same place in the build list")
    ed.check(replaced["scene"]["start_scene"], f"still the start scene: {replaced['scene']}")
    ed.check("BContent" not in b_file.read_text(), "new content")
    await ed.call("undo", scope="project")
    names = [n["name"] for n in (await ed.call("get_scene_tree", scene="OverB", format="json"))["nodes"]]
    ed.check("BContent" in names, f"undo reloads the old content: {names}")


async def test_save_all_migrated(ed: Editor):
    """#516: a scene and a prefab read in an older format are migrated in memory and not marked modified,
    so save_scene all leaves them; all + migrated writes them in the current format, a closed scene too
    (red before: no migrated, the files stayed at their old versions)."""
    # The handshake can finish before --create has made the project directory.
    await ed.call("editor_status")
    fixtures = REPO / "editor" / "tests" / "fixtures" / "migrations"
    (ed.project / "old").mkdir(exist_ok=True)
    shutil.copy(fixtures / "scene-v0.scene", ed.project / "old" / "OpenOld.scene")
    closed_text = (fixtures / "scene-v0.scene").read_text().replace("id: 4102", "id: 4103", 1).replace("name: Old", "name: ClosedOld", 1)
    (ed.project / "old" / "ClosedOld.scene").write_text(closed_text)
    shutil.copy(REPO / "tools" / "fixtures" / "prefab-runtime" / "prefabs" / "Wheel.prefab", ed.project / "old" / "Wheel.prefab")

    def version(path, key="formatVersion"):
        found = re.search(rf"^{key}: (\d+)$", path.read_text(), re.M)
        return int(found.group(1)) if found else 0

    # E1211: scenes a nightly of 20261211-13 stamped 13 with their Rotate Tracks as [w, x, y, z] are
    # repaired when read at 13, and written again by migrated like an older file (red before: refused)
    tracks_text = (fixtures / "scene-v13-rotation-tracks.scene").read_text()
    (ed.project / "old" / "OpenTracks.scene").write_text(tracks_text)
    (ed.project / "old" / "ClosedTracks.scene").write_text(
        tracks_text.replace("id: 9414", "id: 9415", 1).replace("name: Rotation tracks v13 left by a nightly", "name: ClosedTracks", 1))

    opened = (await ed.call("open_scene", scene="old/OpenOld.scene"))["scene"]["id"]
    await ed.call("open_scene", scene="old/OpenTracks.scene")
    await ed.call("edit_build_scenes", action="add", scene="old/ClosedOld.scene")
    await ed.call("edit_build_scenes", action="add", scene="old/ClosedTracks.scene")
    ed.check(not (await scene_ids(ed))["ClosedOld"].get("opened"), "ClosedOld is in the project, closed")
    listed = {s["id"]: s for s in (await ed.call("list_scenes"))["scenes"]}
    ed.check(not listed[opened].get("modified"), f"a migrated scene is not modified: {listed[opened]}")
    await ed.call("save_scene", all=True)
    ed.check_eq(version(ed.project / "old" / "OpenOld.scene"), 0, "save_scene all leaves the migrated scene")

    saved = await ed.call("save_scene", all=True, migrated=True)
    ed.check(version(ed.project / "old" / "OpenOld.scene") > 0, "the open scene is written in the current format")
    ed.check(version(ed.project / "old" / "ClosedOld.scene") > 0, "the closed one too")
    ed.check(version(ed.project / "old" / "Wheel.prefab", "version") > 3, "and the prefab no scene uses")
    ed.check("old/Wheel.prefab" in saved["prefabs_upgraded"], f"the result lists the prefab: {saved}")
    ed.check(not (await scene_ids(ed))["ClosedOld"].get("opened"), "the closed scene is closed again")
    for tracks in ("OpenTracks", "ClosedTracks"):
        text = (ed.project / "old" / f"{tracks}.scene").read_text()
        ed.check("[0.4823573, 0.1215465" not in text and "w: 0.4823573}" in text,
                 f"{tracks}: its track values written by name:\n{text}")
    ed.check(not saved["refused"], f"nothing refused: {saved['refused']}")
    again = await ed.call("save_scene", all=True, migrated=True)
    ed.check_eq((again["saved"], again["prefabs_upgraded"]), ([], []), f"nothing older is left: {again}")
