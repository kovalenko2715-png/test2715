"""Post-processing Volumes through MCP (docs/specs/scene-rendering-controls.md R3, R5, R9-R12, AC5):
create_entity makes one, apply_post_processing_preset {entity} links a preset (its copy made in the
same undo step) and unlinks, edit_post_processing_profile edits the file as one undo step of the
project, get_post_processing_status lists the volumes weighing anything at the game camera and,
with resolved, each blendable field's value and source as the camera's Transform moves; the passes
the volumes keep running (volume_passes), the base-only (R3) and effect-off (R6) warnings reach
`next`; the Scene view and the Game view resolve at their own cameras (Weight now names its
camera); the volume's Inspector draws its rows, warnings and ticks; the profile's Inspector ticks
fields and a group's All and None (driven like a person: xdotool in the harness's Xvfb, aimed
where find_ui_item says a control is drawn).

Runs in one new empty project; tests run in order and share the editor.
"""

from __future__ import annotations

import json
import re

from harness import Editor
import ui_input

CI = True
EDITOR = {"xvfb": "harness", "create": True, "name": "Post Volumes CI", "ui_probe": True}
TIMEOUT = 900

S: dict = {}
FILM = "PostProcessingProfiles/film.postprofile"
KEY = "postprocessingvolume"


async def setup(ed: Editor) -> dict:
    """A 3D scene of its own with a main camera inside a Box volume at the origin."""
    if S.get("ed") is ed:
        await ed.call("select_scene", scene=S["scene"])
        return S
    S.clear()
    S["ed"] = ed
    made = await ed.call("create_scene", name="PostLooks", type="3D", path="scenes/PostLooks")
    S["scene"] = made["scene"]["id"]
    await ed.call("select_scene", scene=S["scene"])
    S["camera"] = (await ed.call("create_entity", scene=S["scene"], type="camera", name="Main Camera", position=[0, 0, 0]))["entity_id"]
    await ed.call("set_main_camera", scene=S["scene"], entity=S["camera"])
    S["volume"] = (await ed.call("create_entity", scene=S["scene"], type="post_processing_volume", name="Cave"))["entity_id"]
    return S


async def status(ed: Editor, **args) -> dict:
    await ed.call("wait", frames=2)
    return await ed.call("get_post_processing_status", scene=S["scene"], **args)


async def volume_values(ed: Editor) -> dict:
    got = await ed.call("get_entity", scene=S["scene"], entity=S["volume"], components=[KEY])
    return got["components"][KEY]


def near(a: float, b: float, tolerance: float = 1e-3) -> bool:
    return abs(a - b) <= tolerance * max(1.0, abs(b))


def profile_fields(ed: Editor, path: str = FILM) -> dict:
    return json.loads((ed.project / path).read_text()).get("fields", {})


async def test_create_volume(ed: Editor):
    ed.require_tools("create_entity", "get_entity")
    await setup(ed)
    values = await volume_values(ed)
    ed.check_eq(values.get("shape"), "global", "Mode defaults to Global")
    ed.check(near(values["weight"], 1.0) and near(values["blendDistance"], 5.0), f"defaults: {values}")
    ed.check(not values.get("profile"), "no profile yet")
    got = await status(ed)
    ed.check_eq(got["volumes"], [], "a volume without a profile weighs nothing")


async def test_link_preset_makes_its_copy(ed: Editor):
    ed.require_tools("apply_post_processing_preset", "undo", "redo")
    s = await setup(ed)
    copy = ed.project / FILM
    linked = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["volume"], preset="film")
    ed.check_eq(linked["profile"], FILM, "linked to the project's copy")
    ed.check(linked["created"], f"the copy is made in that step: {linked}")
    ed.check(copy.is_file(), "the copy is written")
    ed.check(near(linked["fields"]["vignette_intensity"], 0.25), f"its non-default blendable fields are ticked: {linked['fields']}")
    ed.check("vignette_enabled" not in linked["fields"], "a switch is never ticked by a preset copy")
    ed.check("off in the scene's settings" not in linked.get("next", ""),
             f"R3: the copy's strengths turn its effects on, though the scene has them off: {linked.get('next')}")
    meta = (ed.project / (FILM + ".meta")).read_text()

    # one undo step: the link and the copy go together
    await ed.call("undo", scope="scene", scene=s["scene"])
    ed.check(not copy.exists(), "undo deletes the copy")
    ed.check(not (await volume_values(ed)).get("profile"), "and the link")
    await ed.call("redo", scope="scene", scene=s["scene"])
    ed.check(copy.is_file(), "redo writes it again")
    ed.check_eq((ed.project / (FILM + ".meta")).read_text(), meta, "with the same GUID")

    again = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["volume"], preset=FILM)
    ed.check_eq(again["changed"], False, "linking the copy again changes nothing")
    error = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["volume"], preset="nope", expect_error=True)
    ed.check_in("film", error, "an unknown preset lists the presets")
    error = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["camera"], preset="film", expect_error=True)
    ed.check_in("post_processing_volume", error, "a GameObject without a volume names create_entity")


async def test_edit_profile_and_undo(ed: Editor):
    ed.require_tools("edit_post_processing_profile", "undo")
    s = await setup(ed)
    before = (ed.project / FILM).read_text()
    edited = await ed.call("edit_post_processing_profile", path=FILM, set={"exposure": -2.0, "fxaa_enabled": True})
    ed.check(edited["changed"], f"{edited}")
    ed.check_eq(edited["fields"]["exposure"], -2, "set ticks a field the profile did not set")
    ed.check_eq(edited["users"], [{"scene": s["scene"], "scene_name": "PostLooks", "entity": s["volume"]}])
    ed.check_in('"exposure": -2', (ed.project / FILM).read_text(), "the file holds it (camelCase)")
    ed.check_in("fxaa_enabled is taken from the scene's settings only", edited.get("next", ""),
                "R3: a switch without a strength is the scene's")

    cleared = await ed.call("edit_post_processing_profile", path=FILM, clear=["fxaa_enabled"])
    ed.check("fxaa_enabled" not in cleared["fields"], "clear unticks")
    ed.check("taken from the scene's settings only" not in cleared.get("next", ""), "and the warning goes")

    await ed.call("undo", scope="project")
    await ed.call("undo", scope="project")
    ed.check_eq((ed.project / FILM).read_text(), before, "two undo steps put the file back")

    bad = await ed.call("edit_post_processing_profile", path=FILM, set={"thickness": 2}, expect_error=True)
    ed.check_in("not a post-processing field", bad)
    bad = await ed.call("edit_post_processing_profile", path=FILM, set={"exposure": "dark"}, expect_error=True)
    ed.check_in("exposure", bad, "a bad value names the field")
    bad = await ed.call("edit_post_processing_profile", path="PostProcessingProfiles/none.postprofile", set={"exposure": 1}, expect_error=True)
    ed.check_in("from", bad, "a new file needs from")
    made = await ed.call("edit_post_processing_profile", path="PostProcessingProfiles/cave.postprofile", **{"from": {"profile": FILM}})
    ed.check(made["created"] and made["used_by"] == 0, f"{made}")
    ed.check_in("apply_post_processing_preset", made.get("next", ""), "an unused profile's next says how to link it")
    exists = await ed.call("edit_post_processing_profile", path="PostProcessingProfiles/cave.postprofile",
                           **{"from": {"preset": "vhs"}}, expect_error=True)
    ed.check_in("exists", exists)


async def test_status_follows_the_camera(ed: Editor):
    ed.require_tools("set_transform", "set_properties", "set_scene_settings", "get_post_processing_status")
    s = await setup(ed)
    # the base turns the vignette and the curve on, so the volume's values show
    await ed.call("set_scene_settings", scene=s["scene"], settings={"post_processing": {
        "tonemap": "aces", "vignette_enabled": True, "vignette_intensity": 0.2}})
    await ed.call("edit_post_processing_profile", path=FILM, set={"exposure": -2.0})
    await ed.call("set_properties", scene=s["scene"], entity=s["volume"],
                  values={KEY: {"shape": "box", "size": [10, 10, 10], "blendDistance": 10.0, "priority": 2, "weight": 1.0}})
    for x, weight in ((0, 1.0), (10, 0.5), (30, 0.0)):
        await ed.call("set_transform", scene=s["scene"], entity=s["camera"], position=[x, 0, 0])
        got = await status(ed, resolved=True)
        volumes = {v["entity"]: v for v in got["volumes"]}
        vignette = got["resolved"]["vignette_intensity"]
        exposure = got["resolved"]["exposure"]
        if weight > 0:
            ed.check(s["volume"] in volumes, f"camera at x={x}: the volume is listed: {got['volumes']}")
            v = volumes[s["volume"]]
            ed.check(near(v["weight"], weight, 0.02), f"camera at x={x}: weight {v['weight']}, expected {weight}")
            ed.check_eq((v["shape"], v["priority"], v["profile"], v["name"]), ("box", 2, FILM, "Cave"))
            ed.check_eq(vignette["source"], f"volume:{s['volume']}", f"at x={x} the vignette comes from the volume")
            ed.check(near(vignette["value"], 0.2 + (0.25 - 0.2) * weight, 0.02), f"at x={x}: {vignette}")
            ed.check(near(exposure["value"], -2.0 * weight, 0.02), f"at x={x}: {exposure}")
        else:
            ed.check(s["volume"] not in volumes, f"camera at x={x}: no weight, not listed: {got['volumes']}")
            ed.check_eq(vignette, {"value": 0.2, "source": "scene"}, f"at x={x} the scene's value")
            ed.check_eq(exposure["source"], "scene")
        ed.check("bloom_enabled" not in got["resolved"], "a switch is never resolved")
        at = got["resolved_at"]
        ed.check_eq((at["view"], at["camera"]), ("game", s["camera"]), f"resolved for the Game view's camera: {at}")
        ed.check(near(at["position"][0], x), f"at its place: {at}")
    await ed.call("set_transform", scene=s["scene"], entity=s["camera"], position=[0, 0, 0])

    # R3: what the film copy turns on that the scene leaves off runs everywhere, and next says so
    got = await status(ed)
    ed.check("is off in the scene's settings" not in got.get("next", ""), f"every ticked strength turns its effect on: {got.get('next')}")
    ed.check_in("Halation", got.get("volume_passes", []), "the film copy ticks halation, off in the scene")
    ed.check("Vignette" not in got.get("volume_passes", []), "the scene runs the vignette itself")
    ed.check_in("running everywhere in this scene", got.get("next", ""), "next states the cost outside the volumes")
    # a scene vignette turned off: the volume's turns it on and it blends from zero
    await ed.call("set_scene_settings", scene=s["scene"], settings={"post_processing": {"vignette_enabled": False}})
    got = await status(ed, resolved=True)
    ed.check_in("Vignette", got.get("volume_passes", []), "the volume keeps the vignette's pass")
    ed.check(near(got["resolved"]["vignette_intensity"]["value"], 0.25, 0.02), f"inside, the volume's value: {got['resolved']}")
    await ed.call("set_scene_settings", scene=s["scene"], settings={"post_processing": {"vignette_enabled": True}})
    # a switch ticked on turns its effect on too (CRT at its neutral outside the volume)
    edited = await ed.call("edit_post_processing_profile", path=FILM, set={"crt_enabled": True})
    ed.check("crt_enabled" not in edited.get("next", ""), f"a switch ticked on is honoured: {edited.get('next')}")
    got = await status(ed)
    ed.check_in("CRT", got.get("volume_passes", []), "the volume keeps CRT's pass")
    # R6: a palette has no neutral: a volume cannot turn it on
    await ed.call("edit_post_processing_profile", path=FILM, set={"palette_dither_strength": 0.5})
    got = await status(ed)
    ed.check_in("Palette is off in the scene's settings and a volume cannot turn it on", got.get("next", ""))
    await ed.call("edit_post_processing_profile", path=FILM, clear=["crt_enabled", "palette_dither_strength"])


async def test_each_view_resolves_at_its_camera(ed: Editor):
    """R5, R9: the Scene view resolves at its own camera and the Game view at the game camera, as
    Fog Zones do; the Inspector's Weight now names the camera it measures."""
    ed.require_tools("set_scene_camera", "set_transform", "select_entities")
    s = await setup(ed)
    ui = ui_input.for_editor(ed)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("select_entities", scene=s["scene"], entities=[s["volume"]])
    await ui.focus_window("inspector")

    async def weight_now() -> tuple[float, str]:
        await ui_input.frames(ed, 4)
        # (under the profile's rows: scrolled into view)
        item = await ui.reveal("###volume_weight_now", "Inspector")
        found = re.search(r"Weight now ([0-9.]+) at the (Scene view camera|game camera)", item["label"])
        ed.check(found, f"Weight now names its camera: {item['label']}")
        return float(found.group(1)), found.group(2)

    # the game camera outside the cave's shell, the Scene view's inside
    await ed.call("set_transform", scene=s["scene"], entity=s["camera"], position=[40, 0, 0])
    await ed.call("set_scene_camera", scene=s["scene"], position=[0, 0, 0], target=[0, 0, -1])
    weight, camera = await weight_now()
    ed.check_eq(camera, "Scene view camera", "at edit time it measures at the Scene view camera")
    ed.check(near(weight, 1.0), f"the Scene view camera is inside: {weight}")
    got = await status(ed, resolved=True)
    ed.check_eq(got["volumes"], [], "the Game view's camera is outside: nothing blends there")
    ed.check_eq(got["resolved"]["exposure"]["source"], "scene")

    # swapped: the Scene view outside, the game camera inside
    await ed.call("set_scene_camera", scene=s["scene"], position=[60, 0, 0], target=[60, 0, -1])
    await ed.call("set_transform", scene=s["scene"], entity=s["camera"], position=[0, 0, 0])
    weight, camera = await weight_now()
    ed.check(near(weight, 0.0), f"the Scene view camera is outside: {weight}")
    got = await status(ed, resolved=True)
    ed.check_eq([v["entity"] for v in got["volumes"]], [s["volume"]], "the game camera is inside")
    ed.check_eq(got["resolved"]["exposure"]["source"], f"volume:{s['volume']}")
    await ed.call("set_transform", scene=s["scene"], entity=s["camera"], position=[0, 0, 0])


async def test_inspector_warnings_and_ticks(ed: Editor):
    """AC5: the volume Inspector draws the R3 and R6 warning lines and the profile's ticks (an
    untick is one undo step of the file)."""
    ed.require_tools("select_entities", "edit_post_processing_profile", "undo")
    s = await setup(ed)
    ui = ui_input.for_editor(ed)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("edit_post_processing_profile", path=FILM, set={"fxaa_enabled": True, "palette_dither_strength": 0.5})
    await ed.call("select_entities", scene=s["scene"], entities=[s["volume"]])
    await ui.focus_window("inspector")
    await ui.wait_probe("inspector.postVolume.warning")
    before = profile_fields(ed)
    ed.check_in("exposure", before, "the film copy sets exposure")
    await ui.click_item("##volume_set_exposure", "Inspector")
    await ui_input.frames(ed, 4)
    ed.check("exposure" not in profile_fields(ed), "unticking a row removes the override from the file")
    await ed.call("undo", scope="scene", scene=s["scene"])
    ed.check_eq(profile_fields(ed), before, "one undo puts it back")
    await ed.call("edit_post_processing_profile", path=FILM, clear=["fxaa_enabled", "palette_dither_strength"])


async def test_inspector_rows(ed: Editor):
    ed.require_tools("select_entities", "get_inspector_layout")
    s = await setup(ed)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("select_entities", scene=s["scene"], entities=[s["volume"]])
    await ed.call("wait", frames=4)
    layout = await ed.call("get_inspector_layout", scene=s["scene"], entities=[s["volume"]])
    rows = [row for row in layout["rows"] if "volume" in row.get("component", "").lower()]
    paths = [row["path"] for row in rows]
    for path in ("shape", "size", "blendDistance", "priority", "weight", "profile"):
        ed.check_in(path, paths, f"the volume's {path} row")
    # the rows the Inspector drew, by their Unity names
    labels = [row.get("label", "") for row in rows]
    for label in ("Mode", "Blend Distance", "Priority", "Weight", "Profile"):
        ed.check_in(label, labels, f"the Inspector draws {label}")


async def test_unlink(ed: Editor):
    ed.require_tools("apply_post_processing_preset", "undo")
    s = await setup(ed)
    unlinked = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["volume"], unlink=True)
    ed.check(unlinked["changed"] and unlinked["profile"] is None, f"{unlinked}")
    got = await status(ed, resolved=True)
    ed.check_eq(got["volumes"], [], "an unlinked volume weighs nothing")
    ed.check_eq(got["resolved"]["exposure"]["source"], "scene")
    await ed.call("undo", scope="scene", scene=s["scene"])
    ed.check_in("film.postprofile", str((await volume_values(ed)).get("profile")), "undo links it again")
    both = await ed.call("apply_post_processing_preset", scene=s["scene"], entity=s["volume"], unlink=True, preset="film",
                         expect_error=True)
    ed.check_in("not both", both)


async def test_profile_asset_inspector(ed: Editor):
    """R10, AC5: Assets > Create > Post-processing Profile; its Inspector's override ticks and a
    group's All and None, each one project undo step."""
    ed.require_tools("run_command", "respond_dialog", "undo")
    await setup(ed)
    ui = ui_input.for_editor(ed)
    await ed.call("tool_groups", enable=["editor_ux"])
    await ed.call("run_command", id="assets.createPostProcessingProfile")
    await ed.call("respond_dialog", choice="cancel")  # keep the name it was made with
    created = sorted(p.relative_to(ed.project).as_posix() for p in ed.project.rglob("New Post-processing Profile*.postprofile"))
    ed.check(created, "Create > Post-processing Profile writes a .postprofile")
    path = created[0]
    ed.check_eq(profile_fields(ed, path), {}, "it sets no field yet")
    await ui.focus_window("inspector")
    ed.check(await ui.find("##asset_set_exposure", "Inspector"), "the Inspector lists every blendable field with a tick")

    await ui.click_item("##asset_set_exposure", "Inspector")
    await ui_input.frames(ed, 4)
    ed.check_in("exposure", profile_fields(ed, path), "a tick overrides the field")
    # the Color Grading group's All, then its None
    await ui.click_item("##post_group_all_Color Grading", "Inspector")
    await ui_input.frames(ed, 4)
    for name in ("exposure", "contrast", "saturation", "temperature"):
        ed.check_in(name, profile_fields(ed, path), f"All sets {name}")
    await ui.click_item("##post_group_none_Color Grading", "Inspector")
    await ui_input.frames(ed, 4)
    ed.check_eq(profile_fields(ed, path), {}, "None clears the group")
    await ed.call("undo", scope="project")
    ed.check_in("contrast", profile_fields(ed, path), "one undo puts the group back")
    await ed.call("undo", scope="project")
    ed.check_eq(list(profile_fields(ed, path)), ["exposure"], "the next undoes All")
