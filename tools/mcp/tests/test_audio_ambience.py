"""Ambience Zones and scattered Sound Events over MCP (docs/specs/ambience-zones.md R18-R23, AC13, AC14):
edit_sound_event's scatter block (set, reported, a range reset, removed, refused with loop), add_component
ambiencezone and set_properties with events by path and GUID, get_play_state's audio.ambience during Play (the
zone, its events, a passed-over zone's reason, a Lua override and Audio.getAmbience), and the Scene view's zone
handle: a drag sets the radius as one undo step (Xvfb, UI probe). Screenshots go to build/test-output/ambience.
"""

from __future__ import annotations

import json

import harness
import ui_input
from audio_refs import write_tone
from harness import Editor

EDITOR = {"create": True, "name": "Audio Ambience", "xvfb": "harness", "ui_probe": True}
CI = True
TIMEOUT = 900

BED = "sounds/forest_bed.soundevent"
BIRDS = "sounds/birds.soundevent"
SHOT_DIR = harness.REPO / "build" / "test-output" / "ambience"
STATE: dict = {}


def on_disk(ed: Editor, path: str) -> dict:
    return json.loads((ed.project / path).read_text())


def zone_of(entity: dict) -> dict:
    return next(v for k, v in entity["components"].items() if k.lower().replace(" ", "").startswith("ambiencezone"))


async def shot(ed: Editor, name: str):
    r = await ed.call_raw("screenshot", {"view": "editor", "max_width": 1600})
    ed.check(not r.is_error and r.images, f"no editor screenshot: {r.text[:300]}")
    SHOT_DIR.mkdir(parents=True, exist_ok=True)
    (SHOT_DIR / f"{name}.png").write_bytes(r.images[0][0])


async def test_scatter_block_of_a_sound_event(ed: Editor):
    write_tone(ed.project / "sounds/hum.wav", seconds=1.0, frequency=120)
    write_tone(ed.project / "sounds/chirp_a.wav", seconds=0.2, frequency=2400)
    write_tone(ed.project / "sounds/chirp_b.wav", seconds=0.2, frequency=3000)
    await ed.call("sync_files")
    await ed.call("tool_groups", enable=["audio"])
    await ed.call("edit_sound_event", path=BED, create=True, values={"mode": "sequence", "clips": ["sounds/hum.wav"], "loop": True})
    made = await ed.call("edit_sound_event", path=BIRDS, create=True, values={
        "mode": "shuffle", "clips": ["sounds/chirp_a.wav", "sounds/chirp_b.wav"], "max_instances": 3,
        "scatter": {"interval_s": [0.3, 0.6], "radius": [4, 9]}})
    STATE["birds_guid"] = made["guid"]
    ed.check_eq(made["values"]["scatter"], {"interval_s": [0.3, 0.6], "radius": [4, 9], "height": [0, 4]},
                "the missing key takes its default")
    ed.check_eq(on_disk(ed, BIRDS)["scatter"], {"interval_s": [0.3, 0.6], "radius": [4, 9], "height": [0, 4]}, "written whole")
    got = await ed.call("edit_sound_event", path=BIRDS, values={"scatter": {"height": [1, 2], "radius": None}})
    ed.check_eq(got["values"]["scatter"], {"interval_s": [0.3, 0.6], "radius": [5, 20], "height": [1, 2]}, "a range reset by null")
    await ed.check_error("edit_sound_event", path=BIRDS, values={"loop": True}, contains="scatter")
    await ed.check_error("edit_sound_event", path=BIRDS, values={"scatter": {"interval_s": [0.01, 1]}}, contains="scatter.interval_s")
    await ed.check_error("edit_sound_event", path=BIRDS, values={"scatter": {"spread": [1, 2]}}, contains="interval_s, radius, height")
    got = await ed.call("edit_sound_event", path=BIRDS, values={"scatter": None})
    ed.check("scatter" not in got["values"], f"null removes the block: {got['values']}")
    ed.check("scatter" not in on_disk(ed, BIRDS), "and from the file")
    await ed.call("undo", scope="timeline")
    ed.check("scatter" in on_disk(ed, BIRDS), "one undo puts it back")


async def test_zone_through_reflection_and_play_state(ed: Editor):
    await ed.call("create_entity", name="Player", type="empty")
    await ed.call("add_component", entity="Player", component="audiolistener")
    await ed.call("create_entity", name="Forest", type="empty")
    await ed.call("add_component", entity="Forest", component="Ambience Zone")
    await ed.call("set_properties", entity="Forest", values={"ambiencezone": {
        "shape": "box", "size": [40, 10, 40], "priority": 2, "fadeTime": 0.5, "events": [BED, STATE["birds_guid"]]}})
    zone = zone_of(await ed.call("get_entity", entity="Forest"))
    ed.check_eq((zone["shape"], zone["priority"], zone["fadeTime"]), ("box", 2, 0.5), f"{zone}")
    ed.check_eq(len(zone["events"]), 2, f"the events: {zone['events']}")
    ed.check(BIRDS in json.dumps(zone["events"]), f"a GUID resolves to its path: {zone['events']}")
    await ed.call("create_entity", name="Meadow", type="empty")
    await ed.call("add_component", entity="Meadow", component="ambiencezone")
    await ed.call("set_properties", entity="Meadow", values={"ambiencezone": {"radius": 30, "events": [BED]}})

    await ed.call("play", action="start", auto_pause=False)
    try:
        # game time, not the wall clock: both events in and their 0.5 s fade done
        await ed.call("wait", until="#Audio.getAmbience().events == 2 and not Audio.getAmbience().fading", game_seconds=10)
        ambience = (await ed.call("get_play_state"))["audio"].get("ambience")
        ed.check(ambience is not None, "audio.ambience during Play")
        ed.check(ambience["zone"]["path"].endswith("Forest"), f"the higher priority plays: {ambience}")
        events = {e["event"]: e for e in ambience["events"]}
        ed.check_eq(set(events), {BED, BIRDS}, f"{ambience['events']}")
        ed.check(events[BED]["state"] == "playing" and abs(events[BED]["volume"] - 1) < 1e-3, f"the bed faded in: {events[BED]}")
        ed.check(events[BIRDS]["scatter"], f"{events[BIRDS]}")
        reasons = {c["zone"]["path"].split("/")[-1]: c["reason"] for c in ambience["candidates"]}
        ed.check_eq(reasons, {"Meadow": "lower_priority"}, f"{ambience['candidates']}")

        got = (await ed.call("eval_lua", code=f"""
            Audio.setAmbience({{"{BED}"}}, {{fade = 0.2}})
            local now = Audio.getAmbience()
            return {{now.override, now.zone ~= nil and now.zone.name or "none"}}"""))["values"][0]
        ed.check_eq(got, [True, "Forest"], "the override holds at once; the zone is read until the next update")
        await ed.call("wait", until="#Audio.getAmbience().events == 1 and not Audio.getAmbience().fading", game_seconds=10)
        ambience = (await ed.call("get_play_state"))["audio"]["ambience"]
        ed.check(ambience["override"] and ambience["zone"] is None, f"{ambience}")
        ed.check_eq([e["event"] for e in ambience["events"]], [BED], "the bed kept, the birds faded out")
        ed.check(all(c["reason"] == "overridden" for c in ambience["candidates"]), f"{ambience['candidates']}")
        got = (await ed.call("eval_lua", code="""
            Audio.setAmbience(nil)
            local zone = GameObject.find('Forest'):getAmbienceZone()
            return {zone.priority, zone.shape == AmbienceZoneShape.BOX, #zone.events}"""))["values"][0]
        ed.check_eq(got, [2, True, 2], "the component's Lua fields")
        await ed.call("wait", until="not Audio.getAmbience().override and Audio.getAmbience().zone ~= nil and not Audio.getAmbience().fading",
                      game_seconds=10)
        ambience = (await ed.call("get_play_state"))["audio"]["ambience"]
        ed.check(not ambience["override"] and ambience["zone"]["path"].endswith("Forest"), f"handed back: {ambience}")
    finally:
        await ed.call("play", action="stop")


async def test_zone_handle_drag_is_one_undo_step(ed: Editor):
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = (await ed.call("create_scene", name="Ambience 2D", type="2d"))["scene"]["id"]
    STATE["scene2d"] = sid
    await ed.call("select_scene", scene=sid)
    await ed.call("create_entity", scene=sid, name="Pond", type="empty", position=[40, 40, 0])
    await ed.call("add_component", scene=sid, entity="Pond", component="ambiencezone")
    await ed.call("set_properties", scene=sid, entity="Pond", values={"ambiencezone": {"radius": 16}})
    await ed.call("set_scene_camera", scene=sid, center=[40, 40], zoom=0.25)
    await ed.call("save_scene", scene=sid, path="scenes/Ambience2D")
    await ed.call("select_entities", scene=sid, entities=["Pond"])
    await ui.frames(6)
    items = {}
    for _ in range(30):
        items = ed.ui_items()
        if "scene.zoneHandle.Pond.radius.x+" in items and "scene.zoneHandle.Pond.radius.x-" in items:
            break
        await ui.frames(2)
    right, left = items.get("scene.zoneHandle.Pond.radius.x+"), items.get("scene.zoneHandle.Pond.radius.x-")
    ed.check(right and left, f"the radius handles are drawn: {sorted(k for k in items if k.startswith('scene.'))}")
    ed.check("scene.zoneHandle.Pond.radius.z+" not in items, "a 2D view has no z handles")
    centre = lambda r: (int((r[0] + r[2]) / 2), int((r[1] + r[3]) / 2))  # noqa: E731
    ppu = (centre(right)[0] - centre(left)[0]) / 32.0
    ed.check(ppu > 0.5, f"the handles are 32 units apart: {left} {right}")
    await shot(ed, "zone-2d-selected")
    history = await ed.call("get_undo_history", scene=sid, scope="scene", limit=200, include_redo=False)
    before = len(history["entries"])

    start = ui.at(list(centre(right)))
    await ui.drag(start, (start[0] + int(8 * ppu), start[1]), steps=10)
    await ui.frames(4)
    radius = zone_of(await ed.call("get_entity", scene=sid, entity="Pond"))["radius"]
    ed.check(abs(radius - 24) <= 1.5 / ppu + 0.5, f"dragged 8 units out: {radius}")
    history = await ed.call("get_undo_history", scene=sid, scope="scene", limit=200, include_redo=False)
    ed.check_eq(len(history["entries"]), before + 1, "one undo step")
    await shot(ed, "zone-2d-dragged")
    await ed.call("undo", scope="scene")
    radius = zone_of(await ed.call("get_entity", scene=sid, entity="Pond"))["radius"]
    ed.check_eq(radius, 16, "undo puts it back")


async def test_zone_and_reverb_gizmos_in_3d(ed: Editor):
    """Evidence: a box zone and a Reverb Zone selected in a 3D scene, and the Inspector of each."""
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = (await ed.call("create_scene", name="Ambience 3D", type="3d"))["scene"]["id"]
    await ed.call("select_scene", scene=sid)
    await ed.call("create_entity", scene=sid, name="Cave", type="empty", position=[0, 0, 0])
    await ed.call("add_component", scene=sid, entity="Cave", component="ambiencezone")
    await ed.call("set_properties", scene=sid, entity="Cave", values={"ambiencezone": {"shape": "box", "size": [6, 3, 4], "events": [BED]}})
    await ed.call("add_component", scene=sid, entity="Cave", component="audioreverbzone")
    await ed.call("set_properties", scene=sid, entity="Cave", values={"audioreverbzone": {"minDistance": 2, "maxDistance": 5}})
    await ed.call("set_scene_camera", scene=sid, position=[9, 7, 11], target=[0, 0, 0])
    await ed.call("select_entities", scene=sid, entities=["Cave"])
    await ui.frames(8)
    items = ed.ui_items()
    for name in ("size.x+", "size.z-", "minDistance.y+", "maxDistance.x-"):
        ed.check(f"scene.zoneHandle.Cave.{name}" in items, f"{name} is drawn: {sorted(k for k in items if k.startswith('scene.zone'))}")
    await shot(ed, "zone-3d-box-and-reverb")


async def test_sound_event_inspector_scatter_rows(ed: Editor):
    """Evidence: the Sound Event Inspector's Scatter Around Listener rows (R19), the birds event selected in the Project window."""
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ed.call("focus_window", window="project")

    async def project_window() -> dict:
        return (await ed.call("editor_status"))["ui"]["project_window"]

    def middle(rect) -> tuple[int, int]:
        return ui.centre(rect)

    for _ in range(40):
        state = await project_window()
        entry = next((e for e in state.get("entries", []) if e["name"] == "birds.soundevent"), None)
        if entry:
            await ui.click(middle(entry["rect"]))
            await ui.frames(10)
            if "asset.header" in ed.ui_items():
                break
            continue
        folder = next((n for n in state.get("tree", []) if n["path"].rstrip("/").endswith("sounds")), None)
        if folder:
            await ui.click(middle(folder["rect"]))
        else:
            parent = next((n for n in state.get("tree", []) if "arrow" in n and not n["path"].rstrip("/").endswith("sounds")), None)
            if parent:
                await ui.click(ui.at(parent["arrow"]))
        await ui.frames(4)
    state = await project_window()
    ed.check("asset.header" in ed.ui_items(), f"the Sound Event is in the Inspector: tree {[n['path'] for n in state.get('tree', [])]}, "
             f"entries {[e['name'] for e in state.get('entries', [])]}")
    await shot(ed, "sound-event-scatter-rows")


async def test_scatter_checkbox_is_one_undo_step(ed: Editor):
    """R19: the Sound Event Inspector's Scatter Around Listener checkbox removes the block in one step; undo puts it back
    (the birds event is still selected from the test before)"""
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ui.frames(4)
    box = ed.ui_items().get("soundEvent.scatter")
    ed.check(box, f"the checkbox is drawn: {sorted(k for k in ed.ui_items() if 'soundEvent' in k)}")
    ed.check("scatter" in on_disk(ed, BIRDS), "scattered before")
    await ui.click(ui.at(list(box), ((box[2] - box[0]) / 4, (box[3] - box[1]) / 2)))
    await ui.frames(6)
    ed.check("scatter" not in on_disk(ed, BIRDS), "unticked: the block is gone")
    await ed.call("undo", scope="timeline")
    ed.check("scatter" in on_disk(ed, BIRDS), "one undo step puts it back")


async def test_audio_source_of_a_scattered_event_warns(ed: Editor):
    """R6, R19: the Audio Source Inspector says a scattered event plays one pick there"""
    ui = ui_input.for_editor(ed)
    ui.focus()
    await ed.call("create_entity", name="Bird Source", type="audio_source")
    await ed.call("set_properties", entity="Bird Source", values={"audiosource": {"event": BIRDS}})
    await ed.call("select_entities", entities=["Bird Source"])
    await ed.call("focus_window", window="hierarchy")
    await ed.call("focus_window", window="inspector")
    await ui.frames(6)
    # the row is at the Audio Source's end: scroll the Inspector down until it is drawn
    panel = await ed.ui_rect("inspector")
    ed.check(panel, "the inspector is drawn")
    at = ui.at([int((panel[0] + panel[2]) / 2), int((panel[1] + panel[3]) / 2)])
    for _ in range(40):
        await ui.frames(2)
        if "inspector.audioSource.scatterWarning" in ed.ui_items():
            break
        await ui.wheel(at, 2)
    if "inspector.audioSource.scatterWarning" not in ed.ui_items():
        await shot(ed, "audio-source-scatter-warning-missing")
    ed.check("inspector.audioSource.scatterWarning" in ed.ui_items(),
             f"the warning row is drawn: {sorted(k for k in ed.ui_items() if k.startswith('inspector'))[:40]}")
    await shot(ed, "audio-source-scatter-warning")


async def test_zone_handle_esc_cancels_the_drag(ed: Editor):
    """R20: Esc in the middle of a handle drag puts the radius back, with no undo step"""
    ui = ui_input.for_editor(ed)
    ui.focus()
    sid = STATE["scene2d"]
    await ed.call("select_scene", scene=sid)
    await ed.call("select_entities", scene=sid, entities=["Pond"])
    await ui.frames(6)
    handle = ed.ui_items().get("scene.zoneHandle.Pond.radius.x+")
    ed.check(handle, "the handle is drawn")
    before = len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200, include_redo=False))["entries"])
    start = ui.at([int((handle[0] + handle[2]) / 2), int((handle[1] + handle[3]) / 2)])
    await ui.move(start)
    await ui.press(start)
    for dx in (10, 20, 30, 40):
        await ui.move((start[0] + dx, start[1]))
    moved = zone_of(await ed.call("get_entity", scene=sid, entity="Pond"))["radius"]
    ed.check(moved > 16.5, f"the radius follows the drag: {moved}")
    await ui.key("Escape")
    await ui.release()
    await ui.frames(4)
    ed.check_eq(zone_of(await ed.call("get_entity", scene=sid, entity="Pond"))["radius"], 16, "Esc put it back")
    after = len((await ed.call("get_undo_history", scene=sid, scope="scene", limit=200, include_redo=False))["entries"])
    ed.check_eq(after, before, "no undo step")
