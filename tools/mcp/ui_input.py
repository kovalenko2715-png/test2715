"""Real input for the MCP UI tests: xdotool in the harness's Xvfb, paced by editor frames.

    from ui_input import Ui
    EDITOR = {"xvfb": "harness", ...}          # the harness owns the display xdotool talks to
    ui = Ui(ed)                                # skips the test without xdotool or that display
    item = await ui.find("Apply", window="Inspector")
    await ui.click(ui.centre(item))
    await ui.drag(start, end)
    await ui.key("ctrl+z")

The editor reads X events at the start of a frame and ImGui acts on them in that frame, so every
step here waits for editor frames (Ui.frames), never for wall-clock time alone:
on a loaded host one frame can take a second, and a fixed sleep let the next step start before
the editor had seen the last one (a drag that never started, a press read before its release, a
history row read before its click). Two rules on top of that:
 - a press and its release, and each step of a drag, land in different frames: ImGui starts a
   drag only from a move it sees with the button already down, and a widget never sees a press
   that is released in the same frame;
 - a click waits until ImGui's clock has moved past its double-click time since the previous
   release (DOUBLE_CLICK_SECONDS; ImGui's clock is the wall clock between frames). On a busy host
   frames can come in bursts: two clicks a couple of fast frames apart read as a double click;
 - keys go where the keyboard is: Ui.focus_window returns only once editor_status reports the
   window holding it (focus_window's own `focused: false` first), so a key never lands on a
   window or dialog that took the keys back;
 - a press, a key, a wheel turn and typed text wait until the Loading progress modal is down
   (input_ready): it opens while shaders, textures, models or sounds build, and as a modal it
   holds every input meant for the windows under it. A project's first frames build its assets,
   so on a slow host a test's first click came while it was up.
Positions are window coordinates from the editor (find_ui_item rects, view_rect_in_window, the
rects of editor_status and focus_window), turned into screen points with the window's origin.
"""

from __future__ import annotations

import asyncio
import os
import shutil
import subprocess
import time

from harness import Editor, skip

# ImGui's io.MouseDoubleClickTime is 0.30 s; the margin covers the frame that reads the release
DOUBLE_CLICK_SECONDS = 0.45
# double clicks sent before double_click(until=...) gives up, and the frames each one's effect gets
DOUBLE_CLICK_TRIES = 4
DOUBLE_CLICK_EFFECT_FRAMES = 20
# JASPER_MCP_TEST_SPLIT_DOUBLE_CLICKS=N: the first try of the run's first N double_click calls is sent
# as two clicks 0.7 s apart, which ImGui never counts as one (its double-click time is 0.3 s): what two
# loaded frames between the presses do, made certain, so a test shows whether it survives a lost
# double click (a large N: every call's first one lost)
_split_double_clicks = [int(os.environ.get("JASPER_MCP_TEST_SPLIT_DOUBLE_CLICKS", "0") or 0)]
# frames after an input event: the frame that reads it, and one that draws its effect
SETTLE_FRAMES = 2
# a label no control has: find_ui_item with it only waits its two frames
FRAME_PACER = "##ui_input frame pacer (no such item)"
# the progress modal's window (editor/window/LoadingWindow.cpp), focused while it is up
LOADING_MODAL = "Loading"
# focus_window's windows by the ImGui names editor_status reports for them (windows.focused): any one
# of them holds the keys (graph_editor: the window of the graph's kind). A window not listed is
# checked by focus_window's result and editor_status's dialog only
FOCUSED_NAMES = {
    "scene": ("###Scene",), "animation": ("Animation",), "animator": ("Animator",), "inspector": ("Inspector",),
    "project": ("Project",), "hierarchy": ("Hierarchy",), "console": ("Console",), "particle_effect": ("Particle Effect",),
    "sprite_normals": ("Sprite Normal Map",), "vertex_animation_baker": ("Vertex Animation Baker",),
    "pixel_art_cleanup": ("Pixel Art Cleanup",), "pose_animation": ("Pose Animation",), "undo_history": ("Undo History",),
    "title_designer": ("Title Designer",), "vfx_designer": ("Visual Effect Designer",), "skinning_editor": ("Skinning Editor",),
    "terrain": ("Terrain",), "jobs_memory": ("Jobs & Memory",), "crash_reports": ("Crash Reports",), "systems": ("Systems",),
    "play_mode_changes": ("Play Mode Changes",), "texture_synthesis": ("Texture Synthesis",),
    "graph_editor": ("Graph Editor", "Procedural Material", "Noise Graph", "Dialogue"),
}
# focus_window tries before a test fails naming who holds the keys
FOCUS_TRIES = 100
# frames after the keys are confirmed: what the per-test helpers it replaced waited after focus_window
SETTLE_FOCUS_FRAMES = 6
# a hang guard: a software renderer on a loaded host builds a project's shaders for minutes
LOADING_FRAMES = 6000
# pixels under a revealed section header kept in view (reveal(room=ROOM)): its first lines
ROOM = 120
# a window's visible area ends this far above its rect's bottom (padding, border)
EDGE = 8
# a point this far into a window's vertical scrollbar (ImGui's is 14 px wide at 1x)
SCROLLBAR = 5


class NoState:
    """double_click's until for a double click whose effect nothing observable shows (sent once)"""

    def __init__(self, reason: str):
        if not reason:
            raise ValueError("no_state needs the reason nothing shows the double click's effect")
        self.reason = reason


def no_state(reason: str) -> NoState:
    return NoState(reason)


class Ui:
    """xdotool input in the editor's window, each step followed by editor frames."""

    def __init__(self, ed: Editor, window: str | None = None, window_name: str = "JasperEngine"):
        if not shutil.which("xdotool") or not getattr(ed, "_xvfb", None) or not ed._xvfb.display:
            skip("needs xdotool and the harness's Xvfb (EDITOR = {\"xvfb\": \"harness\", ...})")
        self.ed = ed
        self.env = dict(os.environ, DISPLAY=ed._xvfb.display)
        if window is None:
            windows = self.xdo("search", "--name", window_name).split() or self.xdo("search", "--name", ".").split()
            if not windows:
                skip("no editor window found")
            window = windows[-1]
        self.window = window
        self.origin = (0, 0)
        for line in self.xdo("getwindowgeometry", self.window).splitlines():
            if "Position:" in line:
                x, y = (int(v) for v in line.split("Position:")[1].split("(")[0].strip().split(","))
                self.origin = (x, y)
        self.last_release = 0.0     # time.monotonic() once the frame after the last release ran
        self.buttons_down: set[str] = set()

    # -- plumbing ------------------------------------------------------------------------------

    def xdo(self, *args: str) -> str:
        return subprocess.run(["xdotool", *args], env=self.env, capture_output=True, text=True, timeout=20).stdout

    async def frames(self, count: int = SETTLE_FRAMES) -> None:
        """Waits until the editor has run at least `count` frames (it has read and drawn what was
        sent). Paced with find_ui_item, a read-only call answered two frames after it arrives:
        `wait` is refused while a modal dialog is open or a job runs, and ends with an error when
        the input stops Play, and a test's input must go on in all of those."""
        for _ in range((max(1, count) + 1) // 2):
            await self.ed.call("find_ui_item", label=FRAME_PACER)

    async def settle(self, seconds: float = 0.0, frames: int = SETTLE_FRAMES) -> None:
        """Editor frames, after a minimum of wall-clock time (for what is timed by the clock:
        a tooltip's delay, a key repeat). The frames are what make the input count."""
        if seconds > 0:
            await asyncio.sleep(seconds)
        await self.frames(frames)

    def focus(self) -> None:
        self.xdo("windowactivate", "--sync", self.window)
        self.xdo("windowfocus", "--sync", self.window)

    async def focus_window(self, window: str, expect=None, **args) -> dict:
        """`window` fronted with the keyboard, and the editor's X window focused: returns focus_window's
        result (with `keys_on`, editor_status's name for the window) once editor_status agrees the window
        holds the keys (no dialog open, windows.focused naming it: FOCUSED_NAMES, or `expect(name)` for a
        window it does not list), focusing again while they are elsewhere; then SETTLE_FOCUS_FRAMES, as
        the per-test helpers it replaces waited (a fronted tab's layout, the X focus, and what the test
        changed before are drawn before the next input). Fails naming who holds the keys after FOCUS_TRIES."""
        self.xdo("windowfocus", "--sync", self.window)
        names = FOCUSED_NAMES.get(window)
        # (a "###id" names the window whatever its shown title; any other name is the whole one)
        check = expect or ((lambda focused: any(focused == n or (n.startswith("###") and n in focused) for n in names))
                           if names else (lambda focused: bool(focused)))

        def holds(status: dict) -> bool:
            return status.get("dialog") is None and check(status["windows"]["focused"] or "")

        result, status = {}, {}
        for _ in range(FOCUS_TRIES):
            result = await self.ed.call("focus_window", window=window, **args)
            if result.get("focused") is False:
                # (focus_window saw the keys elsewhere: its `next` names the holder)
                await self.frames()
                continue
            status = await self.ed.call("editor_status")
            if holds(status):
                await self.frames(SETTLE_FOCUS_FRAMES)
                return dict(result, keys_on=status["windows"]["focused"])
            # focus_window said the window has the keys, editor_status a call later disagrees
            print(f"ui_input: focus_window {window} reported the keys, editor_status then named "
                  f"{status['windows']['focused']!r} (dialog {status.get('dialog')!r})", flush=True)
            await self.frames()
        focused, dialog = (status.get("windows") or {}).get("focused"), status.get("dialog")
        holder = f"the dialog {dialog.get('title', dialog) if isinstance(dialog, dict) else dialog!r}" if dialog else repr(focused or "no window")
        self.ed.fail(f"focus_window {window} never got the keys in {FOCUS_TRIES} tries: {holder} holds them"
                     + (f" (focus_window: {result.get('next')})" if result.get("next") else ""))

    # -- positions -----------------------------------------------------------------------------

    def at(self, rect, offset: tuple[float, float] = (0.0, 0.0)) -> tuple[int, int]:
        """Screen point of a window-coordinate rect's corner plus offset ({x, y, ...} or [x, y, ...])."""
        x, y = (rect["x"], rect["y"]) if isinstance(rect, dict) else (rect[0], rect[1])
        return (int(self.origin[0] + x + offset[0]), int(self.origin[1] + y + offset[1]))

    def centre(self, rect) -> tuple[int, int]:
        """Screen point at the centre of a window-coordinate rect."""
        x, y, w, h = ((rect["x"], rect["y"], rect["width"], rect["height"]) if isinstance(rect, dict)
                      else (rect[0], rect[1], rect[2], rect[3]))
        return (int(self.origin[0] + x + w / 2), int(self.origin[1] + y + h / 2))

    async def find(self, label: str, window: str | None = None, *, index: int = 0, frames: int = 60,
                   **args) -> dict | None:
        """The index-th drawn, visible find_ui_item match, once the editor draws it (up to
        `frames` editor frames), or None."""
        query = {"label": label, **args}
        if window:
            query["window"] = window
        for _ in range(max(1, frames // 2)):
            items = [i for i in (await self.ed.call("find_ui_item", **query)).get("items", []) if i.get("visible", True)]
            if len(items) > index:
                return items[index]
            await self.frames(2)
        return None

    async def click_item(self, label: str, window: str | None = None, *, index: int = 0, **args) -> dict:
        item = await self.find(label, window, index=index, **args)
        if item is None:
            self.ed.fail(f"no drawn, visible UI item {label!r}" + (f" in {window}" if window else ""))
        await self.click(self.centre(item.get("rect", item)))
        return item

    async def reveal(self, label: str, window: str | None = None, *, index: int = 0, frames: int = 60,
                     notches: int = 200, room: int = 0) -> dict:
        """The index-th find_ui_item match from the top (then the left), scrolled into view, whole:
        while it is drawn outside its window's visible area or cut at its bottom edge, the wheel
        turns over that window toward it, a few notches a step (up to `notches` in all). Fails when
        it never shows.
        It stops at the first frame the item shows, at the window's bottom edge when it scrolled
        down: `room` pixels (ROOM for a section header) under it are scrolled into view too, or as
        many as the window scrolls, so the lines a header draws under it are not clipped (a clipped
        line is no UIProbe item and no visible find_ui_item match)."""
        query = {"label": label, **({"window": window} if window else {})}
        waited = turned = 0
        last_y = None
        while True:
            items = sorted((await self.ed.call("find_ui_item", **query)).get("items", []),
                           key=lambda i: (i["rect"]["y"], i["rect"]["x"]))
            if len(items) > index:
                item = items[index]
                area, rect = item["window_rect"], item["rect"]
                # drawn whole: a UIProbe item is listed only then, and a row cut at the bottom edge
                # takes a click meant for it on the window's edge
                # (the window's rect: its visible area ends a few pixels above, at the padding)
                cut = rect["y"] + rect["height"] > area["y"] + area["height"] - EDGE
                # (a cut item the wheel no longer moves: the window scrolls no further)
                stuck = cut and last_y == rect["y"]
                last_y = rect["y"] if item.get("visible") else None
                if item.get("visible") and (not cut or stuck or turned >= notches):
                    return await self._room_under(query, index, item, room) if room > 0 else item
                centre = rect["y"] + rect["height"] / 2
                # down (> 0) when it is below the window's middle; a notch scrolls a few rows
                distance = centre - (area["y"] + area["height"] / 2)
                step = 1 if item.get("visible") else max(1, min(8, int(abs(distance) // 60)))
                if turned >= notches:
                    self.ed.fail(f"{label!r} is drawn but never scrolled into view ({turned} notches): {item}")
                # (the base class's wheel and click: a test's subclass may take other arguments)
                await Ui.wheel(self, Ui.centre(self, area), step if distance > 0 else -step)
                turned += step
            else:
                if waited >= frames:
                    self.ed.fail(f"no UI item {label!r} is drawn" + (f" in {window}" if window else ""))
                await self.frames(2)
                waited += 2

    async def _room_under(self, query: dict, index: int, item: dict, room: int) -> dict:
        """The wheel turned down over the item's window until `room` pixels under the item are in
        view, or the window scrolls no further (the item stops moving)."""
        for _ in range(16):
            area, rect = item["window_rect"], item["rect"]
            below = area["y"] + area["height"] - (rect["y"] + rect["height"])
            if below >= room:
                return item
            # a notch scrolls about 5 text lines (ImGui: 5 x the font size, ~80 px); over the window's
            # scrollbar: a scrolling child under its middle would take the notch
            await Ui.wheel(self, Ui.at(self, [area["x"] + area["width"] - SCROLLBAR, area["y"] + area["height"] / 2]),
                           max(1, min(4, int((room - below) // 80) + 1)))
            items = sorted((await self.ed.call("find_ui_item", **query)).get("items", []),
                           key=lambda i: (i["rect"]["y"], i["rect"]["x"]))
            if len(items) <= index or items[index]["rect"]["y"] == rect["y"]:
                return item if len(items) <= index else items[index]
            item = items[index]
        return item

    async def wait_probe(self, name: str, frames: int = 120, notches: int = 200, *, hover: bool = False) -> list:
        """The UIProbe rect [x0, y0, x1, y1] of `name` once the editor draws it whole (up to `frames`
        editor frames). While it is drawn but clipped at its window's edge (the probe's "clipped"),
        the wheel turns over that window toward it: waiting never unclips it. Fails saying which:
        never drawn, or drawn but clipped. With hover=True, aim at the centre and confirm the
        item stayed there across the pointer move before the caller clicks."""
        waited = turned = 0
        clipped = None
        while True:
            state = self.ed.ui_probe_state()
            if name in state.get("items", {}):
                rect = state["items"][name]
                if not hover:
                    return rect
                x0, y0, x1, y1 = rect
                await self._pointer(Ui.at(self, [(x0 + x1) / 2, (y0 + y1) / 2]), frames=2)
                if self.ed.ui_items().get(name) == rect:
                    return rect
                waited += 2
                if waited >= frames:
                    self.ed.fail(f"the UI item {name!r} moved under the pointer for {frames} editor frames")
                continue
            seen = state.get("clipped", {}).get(name)
            if seen and turned < notches:
                x0, y0, x1, y1, cx0, cy0, cx1, cy1 = seen
                if clipped and clipped[:4] == seen[:4] and turned:
                    self.ed.fail(f"the UI item {name!r} is drawn but clipped at its window's edge, and the window scrolls "
                                 f"no further toward it ({turned} notches): item {seen[:4]}, visible area {seen[4:]}")
                clipped = seen
                down = (y0 + y1) / 2 > (cy0 + cy1) / 2
                # a notch scrolls about 75 px: a few at once when it is far (up to 8)
                step = max(1, min(8, int(((y1 - cy1) if down else (cy0 - y0)) // 75) + 1))
                # over the window's scrollbar, right of its visible area: a scrolling child under the
                # middle (a list, a curve) would take the notch
                await Ui.wheel(self, Ui.at(self, [cx1 + SCROLLBAR, (cy0 + cy1) / 2]), step if down else -step)
                # the frame that applies the notch, and the one whose probe shows it
                await self.frames(2)
                turned += step
                continue
            if waited >= frames:
                if seen or clipped:
                    self.ed.fail(f"the UI item {name!r} exists but is clipped at its window's edge after {turned} notches: "
                                 f"item {(seen or clipped)[:4]}, visible area {(seen or clipped)[4:]}")
                self.ed.fail(f"the UI item {name!r} was never drawn ({frames} editor frames)")
            await self.frames(2)
            waited += 2

    async def click_revealed(self, label: str, window: str | None = None, *, index: int = 0, **args) -> dict:
        """reveal() then a click at the item's centre."""
        item = await self.reveal(label, window, index=index)
        await Ui.click(self, Ui.centre(self, item["rect"]), **args)
        return item

    # -- pointer -------------------------------------------------------------------------------

    async def _pointer(self, point: tuple[int, int], frames: int = SETTLE_FRAMES) -> None:
        # what every method here moves with: a subclass may give move() other coordinates
        self.xdo("mousemove", str(int(point[0])), str(int(point[1])))
        await self.frames(frames)

    async def move(self, point: tuple[int, int], frames: int = SETTLE_FRAMES) -> None:
        """To a screen point (at(), centre())."""
        await self._pointer(point, frames)

    async def _clear_double_click(self) -> None:
        wait = DOUBLE_CLICK_SECONDS - (time.monotonic() - self.last_release)
        if wait > 0:
            await asyncio.sleep(wait)
            await self.frames(1)

    async def press(self, point: tuple[int, int] | None = None, button: str = "1") -> None:
        if point is not None:
            await self._pointer(point)
        await input_ready(self.ed)
        await self._clear_double_click()
        self.xdo("mousedown", button)
        self.buttons_down.add(button)
        await self.frames()

    async def release(self, button: str = "1") -> None:
        self.xdo("mouseup", button)
        self.buttons_down.discard(button)
        await self.frames()
        self.last_release = time.monotonic()

    async def click(self, point: tuple[int, int] | None = None, button: str = "1",
                    modifier: str | None = None) -> None:
        """A single click: press and release frames apart, never read as a double click; with
        modifier ("ctrl", "shift", "alt") held from a frame before the press to the release."""
        await self._modifier_down(modifier)
        await self.press(point, button)
        await self.release(button)
        await self._modifier_up(modifier)

    async def _modifier_down(self, modifier: str | None) -> None:
        if modifier:
            self.xdo("keydown", modifier)
            await self.frames(1)

    async def _modifier_up(self, modifier: str | None) -> None:
        if modifier:
            self.xdo("keyup", modifier)
            await self.frames()

    async def double_click(self, point: tuple[int, int] | None = None, button: str = "1", *,
                           until, tries: int = DOUBLE_CLICK_TRIES,
                           effect_frames: int = DOUBLE_CLICK_EFFECT_FRAMES) -> bool:
        """Two clicks inside ImGui's double-click time: both pairs land before the next frame
        (ImGui's queue gives each its own frame, and a double click needs them close in time,
        so this one is timed by the editor, not paced). ImGui counts the second press only if its
        frame clock moved less than its double-click time since the first, and the queue puts two
        frames between them: two frames over 0.15 s (a loaded host) lose the double click, as they
        would a user's.

        `until` (required): an async predicate of the double click's effect. The double click is
        sent again, `tries` times at most, only once `effect_frames` editor frames passed without
        it: a slow effect is waited for, never doubled (a toggle, a rename field). The first
        double click that is taken costs nothing more. ui_input.no_state(reason) for a double
        click whose effect nothing shows: sent once. Returns whether the effect held."""
        if isinstance(until, NoState):
            until = None
        elif until is None or not callable(until):
            raise TypeError("double_click needs until=<async predicate of its effect>, or ui_input.no_state(reason)")
        split = _split_double_clicks[0] > 0
        _split_double_clicks[0] -= split
        for _ in range(max(1, tries)):
            if point is not None:   # again on a resend: the predicate may have moved it
                await self._pointer(point)
            await input_ready(self.ed)
            await self._clear_double_click()
            if split:
                split = False
                self.xdo("click", "--repeat", "2", "--delay", "700", button)
            else:
                self.xdo("click", "--repeat", "2", "--delay", "40", button)
            await self.frames(4)
            self.last_release = time.monotonic()
            if until is None:
                return True
            for _ in range(max(1, effect_frames // 2)):
                if await until():
                    return True
                await self.frames(2)
            print("ui_input: a double click was not taken (a loaded frame pair?), sent again", flush=True)
        return False

    async def drag(self, start: tuple[int, int], end: tuple[int, int], steps: int = 12,
                   release: bool = True, button: str = "1", modifier: str | None = None) -> None:
        """Press at start, move to end a frame per step, release (unless release=False; a
        modifier is then left down too)."""
        await self._modifier_down(modifier)
        await self.press(start, button)
        for k in range(1, steps + 1):
            self.xdo("mousemove", str(int(start[0] + (end[0] - start[0]) * k / steps)),
                     str(int(start[1] + (end[1] - start[1]) * k / steps)))
            await self.frames(1)
        await self.frames()
        if release:
            await self.release(button)
            await self._modifier_up(modifier)

    async def drag_to(self, start: tuple[int, int], dx: float, dy: float, steps: int = 12) -> None:
        """Moves a held button from start by (dx, dy), a frame per step (press first)."""
        for k in range(1, steps + 1):
            self.xdo("mousemove", str(int(start[0] + dx * k / steps)), str(int(start[1] + dy * k / steps)))
            await self.frames(1)
        await self.frames()

    async def wheel(self, point: tuple[int, int] | None, notches: int, modifier: str | None = None) -> None:
        """notches > 0 scrolls down (button 5), < 0 up (button 4); one notch a frame."""
        if point is not None:
            await self._pointer(point)
        await input_ready(self.ed)
        if modifier:
            self.xdo("keydown", modifier)
            await self.frames(1)
        for _ in range(abs(notches)):
            self.xdo("click", "5" if notches > 0 else "4")
            await self.frames(1)
        if modifier:
            self.xdo("keyup", modifier)
        await self.frames()

    # -- keyboard ------------------------------------------------------------------------------

    async def key(self, *keys: str) -> None:
        """Keys and chords ("ctrl+z", "Escape"): a chord's modifiers go down first and up last,
        frames apart (`xdotool key ctrl+z` can land Z's press and Ctrl's release in one frame,
        where Ctrl reads up)."""
        for key in keys:
            await input_ready(self.ed)
            *mods, main = key.split("+")
            for mod in mods:
                self.xdo("keydown", mod)
            if mods:
                await self.frames(1)
            self.xdo("key", main)
            await self.frames(1)
            for mod in reversed(mods):
                self.xdo("keyup", mod)
            await self.frames()

    async def type(self, text: str) -> None:
        await input_ready(self.ed)
        self.xdo("type", "--delay", "40", text)
        await self.frames(max(SETTLE_FRAMES, 2 + len(text) // 8))

    async def release_all(self) -> None:
        """Lets go of every button and modifier a failed test may have left down."""
        for button in ("1", "2", "3"):
            self.xdo("mouseup", button)
        for mod in ("ctrl", "shift", "alt", "super"):
            self.xdo("keyup", mod)
        self.buttons_down.clear()
        await self.frames()


async def frames(ed: Editor, count: int = SETTLE_FRAMES) -> None:
    """Ui.frames without a Ui (no xdotool needed): at least `count` editor frames, also while a
    dialog is open, a job runs or Play stops."""
    for _ in range((max(1, count) + 1) // 2):
        await ed.call("find_ui_item", label=FRAME_PACER)


async def wait_for_idle(ed: Editor, after: int = 0) -> None:
    """Wait for an idle transition without sending input to the editor."""
    await ed.wait_for_stderr(lambda text: text.rfind("JASPER_TEST_EDITOR: idle", after) >
                             text.rfind("JASPER_TEST_EDITOR: active", after))


async def input_ready(ed: Editor, frames: int = LOADING_FRAMES) -> None:
    """Until the editor's windows take real input: the Loading progress modal is not up (it holds a
    press or a key that lands while it is). Editor frames apart; `frames` only guards a hang."""
    focused = None
    for _ in range(max(1, frames // 2)):
        focused = (await ed.call("editor_status"))["windows"]["focused"]
        if focused != LOADING_MODAL:
            return
        await ed.call("find_ui_item", label=FRAME_PACER)
    ed.fail(f"the Loading progress modal stayed up for {frames} editor frames: real input would land on it")


def probe_drawn(ed: Editor, name: str) -> bool:
    """Whether the editor drew the UIProbe item `name` in its last frame, whole or clipped at its
    window's edge: what an absence check asks (a clipped item is not a missing one)."""
    probe = ed.ui_probe_state()
    return name in probe.get("items", {}) or name in probe.get("clipped", {})


TEXT_INPUT = "imgui.text_input"


async def text_input_active(ed: Editor) -> bool:
    """Whether a text field holds the keys (Editor(ui_probe=True)): the state a drag field's double
    click causes, to wait for before typing into it."""
    return TEXT_INPUT in ed.ui_items()


def project_folder_open(ed: Editor, folder: str):
    """double_click's until for a Project window folder: the window lists it. A resend after a slow
    one would land on what the folder lists, so this state, not the entry's absence, is waited for."""
    async def opened() -> bool:
        window = (await ed.call("editor_status"))["ui"].get("project_window") or {}
        return window.get("directory", "").rsplit("/", 1)[-1] == folder
    return opened


def for_editor(ed: Editor) -> Ui:
    """The editor's Ui, made on first use (tests with function helpers share one per editor)."""
    ui = getattr(ed, "_ui_input", None)
    if ui is None:
        ui = Ui(ed)
        ed._ui_input = ui
    return ui
