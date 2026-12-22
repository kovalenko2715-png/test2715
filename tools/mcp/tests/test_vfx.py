# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT

"""Visual Effects, the agent side (docs/specs/VFX-visual-effects.md R90-R99; AC25, AC27-AC30, AC43): the vfx group's
list_vfx_library, get_vfx, edit_vfx, preview_vfx and bake_vfx, and read_file / write_file on a .vfx.

- the library: counts per kind, an item's ready op, a sheet that renders the same bytes twice (AC29);
- create from a starter, get_vfx's shape and layer_fields;
- refusals (AC27): a misspelled field names the nearest one and leaves the file as it was; a stale expect_rev; a dry
  run writes nothing;
- undo (AC28): one edit_vfx call is one undo step, and undo puts every file it wrote back byte for byte, the .titleart
  a Lettering layer made from text included;
- preview (AC29, AC30): the same request gives the same filmstrip bytes; invisible fails on an empty effect and
  one_shot_end on a layer that outlives the clip; a preview (try and compare included) leaves the scene, the files
  and the undo histories as they were, also with mode scene, a look, and the effect's preview.look (AC23, AC30);
- video_not_exact (AC58) warns for a video Media card on the web, and only there;
- bake (AC25): without output nothing is written; output baked writes the sheet and its index as one undo step that
  undo removes, and an edit of the effect afterwards makes stale_bake warn;
- outside edits (AC43): a .vfx written on disk shows in external_changes, get_vfx reads the new text and a scene's live
  instance plays the new document;
- a clip keying visualeffect.time scrubs an instance in Edit mode (AC15);
- the screen pass (AC19): in Play an idle Visual Effect adds no pass and no draw, a live Flash adds exactly one draw,
  and a Flash started during a Screen Transition leaves the transition running to its end;
- bake alpha against a Python oracle (AC24): transparent away from the effect, additive glow kept, the Sprite Sheet's
  grid is its @WxH name, the Baked sheet's cells sit on the 4 px grid with 4 px gutters and its index maps every frame
  (identical frames once), a full-screen Flash adds no pixel to a sheet, Soft Intersection is dropped with a warning;
- a video bake (AC25) holds fps x duration frames where FFmpeg with H.264 is on the machine, and is refused naming
  FFmpeg where it is not;
- module_off (AC52) passes for a Lettering layer in a project whose build includes titleart;
- the build (AC53): get_build_info lists the effects' shader variants, and a source export ships each .vfx without its
  preview and library members and only the built-in images the shipped effects name.

Runs in one new empty project; tests run in order and share the editor.
"""

from __future__ import annotations

import json
import re
import shutil
import subprocess
from pathlib import Path

import harness
import particle_sheet_ref as ref
import pngdiff
import ui_input
from harness import Editor
from job_result import job_reply, wait_job

CI = True
EDITOR = {"create": True, "name": "Visual Effects CI"}
TIMEOUT = 1200

TOOLS = ("list_vfx_library", "get_vfx", "edit_vfx", "preview_vfx", "bake_vfx")
SLASH = "assets/fx/slash.vfx"
STARTER = "slash/moon_arc_cut"

S: dict = {}


async def setup(ed: Editor) -> dict:
    if S.get("ed") is ed:
        return S
    S.clear()
    S["ed"] = ed
    ed.require_tools("tool_groups", *TOOLS)
    await ed.call("tool_groups", enable=["vfx"])
    made = await ed.call("create_scene", name="VfxStage", type="3D", path="scenes/VfxStage")
    S["scene"] = made["scene"]["id"]
    await ed.call("select_scene", scene=S["scene"])
    if not (ed.project / SLASH).exists():
        await ed.call("edit_vfx", path=SLASH, create={"from": STARTER})
    return S


def file_bytes(ed: Editor, rel: str) -> bytes:
    return (ed.project / rel).read_bytes()


def check_of(result: dict, check_id: str) -> dict:
    for check in result["checks"]:
        if check["id"] == check_id:
            return check
    raise harness.TestFailure(f"no check {check_id} in {[c['id'] for c in result['checks']]}")


async def steps(ed: Editor, scope: str = "project") -> int:
    return len((await ed.call("get_undo_history", scope=scope, limit=500, include_redo=False))["entries"])


async def lua(ed: Editor, code: str, edit_mode: bool = True) -> list:
    args = {"code": code, "allow_edit_mode": True} if edit_mode else {"code": code}
    return (await ed.call("eval_lua", args))["values"]


async def instance_value(ed: Editor, name: str, member: str, until=None, frames: int = 40):
    """A Visual Effect's live instance value (VisualEffect.<member> through Lua), asked again editor frames apart until
    `until` holds (the last value read after `frames` frames)"""
    value = None
    for _ in range(max(1, frames // 2)):
        value = (await lua(ed, f"return object('{name}'):getVisualEffect().{member}"))[0]
        if until is None or until(value):
            return value
        await ui_input.frames(ed, 2)
    return value


async def first_layer(ed: Editor, rel: str, kind: str) -> dict:
    doc = await ed.call("get_vfx", path=rel)
    for layer in doc["layers"]:
        if layer["type"] == kind:
            return layer
    raise harness.TestFailure(f"{rel} has no {kind} layer: {[l['type'] for l in doc['layers']]}")


async def test_library_counts_item_and_sheet(ed: Editor):
    await setup(ed)
    counts = (await ed.call("list_vfx_library"))["counts"]
    for kind, n in {"starters": 26, "layer_presets": 25, "surface_styles": 10, "color_schemes": 10, "gradients": 12,
                    "looks": 16, "layer_types": 8, "path_templates": 7, "lettering_templates": 6}.items():
        ed.check_eq(counts.get(kind), n, f"{kind}")
    item = await ed.call("list_vfx_library", kind="starters", id=STARTER)
    ed.check_eq(item["use"], {"op": "use", "starter": STARTER}, "a ready use op")
    ed.check_eq(item["create"], {"from": STARTER})
    ed.check(item["values"]["layers"], f"the starter's layers: {item['values']}")
    rows = (await ed.call("list_vfx_library", kind="layer_presets", query="shockwave"))["rows"]
    ed.check_in("shockwave", [r["id"] for r in rows])
    ed.check_eq(next(r for r in rows if r["id"] == "shockwave")["use"], {"op": "add_layer", "preset": "shockwave"})
    err = await ed.check_error("list_vfx_library", kind="starters", id="slash/moon_arc_cutt")
    ed.check_in("moon_arc_cut", err, "the nearest id")

    # a sheet: numbered rows, the same bytes twice (AC29)
    args = {"kind": "starters", "sheet": {"ids": [STARTER, "slash/crimson_flurry"]}}
    first = await ed.call_raw("list_vfx_library", args)
    second = await ed.call_raw("list_vfx_library", args)
    ed.check(not first.is_error and first.images, f"sheet: {first.text[:400]}")
    ed.check_eq([r["n"] for r in first.value["sheet"]], [1, 2])
    ed.check(first.images[0][0] == second.images[0][0], "the same sheet gives the same bytes")


async def test_create_from_starter_and_get(ed: Editor):
    await setup(ed)
    text = (ed.project / SLASH).read_text()
    ed.check('"library"' not in text, "New From Starter drops the library member")
    ed.check_in(STARTER, text, "and records the starter")
    doc = await ed.call("get_vfx", path=SLASH)
    for key in ("rev", "duration", "loop", "seed", "markers", "paths", "gradients", "exposed", "layers", "timing", "problems"):
        ed.check_in(key, doc, "get_vfx")
    ed.check(doc["layers"], "the starter's layers")
    for layer in doc["layers"]:
        for key in ("id", "name", "type", "start", "duration", "enabled"):
            ed.check_in(key, layer, f"layer {layer.get('id')}")
    ed.check_eq(len(doc["timing"]["rows"]), len(doc["layers"]), "a timing row per layer")
    full = await ed.call("get_vfx", path=SLASH, detail="full")
    ed.check("fields" in full["layers"][0], "detail full: every field")

    fields = await ed.call("get_vfx", layer_fields="ribbon")
    by_key = {f["key"]: f for f in fields["layer_fields"]["fields"]}
    ed.check_in("width", by_key, "Ribbon's Width")
    ed.check("default" in by_key["width"] and by_key["width"]["group"], f"width: {by_key['width']}")
    ed.check(fields["layer_fields"]["placement"], "a Ribbon takes a placement")


async def test_misspelled_field_refused(ed: Editor):
    """AC27. Red control: with applyOps accepting an unknown key (VfxOps' unknown_field refusal removed), the call
    succeeds and the file changes, and this test fails at check_error."""
    await setup(ed)
    ribbon = await first_layer(ed, SLASH, "ribbon")
    before = file_bytes(ed, SLASH)
    r = await ed.call_raw("edit_vfx", {"path": SLASH, "ops": [{"op": "set", "layer": ribbon["id"], "values": {"widht": 1.2}}]})
    ed.check(r.is_error, f"a misspelled field is refused: {r.text[:300]}")
    ed.check_eq(((r.structured or {}).get("error") or {}).get("nearest"), "width", f"the nearest field: {r.text[:300]}")
    ed.check_in("widht", r.text, "the error names what was given")
    ed.check(r.text.rstrip().endswith("Nothing was applied."), r.text[:300])
    ed.check(file_bytes(ed, SLASH) == before, "the file is unchanged")


async def test_stale_expect_rev_and_dry_run(ed: Editor):
    await setup(ed)
    ribbon = await first_layer(ed, SLASH, "ribbon")
    rev = (await ed.call("get_vfx", path=SLASH))["rev"]
    before = file_bytes(ed, SLASH)
    err = await ed.check_error("edit_vfx", path=SLASH, expect_rev=rev + 7,
                               ops=[{"op": "retime", "layer": ribbon["id"], "duration": 0.5}])
    ed.check_in("get_vfx", err, "read again")
    ed.check_in("Nothing was applied.", err)
    ed.check(file_bytes(ed, SLASH) == before, "a stale rev writes nothing")
    steps_before = await steps(ed)
    dry = await ed.call("edit_vfx", path=SLASH, expect_rev=rev, dry_run=True,
                        ops=[{"op": "retime", "layer": ribbon["id"], "duration": 0.5}])
    ed.check_eq(dry.get("dry_run"), True)
    ed.check_eq(dry["changed"], True, "the edit would change it")
    ed.check(file_bytes(ed, SLASH) == before, "a dry run writes nothing")
    ed.check_eq(await steps(ed), steps_before, "and makes no undo step")
    ed.check_eq((await ed.call("get_vfx", path=SLASH))["rev"], rev)


async def test_one_step_and_undo_restores_bytes(ed: Editor):
    """AC28: one call, one step; undo restores the .vfx byte for byte and removes the .titleart it made."""
    await setup(ed)
    ribbon = await first_layer(ed, SLASH, "ribbon")
    before = file_bytes(ed, SLASH)
    steps_before = await steps(ed)
    done = await ed.call("edit_vfx", path=SLASH, ops=[
        {"op": "set", "layer": ribbon["id"], "values": {"width": 1.3}},
        {"op": "add_layer", "type": "lettering", "text": "BAM", "template": "sfx/impact"}])
    ed.check_eq(done["changed"], True)
    ed.check_eq(await steps(ed), steps_before + 1, "one undo step")
    titles = done.get("titles") or []
    ed.check_eq(len(titles), 1, f"a title for the Lettering layer: {done}")
    title = titles[0]["path"]
    ed.check((ed.project / title).exists(), f"{title} written in the same step")
    ed.check(file_bytes(ed, SLASH) != before, "the effect changed")
    await ed.call("undo", scope="project")
    ed.check(file_bytes(ed, SLASH) == before, "undo restores the .vfx byte for byte")
    ed.check(not (ed.project / title).exists(), "undo removes the .titleart it created")
    ed.check_eq(await steps(ed), steps_before)


async def test_preview_repeats_and_changes_nothing(ed: Editor):
    """AC29: the same bytes twice. AC30: the scene, the files and the undo histories stay as they were."""
    s = await setup(ed)
    tree = await ed.call("get_scene_tree", scene=s["scene"])
    project_steps, timeline_steps = await steps(ed), await steps(ed, "timeline")
    before = file_bytes(ed, SLASH)
    args = {"path": SLASH, "frames": 3}
    first = await ed.call_raw("preview_vfx", args)
    second = await ed.call_raw("preview_vfx", args)
    ed.check(not first.is_error and first.images, f"preview: {first.text[:400]}")
    ed.check(first.images[0][0] == second.images[0][0], "the same request gives the same filmstrip bytes")
    ed.check_eq(first.value["state_hash"], second.value["state_hash"])
    ed.check_eq(len(first.value["image"]["cells"]) >= 3, True, "a cell per time")
    ed.check_eq(len(first.value["frame_stats"]), first.value["frames"], "measured stats for every rendered frame")
    ed.check(first.value["totals"]["pixels"]["max_coverage"] > 0, f"the filmstrip is not empty: {first.value['totals']}")
    ed.check("estimate" in first.text, "cost is labelled an estimate (R97)")
    report = await ed.call("preview_vfx", path=SLASH, frames=0)
    ed.check_eq(report["frames"], 0, "frames 0: the report alone")

    tried = await ed.call_raw("preview_vfx", {"path": SLASH, "frames": 2,
                                              "try": [[{"op": "apply_color_scheme", "scheme": "frost"}],
                                                      {"label": "seed 7", "ops": [{"op": "randomize", "seed": 7}]}]})
    ed.check(not tried.is_error and tried.images, f"try: {tried.text[:400]}")
    ed.check_eq([r["label"] for r in tried.value["variants"]], ["now", "try 1", "seed 7"])
    rev = (await ed.call("get_vfx", path=SLASH))["rev"]
    compared = await ed.call_raw("preview_vfx", {"path": SLASH, "frames": 2, "compare": f"rev:{rev}"})
    ed.check(not compared.is_error, f"compare: {compared.text[:400]}")
    ed.check_eq(compared.value["compare"]["against"], f"rev:{rev}")

    ed.check(file_bytes(ed, SLASH) == before, "the effect's file is unchanged")
    ed.check_eq(await steps(ed), project_steps, "the project history is unchanged")
    ed.check_eq(await steps(ed, "timeline"), timeline_steps, "the undo timeline is unchanged")
    ed.check_eq(await ed.call("get_scene_tree", scene=s["scene"]), tree, "the scene is unchanged")


async def test_checks_invisible_and_one_shot_end(ed: Editor):
    """AC29: invisible fails on an empty effect; one_shot_end on a layer that outlives the clip."""
    await setup(ed)
    await ed.call("edit_vfx", path="assets/fx/empty.vfx", create=True)
    empty = await ed.call("preview_vfx", path="assets/fx/empty.vfx", frames=0)
    ed.check_eq(check_of(empty, "invisible")["status"], "FAIL", "an effect with no layer draws nothing")
    ed.check_eq(empty["verdict"], "FAIL")
    failed = await ed.call_raw("preview_vfx", {"path": "assets/fx/empty.vfx", "frames": 0, "fail_on": "fail"})
    ed.check(failed.is_error, "fail_on fail makes a FAIL an error result")

    await ed.call("edit_vfx", path="assets/fx/long.vfx", create=True, ops=[
        {"op": "add_layer", "type": "mesh", "name": "Ring"},
        {"op": "retime", "layer": "Ring", "start": 1.5, "duration": 1.0}])
    long = await ed.call("preview_vfx", path="assets/fx/long.vfx", frames=0)
    row = check_of(long, "one_shot_end")
    ed.check_eq(row["status"], "FAIL", f"the Ring ends at 2.5 s of a 2 s clip: {row}")
    ed.check(any(f["check"] == "one_shot_end" for f in long["fixes"]), f"a ready fix: {long['fixes']}")
    fix = next(f for f in long["fixes"] if f["check"] == "one_shot_end")
    await ed.call("edit_vfx", path="assets/fx/long.vfx", ops=[fix["op"]])
    again = await ed.call("preview_vfx", path="assets/fx/long.vfx", frames=0)
    ed.check_eq(check_of(again, "one_shot_end")["status"], "PASS", "the fix op fixes it")


async def test_bake(ed: Editor):
    """AC25: no output writes nothing; baked is one undo step that undo removes; an edit afterwards makes it stale."""
    await setup(ed)
    folder = ed.project / "assets/fx"
    listing = sorted(p.name for p in folder.iterdir())
    shown = await ed.call_raw("bake_vfx", {"path": SLASH, "frames": 4, "cell": 64})
    ed.check(not shown.is_error and shown.images, f"bake preview: {shown.text[:400]}")
    ed.check_eq(sorted(p.name for p in folder.iterdir()), listing, "without output nothing is written")
    ed.check("size" in shown.value, "sizes against the platform budgets")

    steps_before = await steps(ed)
    baked = await ed.call("bake_vfx", path=SLASH, output="baked", frames=4, cell=64)
    written = baked["written"]
    ed.check_eq(sorted(Path(w).name for w in written), ["slash.vfxbake.json", "slash.vfxbake.png"])
    ed.check_eq(await steps(ed), steps_before + 1, "one undo step")
    for w in written:
        ed.check((ed.project / w).exists(), f"{w} written")
    await ed.call("undo", scope="project")
    for w in written:
        ed.check(not (ed.project / w).exists(), f"undo removes {w}")

    await ed.call("bake_vfx", path=SLASH, output="baked", frames=4, cell=64)
    fresh = await ed.call("preview_vfx", path=SLASH, frames=0)
    ed.check_eq(check_of(fresh, "stale_bake")["status"], "PASS", "a bake as new as its effect")
    await ed.call("edit_vfx", path=SLASH, ops=[{"op": "set", "values": {"seed": 9}}])
    stale = await ed.call("preview_vfx", path=SLASH, frames=0)
    ed.check_eq(check_of(stale, "stale_bake")["status"], "WARN", "editing the effect makes its bake stale")


async def test_outside_edit_and_file_tools(ed: Editor):
    """AC43: an edit on disk shows in external_changes, the document reloads and so does a scene's live instance;
    read_file and write_file take .vfx."""
    s = await setup(ed)
    read = await ed.call_raw("read_file", {"path": SLASH})
    ed.check(not read.is_error and "jasperengine.vfx" in read.text, f"read_file reads a .vfx: {read.text[:300]}")
    host = (await ed.call("create_entity", scene=s["scene"], name="FxLiveHost"))["entity_id"]
    await ed.call("add_component", scene=s["scene"], entity=host, component="visualeffect",
                  values={"visualeffect": {"effect": SLASH, "playOnAwake": False}})
    doc = json.loads((ed.project / SLASH).read_text())
    authored = (await ed.call("get_vfx", path=SLASH))["duration"]
    held = await instance_value(ed, "FxLiveHost", "duration", until=lambda d: abs(d - authored) < 1e-3)
    ed.check(abs(held - authored) < 1e-3, f"the instance plays the file: {held} vs {authored}")
    doc["duration"] = 3.25
    (ed.project / SLASH).write_text(json.dumps(doc, indent=2) + "\n")
    r = await ed.call_raw("get_vfx", {"path": SLASH})
    ed.check(not r.is_error, r.text[:300])
    ext = (r.structured or {}).get("external_changes") or {}
    ed.check_in(SLASH, ext.get("changed", []) + ext.get("added", []), f"external_changes: {ext}")
    ed.check_eq(r.value["duration"], 3.25, "get_vfx reads the new text")
    live = await instance_value(ed, "FxLiveHost", "duration", until=lambda d: abs(d - 3.25) < 1e-3)
    ed.check(abs(live - 3.25) < 1e-3, f"the scene's live instance plays the new document: duration {live}, before {held}")

    doc["duration"] = 2.5
    await ed.call("write_file", path=SLASH, content=json.dumps(doc, indent=2) + "\n")
    ed.check_eq((await ed.call("get_vfx", path=SLASH))["duration"], 2.5, "write_file's text is what get_vfx reads")


async def test_scene_mode_and_looks_change_no_scene(ed: Editor):
    """AC30: preview_vfx mode scene leaves the scene, its settings and the undo histories as they were. AC23: a Look
    given to preview_vfx, and the effect's preview.look, restyle the preview only: the scene's post-processing stays."""
    s = await setup(ed)
    host = (await ed.call("create_entity", scene=s["scene"], name="FxPreviewHost"))["entity_id"]
    await ed.call("add_component", entity=host, component="visualeffect", values={"visualeffect": {"effect": SLASH}})
    tree = await ed.call("get_scene_tree", scene=s["scene"])
    values = await ed.call("get_entity", entity=host, detail="yaml")
    names = ["post_processing", "post_process"]
    settings = await ed.call("get_scene_settings", scene=s["scene"], names=names)
    project_steps, scene_steps = await steps(ed), await steps(ed, "scene")

    shown = await ed.call_raw("preview_vfx", {"mode": "scene", "scene": s["scene"], "entity": host, "frames": 2})
    ed.check(not shown.is_error and shown.images, f"mode scene: {shown.text[:400]}")
    plain = await ed.call_raw("preview_vfx", {"path": SLASH, "frames": 2})
    looked = await ed.call_raw("preview_vfx", {"path": SLASH, "frames": 2, "look": "look/noir"})
    ed.check(not looked.is_error and looked.images, f"look: {looked.text[:400]}")
    ed.check(looked.images[0][0] != plain.images[0][0], "the Look restyles the filmstrip")
    ed.check(await steps(ed) == project_steps, "previews make no project step")

    await ed.call("edit_vfx", path=SLASH, ops=[{"op": "set_preview", "values": {"look": "look/noir"}}])
    styled = await ed.call_raw("preview_vfx", {"path": SLASH, "frames": 2})
    ed.check(not styled.is_error and styled.images, f"preview.look: {styled.text[:400]}")
    await ed.call("undo", scope="project")

    ed.check_eq(await ed.call("get_scene_tree", scene=s["scene"]), tree, "the scene is unchanged")
    ed.check_eq(await ed.call("get_entity", entity=host, detail="yaml"), values, "the Visual Effect is unchanged")
    ed.check_eq(await ed.call("get_scene_settings", scene=s["scene"], names=names), settings,
                "the scene's post-processing is unchanged")
    ed.check_eq(await steps(ed, "scene"), scene_steps, "the scene history is unchanged")


async def test_video_not_exact_on_the_web(ed: Editor):
    """AC58 (R49): a Media card playing a video warns video_not_exact when the platform is web, and passes elsewhere."""
    await setup(ed)
    clip = "assets/fx/testcard.webm"
    source = harness.REPO / "engine" / "tests" / "htmlui" / "fixtures" / "video" / "testcard-noaudio.webm"
    (ed.project / clip).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, ed.project / clip)
    path = "assets/fx/video_card.vfx"
    await ed.call("edit_vfx", path=path, create=True, ops=[
        {"op": "add_layer", "type": "media", "name": "Card", "values": {"source": clip}}])
    web = await ed.call("preview_vfx", path=path, frames=0, platform="web")
    row = check_of(web, "video_not_exact")
    ed.check_eq(row["status"], "WARN", f"a video card on the web: {row}")
    ed.check_in("Card", json.dumps(row), "the row names the layer")
    desktop = await ed.call("preview_vfx", path=path, frames=0, platform="desktop")
    ed.check_eq(check_of(desktop, "video_not_exact")["status"], "PASS", "frame-exact off the web")


async def test_keyed_time_scrubs_in_edit_mode(ed: Editor):
    """AC15 (R27): an animation clip keying visualeffect.time seeks the instance in Edit mode; stopping the preview
    leaves the saved Time as it was. Red control: with PropertyBindings' visualEffectTimeKeyed hook removed the
    instance stays at 0 and the two seeks read the same time."""
    s = await setup(ed)
    await ed.call("tool_groups", enable=["animation"])
    clip = "assets/anim/vfx_scrub.anim"
    await ed.call("create_entity", scene=s["scene"], name="FxKeyed")
    await ed.call("add_component", scene=s["scene"], entity="FxKeyed", component="visualeffect",
                  values={"visualeffect": {"effect": SLASH, "playOnAwake": False}})
    got = await ed.call("edit_animation", scene=s["scene"], clip=clip, create={}, root="FxKeyed", length=1.0, tracks=[
        {"path": "", "channel": "property", "component": "visualeffect", "property": "time",
         "keys": [{"time": 0, "value": 0}, {"time": 1, "value": 1}]},
    ])
    bindings = got.get("bindings") or {}
    ed.check(bindings.get("resolved") == bindings.get("total") == 1, f"visualeffect.time binds: {bindings!r}")
    await ed.call("add_component", scene=s["scene"], entity="FxKeyed", component="animationplayer",
                  values={"animationplayer": {"clips": [{"clip": clip}], "playAutomatically": False}})
    saved = (await ed.call("get_entity", scene=s["scene"], entity="FxKeyed", components=["visualeffect"],
                           properties=["time"]))["components"]["visualeffect"]["time"]
    ed.check_eq(await lua(ed, "return object('FxKeyed'):getVisualEffect().time"), [0], "unkeyed, the instance waits at 0")
    try:
        times = []
        for at in (0.25, 0.75):
            await ed.call("preview_animation", scene=s["scene"], animation="FxKeyed", action="seek", time=at)
            previous = times[-1] if times else 0.0
            times.append(await instance_value(ed, "FxKeyed", "time", until=lambda t, p=previous: t > p + 0.05))
        ed.check(0.0 < times[0] < times[1] <= 1.0, f"the keyed time seeks the instance: {times}")
        ed.check(times[1] - times[0] > 0.2, f"each seek shows its own time: {times}")
        ed.check_eq((await ed.call("editor_status"))["playing"], False, "all in Edit mode")
    finally:
        await ed.call("preview_animation", scene=s["scene"], animation="FxKeyed", action="stop")
    after = (await ed.call("get_entity", scene=s["scene"], entity="FxKeyed", components=["visualeffect"],
                           properties=["time"]))["components"]["visualeffect"]["time"]
    ed.check_eq(after, saved, "stopping the preview restores the authored Time")


async def render_counts(ed: Editor) -> tuple[int, int]:
    stats = await ed.call("get_render_stats", view="game")
    ed.check(stats["drawn"], f"the Game view drew: {stats}")
    return stats["passes"], stats["draw_calls"]


async def test_flash_costs_one_draw_only_while_live(ed: Editor):
    """AC19 (R34, R53): in Play, an idle Visual Effect (nothing live) leaves the passes and draws as they are; a live
    Flash adds exactly one draw to the pass that writes the view and no pass; once stopped the frame is as before. A
    Flash played while a Screen Transition runs leaves the transition running to its end. The game runs free at a
    fixed frame rate (not auto_pause): a held frame runs no update, so no Screen request reaches its screen pass. The
    editor's Pause, a Step and Resume keep drawing the live Flash."""
    await setup(ed)
    flash = "assets/fx/flash.vfx"
    # a looping Flash at a steady amount: live on every frame while it plays
    await ed.call("edit_vfx", path=flash, create=True, ops=[
        {"op": "set", "values": {"duration": 1.0, "loop": True}},
        {"op": "add_layer", "type": "screen", "name": "Flash",
         "values": {"flashAmount": 1.0, "flashCurve": [[0, 1, 0, 0], [1, 1, 0, 0]], "shakeAmplitude": 0}},
        {"op": "retime", "layer": "Flash", "start": 0, "duration": 1.0}])
    made = await ed.call("create_scene", name="VfxFlash", type="3D", path="scenes/VfxFlash")
    sid = made["scene"]["id"]
    await ed.call("create_entity", scene=sid, name="Flasher")
    await ed.call("add_component", scene=sid, entity="Flasher", component="visualeffect",
                  values={"visualeffect": {"effect": flash, "playOnAwake": False}})
    await ed.call("save_scene", scene=sid)
    await ed.call("play", action="start", scene=sid, fixed_fps=30, auto_pause=False)
    try:
        await ed.call("wait", frames=10)
        idle = await render_counts(ed)
        await lua(ed, "object('Flasher'):getVisualEffect():play(); return true", edit_mode=False)
        live = idle
        # the screen program may still be being made on the first frames: wait for the frame that draws it
        for _ in range(40):
            await ed.call("wait", frames=3)
            live = await render_counts(ed)
            if live != idle:
                break
        ed.check_eq(live[0], idle[0], f"a live Flash adds no pass: idle {idle}, live {live}")
        ed.check_eq(live[1], idle[1] + 1, f"a live Flash is one draw: idle {idle}, live {live}")
        # a paused Play draws the frame it paused on, its live Flash too, and Step and Resume go on with it
        # (owner decision 2026-12-08: the Pause put Visual Effects in Edit mode, which draws none)
        await ed.call("play", action="pause")
        at = await instance_value(ed, "Flasher", "time")
        # editor frames, the paused game's frames (a wait would step it)
        await ui_input.frames(ed, 8)
        ed.check_eq(await render_counts(ed), live, "a paused Play still draws the live Flash")
        ed.check_eq(await instance_value(ed, "Flasher", "time"), at, "and its time holds")
        await ed.call("play", action="step", frames=1)
        ed.check_eq(await render_counts(ed), live, "a Step draws it")
        await ed.call("play", action="resume")
        await ed.call("wait", frames=3)
        ed.check_eq(await render_counts(ed), live, "and so does the resumed Play")
        await lua(ed, "object('Flasher'):getVisualEffect():stop(); return true", edit_mode=False)
        await ed.call("wait", frames=5)
        ed.check_eq(await render_counts(ed), idle, "stopped, nothing is live: the frame is as before")

        # a Flash never interrupts a running Screen Transition
        await lua(ed, "trHandle = Transition.play('fade', 2.0); return true", edit_mode=False)
        await ed.call("wait", frames=6)
        before = (await lua(ed, "return trHandle.progress", edit_mode=False))[0]
        await lua(ed, "object('Flasher'):getVisualEffect():play(); return true", edit_mode=False)
        await ed.call("wait", frames=6)
        during = await lua(ed, "return trHandle.progress, Transition.active, trHandle:isDone()", edit_mode=False)
        ed.check(during[0] > before and during[1] and not during[2], f"the transition goes on under the Flash: {before} -> {during}")
        waited = await ed.call_raw("wait", {"until": "trHandle:isDone()", "timeout_seconds": 60})
        ed.check(not waited.is_error, f"the transition ends: {waited.text[:300]}")
        ed.check_eq(await lua(ed, "return trHandle.progress, Transition.active", edit_mode=False), [1, False],
                    "it ran to its end, not stopped")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
        await ed.call("select_scene", scene=S["scene"])


BALL = "assets/fx/ball.vfx"
FLAT = [[0, 1, 0, 0], [1, 1, 0, 0]]
# a small additive sphere that does not change over its clip (no pattern, no motion, colour by v): every frame the same
BALL_VALUES = {"shape": "sphere", "size": [0.6, 0.6, 0.6], "pattern": "none", "distortion": 0, "additive": 1, "gradientSource": "v",
               "sizeCurve": FLAT, "visibilityCurve": FLAT, "spin": 0, "wobble": 0}


async def ball_effect(ed: Editor, path: str = BALL, extra: list | None = None, ball: dict | None = None) -> str:
    if not (ed.project / path).exists():
        await ed.call("edit_vfx", path=path, create=True, ops=[
            {"op": "set", "values": {"duration": 1.0}},
            {"op": "add_layer", "type": "mesh", "name": "Ball", "values": {**BALL_VALUES, **(ball or {})}},
            {"op": "retime", "layer": "Ball", "start": 0, "duration": 1.0},
            *(extra or [])])
    return path


def alpha_at(image, x: int, y: int) -> int:
    width = image[0]
    return image[2][(y * width + x) * 4 + 3]


def cell_of(image, x0: int, y0: int, w: int, h: int):
    """(w, h, rgba) of the rectangle at (x0, y0)"""
    width = image[0]
    out = bytearray()
    for y in range(y0, y0 + h):
        start = (y * width + x0) * 4
        out += image[2][start:start + w * 4]
    return w, h, out


async def test_bake_alpha_matches_the_oracle(ed: Editor):
    """AC24 (R44, R45, D20): the written sheets read back here, against what their names and indexes promise. The
    oracle is this file's reading of the PNGs (straight alpha, particle_sheet_ref's cells), not the editor's code."""
    await setup(ed)
    await ball_effect(ed)

    # the Sprite Sheet: its grid is its name, cell by cell; transparent away from the ball, its additive glow kept
    sheet = await ed.call("bake_vfx", path=BALL, output="sprite_sheet", frames=4, cell=64)
    png = next(w for w in sheet["written"] if w.endswith(".png"))
    named = re.search(r"@(\d+)x(\d+)\.png$", png)
    ed.check(named, f"a Sprite Sheet is named <name>@WxH.png: {png}")
    w, h = int(named.group(1)), int(named.group(2))
    ed.check_eq([w, h], sheet["cell"], "the name's cell is the bake's")
    image = pngdiff.decode((ed.project / png).read_bytes())
    columns, rows = sheet["sheet"]["columns"], sheet["sheet"]["rows"]
    ed.check_eq(image[:2], (columns * w, rows * h), "the image is whole cells of the named size, no gutters")
    ed.check(columns * rows >= sheet["frames"] == 4, f"a cell per frame: {sheet}")
    for k in range(columns * rows):
        cell = ref.cell(image, columns, rows, k)
        empty, alphas, _ = ref.coverage(cell)
        if k >= sheet["frames"]:
            ed.check_eq(len(alphas), 0, f"cell {k} after the last frame is empty")
            continue
        ed.check(alphas, f"frame {k} holds the ball")
        ed.check(empty > 0, f"frame {k} is transparent around it: {empty} of {w * h} pixels")
        corners = [alpha_at(cell, x, y) for x, y in ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1))]
        ed.check_eq(corners, [0, 0, 0, 0], f"frame {k}: alpha 0 away from the effect")
        ed.check(alpha_at(cell, w // 2, h // 2) > 0, f"frame {k}: the additive ball keeps its alpha at its centre")
    ball_sheet = image

    # Sample the one-second ball twice and the empty tail twice so even after deduplication
    # a gutter separates the cells.
    baked = await ed.call("bake_vfx", path=BALL, output="baked", frames=4, end=3.0, cell=64)
    index_path = next(w for w in baked["written"] if w.endswith(".vfxbake.json"))
    index = json.loads((ed.project / index_path).read_text())
    page = pngdiff.decode((ed.project / index_path.replace(".vfxbake.json", ".vfxbake.png")).read_bytes())
    ed.check_eq(list(page[:2]), index["size"], "the index's size is its image's")
    cells = index["cells"]
    ed.check_eq(len(index["frames"]), index["frame_count"], "a cell per frame in the index")
    ed.check_eq(index["frame_count"], baked["frames"])
    ed.check(all(0 <= f < len(cells) for f in index["frames"]), f"every frame names a cell: {index['frames']} of {len(cells)}")
    ed.check_eq(sorted(set(index["frames"])), list(range(len(cells))), "every cell is a frame's")
    ed.check_eq(len(cells), baked["baked"]["distinct_frames"], "a cell per distinct frame")
    ed.check(1 < len(cells) < len(index["frames"]), f"the ball and empty frames stay distinct and duplicates share cells: {index['frames']}")
    for x, y, cw, ch in cells:
        ed.check(x % 4 == 0 and y % 4 == 0, f"a cell on the 4 px grid: {[x, y]}")
        ed.check_eq([cw, ch], index["cell_size"], "every cell is the trimmed size")
        ed.check(x + cw <= page[0] and y + ch <= page[1], f"inside the page: {[x, y, cw, ch]} of {page[:2]}")
    for i, a in enumerate(cells):
        for b in cells[i + 1:]:
            apart = (a[0] + a[2] + 4 <= b[0] or b[0] + b[2] + 4 <= a[0] or a[1] + a[3] + 4 <= b[1] or b[1] + b[3] + 4 <= a[1])
            ed.check(apart, f"4 px gutters between cells {a} and {b}")
    inside = set()
    for x, y, cw, ch in cells:
        inside.update((px, py) for py in range(y, y + ch) for px in range(x, x + cw))
    bleeding = [(x, y) for y in range(page[1]) for x in range(page[0]) if (x, y) not in inside and alpha_at(page, x, y)]
    ed.check_eq(bleeding[:5], [], "nothing drawn in the gutters")

    # a full-screen Flash with the ball: the sheet is the ball's alone (R45), and the bake says the Flash stays live
    flashed = await ball_effect(ed, "assets/fx/ball_flash.vfx", extra=[
        {"op": "add_layer", "type": "screen", "name": "Flash", "values": {"flashAmount": 1.0, "flashCurve": FLAT, "shakeAmplitude": 0}},
        {"op": "retime", "layer": "Flash", "start": 0, "duration": 1.0}])
    with_flash = await ed.call("bake_vfx", path=flashed, output="sprite_sheet", frames=4, cell=64)
    ed.check(any("Flash" in w and "not captured" in w for w in with_flash["warnings"]), f"the bake names the Flash it left out: {with_flash['warnings']}")
    flash_png = next(w for w in with_flash["written"] if w.endswith(".png"))
    flash_sheet = pngdiff.decode((ed.project / flash_png).read_bytes())
    ed.check_eq(flash_sheet[:2], ball_sheet[:2], "the same sheet size")
    worst = max(abs(flash_sheet[2][i] - ball_sheet[2][i]) for i in range(3, len(ball_sheet[2]), 4))
    ed.check(worst <= 2, f"no Flash pixel in the sheet: its alpha differs from the ball's alone by {worst}")
    covered = sum(1 for i in range(3, len(flash_sheet[2]), 4) if flash_sheet[2][i])
    alone = sum(1 for i in range(3, len(ball_sheet[2]), 4) if ball_sheet[2][i])
    ed.check(covered <= alone + 0.01 * flash_sheet[0] * flash_sheet[1], f"the sheet is not flooded: {covered} covered pixels, {alone} without the Flash")

    # Soft Intersection reads scene depth, which a capture has none of: dropped, with a warning
    soft = await ball_effect(ed, "assets/fx/ball_soft.vfx", ball={"softIntersection": 0.5})
    shown = await ed.call("bake_vfx", path=soft, frames=2, cell=64)
    ed.check(any("Soft Intersection" in w and "Ball" in w for w in shown["warnings"]), f"the warning names the layer: {shown['warnings']}")


def h264_ffmpeg() -> str | None:
    """The ffmpeg the editor would find on PATH when it has an H.264 encoder (test_recorder.py's probe), else None"""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        return None
    encoders = subprocess.run([ffmpeg, "-hide_banner", "-encoders"], capture_output=True, text=True, timeout=60).stdout
    names = ("libx264", "h264_nvenc", "h264_qsv", "h264_amf", "libopenh264", "h264_vaapi", "h264_v4l2m2m")
    return ffmpeg if any(name in encoders for name in names) else None


def video_frames(ffmpeg: str, movie: Path) -> int:
    """The frames of a movie's video stream: ffprobe's count, else a decode through ffmpeg's null muxer"""
    ffprobe = shutil.which("ffprobe")
    if ffprobe:
        out = subprocess.run([ffprobe, "-v", "error", "-count_frames", "-select_streams", "v:0", "-show_entries",
                              "stream=nb_read_frames", "-of", "json", str(movie)], capture_output=True, text=True, timeout=120)
        return int(json.loads(out.stdout or "{}")["streams"][0]["nb_read_frames"])
    out = subprocess.run([ffmpeg, "-v", "info", "-i", str(movie), "-map", "0:v:0", "-f", "null", "-"], capture_output=True, text=True, timeout=120)
    found = re.findall(r"frame=\s*(\d+)", out.stderr)
    return int(found[-1]) if found else -1


async def test_bake_video_frames_or_ffmpeg_refusal(ed: Editor):
    """AC25's video half: with FFmpeg (and an H.264 encoder) a video holds fps x duration frames and is one undo step;
    without, the refusal names FFmpeg and nothing is written. Whichever this machine has is asserted."""
    await setup(ed)
    await ball_effect(ed)
    ffmpeg = h264_ffmpeg()
    folder = ed.project / "assets/fx"
    if ffmpeg:
        steps_before = await steps(ed)
        r = await ed.call("bake_vfx", path=BALL, output="video", fps=10, cell=64)
        movie = ed.project / r["written"][0]
        ed.check(movie.is_file(), f"the video is written: {r}")
        ed.check_eq(r["frames"], 10, "10 fps over the 1 s clip")
        ed.check_eq(video_frames(ffmpeg, movie), 10, "the file holds fps x duration frames")
        ed.check_eq(await steps(ed), steps_before + 1, "one undo step")
        await ed.call("undo", scope="project")
        ed.check(not movie.exists(), "undo removes it")
    else:
        listing = sorted(p.name for p in folder.iterdir())
        err = await ed.check_error("bake_vfx", path=BALL, output="video", fps=10, cell=64)
        ed.check_in("FFmpeg", err, "the refusal names FFmpeg")
        ed.check_eq(sorted(p.name for p in folder.iterdir()), listing, "nothing written")


async def test_module_off_passes_where_the_build_has_the_module(ed: Editor):
    """AC52 (R38), the editor half that can be driven: a Lettering layer needs titleart, which this project's build
    includes (its module detection counts every .vfx's needs), so module_off passes."""
    await setup(ed)
    path = "assets/fx/letters.vfx"
    if not (ed.project / path).exists():
        await ed.call("edit_vfx", path=path, create=True, ops=[{"op": "add_layer", "type": "lettering", "text": "POW", "template": "sfx/impact"}])
    row = check_of(await ed.call("preview_vfx", path=path, frames=0), "module_off")
    ed.check_eq(row["status"], "PASS", f"titleart is in the build: {row}")


def shipped_builtins(out: Path) -> set[str]:
    """The built-in images (vfx/patterns, vfx/sprites) an export holds, as files or cooked textures"""
    found = set()
    for p in out.rglob("*"):
        text = p.as_posix()
        for folder in ("vfx/patterns/", "vfx/sprites/"):
            at = text.find(folder)
            if at >= 0 and p.is_file() and p.suffix == ".png":
                found.add(text[at:])
    for index in out.rglob("index.json"):
        if "je-cooked" not in index.as_posix():
            continue
        for name in json.loads(index.read_text()).get("textures", []):
            for folder in ("vfx/patterns/", "vfx/sprites/"):
                at = name.find(folder)
                if at >= 0:
                    found.add(name[at:])
    return found


# a Ribbon's and a Mesh's pattern when the layer leaves it at its default (VfxLayerFields.cpp)
DEFAULT_PATTERN = {"ribbon": "flames", "mesh": "clouds"}
BUILTIN_PATTERNS = {"clouds", "flames", "cells", "sigil", "streaks", "waves", "dots"}


def named_builtins(doc: dict) -> set[str]:
    """The built-in images a shipped .vfx names: its Ribbon and Mesh patterns, and any vfx/... image a layer names"""
    out = set()

    def walk(value):
        if isinstance(value, str) and (value.startswith("vfx/patterns/") or value.startswith("vfx/sprites/")):
            out.add(value)
        elif isinstance(value, dict):
            for item in value.values():
                walk(item)
        elif isinstance(value, list):
            for item in value:
                walk(item)

    for layer in doc.get("layers", {}).values():
        kind = layer.get("type")
        if kind in DEFAULT_PATTERN:
            pattern = layer.get("pattern", DEFAULT_PATTERN[kind])
            if pattern in BUILTIN_PATTERNS:
                out.add(f"vfx/patterns/{pattern}.png")
        walk(layer)
    return out


async def test_build_lists_vfx_shaders_and_export_strips_effects(ed: Editor):
    """AC53 (R56, R105): get_build_info lists the Visual Effects' shader variants; a source export (no compiler run)
    ships each .vfx without its preview and library members and only the built-in images the shipped effects name."""
    s = await setup(ed)
    await ed.call("save_scene", scene=s["scene"])
    await ed.call("edit_build_scenes", action="add", scene=s["scene"])
    await ed.call("edit_build_scenes", action="set_start", scene=s["scene"])
    info = await ed.call("get_build_info", include_shaders=True)
    if info.get("shaders_job_id"):
        job = await job_reply(ed, info["shaders_job_id"])
        ed.check_eq(job.structured["status"], "succeeded", job.text[:300])
        info = await ed.call("get_build_info", include_shaders=True)
    listed = [json.dumps(item).lower() for item in info["shaders"]]
    ed.check(any("vfx_ribbon" in item for item in listed), f"the slash's Ribbon variant: {listed[:40]}")
    ed.check(any("vfxscreen" in item or "vfx_screen" in item for item in listed), f"the screen pass of its Flash: {listed[:40]}")

    out = ed.scratch.root / "vfx-source"
    job = await ed.call("build_project", mode="source", output_dir=str(out), platform="linux", backends=["opengl"],
                        overwrite=True)
    job = await wait_job(ed, job)
    ed.check_eq(job["status"], "succeeded", f"{job.get('message')}")
    shipped = out / "project" if (out / "project").is_dir() else out
    effects = sorted(shipped.rglob("*.vfx"))
    ed.check(any(p.name == "slash.vfx" for p in effects), f"the effects ship: {[p.name for p in effects]}")
    named = set()
    for effect in effects:
        doc = json.loads(effect.read_text())
        ed.check("preview" not in doc and "library" not in doc, f"{effect.name} ships without preview and library: {sorted(doc)}")
        named |= named_builtins(doc)
    ed.check(named, "the shipped effects name built-in images")
    ed.check_eq(sorted(shipped_builtins(shipped)), sorted(named), "only the built-in images the shipped effects name ship")
