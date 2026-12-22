"""Unity animation assets over MCP (docs/specs/S94-rendering-anim-gaps.md F35, F36, AC33, AC34):
edit_animation create.unity imports a Unity YAML .anim (tracks, the report with what did not map and
its `next`, the clip's Unity source, one project undo step), refuses a muscle-only clip with the
limit named, and an engine call on a Unity .anim names the import route; edit_animator_controller
create.unity brings the controller with the clips and the mask it uses (GUIDs through the fixture
Unity project), a model clip reported with its name, and create.mirror_x (#986) for every clip it imports
and the mirror of a clip it reuses; edit_avatar_mask create.unity. Inputs:
editor/tests/fixtures/unity (hand-written Unity YAML)."""

from __future__ import annotations

import json
import shutil

from harness import Editor, REPO

EDITOR = {"create": True, "name": "Unity Animation Import"}
CI = True
TIMEOUT = 300

UNITY = REPO / "editor" / "tests" / "fixtures" / "unity"
ANIMATIONS = UNITY / "Project" / "Assets" / "Animations"


async def test_import_unity_anim(ed: Editor):
    clip = "assets/anim/idle.anim"
    r = await ed.call_raw("edit_animation", {"clip": clip, "create": {"unity": str(UNITY / "Idle.anim")}})
    ed.check(not r.is_error, f"create.unity failed: {r.text[:800]}")
    out = r.structured
    ed.check(out["created"], out)
    ed.check_eq(out["unity"]["tracks"], 9, json.dumps(out["unity"])[:800])
    ed.check_eq(out["unity"]["muscle_curves"]["count"], 1)
    ed.check(any("MonoBehaviour.speed" in u["binding"] for u in out["unity"]["unmapped"]), out["unity"]["unmapped"])
    ed.check("list_properties" in out.get("next", ""), f"an unmapped binding gives a next: {out.get('next')}")
    data = json.loads((ed.project / clip).read_text())
    ed.check_eq(data["wrap"], "loop")
    ed.check_eq(data["source"]["kind"], "unity")
    ed.check_eq(len(data["events"]), 2)

    # one project undo step
    await ed.call("undo", scope="project")
    ed.check(not (ed.project / clip).exists(), "undo removes the imported clip")

    # a muscle-only clip is refused with the limit named
    await ed.check_error("edit_animation", {"clip": "assets/anim/wave.anim", "create": {"unity": str(UNITY / "HumanoidWave.anim")}},
                         contains="humanoid (muscle-space) clip")
    # a Unity .anim opened as an engine clip names the import route
    (ed.project / "assets" / "anim").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(UNITY / "Idle.anim", ed.project / "assets" / "anim" / "raw.anim")
    await ed.check_error("edit_animation", {"clip": "assets/anim/raw.anim", "wrap": "loop"}, contains="create: {unity")


async def test_import_unity_controller_and_mask(ed: Editor):
    path = "assets/anim/hero.controller"
    out = await ed.call("edit_animator_controller", {"path": path, "create": {"unity": str(ANIMATIONS / "Hero.controller")}})
    ed.check_eq(len(out["files"]), 5, out["files"])
    for name in ("Walk.anim", "Run.anim", "Idle.anim", "UpperBody.mask"):
        ed.check((ed.project / "assets" / "anim" / name).exists(), f"{name} imported beside the controller")
    ed.check(any('"Jump"' in u["reason"] for u in out["unity"]["unmapped"]), out["unity"]["unmapped"])
    ed.check("set_state" in out.get("next", ""), f"unmapped items give a next: {out.get('next')}")
    layers = json.loads((ed.project / path).read_text())["layers"]
    ed.check_eq([layer["name"] for layer in layers], ["Base Layer", "Upper"])
    # relative to the project's assets folder (this project's is its root)
    ed.check_eq(layers[1]["mask"]["path"], "assets/anim/UpperBody.mask")
    ed.check(layers[1]["mask"]["guid"] == json.loads((ed.project / "assets" / "anim" / "UpperBody.mask").read_text())["guid"], layers[1]["mask"])

    mask = "assets/anim/upper.mask"
    out = await ed.call("edit_avatar_mask", {"path": mask, "create": {"unity": str(ANIMATIONS / "UpperBody.mask")}})
    ed.check_eq(out["files"], [mask])
    data = json.loads((ed.project / mask).read_text())
    ed.check_eq(data["default"], 0)
    await ed.check_error("edit_avatar_mask", {"path": mask, "create": {"unity": str(ANIMATIONS / "UpperBody.mask")}}, contains="already exists")
    await ed.call("undo", scope="project")
    ed.check(not (ed.project / mask).exists(), "undo removes the imported mask")


async def test_import_unity_controller_without_mirror(ed: Editor):
    """#986: a 2D port imports a .controller with create.mirror_x false: its clips keep Unity's X; a
    later import with the default reuses them and says their mirror differs (next), and a mask refuses
    the key."""
    path = "assets/pets/pet.controller"
    out = await ed.call("edit_animator_controller", {"path": path, "create": {"unity": str(ANIMATIONS / "Hero.controller"),
                                                                                 "mirror_x": False}})
    clips = out["unity"]["clips"]
    ed.check_eq(len(clips), 3, f"{clips}")
    ed.check(all(not c["reused"] and c["mirror_x"] is False for c in clips), f"{clips}")
    walk = json.loads((ed.project / "assets" / "pets" / "Walk.anim").read_text())
    hips = [t for t in walk["tracks"] if t.get("path") == "Hips" and t.get("channel") == "position"]
    ed.check_eq(len(hips), 1, f"{walk['tracks']}")
    ed.check_eq(round(max(k["value"][0] for k in hips[0]["keys"]), 4), 1.0, "Unity's X, not mirrored")

    out = await ed.call("edit_animator_controller", {"path": "assets/pets/pet 2.controller",
                                                    "create": {"unity": str(ANIMATIONS / "Hero.controller")}})
    clips = {c["unity"].rsplit("/", 1)[-1]: c for c in out["unity"]["clips"]}
    ed.check(all(c["reused"] for c in clips.values()), f"{clips}")
    # Walk and Run move along X: their keys match mirror_x false; Idle's x is 0, so both mirrors give it
    ed.check_eq([clips[n]["mirror_x"] for n in ("Walk.anim", "Run.anim", "Idle.anim")], [False, False, True], f"{clips}")
    ed.check("mirror_x false" in out.get("next", ""), f"reused clips of the other mirror give a next: {out.get('next')}")

    await ed.check_error("edit_avatar_mask", {"path": "assets/pets/upper.mask",
                                              "create": {"unity": str(ANIMATIONS / "UpperBody.mask"), "mirror_x": False}},
                         contains="mirror_x applies to a Unity .controller")
