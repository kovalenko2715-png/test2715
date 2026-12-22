"""CSS and both anime clocks advance once per recorded frame, including cold UI loads."""

from pathlib import Path

from harness import Editor
import pngdiff

CI = True
EDITOR = {"create": True, "name": "RecorderUiClock"}
TIMEOUT = 900

HTML = """<html><head><style>
body { position: absolute; inset: 0; margin: 0; background: #000; }
.marker { position: absolute; left: 4px; width: 8px; height: 8px; }
#css { top: 8px; background: #f00; animation: slide 3s linear both; }
#ui { top: 40px; background: #0f0; }
#game { top: 72px; background: #00f; }
#steps { top: 104px; background: #ff0; animation: slide 3s steps(90, jump-end) both; }
@keyframes slide { from { left: 4px; } to { left: 94px; } }
</style></head><body><div id="css" class="marker"></div>
<div id="ui" class="marker"></div><div id="game" class="marker"></div>
<div id="steps" class="marker"></div></body></html>
"""

# a Game Time document (S93 Update Mode): its CSS runs on the game clock, which a recording advances too
GAME_HTML = """<html><head><style>
body { position: absolute; inset: 0; margin: 0; }
#gamecss { position: absolute; left: 4px; top: 120px; width: 8px; height: 8px; background: #f0f;
           animation: slide 3s linear both; }
@keyframes slide { from { left: 4px; } to { left: 94px; } }
</style></head><body><div id="gamecss"></div></body></html>
"""

SCRIPT = """---@class RecordedUiClock : ScriptInstance
local RecordedUiClock = { properties = {} }
function RecordedUiClock:init()
    local doc = UIDocument(self.scene, self.entity)
    recordedUiClockDocument = doc
    recordedUiClockWentBack = false
    self.css = doc:getElementById('css')
    RegisterEngineEvent(self, 'onUpdate')
    anime.animate(doc:getElementById('ui'), { translateX = 90, duration = 3000, ease = 'linear' })
    anime.animate(doc:getElementById('game'), { translateX = 90, duration = 3000, ease = 'linear', clock = 'game' })
end
function RecordedUiClock:onUpdate()
    local x = tonumber((self.css.style:getPropertyValue('left'):gsub('px', '')))
    if x and self.previousCss and x < self.previousCss - 0.01 then recordedUiClockWentBack = true end
    self.previousCss = x
end
return RecordedUiClock
"""


def centre(image: tuple[int, int, bytearray], channel: int, first_row: int) -> float:
    width, height, rgba = image
    xs = []
    for y in range(first_row, min(height, first_row + 8)):
        for x in range(width):
            p = (y * width + x) * 4
            matches = (rgba[p] > 200 and rgba[p + 1] < 50 and rgba[p + 2] > 200) if channel == 4 else (
                rgba[p] > 200 and rgba[p + 1] > 200 and rgba[p + 2] < 50) if channel == 3 else (
                rgba[p + channel] > 200 and all(rgba[p + c] < 50 for c in range(3) if c != channel))
            if matches:
                xs.append(x)
    return sum(xs) / len(xs) if xs else -1.0


async def test_recorded_css_and_anime_clocks_repeat_at_exact_steps(ed: Editor):
    await ed.call("set_project_settings", values={"graphics.canvas_width": 128, "graphics.canvas_height": 128})
    scene = (await ed.call("create_scene", name="RecordedUi", type="UI", path="scenes/RecordedUi"))["scene"]["id"]
    await ed.call("write_file", path="assets/ui/recorded.html", content=HTML)
    entity = (await ed.call("create_entity", scene=scene, type="ui_document", name="Animated"))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=entity, values={"uidocument": {"filename": "assets/ui/recorded.html"}})
    await ed.call("create_script", kind="lua", name="RecordedUiClock", content=SCRIPT, scene=scene, entity=entity)
    await ed.call("write_file", path="assets/ui/recorded_game.html", content=GAME_HTML)
    await ed.call("create_ui_document", scene=scene, html="assets/ui/recorded_game.html", name="GameTime", sort_order=10,
                  properties={"update_mode": "game"})
    await ed.call("save_scene", scene=scene)
    recordings = []
    for take in range(2):
        # Different edit-time progress must have no effect on a fresh recording's CSS origin.
        await ed.call("screenshot", view="game")
        out = ed.scratch.root / f"ui-take-{take}"
        result = await ed.call("record_game", frames=16, fps=30, format="png", width=128, height=128,
                               output=str(out), exit_play=True, timeout_seconds=600)
        ed.check_eq(result["frames"], 16, "every requested frame was recorded")
        files = [Path(path) for path in result["files"]]
        ed.check_eq(len(files), 16)
        frames = [path.read_bytes() for path in files]
        recordings.append(frames)
        steps = (1, 3, 9, 15)
        decoded = {i: pngdiff.decode(frames[i]) for i in (0, *steps)}
        for channel, top in ((0, 8), (1, 40), (2, 72), (3, 104), (4, 120)):
            first = centre(decoded[0], channel, top)
            ed.check(first >= 0, f"clock {channel} marker exists")
            ed.check(abs(first - 7.5) <= 0.6, f"clock {channel} starts at its initial value in frame zero: {first}")
            for index in steps:
                position = centre(decoded[index], channel, top)
                ed.check(abs(position - first - index) <= 0.6,
                         f"clock {channel}, frame {index}: moved {position - first}, expected {index}")
    ed.check_eq(sum(a == b for a, b in zip(*recordings)), 16,
                "CSS and both anime clocks produce byte-identical repeated recordings")

    # A newly observed Play session must not replace the recorder's timestep with the
    # MCP clock retained from an earlier call. Poll while it records so the monitor runs.
    owned_job = None
    owned_state = None
    try:
        await ed.call("play", action="set", fixed_fps=60, auto_pause=False)
        started = await ed.call("record_game", frames=64, fps=30, format="png", width=128, height=128,
                                output=str(ed.scratch.root / "ui-clock-owner"), exit_play=False, wait=False)
        owned_job = started["job_id"]
        ed.check(started["status"] in ("running", "pending"), "the clock monitor overlaps an active recording")
        await ed.call("wait", frames=3)
        owned_state = await ed.call("get_job", job_id=owned_job)
        ed.check(owned_state["status"] in ("running", "pending"), "the monitor observes the recorder before it completes")
        await ed.call("play", action="set", fixed_fps=60, auto_pause=True)
        capture_state = await ed.call("get_play_state")
        ed.check_eq(capture_state["state"], "playing", "the auto-pause check overlaps a running capture")
        ed.check_eq(capture_state["time"]["auto_pause"], True, "MCP auto-pause remains configured during capture")
        ed.check_eq(capture_state["time"]["fixed_fps"], 60, "the conflicting MCP rate remains configured during capture")
        for _ in range(256):
            owned_state = await ed.call("get_job", job_id=owned_job)
            if owned_state["status"] not in ("running", "pending"):
                break
            await ed.call("get_play_state")
        ed.check_eq(owned_state["status"], "succeeded", "the recorder completes under MCP auto-pause without advancing calls")
        result = owned_state["result"]
        by_frame = {int(Path(path).stem.rsplit("_", 1)[1]): Path(path).read_bytes() for path in result["files"]}
        first = centre(pngdiff.decode(by_frame[0]), 2, 72)
        ed.check(first >= 0, "the game-clock marker exists in the ownership take")
        for index in (3, 9, 15):
            position = centre(pngdiff.decode(by_frame[index]), 2, 72)
            ed.check(abs(position - first - index) <= 0.6,
                     f"recorder fps=30 owns GAME despite MCP fps=60, frame {index}: moved {position - first}")
        ed.check_eq(result["frames"], 64, "the ownership take records every requested frame")
        ed.check_eq(len(result["files"]), 64, "the ownership take saves every requested frame")
        restored = await ed.call("eval_lua", code="return Time.captureDeltaTime")
        ed.check(abs(restored["values"][0] - 1 / 60) < 1e-9,
                 f"the deferred MCP clock applies after capture leaves Play running: {restored}")
        after_capture = await ed.call("get_play_state")
        ed.check_eq(after_capture["state"], "playing", "the ownership take leaves Play running")
        ed.check(after_capture["time"]["held"], "MCP auto-pause resumes after capture releases its clock")

        # Advance the running UI clock by two seconds before creating the unrelated
        # animation. Only the epoch matters here, so use coarse fixed steps.
        await ed.call("play", action="set", fixed_fps=4, auto_pause=False)
        await ed.call("wait", game_seconds=2.0)
    finally:
        if owned_job and (owned_state is None or owned_state["status"] in ("running", "pending")):
            await ed.call("cancel_job", job_id=owned_job)
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)

    # A fresh take must not reset the shared clock and leave this context behind its old origin.
    unrelated = (await ed.call("create_scene", name="UnrelatedUi", type="UI", path="scenes/UnrelatedUi"))["scene"]["id"]
    await ed.call("write_file", path="assets/ui/unrelated.html", content="""<html><head><style>
        #probe { position:absolute; top:0; left:100px; width:8px; height:8px;
                 animation: epoch 3600s linear both; }
        @keyframes epoch { from { left:100px; } to { left:3600100px; } }
        </style></head><body><div id="probe"></div></body></html>""")
    probe = (await ed.call("create_entity", scene=unrelated, type="ui_document", name="Unrelated"))["entity_id"]
    await ed.call("set_properties", scene=unrelated, entity=probe,
                  values={"uidocument": {"filename": "assets/ui/unrelated.html"}})
    await ed.call("save_scene", scene=unrelated)

    async def probe_x():
        result = await ed.call("inspect_ui", scene=unrelated, entity=probe, selector="#probe", depth=0)
        return result["elements"][0]["box"][0]

    before = await probe_x()
    for _ in range(60):
        if before >= 102:
            break
        await ed.call("wait", frames=1)
        before = await probe_x()
    ed.check(before >= 102, f"the unrelated animation advanced beyond its initial state: {before}")
    await ed.call("select_scene", scene=scene)
    result = await ed.call("record_game", frames=16, fps=30, format="png", width=128, height=128,
                           output=str(ed.scratch.root / "ui-preserves-epoch"), exit_play=True, timeout_seconds=600)
    ed.check_eq(result["frames"], 16, "the epoch-preserving take records every requested frame")
    ed.check_eq(len(result["files"]), 16, "the epoch-preserving take saves every requested frame")
    await ed.call("select_scene", scene=unrelated)
    await ed.call("wait", frames=2)
    after = await probe_x()
    ed.check(after >= before, f"an unrelated UI context keeps its clock origin: {before} -> {after}")
    await ed.call("select_scene", scene=scene)

    # Ending a mid-Play recording must not rewind a running CSS animation.
    await ed.call("play", action="start", scene=scene, fixed_fps=30, auto_pause=False)
    await ed.call("eval_lua", code="recordedUiClockWentBack = false")
    try:
        out = ed.scratch.root / "ui-mid-play"
        result = await ed.call("record_game", frames=16, fps=30, format="png", width=128, height=128,
                               output=str(out), exit_play=False, timeout_seconds=600)
        ed.check_eq(result["frames"], 16, "a mid-Play take records every requested frame")
        ed.check_eq(len(result["files"]), 16, "a mid-Play take saves every requested frame")
        await ed.call("wait", frames=3)
        state = await ed.call("eval_lua", code="return recordedUiClockWentBack")
        ed.check_eq(state["values"], [False], "CSS time never moves backward when a recording ends without exiting Play")

        # Paused gameplay keeps its CSS UI clock running, including while it records.
        await ed.call("play", action="pause", auto_pause=False)
        await ed.call("eval_lua", code="recordedUiClockDocument:getElementById('css'):setStyleProperty('animation-name', 'none')")
        await ed.call("wait", frames=2)
        await ed.call("eval_lua", code="recordedUiClockDocument:getElementById('css'):setStyleProperty('animation-name', 'slide')")
        out = ed.scratch.root / "ui-paused-play"
        result = await ed.call("record_game", frames=16, fps=30, format="png", width=128, height=128,
                               output=str(out), exit_play=False, timeout_seconds=600)
        ed.check_eq(result["frames"], 16, "a paused-Play take records every requested frame")
        ed.check_eq(len(result["files"]), 16, "a paused-Play take saves every requested frame")
        frames = [Path(path).read_bytes() for path in result["files"]]
        ed.check(centre(pngdiff.decode(frames[-1]), 0, 8) - centre(pngdiff.decode(frames[0]), 0, 8) >= 14.0,
                 "paused Play records a moving CSS UI rather than a frozen clock")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)


ONE_SHOT_HTML = """<html><head><style>
body { position: absolute; inset: 0; margin: 0; }
#shot { position: absolute; left: 4px; top: 8px; width: 8px; height: 8px; background: #f00; animation: slide 3s linear both; }
@keyframes slide { from { left: 4px; } to { left: 94px; } }
</style></head><body><div id="shot"></div></body></html>
"""


async def test_play_restarts_one_shot_css_after_edit_mode(ed: Editor):
    """#65: a document's one-shot CSS animation, already run in edit mode, starts again with plain Play (no recorder)."""
    scene = (await ed.call("create_scene", name="OneShotUi", type="UI", path="scenes/OneShotUi"))["scene"]["id"]
    await ed.call("write_file", path="assets/ui/one_shot.html", content=ONE_SHOT_HTML)
    entity = (await ed.call("create_entity", scene=scene, type="ui_document", name="OneShot"))["entity_id"]
    await ed.call("set_properties", scene=scene, entity=entity, values={"uidocument": {"filename": "assets/ui/one_shot.html"}})
    await ed.call("save_scene", scene=scene)

    async def shot_x():
        result = await ed.call("inspect_ui", scene=scene, entity=entity, selector="#shot", depth=0)
        return result["elements"][0]["box"][0]

    edit_x = await shot_x()
    for _ in range(240):
        if edit_x >= 40:
            break
        await ed.call("wait", frames=2)
        edit_x = await shot_x()
    ed.check(edit_x >= 40, f"the animation ran in edit mode: {edit_x}")
    try:
        # held between calls: the UI clock stands at Play's start while we read it
        await ed.call("play", action="start", scene=scene, fixed_fps=30, auto_pause=True)
        play_x = await shot_x()
        ed.check(play_x <= 8, f"Play starts the one-shot animation from its first keyframe: left {play_x}, edit mode had {edit_x}")
        await ed.call("wait", frames=15)
        moved = await shot_x()
        ed.check(moved - play_x >= 10, f"and plays it on: {play_x} -> {moved}")
    finally:
        await ed.call("play", action="stop", fixed_fps=0, auto_pause=False)
