"""Script lifecycle (script-lifecycle spec 11): init / onEnable / start / onDisable / onDestroy in
editor Play, the runtime script fields of get_runtime_entity, enabling a script while playing,
check_script's lifecycle warnings, and a scene loaded again in Play being built anew. After Stop,
an idle editor finishes cooking the scenes the project's build lacks, and that cook keeps the main
thread's frames short (#1371)."""

import asyncio
import re
import shutil
import tempfile
import time
from pathlib import Path

import harness
from harness import REPO, Editor

EDITOR = {"create": True, "name": "Lifecycle"}
CI_EXCLUDED = ("long-running (about 100 s on a loaded server: a C++ script compiled for Play); "
               "in the full suite (MCP_SUITE=all) on the build servers")
AFTER_PLAYER_BUILDS = "a C++ script built for Play"
# a test's own cap: test_idle_editor_finishes_the_cook_pass plays a project of 101 scenes, whose first start
# reads every closed one (minutes with the nightly's heap checks) before the cook after Stop
TIMEOUT = 1500

LOGGER = """---@class Logger : ScriptInstance
local Logger = {}
function Logger:init()
    lifecycleInits = (lifecycleInits or 0) + 1
    print("lifecycle init " .. self.gameObject.name .. " " .. lifecycleInits)
end
function Logger:onEnable() print("lifecycle enable") end
function Logger:start() print("lifecycle start") end
function Logger:onDisable() print("lifecycle disable") end
function Logger:onDestroy() print("lifecycle destroy") end
function Logger:onApplicationQuit() print("lifecycle quit") end
return Logger
"""


def lifecycle_lines(entries: list[dict], counts: bool = True) -> list[str]:
    lines = [e["message"] for e in entries if e["message"].startswith("lifecycle ")]
    # "lifecycle init <name> <n>": n counts across Play sessions (a Lua global)
    return lines if counts else [" ".join(line.split(" ")[:3]) for line in lines]


async def test_check_script_lifecycle_warnings(ed: Editor):
    code = ("local M = { properties = {{ name = 'enabled', type = 'bool', default = true }} }\n"
            "function M:Update() end\n"
            "function M:onUpdate() end\n"
            "-- function M:Start() end\n"
            "function M:init() end\n"
            "return M\n")
    result = await ed.call("check_script", code=code, language="lua")
    warnings = result.get("warnings", [])
    text = " | ".join(w["message"] for w in warnings)
    ed.check(any(w["line"] == 2 and "Update is never called" in w["message"] and "onUpdate" in w["message"] for w in warnings), text)
    ed.check(any(w["line"] == 3 and "never registered" in w["message"] for w in warnings), text)
    ed.check(any("reserved name" in w["message"] for w in warnings), text)
    ed.check(not any("Start" in w["message"] for w in warnings), "a commented-out method is not reported")
    clean = await ed.call("check_script", code="local M = {}\nfunction M:init() RegisterEngineEvent(self, 'onUpdate') end\n"
                                                "function M:onUpdate() end\nfunction M:start() end\nreturn M\n", language="lua")
    ed.check("warnings" not in clean, f"no warnings for a correct script: {clean.get('warnings')}")


async def test_lifecycle_in_play(ed: Editor):
    await ed.call("eval_lua", code="lifecycleInits = nil", allow_edit_mode=True)
    entity = (await ed.call("create_entity", name="LifeHost", type="empty"))["entity_id"]
    await ed.call("create_script", kind="lua", name="Logger", content=LOGGER, entity=entity)
    await ed.console_since(None)
    await ed.call("play", action="start", auto_pause=True, fixed_fps=60)
    try:
        await ed.call("wait", frames=2)
        lines = lifecycle_lines(await ed.console_since())
        ed.check_eq(lines, ["lifecycle init LifeHost 1", "lifecycle enable", "lifecycle start"], "load order")

        live = await ed.call("get_runtime_entity", entity="LifeHost")
        script = live["scripts"][0]
        ed.check_eq((script["enabled"], script["initialized"], script["started"], script["active_and_enabled"]),
                    (True, True, True, True), f"runtime script fields: {script}")

        # the Inspector / MCP path: onDisable, onEnable at once
        await ed.call("set_runtime_property", entity="LifeHost", component="script", property="scripts[0].enabled", value=False)
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle disable"])
        live = await ed.call("get_runtime_entity", entity="LifeHost")
        ed.check_eq(live["scripts"][0]["active_and_enabled"], False)
        await ed.call("set_runtime_property", entity="LifeHost", component="script", property="scripts[0].enabled", value=True)
        await ed.call("wait", frames=1)
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle enable"], "start ran already")

        # from Lua: self.enabled, deactivating the GameObject
        value = await ed.call("eval_lua", code="local s = object('LifeHost'):getScript('Logger'); s.enabled = false; "
                                                "local was = s.isActiveAndEnabled; s.enabled = true; "
                                                "object('LifeHost'):setActive(false); return was, s.isActiveAndEnabled")
        ed.check_eq(value["values"], [False, False])
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle disable", "lifecycle enable", "lifecycle disable"])
        await ed.call("eval_lua", code="object('LifeHost'):setActive(true)")
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle enable"], "no second init")

        # the scene loaded again is built anew, as in an exported build (old onDestroy first)
        await ed.call("eval_lua", code="SceneManager.loadScene(SceneManager.currentSceneName)")
        await ed.call("wait", frames=3)
        ed.check_eq(lifecycle_lines(await ed.console_since()),
                    ["lifecycle disable", "lifecycle destroy", "lifecycle init LifeHost 2", "lifecycle enable", "lifecycle start"],
                    "reload: the old instance goes, a new one starts")
        count = await ed.call("eval_lua", code="return lifecycleInits, object('LifeHost'):getScript('Logger').isActiveAndEnabled")
        ed.check_eq(count["values"], [2, True])
        live = await ed.call("get_runtime_entity", entity="LifeHost")
        ed.check_eq(live["scripts"][0]["started"], True, "the default scene is the reloaded copy")
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)

    lines = lifecycle_lines(await ed.console_since())
    ed.check_eq(lines, ["lifecycle quit", "lifecycle disable", "lifecycle destroy"], "Play stop quits")
    # the played scene is back to its saved state, with its script
    listed = await ed.call("list_scripts", entity="LifeHost")
    ed.check_eq([s["class_name"] for s in listed["scripts"]], ["Logger"])
    await ed.check_alive()


async def test_disabled_and_inactive_scripts(ed: Editor):
    scene = (await ed.call("create_scene", name="Disabled", type="2d"))["scene"]["id"]
    host = (await ed.call("create_entity", name="OffHost", type="empty"))["entity_id"]
    asleep = (await ed.call("create_entity", name="Asleep", type="empty"))["entity_id"]
    await ed.call("create_script", kind="lua", name="Logger2", content=LOGGER.replace("Logger", "Logger2"), entity=host)
    await ed.call("attach_script", entity=asleep, path="Logger2.lua")
    await ed.call("update_script_entry", entity=host, enabled=False)
    await ed.call("set_entity_state", entity=asleep, active=False)
    await ed.console_since(None)
    await ed.call("play", action="start", scene=scene, auto_pause=True, fixed_fps=60)
    try:
        await ed.call("wait", frames=2)
        ed.check_eq(lifecycle_lines(await ed.console_since(), False), ["lifecycle init OffHost"],
                    "a disabled script inits (Awake); an inactive object waits")
        live = await ed.call("get_runtime_entity", entity="Asleep")
        ed.check_eq(live["scripts"][0]["initialized"], False)
        await ed.call("set_entity_state", entity="Asleep", active=True)
        ed.check_eq(lifecycle_lines(await ed.console_since(), False), ["lifecycle init Asleep", "lifecycle enable"])
        # update_script_entry in Play: enabled only, on the running GameObject
        await ed.check_error("update_script_entry", entity="OffHost", move_to=0, contains="only enabled")
        updated = await ed.call("update_script_entry", entity="OffHost", enabled=True)
        ed.check_eq(updated["scripts"][0]["enabled"], True)
        await ed.call("wait", frames=1)
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle enable", "lifecycle start", "lifecycle start"])
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)


CPP_HEADER = """#pragma once
#include "ScriptBase.h"
#include "ScriptProperty.h"
#include <string>

class CppLife : public jasperengine::ScriptBase {
public:
    DPROPERTY("Label")
    std::string label = "constructor";

    CppLife(jasperengine::Scene* scene, jasperengine::Entity entity);
    void init() override;
    void start() override;
    void onEnable() override;
    void onDisable() override;
    void onDestroy() override;
};
"""

CPP_SOURCE = """#include "CppLife.h"
#include "Log.h"

using namespace jasperengine;

CppLife::CppLife(Scene* scene, Entity entity): ScriptBase(scene, entity) {}
void CppLife::init() { Log::print("lifecycle cpp init %s %s", label.c_str(), getScript<CppLife>() == this ? "self" : "other"); }
void CppLife::start() { Log::print("lifecycle cpp start"); }
void CppLife::onEnable() { Log::print("lifecycle cpp enable %d", isEnabled() ? 1 : 0); }
void CppLife::onDisable() { Log::print("lifecycle cpp disable"); }
void CppLife::onDestroy() { Log::print("lifecycle cpp destroy"); }
"""


async def test_cpp_script_lifecycle(ed: Editor):
    scene = (await ed.call("create_scene", name="Cpp", type="2d"))["scene"]["id"]
    entity = (await ed.call("create_entity", scene=scene, name="CppHost", type="empty", select=False))["entity_id"]
    await ed.call("create_script", kind="cpp_script", name="CppLife", entity=entity, scene=scene,
                  header_content=CPP_HEADER, source_content=CPP_SOURCE)
    await ed.call("set_script_properties", entity=entity, scene=scene, values={"label": "bound"})
    await ed.call("save_scene", scene=scene, path="CppLife.scene")
    await ed.console_since(None)
    started = await ed.call_raw("play", {"action": "start", "scene": scene, "timeout_seconds": 900, "auto_pause": True,
                                         "fixed_fps": 60}, timeout=1000)
    ed.check(not started.is_error, f"play with the C++ script: {started.text[:1500]}")
    try:
        await ed.call("wait", frames=2)
        ed.check_eq(lifecycle_lines(await ed.console_since()),
                    ["lifecycle cpp init bound self", "lifecycle cpp enable 1", "lifecycle cpp start"],
                    "init after the properties are bound, then onEnable, then start")
        await ed.call("set_runtime_property", entity="CppHost", component="script", property="scripts[0].enabled", value=False)
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle cpp disable"])
        live = await ed.call("get_runtime_entity", entity="CppHost")
        ed.check_eq((live["scripts"][0]["initialized"], live["scripts"][0]["started"], live["scripts"][0]["active_and_enabled"]),
                    (True, True, False))
        await ed.call("set_runtime_property", entity="CppHost", component="script", property="scripts[0].enabled", value=True)
        ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle cpp enable 1"])
    finally:
        await ed.call("play", action="stop", auto_pause=False, fixed_fps=0)
    ed.check_eq(lifecycle_lines(await ed.console_since()), ["lifecycle cpp disable", "lifecycle cpp destroy"], "Play stop")


# enough closed scenes (900 KB each) that their cook outlasts the frames Stop itself asks for
COOK_COPIES = 100


def bench_with_copies(copies: int) -> Path:
    """The lighting bench (one 900 KB scene) and `copies` closed copies of its scene, in the build."""
    src = Path(tempfile.mkdtemp(prefix="lifecycle-cook-")) / "project"
    shutil.copytree(REPO / "tools" / "fixtures" / "lighting" / "bench", src)
    scene = (src / "bench.scene").read_text()
    listed = (src / "project.yaml").read_text().rstrip("\n") + "\n"
    for i in range(copies):
        guid = f"{i + 1:032x}"
        copy = re.sub(r"^guid: .*$", f"guid: {guid}", scene, count=1, flags=re.M)
        copy = re.sub(r"^id: .*$", f"id: {1000000 + i}", copy, count=1, flags=re.M)
        copy = re.sub(r"^name: .*$", f"name: CookCopy{i}", copy, count=1, flags=re.M)
        (src / f"cook_copy{i}.scene").write_text(copy)
        listed += f"  - filepath: cook_copy{i}.scene\n    filepathGuid: {guid}\n"
    (src / "project.yaml").write_text(listed)
    return src


async def test_cook_after_stop_keeps_frames_short():
    """After Play the editor cooks, a frame each, every scene without a cooked file for the project's
    build. A closed scene's frame read, parsed and migrated its file too, two thirds of it for a large
    scene (#1371); a job reads it now. The main thread's longest stall while 40 such scenes cook is
    a budget (the benchmark run enforces it)."""
    src = bench_with_copies(40)
    try:
        async with Editor(src) as ed:
            await ed.call("play", action="start", scene="BakedLightingBench")
            await ed.call("wait", frames=2)
            await ed.call("play", action="stop")
            cooked_dir = Path(ed.project) / ".jasperengine" / "cooked" / "scenes"
            stalls = []
            deadline = time.monotonic() + 600
            next_status = 0.0
            cooking = True
            while cooking and time.monotonic() < deadline:
                stalls.append((await ed.call("get_editor_health", timeout=60)).get("stalled_ms", 0))
                if time.monotonic() >= next_status:
                    # a main-thread call a second, as an editor in use gets frames
                    status = await ed.call("editor_status")
                    cooking = any(job.get("kind") == "cook_scenes" for job in status.get("jobs", [])) or \
                        len(list(cooked_dir.glob("*.jscn"))) < 41
                    next_status = time.monotonic() + 1.0
                await asyncio.sleep(0.025)
            done = len(list(cooked_dir.glob("*.jscn")))
            ed.check(not cooking, f"the cook ended: {done} of 41 scenes cooked")
            stalls.sort()
            slow = harness.over_budget("main-thread stall while 40 closed scenes cook after Stop",
                                       {"longest": stalls[-1], "p99": stalls[int(len(stalls) * 0.99)]}, 70, unit="ms")
            ed.check(not slow, f"stalls while the scenes cook: {slow}")
    finally:
        shutil.rmtree(src.parent, ignore_errors=True)


async def wait_play_state(ed: Editor, wanted: str, seconds: float) -> None:
    """get_play_state until its state is `wanted`, bounded: the last state when it never is."""
    deadline = time.monotonic() + seconds
    state = ""
    while time.monotonic() < deadline:
        state = (await ed.call("get_play_state")).get("state", "")
        if state == wanted:
            return
        await asyncio.sleep(0.25)
    ed.fail(f"Play never reached {wanted!r} in {seconds:g} s: {state!r}")


async def test_idle_editor_finishes_the_cook_pass():
    """After Play the editor cooks every scene without a cooked file for the project's build, a scene
    a frame. The pass asked for no frames: once Stop's own frames ended, an editor nobody touched went
    idle with scenes left, and the pass waited for the next input (#1371). The test goes quiet only
    once Play has started (its preparation marks the cook) and Stop has ended (no pass runs while a
    session is there): a Stop sent while a slow start was still reading the closed scenes ended a Play
    that never prepared, and the idle editor that followed had nothing to cook (#1388)."""
    src = bench_with_copies(COOK_COPIES)
    try:
        async with Editor(src, env={"JASPER_TEST_REPORT_IDLE": "1"}, stderr_events=True) as ed:
            started = time.monotonic()
            await ed.call("play", action="start", scene="BakedLightingBench")
            await wait_play_state(ed, "playing", 600)
            # a first Play reads every closed scene's shader keys: each file hashed once (#1418)
            harness.over_budget("Play start with 100 closed scenes never read", {"to playing": time.monotonic() - started}, 75)
            await ed.call("wait", frames=2)
            await ed.call("play", action="stop")
            await wait_play_state(ed, "stopped", 300)
            since = len(ed.stderr_text())
            # no call from here until the editor idles: a main-thread call would give it a frame
            await asyncio.wait_for(ed.wait_for_stderr(lambda text: "JASPER_TEST_EDITOR: idle\n" in text[since:]), 400)
            cooked = len(list((Path(ed.project) / ".jasperengine" / "cooked" / "scenes").glob("*.jscn")))
            status = await ed.call("editor_status")
            cooking = [job for job in status.get("jobs", []) if job.get("kind") == "cook_scenes"]
            ed.check(not cooking, f"idle with the pass unfinished: {cooking}, {cooked} of {COOK_COPIES + 1} scenes cooked")
            ed.check_eq(cooked, COOK_COPIES + 1, "every scene cooked once the editor idles")
    finally:
        shutil.rmtree(src.parent, ignore_errors=True)
