"""A hidden exported Linux game updates without drawing (docs/superpowers/specs/2026-11-04-platform-lifecycle-design.md
D1-D4, AC1-AC2): a real prebuilt player, run as a person runs it (not --headless) on an X server of its own,
logs "Window hidden: updating at 60 Hz without drawing" when its window is unmapped, keeps calling onUpdate and
stops drawing; mapped again it logs "Window visible: drawing again" and draws. The same for
_NET_WM_STATE_HIDDEN, the state mutter sets when it minimizes without unmapping. The probe script quits the
game after the second show.

Set JASPER_SLOW_BUILD=1 to run it: it uses the run's prebuilt glcore runtime (build_cache).
"""

import asyncio
import os
import re
import shutil
import subprocess
import threading

import build_cache
from harness import Editor, Xvfb, skip
from job_result import wait_job

CI = True
PREBUILT_PLAYERS = ["glcore-release"]
EDITOR = {"create": True, "name": "Hidden Player", "env": build_cache.player_env("glcore", "release")}

PROBE = """local HiddenProbe = {}
function HiddenProbe:init()
    self.updates, self.draws, self.shown, self.drawsAtShow = 0, 0, 0, 0
    RegisterEngineEvent(self, "onUpdate")
    RegisterEngineEvent(self, "onDraw")
    RegisterEngineEvent(self, "onVisibilityChanged")
end
function HiddenProbe:onUpdate(dt)
    self.updates = self.updates + 1
    -- Measure a full, uninterrupted second of game time in the new visibility state.
    if not self.clock then
        self.clock, self.firstUpdate, self.firstDraw = 0, self.updates, self.draws
    else
        self.clock = self.clock + Engine.unscaledDeltatime
        if self.clock >= 1 then
            print(string.format("hiddenprobe updates=%d draws=%d visible=%s",
                  self.updates - self.firstUpdate, self.draws - self.firstDraw, tostring(Engine.isVisible)))
            self.clock = nil
        end
    end
    -- the second show, and drawn frames after it: done
    if self.shown >= 2 and self.draws - self.drawsAtShow >= 30 then Engine.quit(0) end
end
function HiddenProbe:onDraw() self.draws = self.draws + 1 end
function HiddenProbe:onVisibilityChanged(visible)
    self.clock = nil
    print("hiddenprobe visibility " .. tostring(visible))
    if visible then self.shown = self.shown + 1; self.drawsAtShow = self.draws end
end
return HiddenProbe
"""

LINE = re.compile(r"hiddenprobe updates=(\d+) draws=(\d+) visible=(\w+)")


class Player:
    def __init__(self, executable: str, cwd, display: str):
        self.env = dict(os.environ, DISPLAY=display)
        self.proc = subprocess.Popen([executable], cwd=cwd, env=self.env, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, text=True)
        self.lines: list[str] = []
        self.changed = threading.Condition()
        self.closed = False
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.proc.stdout:
            with self.changed:
                self.lines.append(line.rstrip("\n"))
                self.changed.notify_all()
        with self.changed:
            self.closed = True
            self.changed.notify_all()

    def wait_line(self, mark: int, text: str, timeout: float = 5.0) -> str:
        with self.changed:
            def match():
                return next((line for line in self.lines[mark:] if text in line), "")
            self.changed.wait_for(lambda: self.closed or match(), timeout)
            return match()

    async def counts(self, mark: int, visible: str, timeout: float = 5.0) -> tuple[int, int]:
        line = await asyncio.to_thread(self.wait_line, mark, "visible=" + visible, timeout)
        sample = LINE.search(line)
        if not sample:
            raise AssertionError(f"no player sample with visible={visible}: {self.lines[-30:]}")
        return int(sample.group(1)), int(sample.group(2))

    def xdo(self, *args: str) -> str:
        return subprocess.run(["xdotool", *args], env=self.env, capture_output=True, text=True, timeout=20).stdout

    def xprop(self, *args: str) -> None:
        subprocess.run(["xprop", *args], env=self.env, capture_output=True, text=True, timeout=20)


async def test_a_hidden_player_updates_without_drawing(ed: Editor):
    if os.environ.get("JASPER_SLOW_BUILD", "") in ("", "0"):
        skip("set JASPER_SLOW_BUILD=1 to build and run a real player (the run builds its prebuilt runtime once)")
    if not shutil.which("xdotool") or not shutil.which("xprop"):
        skip("needs xdotool and xprop")
    await ed.call("create_entity", name="Probe", type="empty")
    await ed.call("create_script", kind="lua", name="HiddenProbe", content=PROBE, entity="Probe")
    await ed.call("create_entity", name="Sprite", type="sprite")
    saved = await ed.call("save_project", untitled_scene_dir="scenes")
    await ed.call("edit_build_scenes", action="set_start", scene=saved["scenes_in_build"][0]["id"])

    await build_cache.player_runtime(ed, "glcore", "release")
    out = ed.scratch.root / "export-hidden-player"
    job = await ed.call("build_project", mode="desktop", output_dir=str(out), method="prebuilt", timeout_seconds=30)
    job = await wait_job(ed, job)
    ed.check_eq(job["status"], "succeeded", f"{job}")

    xvfb = Xvfb()
    display = await asyncio.to_thread(xvfb.start)
    player = Player(job["result"]["executable"], out, display)
    try:
        updates, draws = await player.counts(0, "true", 20.0)
        ed.check(draws > 10, f"visible: the player draws ({updates}, {draws})")
        windows = player.xdo("search", "--name", "Hidden Player").split()
        ed.check(windows, "the player's window")
        window = windows[-1]

        for hide, show, what in (
                (lambda: player.xdo("windowunmap", "--sync", window), lambda: player.xdo("windowmap", "--sync", window),
                 "unmapped"),
                (lambda: player.xprop("-id", window, "-f", "_NET_WM_STATE", "32a", "-set", "_NET_WM_STATE",
                                      "_NET_WM_STATE_HIDDEN"),
                 lambda: player.xprop("-id", window, "-remove", "_NET_WM_STATE"), "_NET_WM_STATE_HIDDEN")):
            mark = len(player.lines)
            hide()
            hidden = await asyncio.to_thread(player.wait_line, mark, "Window hidden: updating at 60 Hz without drawing")
            ed.check(hidden, f"{what}: the hidden line: {player.lines[-20:]}")
            updates, draws = await player.counts(mark, "false")
            ed.check(updates >= 40, f"{what}: the game keeps updating ({updates} in a game second)")
            ed.check_eq(draws, 0, f"{what}: nothing is drawn")
            mark = len(player.lines)
            show()
            shown = await asyncio.to_thread(player.wait_line, mark, "hiddenprobe visibility true")
            ed.check_eq(shown, "hiddenprobe visibility true", f"{what}: shown again: {player.lines[-20:]}")
        code = await asyncio.to_thread(player.proc.wait, 60)
        ed.check_eq(code, 0, f"the probe quits the game after the second show: {player.lines[-30:]}")
        ed.check(any("Window visible: drawing again" in line for line in player.lines), "the visible line")
    finally:
        if player.proc.poll() is None:
            player.proc.kill()
        xvfb.stop()
