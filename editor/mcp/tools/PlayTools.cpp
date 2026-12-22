// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// W3: play control, runtime inspection, Lua eval, input injection
//
//   play                  start / stop / pause / resume / step / restart, waits (job) for startup
//   get_play_state        state of the play session, crash report of the last one
//   wait                  let the game run N seconds / frames / until a Lua condition, then report
//   eval_lua              run Lua in the game's Lua state, results as JSON
//   list_runtime_entities / get_runtime_entity / set_runtime_property   live GameObjects
//   send_input            keyboard / text / mouse / touch / gamepad sequences across frames
#include "subsystem/UISystem.h"
#include "component/ButtonComponent.h"
#include "camera/ShakerRuntime.h"
#include "component/CameraFollowComponent.h"
#include "component/WorldMarkerComponent.h"
#include "component/CameraShakerComponent.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "object/physics/Joint3D.h"
#include "object/physics/Rigidbody.h"
#include "McpTools.h"

#include "debug/DebugOverlay.h"
#include "platform/DeviceConsole.h"
#include "platform/DeviceRunner.h"
#include "thread/ThreadUtil.h"
#include "HtmlUiShared.h"
#include "PlayViewCommon.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpJobs.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpServer.h"
#include "mcp/McpUndo.h"
#include "mcp/McpValues.h"
#include "subsystem/VideoPlayerSystem.h"

#include "App.h"
#include "Catalog.h"
#include "Engine.h"
#include "net/Http.h"
#include "Input.h"
#include "input/InputActions.h"
#include "input/InputControlPath.h"
#include "input/InputRecorder.h"
#include "input/InputReplay.h"
#include "input/InputScript.h"
#include "recorder/RecordInput.h"
#include "Platform.h"
#include <atomic>
#include <filesystem>
#include <memory>
#include "audio/Ambience.h"
#include "audio/AudioAnalysis.h"
#include "audio/AudioCapture.h"
#include "audio/AudioMixer.h"
#include "audio/MusicPlayer.h"
#include "audio/AudioSessionReader.h"
#include "jobs/JobSystem.h"
#include "audio/LoudnessMonitor.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"
#include "Project.h"
#include "recorder/RecorderSession.h"
#include "Screen.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/CommandNames.h"
#include "command/PlayChangeReview.h"
#include "test/PlayData.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/ScriptComponent.h"
#include "component/NavMeshAgentComponent.h"
#include "component/NavMeshLinkComponent.h"
#include "component/NavMeshModifierComponent.h"
#include "component/NavMeshObstacleComponent.h"
#include "component/Joint2DComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "object/physics/Joint2D.h"
#include "object/physics/Rigidbody2D.h"
#include "subsystem/NavigationSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "physics/PhysicsVolumes.h"
#include "component/LaunchPadComponent.h"
#include "component/EffectorComponents.h"
#include "object/GameObject.h"
#include "script/LuaBinding.h"
#include "script/LuaHooks.h"
#include "script/ScriptScheduler.h"
#include "script/LuaBreakpoints.h"
#include "debug/PlayBreak.h"
#include "util/Scheduler.h"
#include "script/ScriptRuntime.h"
#include "manager/SceneManager.h"
#include "util/EntityPath.h"
#include "util/PlatformRules.h"
#include "window/DeviceProfiles.h"
#include "window/GameWindow.h"
#include "window/PlayInput.h"

#include "lua.hpp"
#include "export/PlayContentCheck.h"
#include "io/StrippedAssets.h"
#include "LuaBridge.h"

#include "object/EntityHandle.h"
#include "math/Quaternion.h"
#include "math/Rect.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <algorithm>
#include <optional>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <unordered_set>

namespace jasperengine::editor::mcp {

namespace {

using Clock = std::chrono::steady_clock;

std::string lowerCopy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool isRunningState(ScenePlayState state) {
    return state == ScenePlayState::PLAYING || state == ScenePlayState::PAUSED;
}

double secondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// A call that waits for game frames is guarded against a game that stopped advancing, not by a
// wall-clock budget: under load (software rendering, a busy host) a frame takes any time, and a
// wait for N frames must still run N frames, so that a fixed_fps game reaches the same state
// however fast the machine is. Stalled: no game frame for kStallSeconds.
constexpr double kStallSeconds = 60.0;

struct FrameProgress {
    uint64_t frames = Engine::getTotalGameFrames();
    Clock::time_point at = Clock::now();

    bool stalled() {
        const uint64_t now = Engine::getTotalGameFrames();
        if (now != frames) {
            frames = now;
            at = Clock::now();
            return false;
        }
        return secondsSince(at) >= kStallSeconds;
    }
};

double round3(double value);

// the pending timers of the game: ScriptScheduler's (self:invoke, ScriptBase::invoke) and the game
// Scheduler's (Lua's Timer), nearest first, at most 50; their total in out["pending_timers_total"]
Json pendingTimersJson(Project* project, Json& out) {
    struct Item {
        double remaining;
        Json json;
    };
    std::vector<Item> items;
    for (const ScriptTimerInfo& timer : ScriptScheduler::pendingTimers(50)) {
        Json item = {{"id", timer.id}, {"kind", "delayed_call"}, {"callback", timer.callback}, {"remaining", round3(timer.remaining)}};
        if (timer.interval > 0.0) item["interval"] = round3(timer.interval);
        if (timer.unscaled) item["unscaled"] = true;
        if (!timer.className.empty()) item["script"] = timer.className;
        if (!timer.origin.empty()) item["origin"] = timer.origin;
        if (timer.scene && timer.entity != NULL_ENTITY) {
            for (SceneProject& scene : project->getScenes()) {
                if (scene.scene == timer.scene && scene.scene->isEntityCreated(timer.entity)) {
                    item["game_object"] = McpRefs::entityJson(&scene, timer.entity);
                    break;
                }
            }
        }
        items.push_back({timer.remaining, std::move(item)});
    }
    size_t gameTotal = 0;
    const SchedulerStats stats = Scheduler::game().stats();
    for (size_t d = 0; d < TIME_DOMAIN_COUNT; d++) gameTotal += stats.pending[d];
    for (const TimerInfo& info : Scheduler::game().pending(nullptr, 50)) {
        Json item = {{"id", info.id}, {"kind", "timer"}, {"callback", info.debugName.empty() ? std::string("function") : info.debugName},
                     {"remaining", round3(info.remaining)}, {"clock", timeDomainName(info.domain)}};
        if (info.period > 0.0) item["interval"] = round3(info.period);
        items.push_back({info.remaining, std::move(item)});
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.remaining < b.remaining; });
    Json list = Json::array();
    for (size_t i = 0; i < items.size() && i < 50; i++) list.push_back(std::move(items[i].json));
    out["pending_timers_total"] = ScriptScheduler::timerCount() + gameTotal;
    return list;
}

Json pairsJson(const std::vector<std::pair<std::string, std::string>>& values) {
    Json object = Json::object();
    for (const auto& [name, value] : values) object[name] = value;
    return object;
}

Json breakpointHitJson(const LuaBreakpointHit& hit) {
    Json item = {{"id", hit.id}, {"kind", hit.kind}, {"file", hit.file}, {"line", hit.line}, {"game_time", round3(hit.gameTime)},
                 {"frame", hit.frame}};
    if (hit.breakpoint) item["breakpoint"] = hit.breakpoint;
    if (!hit.function.empty()) item["function"] = hit.function;
    if (hit.hit) item["hit"] = hit.hit;
    if (!hit.locals.empty()) item["locals"] = pairsJson(hit.locals);
    if (!hit.upvalues.empty()) item["upvalues"] = pairsJson(hit.upvalues);
    if (!hit.selfFields.empty()) item["self"] = pairsJson(hit.selfFields);
    if (!hit.traceback.empty()) item["traceback"] = hit.traceback;
    if (!hit.message.empty()) item["message"] = hit.message;
    return item;
}

double round3(double value) {
    return std::round(value * 1000.0) / 1000.0;
}

// ================================================================== session tracking

// What the server saw of a play session (whoever started it)
struct SessionRecord {
    uint64_t serial = 0;
    bool active = false;
    uint32_t sceneId = NULL_PROJECT_SCENE;
    std::string sceneName;
    uint64_t startLogId = 0;
    uint64_t scanCursor = 0;
    Clock::time_point startTime;
    bool reachedPlaying = false;
    bool stopRequested = false;     // stopped through the play tool
    uint64_t framesPlaying = 0;     // game frames (Engine::getTotalGameFrames since the session began)
    bool ranFirstFrame = false;     // a game frame updated the running scene (afterGameFrame)
    uint64_t engineFramesBase = 0;
    double engineTimeBase = 0.0;
    double gameTime = 0.0;          // scaled seconds the game advanced
    size_t errors = 0;
    size_t warnings = 0;
    std::string crash;              // "Script crash in scene ..." message
    // play start's owner: while it is set, other callers' Play changes are refused (refuseForeignPlay)
    std::string owner;
    // when ended
    std::string endReason;          // stopped | crashed | failed_to_start | cancelled | stopped_outside_mcp
    double durationSeconds = 0.0;
};

struct PlayStartWait {
    JobPtr job;
    uint32_t sceneId = NULL_PROJECT_SCENE;
    uint64_t startLogId = 0;
    Clock::time_point started;
    bool cancelling = false;
};

// Game clock settings of the MCP (play time_scale / fixed_fps / auto_pause); they stay for
// later sessions until changed
struct TimeControl {
    double timeScale = 1.0;
    int fixedFps = 0;               // 0: real time
    bool autoPause = false;
    bool render = true;             // false: the game updates without drawing (logic tests, #507)
    int advancers = 0;              // calls letting an auto-paused game run (wait, send_input, step)
    int shotHolds = 0;              // input `shot` steps being read: the game waits for them
};

struct PlayToolsState {
    McpContext* frameHookCtx = nullptr;  // afterGameFrame's context
    TimeControl time;
    bool clockSettingsDeferred = false;
    SessionRecord current;
    SessionRecord last;
    uint64_t serialCounter = 0;
    uint64_t pendingStartLogId = 0;     // set by play start just before Project::start
    // input an agent is holding down in the game (send_input), released at stop
    std::shared_ptr<input::HeldInput> held = std::make_shared<input::HeldInput>();
    std::vector<PlayStartWait> startWaits;
    bool monitorScheduled = false;
    // play {input}: what the start's result warns of (scene_override)
    Json replayWarnings = Json::array();
    bool clockOwnedByTests = false;
    // Where the last send_input ended (its session, total game frames and game time), until the
    // first Game view screenshot after it (w3::takeInputDriftNext) or a wait / step (serial 0: none)
    struct InputEnd {
        uint64_t serial = 0;
        uint64_t frame = 0;
        double gameTime = 0.0;
    } inputEnd;
    uint64_t holdHintSerial = 0;    // the session whose screenshot hint already gave the auto_pause route
};

PlayToolsState& state() {
    static PlayToolsState s;
    return s;
}

void releaseHeldInput(McpContext& ctx);

void scanSessionLogs(SessionRecord& record) {
    const std::vector<LogEntry> logs = Out::getLogsSince(record.scanCursor, 0, true);
    for (const LogEntry& entry : logs) {
        record.scanCursor = entry.id;
        if (entry.type == LogType::Error) {
            record.errors++;
            if (record.crash.empty() && entry.message.rfind("Script crash in scene", 0) == 0) record.crash = entry.message;
        } else if (entry.type == LogType::Warning) {
            record.warnings++;
        }
    }
    record.scanCursor = std::max(record.scanCursor, Out::lastLogId());
}

Json problemsSince(uint64_t since, size_t limit) {
    w3::ConsoleQuery query;
    query.since = since;
    query.onlyProblems = true;
    query.limit = 0;
    query.maxMessageChars = 3000;
    w3::ConsoleResult all = w3::queryConsole(query);
    // Build output is mostly progress lines: keep errors, warnings and build lines that
    // look like diagnostics, the newest when there are too many
    Json picked = Json::array();
    int context = 0;   // source lines a compiler prints under a diagnostic
    for (const Json& entry : all.entries) {
        const std::string type = entry.value("type", "");
        const std::string text = lowerCopy(entry.value("message", ""));
        const bool diagnostic = text.find("error") != std::string::npos || text.find("fatal") != std::string::npos ||
                                text.find("undefined reference") != std::string::npos || text.find("failed") != std::string::npos;
        if (type == "error" || type == "warning" || diagnostic) {
            picked.push_back(entry);
            context = (type == "build" && (text.find("error:") != std::string::npos || text.find("warning:") != std::string::npos)) ? 2 : 0;
        } else if (context > 0 && type == "build") {
            picked.push_back(entry);
            context--;
        }
    }
    if (picked.size() > limit) {
        Json tail = Json::array();
        for (size_t i = picked.size() - limit; i < picked.size(); i++) tail.push_back(picked[i]);
        return tail;
    }
    return picked;
}

Json sessionJson(const SessionRecord& record) {
    if (record.serial == 0) return nullptr;
    Json out = {
        {"scene_id", record.sceneId},
        {"scene", record.sceneName},
        {"console_cursor_at_start", record.startLogId},
        {"errors", record.errors},
        {"warnings", record.warnings},
        {"crashed", !record.crash.empty()},
        {"frames", record.framesPlaying},
        {"game_time", round3(record.gameTime)}
    };
    if (!record.crash.empty()) out["crash"] = record.crash;
    if (record.active) {
        out["seconds"] = round3(secondsSince(record.startTime));
    } else {
        out["ended"] = record.endReason;
        out["seconds"] = round3(record.durationSeconds);
    }
    return out;
}

void finishStartWaits(McpContext& ctx);

// ================================================================== game clock

// The MCP's time_scale / fixed_fps on the Engine (Project resets both when play stops)
void applyTimeSettings() {
    PlayToolsState& s = state();
    if (s.clockOwnedByTests) return;
    // A capture keeps its timestep when the monitor first notices its Play session.
    if (recorder::RecorderSession::get().recording()) {
        s.clockSettingsDeferred = true;
        return;
    }
    s.clockSettingsDeferred = false;
    const TimeControl& t = s.time;
    Engine::setTimeScale(static_cast<float>(t.timeScale));
    // a replay's or a Record Input session's frame rate wins (its file's fixed_fps)
    const int sessionFps = recordinput::RecordInput::get().sessionFixedFps();
    const int fps = sessionFps > 0 ? sessionFps : t.fixedFps;
    Engine::setFixedDeltatime(fps > 0 ? 1.0 / fps : 0.0);
}

// auto_pause: the simulation is held unless a call is advancing it; the game always gets its
// first frame (so it has drawn once) before the first hold
void applyHold(McpContext& ctx) {
    PlayToolsState& s = state();
    if (s.clockOwnedByTests) return;
    Project* project = ctx.project();
    const uint32_t playId = project ? project->getPlaySessionSceneId() : NULL_PROJECT_SCENE;
    SceneProject* sp = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
    const bool running = sp && isRunningState(sp->playState) && s.current.active;
    // Record Input and replays hold the game until their scene runs and while a shot is read; a
    // capture owns its load-settling hold and advances independently of MCP auto-pause
    const auto& recorderSession = recorder::RecorderSession::get();
    const bool hold = recorderSession.isHoldingFrame() || (running && s.time.shotHolds > 0) || recordinput::RecordInput::get().wantsHold() ||
        (!recorderSession.recording() && running && s.time.autoPause && s.time.advancers == 0 && s.current.ranFirstFrame);
    if (Engine::isSimulationHeld() != hold) Engine::setSimulationHeld(hold);
}

// Engine::onPostUpdate, after every game frame's update: the first frame that updates the running
// scene is the last before an auto_pause hold. Holding here, not when a tool next looks (one or
// more editor frames later), makes the frames a game runs before its first hold the same on every
// machine: one.
void afterGameFrame() {
    PlayToolsState& s = state();
    McpContext* ctx = s.frameHookCtx;
    if (!ctx || !s.current.active) return;
    Project* project = ctx->project();
    if (!project || project->getPlaySessionSceneId() != s.current.sceneId) return;
    SceneProject* sp = project->getScene(s.current.sceneId);
    if (!sp || !isRunningState(sp->playState)) return;
    s.current.ranFirstFrame = true;
    applyHold(*ctx);
}

// (again on every look: Engine::clearAllSubscriptions at play stop drops it; add replaces)
void subscribeFrameHook(McpContext& ctx) {
    state().frameHookCtx = &ctx;
    Engine::onPostUpdate.add("jasperengine::mcp::PlayTools_afterGameFrame", std::function<void()>(afterGameFrame));
}

// A call lets the game run (auto_pause) from now until its Advance is released
struct Advance {
    McpContext* ctx = nullptr;
    bool active = false;
    void acquire(McpContext& c) {
        if (active) return;
        ctx = &c;
        active = true;
        state().time.advancers++;
        applyHold(c);
    }
    void release() {
        if (!active) return;
        active = false;
        state().time.advancers = std::max(0, state().time.advancers - 1);
        applyHold(*ctx);
    }
    // a dropped call (cancelled): the monitor re-applies the hold on its next frame
    ~Advance() {
        if (active) state().time.advancers = std::max(0, state().time.advancers - 1);
    }
};

Json timeJson(bool withSession) {
    const PlayToolsState& s = state();
    // while it plays, the Engine's (a script may change Engine.timeScale)
    Json out = {
        {"time_scale", withSession ? round3(Engine::getTimeScale()) : s.time.timeScale},
        {"fixed_fps", s.time.fixedFps > 0 ? Json(s.time.fixedFps) : Json(nullptr)},
        {"auto_pause", s.time.autoPause},
        {"render", s.time.render}
    };
    if (withSession) {
        out["held"] = Engine::isSimulationHeld();
        out["game_time"] = round3(s.current.gameTime);
        out["frames"] = s.current.framesPlaying;
    }
    if (withSession && std::abs(Engine::getTimeScale() - s.time.timeScale) > 1e-3) out["time_scale_set_by_mcp"] = s.time.timeScale;
    return out;
}

// Called every frame by the monitor and at the start of every play tool call
void observeSession(McpContext& ctx) {
    PlayToolsState& s = state();
    Project* project = ctx.project();
    const uint32_t playId = project ? project->getPlaySessionSceneId() : NULL_PROJECT_SCENE;
    if (playId != NULL_PROJECT_SCENE) subscribeFrameHook(ctx);

    if (playId != NULL_PROJECT_SCENE && (!s.current.active || s.current.sceneId != playId)) {
        if (s.current.active) {
            s.current.active = false;
            s.current.endReason = "stopped_outside_mcp";
            s.last = s.current;
        }
        SessionRecord record;
        record.serial = ++s.serialCounter;
        record.active = true;
        record.sceneId = playId;
        SceneProject* sp = project->getScene(playId);
        record.sceneName = sp ? sp->name : std::string();
        record.startLogId = s.pendingStartLogId ? s.pendingStartLogId : Out::lastLogId();
        record.scanCursor = record.startLogId;
        record.startTime = Clock::now();
        record.engineFramesBase = Engine::getTotalGameFrames();
        record.engineTimeBase = Engine::getTotalGameTime();
        s.pendingStartLogId = 0;
        s.current = record;
        applyTimeSettings();
    }

    if (s.current.active) {
        scanSessionLogs(s.current);
        SceneProject* sp = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
        if (sp && isRunningState(sp->playState)) {
            s.current.reachedPlaying = true;
        }
        if (playId != NULL_PROJECT_SCENE) {
            s.current.framesPlaying = Engine::getTotalGameFrames() - std::min(Engine::getTotalGameFrames(), s.current.engineFramesBase);
            s.current.gameTime = std::max(0.0, Engine::getTotalGameTime() - s.current.engineTimeBase);
        }
        if (playId == NULL_PROJECT_SCENE) {
            SessionRecord& r = s.current;
            r.active = false;
            r.durationSeconds = secondsSince(r.startTime);
            if (!r.crash.empty()) r.endReason = "crashed";
            else if (!r.reachedPlaying) r.endReason = r.stopRequested ? "cancelled" : "failed_to_start";
            else if (r.stopRequested) r.endReason = "stopped";
            else r.endReason = "stopped_outside_mcp";
            s.last = r;
            s.current = SessionRecord();
            releaseHeldInput(ctx);
        }
    }

    if (s.clockSettingsDeferred && !recorder::RecorderSession::get().recording()) {
        if (s.current.active) applyTimeSettings();
        else s.clockSettingsDeferred = false;
    }
    applyHold(ctx);
    finishStartWaits(ctx);
}

bool monitorNeeded(McpContext& ctx) {
    PlayToolsState& s = state();
    Project* project = ctx.project();
    return (project && project->getPlaySessionSceneId() != NULL_PROJECT_SCENE) || s.current.active ||
           !s.startWaits.empty() || !s.held->empty();
}

// A main-thread task re-posting itself every frame while there is something to watch
void ensureMonitor(McpContext& ctx) {
    PlayToolsState& s = state();
    if (s.monitorScheduled) return;
    s.monitorScheduled = true;
    McpContext* context = &ctx;
    struct Tick {
        static void run(McpContext* c) {
            observeSession(*c);
            if (monitorNeeded(*c)) {
                c->app().enqueueMainThreadTask([c]() { McpWriteScope writeScope; run(c); });
            } else {
                state().monitorScheduled = false;
            }
        }
    };
    ctx.app().enqueueMainThreadTask([context]() { McpWriteScope writeScope; Tick::run(context); });
}

std::string playStateName(Project* project) {
    const uint32_t playId = project->getPlaySessionSceneId();
    if (playId == NULL_PROJECT_SCENE) return "stopped";
    SceneProject* sp = project->getScene(playId);
    return sp ? McpRefs::playStateName(sp->playState) : "stopped";
}

std::string sessionSummaryText(const SessionRecord& r) {
    std::string text = "\"" + r.sceneName + "\" ";
    if (r.endReason == "crashed") text += "crashed after " + std::to_string((int)std::round(r.durationSeconds)) + " s: " + r.crash;
    else if (r.endReason == "failed_to_start") text += "failed to start";
    else if (r.endReason == "cancelled") text += "was stopped while starting";
    else if (r.endReason == "stopped") text += "played " + std::to_string((int)std::round(r.durationSeconds)) + " s and was stopped";
    else text += "stopped (by the editor UI or the game) after " + std::to_string((int)std::round(r.durationSeconds)) + " s";
    text += " (" + std::to_string(r.errors) + " error(s), " + std::to_string(r.warnings) + " warning(s) logged).";
    return text;
}

// ================================================================== runtime scenes / entities

std::vector<SceneProject*> runningScenes(Project* project) {
    std::vector<SceneProject*> out;
    const uint32_t playId = project->getPlaySessionSceneId();
    if (playId == NULL_PROJECT_SCENE) return out;
    SceneProject* main = project->getScene(playId);
    if (!main || !isRunningState(main->playState)) return out;
    out.push_back(main);
    for (SceneProject* layer : project->getRunningRuntimeLayerScenes(playId)) {
        if (layer && layer != main && std::find(out.begin(), out.end(), layer) == out.end()) out.push_back(layer);
    }
    return out;
}

Json runningScenesJson(Project* project) {
    Json list = Json::array();
    for (SceneProject* sp : runningScenes(project)) {
        Json item = {{"id", sp->id}, {"name", sp->name}};
        const uint32_t source = project->getPlaySourceSceneId(sp->id);
        if (source != sp->id) item["source_scene_id"] = source;
        item["main"] = sp->id == project->getPlaySessionSceneId();
        // DontDestroyOnLoad's scene: survives scene loads
        if (project->isPersistentPlayScene(sp->id)) item["persistent"] = true;
        list.push_back(item);
    }
    return list;
}

// ================================================================== input

// The control names are InputControlNames' (engine/core/input/InputControlPath.cpp), shared with
// InputActions' control paths and get_input_state
std::string keyName(int key) {
    return InputControlNames::keyName(key);
}

// the owner of what send_input's action / axis / axis_delta events give the input actions (a
// virtual source, as an on-screen control; input_action forces an action with InputActions::inject)
const char* const kMcpInputSource = "mcp";

void releaseHeldInput(McpContext& ctx) {
    input::releaseHeldInput(*state().held, kMcpInputSource);
    if (PlayInput* input = ctx.playInput()) input->setPointerInjected(false);
}

Json heldInputJson() {
    const input::HeldInput& held = *state().held;
    Json keys = Json::array();
    for (int key : held.keys) keys.push_back(keyName(key));
    Json buttons = Json::array();
    for (int button : held.mouseButtons) buttons.push_back(InputControlNames::mouseButtonName(button));
    Json touches = Json::array();
    for (const auto& [pointer, point] : held.touches) touches.push_back(pointer);
    Json pads = Json::array();
    for (int pad : held.gamepads) {
        Json item = {{"gamepad", pad}, {"buttons", Json::array()}};
        auto it = held.gamepadButtons.find(pad);
        if (it != held.gamepadButtons.end()) for (int b : it->second) item["buttons"].push_back(b);
        pads.push_back(item);
    }
    Json actions = Json::array();
    for (const std::string& action : held.actions) actions.push_back(action);
    Json out = {{"keys", keys}, {"mouse_buttons", buttons}, {"touches", touches}, {"gamepads", pads}, {"input_actions", actions}};
    if (!held.managerActions.empty()) out["actions"] = held.managerActions;
    if (!held.axes.empty()) out["axes"] = held.axes;
    return out;
}

// What the game's input reads now (get_play_state while playing): the Input Manager's view of
// the actions that are not at rest (a value, or "pressed" for a button action), the touch count,
// the keys held
Json playInputJson(Project* project) {
    Json actions = Json::object();
    for (const std::string& name : InputActions::getActionNames()) {
        InputActions::State st;
        const InputAction* action = InputActions::find(name);
        if (!action || !InputActions::getState(name, st) || !st.enabled) continue;
        if (action->getType() == InputActionType::BUTTON) {
            if (st.pressed) actions[name] = "pressed";
        } else if (std::fabs(st.value) >= 0.0005f) {
            actions[name] = std::round(st.value * 1000.0f) / 1000.0f;
        }
    }
    Json keys = Json::array();
    for (int key = 0; key <= D_KEY_LAST && keys.size() < 16; key++) {
        if (Input::isKeyPressed(key)) keys.push_back(keyName(key));
    }
    // the component UI's selection of each scene that has one (keyboard, gamepad and TV menus)
    Json selected = Json::array();
    for (SceneProject* sp : runningScenes(project)) {
        if (!sp->scene) continue;
        UISystem& ui = *sp->scene->getSystem<UISystem>();
        if (!ui.hasSelection()) continue;
        const Entity entity = ui.getSelected();
        selected.push_back({{"scene", sp->name}, {"entity", {{"id", entity}, {"path", EntityPath::of(sp->scene, entity)}}}});
    }
    return {{"actions", actions}, {"touches", Input::getTouchCount()}, {"keys_held", keys}, {"ui_selected", selected}};
}

// What the game's audio does now (get_play_state while playing): the voices, and the mixer
// groups that are audible (above -60 dB)
Json playAudioJson(Project* project) {
    Json meters = Json::object();
    for (const std::string& group : AudioMixer::getGroupNames()) {
        const float db = AudioMixer::getMeterDb(group);
        if (db > -60.0f) meters[group] = std::round(db * 10.0f) / 10.0f;
    }
    Json out = {{"voices", AudioSystem::getVoiceCount()}, {"mixer_meters", meters}};
    // an echo or reverb of a source still ringing after its sound ended (not in voices)
    if (const unsigned int tails = AudioSystem::getVoiceTailCount()) out["voice_tails"] = tails;
    if (!AudioSystem::isOutputAvailable()) out["output"] = "none (mixing without a device)";
    if (AudioSystem::isListenerPaused()) out["listener_paused"] = true;
    // the music system (S39 R20)
    const MusicPlayer::Status music = MusicPlayer::status();
    if (music.playing) {
        out["music"] = {{"track", music.track}, {"section", music.section}, {"time_s", std::round(music.timeSeconds * 1000.0) / 1000.0},
                        {"bar", music.bar}, {"beat", music.beat}, {"bpm", music.bpm},
                        {"volume", std::round(music.volume * 1000.0f) / 1000.0f}, {"pitch", std::round(music.pitch * 1000.0f) / 1000.0f}};
    }
    // who hears, the reverb zone, the occluded sources (S104 R9)
    auto entityJson = [](Scene* scene, Entity entity) -> Json {
        if (!scene || entity == NULL_ENTITY) return nullptr;
        return {{"id", entity}, {"path", EntityPath::of(scene, entity)}};
    };
    const AudioSystem::ListenerStatus listener = AudioSystem::getListenerStatus();
    if (listener.valid) {
        out["listener"] = {{"by", listener.component ? "audio_listener" : "camera"}, {"entity", entityJson(listener.scene, listener.entity)},
                           {"position", {std::round(listener.position.x * 1000.0f) / 1000.0f, std::round(listener.position.y * 1000.0f) / 1000.0f,
                                         std::round(listener.position.z * 1000.0f) / 1000.0f}}};
    }
    const AudioSystem::ReverbZoneStatus zone = AudioSystem::getReverbZoneStatus();
    if (zone.entity != NULL_ENTITY) {
        out["reverb_zone"] = {{"entity", entityJson(zone.scene, zone.entity)}, {"weight", std::round(zone.weight * 1000.0f) / 1000.0f},
                              {"group", zone.groupId.empty() ? std::string("Master") : AudioMixer::getGroupName(zone.groupId)},
                              {"has_reverb", zone.hasReverb}};
    }
    Json occluded = Json::array();
    for (SceneProject* sp : runningScenes(project)) {
        if (!sp->scene) continue;
        auto sources = sp->scene->getComponentArray<AudioSourceComponent>();
        for (size_t i = 0; i < sources->size() && occluded.size() < 16; i++) {
            const AudioSourceComponent& source = sources->getComponentFromIndex(i);
            if (!source.occlusion || !(source.occlusionAmount > 0.0f)) continue;
            Json item = entityJson(sp->scene, sources->getEntity(i));
            item["amount"] = std::round(source.occlusionAmount * 1000.0f) / 1000.0f;
            occluded.push_back(std::move(item));
        }
    }
    if (!occluded.empty()) out["occluded"] = occluded;
    // the ambience (docs/specs/ambience-zones.md R23): the zone that plays, its events and the zones passed over
    const Ambience::Status ambience = Ambience::status();
    if (ambience.running) {
        Json events = Json::array();
        for (const Ambience::EventStatus& event : ambience.events) {
            events.push_back({{"event", event.event}, {"state", Ambience::stateName(event.state)},
                              {"volume", std::round(event.volume * 1000.0f) / 1000.0f}, {"scatter", event.scatter}, {"voices", event.voices}});
        }
        Json candidates = Json::array();
        for (const Ambience::Candidate& candidate : ambience.candidates) {
            candidates.push_back({{"zone", entityJson(candidate.scene, candidate.zone)}, {"reason", Ambience::reasonName(candidate.reason)}});
        }
        out["ambience"] = {{"zone", entityJson(ambience.scene, ambience.zone)}, {"override", ambience.override}, {"snapshot", ambience.snapshot},
                           {"fade_time", std::round(ambience.fadeTime * 1000.0f) / 1000.0f}, {"events", events}, {"candidates", candidates}};
    }
    // the clips in memory (S97 REQ-15): what the cache holds, and the biggest five
    {
        std::vector<SoundPoolEntry> entries = SoundPool::getEntries();
        size_t bytes = 0;
        for (const SoundPoolEntry& entry : entries) bytes += entry.memoryBytes;
        std::stable_sort(entries.begin(), entries.end(), [](const SoundPoolEntry& a, const SoundPoolEntry& b) { return a.memoryBytes > b.memoryBytes; });
        Json largest = Json::array();
        for (size_t i = 0; i < entries.size() && i < 5; i++) {
            largest.push_back({{"path", entries[i].file}, {"load_type", SoundPool::loadTypeName(entries[i].loadType)},
                               {"bytes", entries[i].memoryBytes}, {"holders", entries[i].holders}});
        }
        out["clips"] = {{"count", entries.size()}, {"bytes", bytes}, {"unused_bytes", SoundPool::getUnusedBytes()},
                        {"loading", SoundPool::getLoadingCount()}, {"largest", largest}};
    }
    // from the first read until Stop: a first read's value is null, the next ones measure
    LoudnessMonitor::get().requestByAgent();
    const LoudnessMonitor::Reading reading = LoudnessMonitor::get().reading();
    out["loudness"] = {{"momentary_lufs", reading.momentary ? Json(std::round(*reading.momentary * 100.0) / 100.0) : Json(nullptr)},
                       {"true_peak_dbtp", std::round(reading.truePeakDb * 100.0) / 100.0}};
    return out;
}

} // namespace

// ================================================================== shared (w3)

namespace w3 {

SceneProject* gameViewScene(Project* project) {
    if (!project) return nullptr;
    const uint32_t playId = project->getPlaySessionSceneId();
    if (playId != NULL_PROJECT_SCENE) return project->getScene(playId);
    return project->getScene(project->getSceneBehindPrefabStage(project->getSelectedSceneId()));
}

std::string playOwner(McpContext& ctx) {
    observeSession(ctx);
    return state().current.active ? state().current.owner : std::string();
}

bool refuseForeignPlay(const CallPtr& call, const std::string& what, bool hasForce) {
    const std::string owner = playOwner(call->ctx());
    const Json& args = call->args();
    if (owner.empty() || args.value("owner", std::string()) == owner || (hasForce && args.value("force", false))) return false;
    call->fail("Play is held by owner \"" + owner + "\" (its play start named it): " + what + " is refused. Pass owner: \"" + owner +
               "\" if you are that client, or " + (hasForce ? "force: true to take it over." : "end it with play {action: \"stop\", force: true}."),
               playStateJson(call->ctx()));
    return true;
}

void setPlayClockOwnedByTests(bool owned) {
    state().clockOwnedByTests = owned;
}

// What play start runs without a scene: the project's start scene when it is open (not a
// selected child/HUD scene), else the selected scene
SceneProject* defaultPlayScene(Project* project) {
    SceneProject* start = project ? project->getScene(project->getStartSceneId()) : nullptr;
    return start && start->scene && start->opened ? start : gameViewScene(project);
}

// The game's HTTP requests (Http): counts of this Play, the simulated network, the last failures
static Json httpJson() {
    const Http::Stats stats = Http::getStats();
    Json failures = Json::array();
    for (const HttpResponse& failure : stats.lastFailures) {
        failures.push_back({{"method", failure.method}, {"url", failure.url}, {"status", failure.status},
                            {"error_code", failure.errorCode}, {"error", failure.error}});
    }
    return {{"active", stats.active}, {"queued", stats.queued}, {"finished", stats.finished}, {"failed", stats.failed},
            {"cancelled", stats.cancelled}, {"offline", Http::isOfflineSimulated()}, {"last_failures", failures}};
}

// The accelerometer (send_input accelerometer, the Game view's Tilt), 4 decimals
static Json accelerationJson() {
    auto vec = [](const Vector3& v) {
        auto r = [](float f) { return std::round(f * 10000.0) / 10000.0; };
        return Json::array({r(v.x), r(v.y), r(v.z)});
    };
    return {{"value", vec(Input::peekAcceleration())}, {"device", vec(Input::getDeviceAcceleration())},
            {"has", Input::hasAccelerometer()}, {"active", Input::isAccelerometerActive()},
            {"compensate", Input::getCompensateSensors()}};
}

// The platform side of the running game: lifecycle, frame pacing, orientation, the simulated
// device and language, and what the game asked the system for (URLs, vibrations)
Json platformJson() {
    System& system = System::instance();
    Json urls = Json::array();
    for (const OpenedUrl& url : Platform::getOpenedUrls()) {
        urls.push_back({{"url", url.url}, {"launched", url.launched},
                        {"seconds_ago", std::round((Engine::getSystemTime() - url.time) * 10.0) / 10.0}});
    }
    const PlatformSimulation& simulation = Platform::getSimulation();
    Json out = {
        {"focused", Engine::isFocused()},
        {"paused", Engine::isPaused()},
        // false: the game updates without drawing (the editor hidden, or send_input app hide)
        {"visible", Engine::isVisible()},
        {"hidden_update_fps", Engine::getHiddenUpdateFps()},
        {"orientation", PlatformRules::orientationName(Screen::getOrientation())},
        {"requested_orientation", PlatformRules::orientationName(Screen::getRequestedOrientation())},
        {"target_frame_rate", Engine::getTargetFrameRate()},
        {"vsync_count", Engine::getVSyncCount()},
        {"language", system.getLocale()},
        {"system_language", LocaleRules::systemLanguageName(system.getSystemLanguage())},
        {"device", simulation.device ? Json(simulation.device->id) : Json()},
        {"opened_urls", urls},
        {"vibrations", Platform::getVibrationCount()},
        {"haptics", Platform::getHapticCount()},
        // send_input app view_lost / view_restored of this Play
        {"lifecycle", {{"view_lost", Platform::getViewLostCount()}, {"view_restored", Platform::getViewRestoredCount()},
                       {"view", Platform::isViewLostSimulated() ? "lost" : "loaded"}}},
        // Input.acceleration as the game reads it (read here without starting the sensor) and as
        // the device gives it; active: the game reads it
        {"acceleration", accelerationJson()}
    };
    if (Platform::getOpenedUrlCount() > (int)urls.size()) out["opened_url_count"] = Platform::getOpenedUrlCount();
    return out;
}

// Screen.safeArea as the game sees it (canvas units; stopped: for the project canvas, as the
// Scene view lays UI out), the insets with extras, the extras, and the simulated device
Json safeAreaJson() {
    auto r = [](float v) { return std::round(v * 100.0f) / 100.0f; };
    const Rect rect = Screen::getSafeArea();
    const EdgeInsets insets = Screen::getSafeAreaInsets();
    const EdgeInsets extra = Screen::getExtraInsets();
    const PlatformSimulation& simulation = Platform::getSimulation();
    return {{"rect", {r(rect.getX()), r(rect.getY()), r(rect.getWidth()), r(rect.getHeight())}},
            {"insets", {r(insets.left), r(insets.top), r(insets.right), r(insets.bottom)}},
            {"extra", {r(extra.left), r(extra.top), r(extra.right), r(extra.bottom)}},
            {"device", simulation.device ? Json(simulation.device->id) : Json()}};
}

std::string takeInputDriftNext(McpContext& ctx) {
    observeSession(ctx);
    PlayToolsState& s = state();
    const PlayToolsState::InputEnd end = s.inputEnd;
    if (end.serial == 0 || !s.current.active) return {};
    s.inputEnd = {};
    const uint64_t frames = Engine::getTotalGameFrames() - std::min(Engine::getTotalGameFrames(), end.frame);
    if (end.serial != s.current.serial || s.time.autoPause || frames == 0) return {};
    const std::string seconds = Json(round3(std::max(0.0, Engine::getTotalGameTime() - end.gameTime))).dump();
    const std::string ran = std::to_string(frames) + " frame(s) (" + seconds + " s of game time) ran between the end of send_input "
                            "and this image";
    // the route once a session: an agent that read it needs only the measure after that
    if (s.holdHintSerial == s.current.serial) return ran + ".";
    s.holdHintSerial = s.current.serial;
    return ran + ": the game runs in real time between calls. To catch a short effect, hold it between calls: play {action: "
           "\"set\", auto_pause: true, fixed_fps: 60}, then send_input with frames_after (the frames to show after the input) "
           "and screenshot; wait {frames} steps on.";
}

Json playStateJson(McpContext& ctx) {
    Project* project = ctx.project();
    PlayToolsState& s = state();
    Json out = Json::object();
    if (!project) {
        out["state"] = "no_project";
        return out;
    }
    const uint32_t playId = project->getPlaySessionSceneId();
    out["state"] = playStateName(project);
    if (playId != NULL_PROJECT_SCENE) {
        if (SceneProject* sp = project->getScene(playId)) out["scene"] = McpRefs::sceneJson(project, *sp);
        out["running_scenes"] = runningScenesJson(project);
        // what the Scene view draws as its scene: the played one, or the one a game load put in its place
        SceneProject* replacing = project->getReplacingMainScene(playId);
        out["scene_view_scene_id"] = replacing ? replacing->id : playId;
        if (s.current.active) out["session"] = sessionJson(s.current);
        if (s.current.active && !s.current.owner.empty()) out["owner"] = s.current.owner;
    } else if (SceneProject* sp = defaultPlayScene(project)) {
        out["play_would_start"] = {{"id", sp->id}, {"name", sp->name}};
    }
    out["time"] = timeJson(playId != NULL_PROJECT_SCENE && s.current.active);
    // Play Data (project-test-runner R43): the folder data:// is in this session
    out["data"] = {{"profile", gametests::PlayData::get().profile()},
                   {"folder", project->normalizeToProjectRelative(gametests::PlayData::get().active()
                                                                     ? gametests::PlayData::get().folder()
                                                                     : project->getProjectInternalPath() / "user" / "rundata").generic_string()}};
    if (playId != NULL_PROJECT_SCENE) {
        out["platform"] = platformJson();
        out["http"] = httpJson();
        // a shown, interactive Is Menu document (Back goes there; Pause On Focus Loss stays quiet)
        out["menu_showing"] = Engine::isMenuShowing();
    }
    out["safe_area"] = safeAreaJson();
    if (s.last.serial != 0) out["last_session"] = sessionJson(s.last);
    // Play Mode Changes waiting after a Stop (get_play_changes)
    size_t pending = 0;
    for (uint32_t sceneId : PlayChangeReview::get().pendingScenes()) pending += PlayChangeReview::get().pendingCount(sceneId);
    out["pending_play_changes"] = pending;
    if (!s.held->empty()) out["held_input"] = heldInputJson();
    const recordinput::RecordInput& recordInput = recordinput::RecordInput::get();
    // the toolbar's Record Input (R13): armed for the next Play, the file it last wrote, a write to retry
    if (recordInput.isArmed() || !recordInput.lastWritten().empty() || recordInput.writePendingFailed()) {
        Json record = {{"armed", recordInput.isArmed()}};
        if (!recordInput.lastWritten().empty()) record["last_file"] = project->normalizeToProjectRelative(recordInput.lastWritten()).generic_string();
        if (recordInput.writePendingFailed()) record["error"] = recordInput.writeError();
        out["record_input"] = record;
    }
    // input recordings and replays (R41)
    Json inputState = Json::object();
    if (input::InputRecorder::isRecording()) {
        inputState["recording"] = {{"frame", input::InputRecorder::frame()}, {"events", input::InputRecorder::events()},
                                   {"truncated", input::InputRecorder::truncated()}};
        // Record Input's file, written at Stop Recording or Play's stop (a Lua recording's is its stop path)
        if (recordInput.isRecording()) inputState["recording"]["file"] = project->normalizeToProjectRelative(recordInput.recordingFile()).generic_string();
    }
    if (const Json replaying = recordInput.replayingJson(); !replaying.is_null()) inputState["replaying"] = replaying;
    if (!recordInput.shots().empty()) inputState["shots"] = recordInput.shotsJson();
    // what the game's input reads (the Input Manager's actions, touches, keys)
    if (playId != NULL_PROJECT_SCENE && s.current.active) {
        out["input"] = playInputJson(project);
        out["input"].update(inputState);
        // a cursor the game holds, and whether the editor took it back (Escape, Release Game Cursor)
        static const char* const mouseModes[] = {"normal", "hidden", "captured", "confined"};
        const int mode = static_cast<int>(Engine::getMouseMode());
        out["input"]["cursor"] = {{"mode", mode >= 0 && mode < 4 ? mouseModes[mode] : "normal"},
                                  {"released_to_editor", ctx.playInput() && ctx.playInput()->isCursorReleased()}};
        // the on-device console and stats overlay (Project Settings > Debug, DebugOverlay)
        static const char* const statsModes[] = {"off", "fps", "full"};
        const int statsMode = static_cast<int>(DebugOverlay::getStatsMode());
        out["debug_overlay"] = {{"enabled", DebugOverlay::isEnabled()}, {"console_visible", DebugOverlay::isConsoleVisible()},
                                {"stats", statsMode >= 0 && statsMode < 3 ? statsModes[statsMode] : "off"},
                                {"commands_enabled", console::commandsEnabled()}, {"cheats_used", console::cheatsUsed()}};
    }
    if (playId != NULL_PROJECT_SCENE && s.current.active) out["audio"] = playAudioJson(project);
    // script coroutines and pending timers of the game (get_runtime_entity lists them per script)
    out["coroutines"] = ScriptScheduler::coroutineCount();
    out["timers"] = ScriptScheduler::timerCount();
    if (playId != NULL_PROJECT_SCENE && s.current.active) {
        // the pending timers and delayed calls, nearest first (script-debugging R17)
        out["pending_timers"] = pendingTimersJson(project, out);
        // breakpoint hits and Debug.breakPlay() (R42): the newest, oldest first
        Json hits = Json::array();
        for (const LuaBreakpointHit& hit : LuaBreakpoints::recentHits(10)) hits.push_back(breakpointHitJson(hit));
        if (!hits.empty()) {
            out["breakpoint_hits"] = hits;
            out["breakpoint_hits_total"] = LuaBreakpoints::hitTotal();
        }
    }
    return out;
}

SceneProject* resolveRuntimeScene(Project* project, const Json& ref, std::string& error) {
    if (!project) {
        error = "No project is open.";
        return nullptr;
    }
    const uint32_t playId = project->getPlaySessionSceneId();
    SceneProject* main = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
    if (!main) {
        error = "Nothing is playing. Start the game with play {action: \"start\"} first.";
        return nullptr;
    }
    if (!isRunningState(main->playState)) {
        error = "Play mode is " + McpRefs::playStateName(main->playState) + "; wait until it is playing (play start waits).";
        return nullptr;
    }
    std::vector<SceneProject*> running = runningScenes(project);
    // after a scene load replaced the played scene (another scene, or the same one loaded
    // again: a fresh copy), the default is the main scene the game shows now
    SceneProject* shown = main;
    if (project->isPlayedSceneReplaced(main->id)) {
        Scene* loadedMain = SceneManager::getScenePtr(SceneManager::getCurrentSceneId());
        for (SceneProject* sp : running) {
            if (sp != main && sp->scene == loadedMain) shown = sp;
        }
    }
    if (ref.is_null()) return shown;

    std::string text = ref.is_string() ? ref.get<std::string>() : ref.dump();
    // a Play copy id or a running scene's name
    for (SceneProject* sp : running) {
        if (std::to_string(sp->id) == text || sp->name == text) return sp;
    }
    std::string refError;
    SceneProject* source = McpRefs::resolveScene(project, ref, refError);
    if (source) {
        if (source == main) return shown;
        const uint32_t runtimeId = project->getPlayRuntimeSceneId(source->id);
        if (runtimeId != NULL_PROJECT_SCENE) {
            if (SceneProject* runtime = project->getScene(runtimeId)) return runtime;
        }
    }
    error = "Scene " + text + " is not running. Running scenes:";
    for (SceneProject* sp : running) error += " " + std::to_string(sp->id) + " \"" + sp->name + "\"";
    error += ".";
    return nullptr;
}

std::vector<Entity> liveEntities(Project* project, SceneProject* scene) {
    std::vector<Entity> entities = scene->entities;
    if (project && scene->scene && isRunningState(scene->playState)) {
        for (Entity entity : project->getPlayCreatedEntities(scene)) {
            if (std::find(entities.begin(), entities.end(), entity) == entities.end()) entities.push_back(entity);
        }
    }
    return entities;
}

Entity resolveLiveEntity(Project* project, SceneProject* scene, const Json& ref, std::string& error) {
    if (!scene || !scene->scene) {
        error = "The scene is not loaded.";
        return NULL_ENTITY;
    }
    if (!isRunningState(scene->playState)) return McpRefs::resolveEntity(scene, ref, error);

    const std::vector<Entity> entities = liveEntities(project, scene);
    const std::string label = "scene " + std::to_string(scene->id) + " \"" + scene->name + "\"";
    std::string text;
    if (ref.is_number_integer()) text = std::to_string(ref.get<long long>());
    else if (ref.is_string()) text = ref.get<std::string>();
    else {
        error = "entity must be a GameObject id (integer) or a name path like \"Player/Gun\".";
        return NULL_ENTITY;
    }
    if (!text.empty() && text.size() < 11 && std::all_of(text.begin(), text.end(), ::isdigit)) {
        const Entity entity = static_cast<Entity>(std::stoul(text));
        if (std::find(entities.begin(), entities.end(), entity) != entities.end() && scene->scene->isEntityCreated(entity)) {
            return entity;
        }
        if (!ref.is_string()) {
            error = "No GameObject with id " + text + " in the running " + label + ". List them with list_runtime_entities.";
            return NULL_ENTITY;
        }
    }
    while (!text.empty() && text.front() == '/') text.erase(0, 1);
    const std::vector<Entity> matches = EntityPath::resolve(scene->scene, entities, text);
    if (matches.size() == 1) return matches[0];
    if (matches.size() > 1) {
        EntityPath::Cache cache;
        error = "\"" + text + "\" matches " + std::to_string(matches.size()) + " GameObjects in the running " + label + ":";
        for (size_t i = 0; i < matches.size() && i < 20; i++) {
            error += " " + std::to_string(matches[i]) + " (" + EntityPath::of(scene->scene, matches[i], &cache) + ")";
        }
        error += ". Pass an id or a full path.";
        return NULL_ENTITY;
    }
    error = "No GameObject \"" + text + "\" in the running " + label + ". List them with list_runtime_entities.";
    return NULL_ENTITY;
}

} // namespace w3

namespace {

// ================================================================== Lua evaluation

struct LuaEvalContext {
    Project* project = nullptr;
    SceneProject* scene = nullptr;
    std::vector<std::string>* printed = nullptr;
};

struct LuaSerializer {
    lua_State* L;
    Project* project;
    int maxDepth = 4;
    size_t maxItems = 200;
    size_t maxString = 4000;
    bool iteratePairs = false;   // userdata with __pairs (data-model proxies) as tables
    std::unordered_set<const void*> visiting;

    std::string sceneNameOf(Scene* scene) const {
        if (!project || !scene) return {};
        for (SceneProject& sp : project->getScenes()) if (sp.scene == scene) return sp.name;
        for (SceneProject* sp : runningScenes(project)) if (sp->scene == scene) return sp->name;
        return {};
    }

    SceneProject* sceneProjectOf(Scene* scene) const {
        if (!project || !scene) return nullptr;
        for (SceneProject* sp : runningScenes(project)) if (sp->scene == scene) return sp;
        for (SceneProject* sp : project->getScenesAndPrefabStages()) if (sp->scene == scene) return sp;
        return nullptr;
    }

    std::string luabridgeTypeName(int index) {
        std::string name;
        if (lua_getmetatable(L, index)) {
            lua_rawgetp(L, -1, luabridge::detail::getTypeKey());
            if (lua_isstring(L, -1)) name = lua_tostring(L, -1);
            lua_pop(L, 2);
        }
        return name;
    }

    Json toJson(int index, int depth) {
        index = lua_absindex(L, index);
        switch (lua_type(L, index)) {
            case LUA_TNIL:
            case LUA_TNONE:
                return nullptr;
            case LUA_TBOOLEAN:
                return lua_toboolean(L, index) != 0;
            case LUA_TNUMBER:
                if (lua_isinteger(L, index)) return static_cast<long long>(lua_tointeger(L, index));
                {
                    const double value = lua_tonumber(L, index);
                    if (!std::isfinite(value)) return std::isnan(value) ? "nan" : (value > 0 ? "inf" : "-inf");
                    return value;
                }
            case LUA_TSTRING: {
                size_t len = 0;
                const char* text = lua_tolstring(L, index, &len);
                std::string value(text, len);
                if (value.size() > maxString) value = value.substr(0, maxString) + "...";
                return value;
            }
            case LUA_TTABLE:
                return tableToJson(index, depth);
            case LUA_TFUNCTION:
                return "<function>";
            case LUA_TUSERDATA:
                return userdataToJson(index, depth);
            default: {
                std::string text = luaL_tolstring(L, index, nullptr);
                lua_pop(L, 1);
                return text;
            }
        }
    }

    Json userdataToJson(int index, int depth) {
        if (luabridge::Stack<Vector3>::isInstance(L, index)) {
            if (auto v = luabridge::Stack<Vector3>::get(L, index)) return McpValues::toJson(*v);
        }
        if (luabridge::Stack<Vector2>::isInstance(L, index)) {
            if (auto v = luabridge::Stack<Vector2>::get(L, index)) return McpValues::toJson(*v);
        }
        if (luabridge::Stack<Vector4>::isInstance(L, index)) {
            if (auto v = luabridge::Stack<Vector4>::get(L, index)) return McpValues::toJson(*v);
        }
        if (luabridge::Stack<Quaternion>::isInstance(L, index)) {
            if (auto v = luabridge::Stack<Quaternion>::get(L, index)) return McpValues::toJson(*v);
        }
        if (luabridge::Stack<Rect>::isInstance(L, index)) {
            if (auto v = luabridge::Stack<Rect>::get(L, index)) {
                const Rect r = *v;
                return Json{{"x", r.getX()}, {"y", r.getY()}, {"width", r.getWidth()}, {"height", r.getHeight()}};
            }
        }
        const std::string typeName = luabridgeTypeName(index);
        if (luabridge::Stack<EntityHandle*>::isInstance(L, index)) {
            auto handle = luabridge::Stack<EntityHandle*>::get(L, index);
            if (handle && *handle) {
                EntityHandle* h = *handle;
                Json out = {{"type", typeName.empty() ? "EntityHandle" : typeName}, {"entity", h->getEntity()}};
                // Only scenes the editor still has are dereferenced: a handle kept in a Lua
                // global from an earlier Play can point at a Play copy deleted since
                SceneProject* sp = sceneProjectOf(h->getScene());
                if (!sp) {
                    out["stale"] = true;
                } else if (sp->scene->isEntityCreated(h->getEntity())) {
                    out["name"] = sp->scene->getEntityName(h->getEntity());
                    out["path"] = EntityPath::of(sp->scene, h->getEntity());
                    out["scene"] = sp->name;
                } else {
                    out["destroyed"] = true;
                }
                return out;
            }
        }
        if (luabridge::Stack<Scene*>::isInstance(L, index)) {
            auto scene = luabridge::Stack<Scene*>::get(L, index);
            if (scene && *scene) return Json{{"type", "Scene"}, {"name", sceneNameOf(*scene)}};
        }
        if (iteratePairs && typeName.empty() && luaL_getmetafield(L, index, "__pairs") != LUA_TNIL) {
            lua_pop(L, 1);
            return pairsToJson(index, depth);
        }
        std::string text = luaL_tolstring(L, index, nullptr);
        lua_pop(L, 1);
        return text;
    }

    // A userdata walked through its __pairs (next, state, control), as `pairs` does: an array when
    // its keys are 1..n in order, else an object
    Json pairsToJson(int index, int depth) {
        const void* ptr = lua_topointer(L, index);
        if (visiting.count(ptr)) return "<cycle>";
        const int top = lua_gettop(L);
        luaL_getmetafield(L, index, "__pairs");
        lua_pushvalue(L, index);
        if (lua_pcall(L, 1, 3, 0) != LUA_OK) {
            lua_settop(L, top);
            std::string text = luaL_tolstring(L, index, nullptr);
            lua_pop(L, 1);
            return text;
        }
        visiting.insert(ptr);
        Json array = Json::array();
        Json object = Json::object();
        bool sequence = true;
        size_t count = 0;
        bool more = false;
        while (true) {
            lua_pushvalue(L, top + 1);
            lua_pushvalue(L, top + 2);
            lua_pushvalue(L, top + 3);
            if (lua_pcall(L, 2, 2, 0) != LUA_OK || lua_isnil(L, -2)) {
                lua_settop(L, top + 3);
                break;
            }
            if (count >= maxItems) {
                more = true;
                lua_settop(L, top + 3);
                break;
            }
            std::string key;
            if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2)) {
                const lua_Integer k = lua_tointeger(L, -2);
                if (k != static_cast<lua_Integer>(count) + 1) sequence = false;
                key = std::to_string(k);
            } else {
                sequence = false;
                lua_pushvalue(L, -2);
                key = luaL_tolstring(L, -1, nullptr);
                lua_pop(L, 2);
            }
            Json value = depth + 1 >= maxDepth && (lua_type(L, -1) == LUA_TTABLE || lua_type(L, -1) == LUA_TUSERDATA)
                             ? Json("<nested>") : toJson(-1, depth + 1);
            array.push_back(value);
            object[key] = std::move(value);
            count++;
            lua_pop(L, 1);                 // the value: the key becomes the next control value
            lua_replace(L, top + 3);
        }
        lua_settop(L, top);
        visiting.erase(ptr);
        Json out = sequence && count > 0 ? array : object;
        if (more) {
            if (out.is_array()) out.push_back("... more");
            else out["..."] = "more";
        }
        return out;
    }

    Json tableToJson(int index, int depth) {
        const void* ptr = lua_topointer(L, index);
        if (visiting.count(ptr)) return "<cycle>";
        if (depth >= maxDepth) {
            size_t count = 0;
            lua_pushnil(L);
            while (lua_next(L, index) != 0) {
                count++;
                lua_pop(L, 1);
            }
            return "<table with " + std::to_string(count) + " entries>";
        }
        visiting.insert(ptr);

        // A sequence 1..n is an array
        const lua_Unsigned length = lua_rawlen(L, index);
        size_t count = 0;
        bool sequence = length > 0;
        lua_pushnil(L);
        while (lua_next(L, index) != 0) {
            count++;
            if (sequence) {
                if (!lua_isinteger(L, -2)) sequence = false;
                else {
                    const lua_Integer key = lua_tointeger(L, -2);
                    if (key < 1 || static_cast<lua_Unsigned>(key) > length) sequence = false;
                }
            }
            lua_pop(L, 1);
        }
        if (sequence && count != length) sequence = false;

        Json out;
        if (sequence) {
            out = Json::array();
            for (lua_Unsigned i = 1; i <= length; i++) {
                if (out.size() >= maxItems) {
                    out.push_back("... " + std::to_string(length - out.size()) + " more");
                    break;
                }
                lua_rawgeti(L, index, static_cast<lua_Integer>(i));
                out.push_back(toJson(-1, depth + 1));
                lua_pop(L, 1);
            }
        } else {
            out = Json::object();
            size_t added = 0;
            lua_pushnil(L);
            while (lua_next(L, index) != 0) {
                if (added >= maxItems) {
                    lua_pop(L, 2);
                    out["..."] = std::to_string(count - added) + " more";
                    break;
                }
                std::string key;
                if (lua_type(L, -2) == LUA_TSTRING) {
                    key = lua_tostring(L, -2);
                } else {
                    lua_pushvalue(L, -2);
                    key = luaL_tolstring(L, -1, nullptr);
                    lua_pop(L, 2);
                }
                // the scene handle every script instance carries says nothing useful
                if (key == "__scriptRef" || (key == "scene" && lua_type(L, -1) == LUA_TUSERDATA && depth > 0)) {
                    lua_pop(L, 1);
                    continue;
                }
                out[key] = toJson(-1, depth + 1);
                added++;
                lua_pop(L, 1);
            }
        }
        visiting.erase(ptr);
        return out;
    }
};

} // namespace

namespace w3 {

GameAdvance::GameAdvance(McpContext& c) : ctx(&c) {
    state().time.advancers++;
    applyHold(c);
}

GameAdvance::~GameAdvance() {
    state().time.advancers = std::max(0, state().time.advancers - 1);
    applyHold(*ctx);
}

Json luaToJson(Project* project, lua_State* L, int index, int maxDepth, size_t maxItems) {
    LuaSerializer serializer{L, project, maxDepth, maxItems};
    serializer.iteratePairs = true;
    return serializer.toJson(index, 0);
}

} // namespace w3

namespace {

// The call's context, through a box (a full userdata) the call empties when it returns: a
// function eval_lua defined can outlive it (a coroutine it started, a callback), and then has none
LuaEvalContext* evalContext(lua_State* L) {
    LuaEvalContext** box = static_cast<LuaEvalContext**>(lua_touserdata(L, lua_upvalueindex(1)));
    return box ? *box : nullptr;
}

// Lua is built as C: lua_error longjmps past C++ destructors, so every helper below raises
// errors only once its C++ objects are gone (the message is left on the Lua stack)

int luaEvalPrint(lua_State* L) {
    LuaEvalContext* ctx = evalContext(L);
    if (!ctx) {
        // the eval_lua call ended (a coroutine or callback it started prints): the game's print
        lua_getglobal(L, "print");
        lua_insert(L, 1);
        lua_call(L, lua_gettop(L) - 1, 0);
        return 0;
    }
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; i++) {
        if (i > 1) lua_pushliteral(L, "\t");
        luaL_tolstring(L, i, nullptr);
    }
    if (n == 0) lua_pushliteral(L, "");
    else lua_concat(L, 2 * n - 1);
    size_t len = 0;
    const char* text = lua_tolstring(L, -1, &len);
    if (ctx->printed && ctx->printed->size() < 500) ctx->printed->push_back(std::string(text, len));
    return 0;
}

// Reads a ref argument (integer or string); false with an error message pushed
bool helperRef(lua_State* L, int argIndex, Json& out) {
    if (lua_isinteger(L, argIndex)) {
        out = static_cast<long long>(lua_tointeger(L, argIndex));
        return true;
    }
    if (lua_type(L, argIndex) == LUA_TSTRING) {
        out = std::string(lua_tostring(L, argIndex));
        return true;
    }
    lua_pushfstring(L, "argument %d must be a GameObject id or path (or scene name)", argIndex);
    return false;
}

// The scene a helper works on: its optional scene argument, else the eval's scene
bool helperScene(lua_State* L, int argIndex, SceneProject*& out) {
    LuaEvalContext* ctx = evalContext(L);
    if (!ctx) {
        lua_pushliteral(L, "eval_lua's entity/script/object/getScene helpers work only during the eval_lua call "
                           "(this runs later, in a coroutine or callback it started): keep the values in locals");
        return false;
    }
    out = ctx->scene;
    if (lua_gettop(L) < argIndex || lua_isnil(L, argIndex)) return true;
    Json ref;
    if (!helperRef(L, argIndex, ref)) return false;
    std::string error;
    if (ctx->project->getPlaySessionSceneId() != NULL_PROJECT_SCENE) out = w3::resolveRuntimeScene(ctx->project, ref, error);
    else out = McpRefs::resolveScene(ctx->project, ref, error);
    if (!out) {
        lua_pushstring(L, error.c_str());
        return false;
    }
    return true;
}

bool helperEntity(lua_State* L, SceneProject* sp, int argIndex, Entity& out) {
    LuaEvalContext* ctx = evalContext(L);
    Json ref;
    if (!helperRef(L, argIndex, ref)) return false;
    std::string error;
    out = w3::resolveLiveEntity(ctx->project, sp, ref, error);
    if (out == NULL_ENTITY) {
        lua_pushstring(L, error.c_str());
        return false;
    }
    return true;
}

// entity(ref [, scene]) → GameObject id
int luaEvalEntity(lua_State* L) {
    SceneProject* sp = nullptr;
    Entity entity = NULL_ENTITY;
    if (!helperScene(L, 2, sp) || !helperEntity(L, sp, 1, entity)) return lua_error(L);
    lua_pushinteger(L, static_cast<lua_Integer>(entity));
    return 1;
}

// Pushes the instance, or an error message; true when found
bool pushScriptInstance(lua_State* L, SceneProject* sp, Entity entity, const char* className) {
    const std::string wanted = className ? className : "";
    std::string available;
    if (ScriptComponent* scripts = sp->scene->findComponent<ScriptComponent>(entity)) {
        for (ScriptEntry& entry : scripts->scripts) {
            if (entry.type != ScriptType::LUA) continue;
            available += " " + entry.className;
            if (!entry.instance || (!wanted.empty() && entry.className != wanted)) continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<lua_Integer>(reinterpret_cast<intptr_t>(entry.instance)));
            return true;
        }
    }
    const std::string message = available.empty()
        ? std::string("That GameObject has no Lua script.")
        : "No running Lua script" + (wanted.empty() ? std::string() : " " + wanted) + " on that GameObject (it has:" +
          available + "; script instances exist only while playing).";
    lua_pushstring(L, message.c_str());
    return false;
}

// script(ref [, className [, scene]]) → the Lua script instance (self) of that GameObject
int luaEvalScript(lua_State* L) {
    SceneProject* sp = nullptr;
    Entity entity = NULL_ENTITY;
    if (!helperScene(L, 3, sp) || !helperEntity(L, sp, 1, entity)) return lua_error(L);
    const char* className = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : nullptr;
    if (!pushScriptInstance(L, sp, entity, className)) return lua_error(L);
    return 1;
}

bool pushObjectHandle(lua_State* L, SceneProject* sp, Entity entity, const char* typeName) {
    const std::string type = typeName ? typeName : "GameObject";
    const int top = lua_gettop(L);
    if (LuaBinding::pushScriptObject(L, sp->scene, entity, type)) return true;
    lua_settop(L, top);
    const std::string message = "Can't wrap that GameObject as " + type +
                                " (types: GameObject, Sprite, Text, Image, Camera, Mesh, Model, AudioSource, ...).";
    lua_pushstring(L, message.c_str());
    return false;
}

// object(ref [, type [, scene]]) → an engine handle (GameObject, Sprite, Text, ...)
int luaEvalObject(lua_State* L) {
    SceneProject* sp = nullptr;
    Entity entity = NULL_ENTITY;
    if (!helperScene(L, 3, sp) || !helperEntity(L, sp, 1, entity)) return lua_error(L);
    const char* typeName = lua_type(L, 2) == LUA_TSTRING ? lua_tostring(L, 2) : nullptr;
    if (!pushObjectHandle(L, sp, entity, typeName)) return lua_error(L);
    return 1;
}

// getScene(name) → a Scene of the running game
int luaEvalGetScene(lua_State* L) {
    SceneProject* sp = nullptr;
    if (!helperScene(L, 1, sp)) return lua_error(L);
    if (!sp || !sp->scene || !luabridge::push<Scene*>(L, sp->scene)) lua_pushnil(L);
    return 1;
}

thread_local Clock::time_point evalDeadline;
thread_local double evalTimeoutSeconds = 5.0;

// a client of the shared hook (LuaHooks) while the eval runs: a coroutine the eval made and that
// runs on after it no longer reaches it (#513), and the other clients (breakpoints, the watchdog)
// keep theirs during the eval
void evalTimeoutHook(lua_State* L, lua_Debug*) {
    if (Clock::now() > evalDeadline) {
        char message[192];
        snprintf(message, sizeof(message),
                 "eval_lua: timed out after %.1f s: pass timeout_seconds (up to 60); for longer work, run it as a "
                 "coroutine in a script and wait with wait {until}", evalTimeoutSeconds);
        luaL_error(L, "%s", message);
    }
}

struct LuaEvalResult {
    bool ok = false;
    std::string error;
    Json values = Json::array();
    std::vector<std::string> printed;
};

LuaEvalResult runLua(Project* project, SceneProject* scene, const std::string& code, double timeoutSeconds,
                     int maxDepth, size_t maxItems) {
    LuaEvalResult result;
    lua_State* L = LuaBinding::getLuaState();
    if (!L) {
        result.error = "The Lua state does not exist.";
        return result;
    }
    const int top = lua_gettop(L);

    // An expression first (like a REPL), then a chunk
    const std::string expression = "return " + code;
    int status = luaL_loadbufferx(L, expression.c_str(), expression.size(), "=eval_lua", "t");
    if (status != LUA_OK) {
        lua_pop(L, 1);
        status = luaL_loadbufferx(L, code.c_str(), code.size(), "=eval_lua", "t");
        if (status != LUA_OK) {
            result.error = "Lua syntax error: " + LuaBinding::getLuaStackErrorString(L, -1);
            lua_settop(L, top);
            return result;
        }
    }
    const int chunk = lua_gettop(L);

    LuaEvalContext context;
    context.project = project;
    context.scene = scene;
    context.printed = &result.printed;

    // Environment: reads and global writes go to _G; the helpers live in the env itself. They
    // are set before the metatable: with __newindex in place they would land in _G, and the
    // game's own print would then write through this call's dead context.
    lua_newtable(L);
    if (scene && scene->scene && luabridge::push<Scene*>(L, scene->scene)) {
        lua_setfield(L, -2, "scene");
    }
    const std::pair<const char*, lua_CFunction> helpers[] = {
        {"print", luaEvalPrint}, {"entity", luaEvalEntity}, {"script", luaEvalScript},
        {"object", luaEvalObject}, {"getScene", luaEvalGetScene}
    };
    LuaEvalContext** contextBox = static_cast<LuaEvalContext**>(lua_newuserdatauv(L, sizeof(LuaEvalContext*), 0));
    *contextBox = &context;
    // anchored while the call runs: the box is emptied after it, whatever the collector did
    lua_pushvalue(L, -1);
    const int contextBoxRef = luaL_ref(L, LUA_REGISTRYINDEX);
    for (const auto& [name, fn] : helpers) {
        lua_pushvalue(L, -1);
        lua_pushcclosure(L, fn, 1);
        lua_setfield(L, -3, name);
    }
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__index");
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    if (!lua_setupvalue(L, chunk, 1)) lua_pop(L, 1);

    evalTimeoutSeconds = timeoutSeconds;
    evalDeadline = Clock::now() + std::chrono::milliseconds(static_cast<long long>(timeoutSeconds * 1000.0));
    // a nested eval (a script's eval through the console) keeps the outer deadline's client
    const bool armedHere = !LuaHooks::armed(LuaHooks::Client::EvalTimeout);
    if (armedHere) LuaHooks::arm(LuaHooks::Client::EvalTimeout, LUA_MASKCOUNT, 10000, evalTimeoutHook);

    status = LuaBinding::pcallWithTraceback(L, 0, LUA_MULTRET);

    if (armedHere) LuaHooks::disarm(LuaHooks::Client::EvalTimeout);
    *contextBox = nullptr;
    luaL_unref(L, LUA_REGISTRYINDEX, contextBoxRef);

    if (status != LUA_OK) {
        result.error = LuaBinding::getLuaStackErrorString(L, -1);
        lua_settop(L, top);
        return result;
    }
    LuaSerializer serializer{L, project, maxDepth, maxItems};
    const int results = lua_gettop(L) - (chunk - 1);
    for (int i = 0; i < results; i++) {
        result.values.push_back(serializer.toJson(chunk + i, 0));
    }
    lua_settop(L, top);
    result.ok = true;
    return result;
}

bool luaTruthy(const Json& value) {
    return !(value.is_null() || (value.is_boolean() && !value.get<bool>()));
}

// ================================================================== play start jobs

constexpr const char* kNotSavedNext =
    "Changed by another client or the editor's user (or by none known), so Play ran them from memory and did not save "
    "them: save_scene saves one if its changes are yours to keep. Unnamed `jasperengine-editor call`s are one client: "
    "two agents name themselves with call --client.";

std::vector<std::string> notSavedNames(const Json& notSaved) {
    std::vector<std::string> names;
    for (const Json& entry : notSaved) names.push_back(entry.value("scene", std::string()));
    return names;
}

std::string quotedSceneNames(const std::vector<std::string>& names) {
    std::string text;
    for (const std::string& name : names) text += (text.empty() ? "\"" : ", \"") + name + "\"";
    return text;
}

// in the job's result, so get_job (and `call`, which follows the job) has it too
void addPlaySaves(McpContext& ctx, Json& data) {
    const Project* project = ctx.project();
    if (!project) return;
    const PlaySaveReport& saves = project->getPlaySaveReport();
    if (!saves.saved.empty()) data["saved_scenes"] = saves.saved;
    if (saves.notSaved.empty()) return;
    Json notSaved = Json::array();
    for (const PlaySaveReport::Unsaved& scene : saves.notSaved) {
        notSaved.push_back({{"scene", scene.scene}, {"why", scene.why}, {"changed_by", scene.changedBy}});
    }
    data["not_saved"] = notSaved;
    // a replay's next (wait for it) stays: the text says this one
    if (!data.contains("next")) data["next"] = kNotSavedNext;
}

Json startResultJson(McpContext& ctx, uint64_t startLogId, double seconds) {
    Json data = w3::playStateJson(ctx);
    const input::ParsedScript* replay = recordinput::RecordInput::get().replayScript();
    if (replay) {
        data["next"] = {{"tool", "wait"}, {"args", {{"until", "not InputRecording.isReplaying()"}, {"frames", replay->lastFrame() + 60}}}};
        Json warnings = state().replayWarnings;
        // normalized points scale to another canvas; anchored UI may move (R16)
        const Vector2 recorded = replay->header.canvas;
        const int width = Engine::getCanvasWidth(), height = Engine::getCanvasHeight();
        if (replay->header.kind == input::ScriptKind::Recording && recorded.x > 0 && recorded.y > 0 && width > 0 && height > 0 &&
            std::abs(recorded.x / recorded.y - static_cast<float>(width) / height) > 0.01f) {
            warnings.push_back({{"code", "aspect_mismatch"}, {"recorded_canvas", Json::array({recorded.x, recorded.y})},
                                {"canvas", Json::array({width, height})}});
        }
        if (!warnings.empty()) data["warnings"] = warnings;
    }
    data["startup_seconds"] = round3(seconds);
    data["console_cursor_at_start"] = startLogId;
    data["problems"] = problemsSince(startLogId, 30);
    data["next_cursor"] = Out::lastLogId();
    addPlaySaves(ctx, data);
    return data;
}

void finishStartWaits(McpContext& ctx) {
    PlayToolsState& s = state();
    if (s.startWaits.empty()) return;
    Project* project = ctx.project();
    std::vector<PlayStartWait> keep;
    for (PlayStartWait& wait : s.startWaits) {
        if (wait.job->finished()) continue;
        const uint32_t playId = project->getPlaySessionSceneId();
        SceneProject* sp = project->getScene(wait.sceneId);
        const double seconds = secondsSince(wait.started);
        if (wait.job->cancelRequested() && !wait.cancelling) {
            wait.cancelling = true;
            s.current.stopRequested = true;
            if (playId == wait.sceneId && sp && sp->playState != ScenePlayState::CANCELLING) project->stop(wait.sceneId);
        }
        // auto_pause: once its first frame ran and it is held
        const bool settled = !s.time.autoPause || Engine::isSimulationHeld() || seconds > 30.0;
        if (playId == wait.sceneId && sp && isRunningState(sp->playState) && settled) {
            Json data = startResultJson(ctx, wait.startLogId, seconds);
            wait.job->succeed("Playing \"" + sp->name + "\".", data);
            continue;
        }
        if (playId != wait.sceneId) {
            Json data = startResultJson(ctx, wait.startLogId, seconds);
            if (wait.cancelling || (!s.current.active && s.last.endReason == "cancelled")) {
                wait.job->markCancelled("Play start cancelled: play was stopped while starting.");
                continue;
            }
            std::string message = "Play failed to start";
            const Json& problems = data["problems"];
            // the first compiler diagnostic says more than "Build failed"
            std::string firstError;
            for (const Json& entry : problems) {
                if (entry.value("type", "") == "build" && entry.value("message", "").find("error") != std::string::npos &&
                    entry.value("message", "").find(": ") != std::string::npos) {
                    firstError = entry.value("message", "");
                    break;
                }
            }
            for (const Json& entry : problems) {
                if (!firstError.empty()) break;
                if (entry.value("type", "") == "error") firstError = entry.value("message", "");
            }
            if (!firstError.empty()) message += ": " + firstError.substr(0, 300);
            wait.job->fail(message, data);
            continue;
        }
        if (sp) {
            wait.job->setProgress(-1.0, sp->playState == ScenePlayState::LOADING ? "Loading (building scripts if needed)..." :
                                         McpRefs::playStateName(sp->playState));
        }
        keep.push_back(wait);
    }
    s.startWaits.swap(keep);
}

// ================================================================== tool: play

// A console error from a game script that failed while Play started (a Lua init() that
// threw, a script that did not load, a C++ script crash). Other errors (no audio device...)
// don't make the start a failure.
bool isScriptStartupError(const Json& entry) {
    if (entry.value("type", "") != "error") return false;
    const std::string message = entry.value("message", "");
    static const char* const markers[] = {
        "Lua Error:", "Lua script file not found", "Failed to load Lua file", "Failed to execute Lua module",
        "did not return a table", "Script crash in scene"
    };
    for (const char* marker : markers) {
        if (message.find(marker) != std::string::npos) return true;
    }
    // LuaBinding: "Lua init() failed for 'Player': ..."
    return message.rfind("Lua ", 0) == 0 && message.find("() failed for") != std::string::npos;
}


ToolResult playStartResult(McpContext& ctx, const McpJob& job, bool screenshotLater) {
    (void)screenshotLater;
    Json data = job.result();
    if (!data.is_object()) data = Json::object();
    data["job_id"] = job.id();
    std::string text;
    if (const Project* project = ctx.project(); project && !project->getAudioCaptureError().empty()) {
        data["audio_capture_error"] = project->getAudioCaptureError();
    }
    // what this start saved, and the scenes it played from memory unsaved (#598)
    std::string savesText;
    if (data.contains("saved_scenes")) savesText += " Saved: " + quotedSceneNames(data["saved_scenes"].get<std::vector<std::string>>()) + ".";
    if (data.contains("not_saved")) savesText += " Not saved: " + quotedSceneNames(notSavedNames(data["not_saved"])) + ". " + kNotSavedNext;
    const Json problems = data.value("problems", Json::array());
    Json scriptErrors = Json::array();
    for (const Json& entry : problems) {
        if (entry.is_object() && isScriptStartupError(entry)) scriptErrors.push_back(entry);
    }
    if (job.status() == JobStatus::Succeeded && !scriptErrors.empty()) {
        // The game runs, but a script failed while it started: report it as the error it is
        data["script_errors"] = scriptErrors;
        text = "Play started but " + std::to_string(scriptErrors.size()) +
               " script error(s) happened at startup (the game is still running; fix the script, then play "
               "{action: \"restart\"}, or stop it):\n" + w3::formatConsoleText(scriptErrors, 6000);
        Json others = Json::array();
        for (const Json& entry : problems) {
            if (!(entry.is_object() && isScriptStartupError(entry))) others.push_back(entry);
        }
        if (!others.empty()) text += "\nOther console problems since start:\n" + w3::formatConsoleText(others, 2000);
        return ToolResult::error(text, data);
    }
    if (job.status() == JobStatus::Succeeded) {
        text = job.message() + " Started in " + std::to_string(data.value("startup_seconds", 0.0)).substr(0, 5) + " s." + savesText;
        if (data.contains("audio_capture_error")) text += " Audio capture failed: " + data["audio_capture_error"].get<std::string>() + ".";
        if (AudioCapture::isActive()) {
            data["audio_capture"] = {{"session", AudioCapture::sessionId()}, {"next", "play stop gives the numbers; audio_session report (group audio) reads them"}};
            text += " Capturing audio: play stop gives its numbers, audio_session report (group audio) reads them.";
        }
        if (!problems.empty()) {
            text += " Console problems since start:\n" + w3::formatConsoleText(problems, 4000);
        } else {
            text += " No errors in the console.";
        }
        text += "\nNext: wait / send_input / screenshot / eval_lua; read_console since " +
                std::to_string(data.value("next_cursor", 0ull)) + ".";
        return ToolResult::success(text, data);
    }
    text = job.message() + ".";
    if (!problems.empty()) text += "\n" + w3::formatConsoleText(problems, 8000);
    else text += " Nothing was logged; check read_console.";
    (void)ctx;
    return ToolResult::error(text, data);
}

void replyWithOptionalScreenshot(const CallPtr& call, ToolResult result) {
    w3::CaptureRequest request;
    bool wanted = false;
    std::string error;
    if (!w3::parseScreenshotOption(call->args(), request, wanted, error) || !wanted) {
        if (!error.empty()) result.text += "\n(" + error + ")";
        call->reply(std::move(result));
        return;
    }
    auto shared = std::make_shared<ToolResult>(std::move(result));
    w3::captureView(call, request, [call, shared](w3::CaptureResult capture) {
        if (capture.ok) {
            shared->images.push_back(std::move(capture.image));
            if (!capture.note.empty()) shared->text += "\nScreenshot note: " + capture.note;
        } else {
            shared->text += "\n(Screenshot failed: " + capture.error + ")";
        }
        call->reply(std::move(*shared));
    });
}

void playStart(const CallPtr& call, const Json& sceneRef);

// pause_at (a frame number or a marker name) as the transport's point after `afterFrame`; false + error
// pause_at as text (a frame number or a marker's name); false + error
bool pausePointText(const Json& args, std::string& text, std::string& error) {
    const Json& value = args["pause_at"];
    if (value.is_number_unsigned() || (value.is_number_integer() && value.get<int64_t>() >= 0)) text = std::to_string(value.get<uint64_t>());
    else if (value.is_string() && !value.get<std::string>().empty()) text = value.get<std::string>();
    else {
        error = "pause_at is a frame number (0 or more) or a marker's name.";
        return false;
    }
    if (state().time.autoPause) {
        error = "pause_at runs the replay to its frame: turn auto_pause off (play {action: \"set\", auto_pause: false}).";
        return false;
    }
    return true;
}

bool pausePointArg(const Json& args, const std::string& file, const input::ParsedScript& script, int64_t afterFrame,
                   recordinput::TransportOptions& transport, std::string& error) {
    std::string text;
    if (!pausePointText(args, text, error)) return false;
    uint32_t frame = 0;
    std::string marker;
    if (!recordinput::resolvePausePoint(script, file, text, afterFrame, frame, marker, error)) return false;
    transport.pauseAt = frame;
    transport.pauseMarker = marker;
    transport.fastForward = true;
    return true;
}

// play start / resume with pause_at (R28): replies once the replay pauses (or ends, or Play ends).
// A restart (a point behind the replay) is a new replay session: its first pause counts
void replyWhenReplayPauses(const CallPtr& call, uint64_t serialBefore, uint64_t pausesBefore, double timeout, const std::string& prefix) {
    auto paused = [serialBefore, pausesBefore]() {
        const recordinput::RecordInput& rec = recordinput::RecordInput::get();
        return rec.replaySerial() == serialBefore ? rec.pauseCount() > pausesBefore : rec.pauseCount() > 0;
    };
    call->waitUntil([call, paused]() {
        McpContext& c = call->ctx();
        observeSession(c);
        const recordinput::RecordInput& rec = recordinput::RecordInput::get();
        // a restart stops Play first: not an end
        if (rec.restartPending()) return false;
        return paused() || c.project()->getPlaySessionSceneId() == NULL_PROJECT_SCENE || (rec.replayStarted() && !rec.replayRunning());
    }, static_cast<int>(timeout * 1000.0), [call, paused, prefix](bool timedOut) {
        McpContext& c = call->ctx();
        observeSession(c);
        const recordinput::RecordInput& rec = recordinput::RecordInput::get();
        Json data = w3::playStateJson(c);
        if (paused() && rec.lastPause()) {
            const recordinput::PauseReport& pause = *rec.lastPause();
            data["paused"] = pause.toJson();
            data["next"] = pause.next();
            std::string why = pause.reason + (pause.marker.empty() ? std::string() : " " + pause.marker);
            for (const Json& probe : pause.divergedProbes)
                why += "; " + probe.value("probe", std::string()) + " moved " + std::to_string(probe.value("distance", 0.0)).substr(0, 6);
            replyWithOptionalScreenshot(call, ToolResult::success(prefix + "The replay paused at frame " + std::to_string(pause.frame) + " (" +
                                                                  why + "). Next: " + pause.next(), data));
            return;
        }
        if (timedOut) {
            call->ok(prefix + "The replay is still running to its pause point: poll get_play_state (input.replaying.paused).", data);
            return;
        }
        if (c.project()->getPlaySessionSceneId() == NULL_PROJECT_SCENE) {
            call->fail(prefix + "Play ended before the replay paused: " + sessionSummaryText(state().last), data);
            return;
        }
        const Json replaying = rec.replayingJson();
        call->fail(prefix + "The replay ended at frame " + std::to_string(rec.replayFrame()) + " without pausing" +
                   (replaying.contains("error") ? ": " + replaying["error"].get<std::string>() : std::string(".")), data);
    });
}

void playStop(const CallPtr& call, std::function<void()> after) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const uint32_t playId = project->getPlaySessionSceneId();
    PlayToolsState& s = state();
    const Json& args = call->args();
    const double timeout = std::clamp(args.value("timeout_seconds", 120.0), 1.0, 3600.0);

    if (playId == NULL_PROJECT_SCENE) {
        if (after) {
            after();
            return;
        }
        Json data = w3::playStateJson(ctx);
        call->ok("Not playing." + (s.last.serial ? " Last session: " + sessionSummaryText(s.last) : std::string()), data);
        return;
    }
    SceneProject* sp = project->getScene(playId);
    s.current.stopRequested = true;
    releaseHeldInput(ctx);
    // an agent's Stop: the Play Mode Changes window stays shut (keep_changes, get_play_changes)
    PlayChangeReview::get().setQuietStop(true);
    if (sp && sp->playState != ScenePlayState::CANCELLING) project->stop(playId);
    ensureMonitor(ctx);

    call->waitUntil([call, playId]() {
        McpContext& c = call->ctx();
        observeSession(c);
        Project* p = c.project();
        SceneProject* scene = p->getScene(playId);
        return p->getPlaySessionSceneId() == NULL_PROJECT_SCENE && (!scene || scene->playState == ScenePlayState::STOPPED);
    }, static_cast<int>(timeout * 1000.0), [call, after, playId](bool timedOut) {
        McpContext& c = call->ctx();
        observeSession(c);
        PlayChangeReview::get().setQuietStop(false);
        if (timedOut) {
            call->fail("Play mode is still stopping (waiting for a C++ build to cancel?). Check get_play_state.",
                       w3::playStateJson(c));
            return;
        }
        if (after) {
            after();
            return;
        }
        // keep_changes: what to do with the edits made while playing (absent: they wait, get_play_changes)
        std::string keepNote;
        const std::string keep = call->args().value("keep_changes", std::string());
        Json kept = nullptr;
        if (PlayChangeReview::get().pending(playId)) {
            if (keep == "all") {
                PlayChangeReview::ApplyResult applied = PlayChangeReview::get().apply(c.project(), playId, nullptr);
                kept = {{"kept", applied.kept.size()}, {"skipped", applied.skipped.size()}};
                if (applied.entryId != 0) kept["undo"] = {{"id", applied.entryId}, {"name", applied.entryName}};
                keepNote = " Kept " + std::to_string(applied.kept.size()) + " play-mode change(s)" +
                           (applied.skipped.empty() ? std::string(".") : ", " + std::to_string(applied.skipped.size()) + " could not be kept.");
            } else if (keep == "none") {
                PlayChangeReview::get().discard(playId);
                keepNote = " Play-mode changes discarded.";
            } else {
                keepNote = " " + std::to_string(PlayChangeReview::get().pendingCount(playId)) +
                           " play-mode change(s) can be kept: get_play_changes, then apply_play_changes.";
            }
        }
        const SessionRecord& last = state().last;
        Json data = w3::playStateJson(c);
        data["problems"] = problemsSince(last.startLogId, 30);
        data["next_cursor"] = Out::lastLogId();
        // the Stop's own main-thread CPU, without the frames drawn while it ran (S71's gate)
        data["stop_cpu_ms"] = std::round(c.project()->getLastStopCpuMs() * 10.0) / 10.0;
        if (!kept.is_null()) data["kept_changes"] = kept;
        std::string text = "Stopped. " + sessionSummaryText(last) + " The scene is back to its edit-time state." + keepNote;
        // Check Build Content in Play (scene-check-presets-build-content R22): what the game loaded that builds leave out
        const PlayContentCheck& contentCheck = PlayContentCheck::get();
        if (contentCheck.ran()) {
            const size_t count = contentCheck.count();
            data["content_loads"] = contentCheck.rowsJson(50);
            data["content_loads_count"] = count;
            if (count > 0) {
                const std::string next = contentCheck.next(*c.project());
                const std::string before = data.contains("next") && data["next"].is_string() ? data["next"].get<std::string>() + " " : std::string();
                data["next"] = before + next;
                text += "\n" + std::to_string(count) + " file(s) the game loaded are not in builds (content_loads; all: get_build_report "
                        "{play_loads: true}). " + next;
            }
        }
        if (!data["problems"].empty()) text += "\nProblems during the session:\n" + w3::formatConsoleText(data["problems"], 4000);
        // the capture's numbers, read off the main thread (R20)
        const std::string session = c.project()->takeAudioCaptureSession();
        if (!session.empty()) {
            const std::filesystem::path root = AudioAnalysis::captureRoot(c.project()->getProjectPath());
            auto summary = std::make_shared<Json>();
            JobPtr job = c.jobs().create("play_audio_summary", "Measure the audio capture");
            jobs::submit([root, session, summary, job]() {
                AudioAnalysis::Capture capture;
                AudioSessionData audio;
                std::string error;
                if (AudioAnalysis::findCapture(root, session, std::string(), capture, error) && AudioSessionReader::load(capture, 0.0, -1.0, audio, error)) {
                    *summary = AudioSessionReader::stopSummary(audio);
                    job->succeed("Measured.", *summary);
                } else {
                    job->fail(error);
                }
            }, {jobs::Lane::Background, jobs::GateClass::Default, "play-audio-summary"});
            replyWhenJobDone(call, job, true, 120.0, [data, text, summary](const McpJob&) mutable {
                if (summary->is_object()) {
                    const Json& audio = *summary;
                    data["audio"] = audio;
                    const auto number = [&audio](const char* key) { return audio[key].is_number() ? std::to_string(audio[key].get<double>()).substr(0, 6) : std::string("none"); };
                    text += "\nAudio capture " + audio.value("session", "") + ": " + number("duration_s") + " s, " + number("integrated_lufs") + " LUFS, momentary max " +
                            number("momentary_max") + ", true peak " + number("true_peak_dbtp") + " dBTP, " + std::to_string(audio.value("voices_started", 0)) + " voices. Next: audio_session report.";
                }
                return ToolResult::success(text, data);
            });
            return;
        }
        call->ok(text, data);
    });
}

void playStart(const CallPtr& call, const Json& sceneRef) {
    // Play builds the C++ scripts: not while an export or compile_scripts job holds the project
    if (call->server().refuseIfBusy(call, ToolActivity::PlayStart)) return;
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const Json& args = call->args();
    const bool wait = args.value("wait", true);
    const double timeout = std::clamp(args.value("timeout_seconds", 120.0), 1.0, 3600.0);

    // input: a .input.json replayed from the first frame the scene runs (R16, R21); a recording
    // plays its scene unless scene is given
    std::shared_ptr<input::ParsedScript> replay;
    const std::string inputFile = args.value("input", "");
    Json sceneToPlay = sceneRef;
    state().replayWarnings = Json::array();
    // the replay transport (replay-transport-and-benchmark.md R28): pause points and divergence pauses
    recordinput::TransportOptions transport;
    const bool hasPauseAt = args.contains("pause_at") && !args["pause_at"].is_null();
    if ((hasPauseAt || (args.contains("pause_on_divergence") && !args["pause_on_divergence"].is_null())) && inputFile.empty()) {
        call->fail(std::string(hasPauseAt ? "pause_at" : "pause_on_divergence") +
                   " needs input: play {action: \"start\", input: \"<file>\", pause_at: N}.");
        return;
    }
    if (!inputFile.empty()) {
        std::string error;
        if (!recordinput::RecordInput::get().loadReplay(inputFile, replay, error)) {
            call->fail(error);
            return;
        }
        transport.pauseOnDivergence = args.value("pause_on_divergence", true);
        if (hasPauseAt) {
            // a replay about to start: a marker at frame 0 is the first one (-1: before any frame)
            if (!pausePointArg(args, inputFile, *replay, -1, transport, error)) {
                call->fail(error);
                return;
            }
        }
        const std::string& recordedScene = replay->header.scene;
        if (replay->header.kind == input::ScriptKind::Recording && !recordedScene.empty()) {
            if (sceneRef.is_null()) sceneToPlay = recordedScene;
            else state().replayWarnings.push_back({{"code", "scene_override"}, {"recorded_scene", recordedScene}});
        }
    }

    SceneProject* sp = nullptr;
    if (!sceneToPlay.is_null()) {
        std::string error;
        sp = McpRefs::resolveScene(project, sceneToPlay, error);
        if (!sp) {
            call->fail(error);
            return;
        }
        if (project->isPrefabStage(sp->id)) sp = project->getScene(project->getSceneBehindPrefabStage(sp->id));
    } else if (project->getPlaySessionSceneId() != NULL_PROJECT_SCENE) {
        sp = w3::gameViewScene(project);
    } else {
        sp = w3::defaultPlayScene(project);
    }
    if (!sp) {
        call->fail("No scene to play: open or create a scene first.");
        return;
    }
    if (!sp->scene || !sp->opened) {
        call->fail("Scene \"" + sp->name + "\" is not open in the editor; open it first (Play runs an open scene, "
                   "like the toolbar), or play the scene that loads it.");
        return;
    }

    const uint32_t playId = project->getPlaySessionSceneId();
    if (playId != NULL_PROJECT_SCENE) {
        SceneProject* playing = project->getScene(playId);
        if (playId == sp->id && playing && isRunningState(playing->playState)) {
            Json data = w3::playStateJson(ctx);
            replyWithOptionalScreenshot(call, ToolResult::success(
                "Already playing \"" + sp->name + "\" (" + McpRefs::playStateName(playing->playState) +
                "). Use action restart to start over.", data));
            return;
        }
        if (playId == sp->id && playing && playing->playState == ScenePlayState::LOADING) {
            // join the startup already under way
            for (PlayStartWait& w : state().startWaits) {
                if (w.sceneId == playId && !w.job->finished()) {
                    replyWhenJobDone(call, w.job, wait, timeout, [call](const McpJob& job) {
                        return playStartResult(call->ctx(), job, false);
                    });
                    return;
                }
            }
        }
        if (playing && playing->playState == ScenePlayState::CANCELLING) {
            call->fail("Play mode is still stopping; call get_play_state until it is stopped, then start again.",
                       w3::playStateJson(ctx));
            return;
        }
        call->fail("\"" + (playing ? playing->name : std::string("?")) + "\" is " +
                   (playing ? McpRefs::playStateName(playing->playState) : std::string("playing")) +
                   "; stop it first (play {action: \"stop\"}) or use action restart.", w3::playStateJson(ctx));
        return;
    }
    if (sp->playState != ScenePlayState::STOPPED) {
        call->fail("Scene \"" + sp->name + "\" is " + McpRefs::playStateName(sp->playState) + "; try again in a moment.");
        return;
    }

    // Play Data: the project's folder, an empty one, or a copy of a snapshot (project-test-runner R43)
    const std::string data = args.value("data", std::string("project"));
    {
        std::string error;
        if (!gametests::PlayData::validProfile(project, data, error)) {
            call->fail(error);
            return;
        }
    }
    observeSession(ctx);
    releaseHeldInput(ctx);
    const uint64_t startLogId = Out::lastLogId();
    state().pendingStartLogId = startLogId;
    if (replay) recordinput::RecordInput::get().prepareReplay(replay, inputFile, {}, true, transport);
    if (args.contains("data")) gametests::PlayData::get().setNextSession(data);
    project->start(sp->id, McpUndo::callClient(*call).key);
    if (project->getPlaySessionSceneId() != sp->id) {
        state().pendingStartLogId = 0;
        if (replay) recordinput::RecordInput::get().cancelPrepared();
        Json problems = problemsSince(startLogId, 20);
        call->fail("Play did not start." + (problems.empty() ? std::string() : "\n" + w3::formatConsoleText(problems)),
                   Json{{"problems", problems}});
        return;
    }
    observeSession(ctx);
    state().current.owner = args.value("owner", std::string());

    JobPtr job = ctx.jobs().create("play", "Play \"" + sp->name + "\"");
    job->setProgress(-1.0, "Starting");
    const uint32_t sceneId = sp->id;
    job->setCancelHandler([&ctx, sceneId]() {
        // finishStartWaits stops play on the next frame and marks the job cancelled
        (void)sceneId;
        ensureMonitor(ctx);
    });
    PlayStartWait startWait;
    startWait.job = job;
    startWait.sceneId = sceneId;
    startWait.startLogId = startLogId;
    startWait.started = Clock::now();
    state().startWaits.push_back(startWait);
    ensureMonitor(ctx);

    if (!wait) {
        call->ok("Play is starting (job " + job->id() + "). Poll get_job or get_play_state; play {action:\"start\"} "
                 "again joins it.", Json{{"job_id", job->id()}, {"state", "loading"}});
        return;
    }
    // pause_at: the reply waits for the replay to pause there (it runs there without drawing)
    if (replay && hasPauseAt) {
        call->waitUntil([job]() { return job->finished(); }, static_cast<int>(timeout * 1000.0), [call, job, timeout](bool timedOut) {
            if (timedOut) {
                call->ok("Play is still starting (job " + job->id() + "): poll get_job.", job->toJson(10));
                return;
            }
            ToolResult result = playStartResult(call->ctx(), *job, false);
            if (result.isError) {
                call->reply(std::move(result));
                return;
            }
            replyWhenReplayPauses(call, recordinput::RecordInput::get().replaySerial(), 0, timeout, result.text + "\n");
        });
        return;
    }
    // Screenshots only make sense once it plays: reply, then shoot
    const bool wantsShot = args.contains("screenshot") && !args["screenshot"].is_null() && args["screenshot"] != false;
    if (!wantsShot) {
        replyWhenJobDone(call, job, true, timeout, [call](const McpJob& done) {
            return playStartResult(call->ctx(), done, false);
        });
        return;
    }
    call->waitUntil([job]() { return job->finished(); }, static_cast<int>(timeout * 1000.0), [call, job](bool timedOut) {
        if (timedOut) {
            call->ok("Play is still starting (job " + job->id() + "): poll get_job.", job->toJson(10));
            return;
        }
        ToolResult result = playStartResult(call->ctx(), *job, true);
        if (result.isError) {
            call->reply(std::move(result));
            return;
        }
        // let the first frames draw
        call->afterFrames(3, [call, result]() mutable { replyWithOptionalScreenshot(call, std::move(result)); });
    });
}

// play's time_scale / fixed_fps / auto_pause (any action); false + error for bad values
bool applyTimeArgs(McpContext& ctx, const Json& args, std::string& error) {
    TimeControl next = state().time;
    if (args.contains("time_scale") && !args["time_scale"].is_null()) {
        if (!args["time_scale"].is_number() || args["time_scale"].get<double>() < 0.0 || args["time_scale"].get<double>() > 100.0) {
            error = "time_scale must be a number from 0 to 100 (1 = real time, 0.5 = half speed, 0 = frozen).";
            return false;
        }
        next.timeScale = args["time_scale"].get<double>();
    }
    if (args.contains("fixed_fps") && !args["fixed_fps"].is_null()) {
        const Json& v = args["fixed_fps"];
        if (v.is_boolean()) next.fixedFps = v.get<bool>() ? 60 : 0;
        else if (v.is_number_integer() && v.get<int>() >= 0 && v.get<int>() <= 1000) next.fixedFps = v.get<int>();
        else {
            error = "fixed_fps must be an integer from 0 (real time) to 1000; 60 = every frame advances exactly 1/60 s.";
            return false;
        }
    }
    if (args.contains("auto_pause") && !args["auto_pause"].is_null()) {
        if (!args["auto_pause"].is_boolean()) {
            error = "auto_pause must be true or false.";
            return false;
        }
        next.autoPause = args["auto_pause"].get<bool>();
    }
    if (args.contains("render") && !args["render"].is_null()) {
        if (!args["render"].is_boolean()) {
            error = "render must be true or false (false: the game updates without drawing).";
            return false;
        }
        next.render = args["render"].get<bool>();
    }
    const bool clockChanged = next.timeScale != state().time.timeScale || next.fixedFps != state().time.fixedFps ||
                              args.contains("time_scale") || args.contains("fixed_fps");
    next.advancers = state().time.advancers;
    state().time = next;
    ctx.app().setGameRenderOff(!next.render);
    if (clockChanged && ctx.project() && ctx.project()->getPlaySessionSceneId() != NULL_PROJECT_SCENE) applyTimeSettings();
    applyHold(ctx);
    return true;
}

std::string timeSummary() {
    const TimeControl& t = state().time;
    std::string text = "Clock: ";
    text += t.fixedFps > 0 ? "fixed 1/" + std::to_string(t.fixedFps) + " s per frame" : std::string("real time");
    if (t.timeScale != 1.0) text += ", time_scale " + std::to_string(t.timeScale).substr(0, 5);
    if (t.autoPause) text += ", auto_pause (the game only runs inside wait / send_input / step)";
    if (!t.render) text += ", render off (the game updates without drawing; screenshots of it are refused)";
    return text + ".";
}

void playTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    if (!project) {
        call->fail("No project is open.");
        return;
    }
    observeSession(ctx);
    const std::string action = lowerCopy(args.value("action", ""));
    const Json sceneRef = args.contains("scene") ? args["scene"] : Json();
    if (w3::refuseForeignPlay(call, "play " + action, true)) return;
    {
        std::string error;
        if (!applyTimeArgs(ctx, args, error)) {
            call->fail(error);
            return;
        }
    }
    if (args.contains("pause_at") && !args["pause_at"].is_null() && action != "start" && action != "restart" && action != "resume") {
        call->fail("pause_at is for start (with input), restart and resume.");
        return;
    }
    if (action == "set") {
        Json data = w3::playStateJson(ctx);
        call->ok(timeSummary() + (project->getPlaySessionSceneId() == NULL_PROJECT_SCENE
                                      ? " Applies when play starts (and to later sessions until changed)."
                                      : " Applied to the running game."), data);
        return;
    }

    if (action == "start" || action == "restart") {
        // Play writes generated sources and build trees into the project's internal folder (in
        // later frames too, outside this call's write scope): it must stay inside the project
        if (const std::string escape = McpRefs::internalFoldersEscape(project); !escape.empty()) {
            call->fail(escape);
            return;
        }
    }
    if (action == "start") {
        playStart(call, sceneRef);
        return;
    }
    if (action == "stop") {
        playStop(call, nullptr);
        return;
    }
    if (action == "restart") {
        Json scene = sceneRef;
        if (scene.is_null() && project->getPlaySessionSceneId() != NULL_PROJECT_SCENE) {
            scene = project->getPlaySessionSceneId();
        }
        playStop(call, [call, scene]() { playStart(call, scene); });
        return;
    }

    const uint32_t playId = project->getPlaySessionSceneId();
    SceneProject* sp = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
    if (action != "pause" && action != "resume" && action != "step") {
        call->fail("action must be start, stop, restart, pause, resume, step or set.");
        return;
    }
    if (!sp || !isRunningState(sp->playState)) {
        call->fail(std::string("Can't ") + action + ": " +
                   (sp ? "play mode is " + McpRefs::playStateName(sp->playState) + "." : "nothing is playing; use action start."),
                   w3::playStateJson(ctx));
        return;
    }
    const uint64_t cursor = Out::lastLogId();

    if (action == "pause") {
        project->pause(playId);
        replyWithOptionalScreenshot(call, ToolResult::success("Paused \"" + sp->name + "\". Use step to advance frame by frame, resume to continue.",
                                                             w3::playStateJson(ctx)));
        return;
    }
    if (action == "resume" && args.contains("pause_at") && !args["pause_at"].is_null()) {
        // run to a point of the replay (R28): ahead, it fast-forwards there; behind (or once it
        // ended), the session restarts from Play's start on the same Play Data and runs to it
        recordinput::RecordInput& rec = recordinput::RecordInput::get();
        if (!rec.replayScript() || !rec.replayStarted()) {
            call->fail("pause_at needs a replay: play {action: \"start\", input: \"<file>\", pause_at: N}.");
            return;
        }
        std::string text, error;
        if (!pausePointText(args, text, error)) {
            call->fail(error);
            return;
        }
        const uint64_t serial = rec.replaySerial();
        const uint64_t before = rec.pauseCount();
        const bool restarts = !rec.replayRunning() || [&]() {
            uint32_t frame = 0;
            std::string marker, ignored;
            return recordinput::resolvePausePoint(*rec.replayScript(), rec.replayFileName(), text, rec.replayFrame(), frame, marker, ignored) &&
                   recordinput::runToRestarts(rec.replayFrame(), false, frame);
        }();
        if (!rec.runTo(text, error)) {
            call->fail(error);
            return;
        }
        const double timeout = std::clamp(args.value("timeout_seconds", 120.0), 1.0, 3600.0);
        replyWhenReplayPauses(call, serial, before, timeout,
                              restarts ? "Behind the replay: restarted \"" + sp->name + "\" from Play's start on the same data. "
                                       : "Resumed \"" + sp->name + "\". ");
        return;
    }
    if (action == "resume") {
        project->resume(playId);
        replyWithOptionalScreenshot(call, ToolResult::success("Resumed \"" + sp->name + "\".", w3::playStateJson(ctx)));
        return;
    }

    // step: n frames, each a single update of the paused game
    state().inputEnd = {};
    const int frames = std::clamp(args.value("frames", 1), 1, 600);
    auto done = std::make_shared<int>(0);
    auto finish = [call, done, cursor](const std::string& note) {
        McpContext& cx = call->ctx();
        observeSession(cx);
        Json data = w3::playStateJson(cx);
        w3::ConsoleQuery query;
        query.since = cursor;
        query.limit = 50;
        w3::ConsoleResult console = w3::queryConsole(query);
        data["stepped_frames"] = *done;
        data["console"] = console.entries;
        data["next_cursor"] = console.nextCursor;
        std::string text = "Stepped " + std::to_string(*done) + " frame(s)" + note + ".";
        if (!console.entries.empty()) text += " Console:\n" + w3::formatConsoleText(console.entries, 3000);
        // stepping that ends play (crash) is an error
        replyWithOptionalScreenshot(call, cx.project()->getPlaySessionSceneId() == NULL_PROJECT_SCENE
            ? ToolResult::error(text + "\nPlay ended: " + sessionSummaryText(state().last), data)
            : ToolResult::success(text, data));
    };

    // auto_pause: the game stays "playing" and runs exactly `frames` frames
    if (state().time.autoPause && sp->playState == ScenePlayState::PLAYING) {
        auto advance = std::make_shared<Advance>();
        const uint64_t base = Engine::getTotalGameFrames();
        advance->acquire(ctx);
        auto progress = std::make_shared<FrameProgress>();
        auto stalled = std::make_shared<bool>(false);
        call->waitUntil([call, playId, base, frames, done, progress, stalled]() {
            McpContext& cx = call->ctx();
            observeSession(cx);
            *done = static_cast<int>(Engine::getTotalGameFrames() - base);
            if (cx.project()->getPlaySessionSceneId() != playId || *done >= frames) return true;
            *stalled = progress->stalled();
            return *stalled;
        }, 0, [advance, finish, playId, call, stalled](bool timedOut) {
            advance->release();
            if (call->ctx().project()->getPlaySessionSceneId() != playId) finish(", then play ended");
            else finish(*stalled || timedOut ? " (stopped: the game did not advance for " + std::to_string((int)kStallSeconds) +
                                               " s; is it rendering?); held" : "; held (auto_pause)");
        });
        return;
    }

    if (sp->playState == ScenePlayState::PLAYING) project->pause(playId);
    auto remaining = std::make_shared<int>(frames);
    auto advance = std::make_shared<Advance>();
    advance->acquire(ctx);   // a held simulation would not step
    auto stepOnce = std::make_shared<std::function<void()>>();
    *stepOnce = [call, playId, remaining, done, stepOnce, finish, advance]() {
        McpContext& c = call->ctx();
        Project* p = c.project();
        SceneProject* scene = p->getScene(playId);
        if (!scene || p->getPlaySessionSceneId() != playId || !isRunningState(scene->playState) || call->cancelled()) {
            advance->release();
            finish(", then play ended");
            return;
        }
        if (*remaining <= 0) {
            advance->release();
            finish("; paused");
            return;
        }
        p->step(playId);
        call->waitUntil([call, playId]() {
            McpContext& cx = call->ctx();
            observeSession(cx);
            return !cx.project()->isStepPending(playId) || cx.project()->getPlaySessionSceneId() != playId;
        }, static_cast<int>(kStallSeconds * 1000.0), [remaining, done, stepOnce, advance, finish](bool timedOut) {
            if (timedOut) {
                // the step did not happen: not counted, and no more steps
                advance->release();
                finish(" (stopped: a step did not run in " + std::to_string((int)kStallSeconds) + " s; is the game rendering?)");
                return;
            }
            (*remaining)--;
            (*done)++;
            (*stepOnce)();
        });
    };
    (*stepOnce)();
}

// ================================================================== tool: get_play_state

void getPlayStateTool(const CallPtr& call) {
    McpContext& ctx = call->ctx();
    observeSession(ctx);
    if (ctx.project() && ctx.project()->getPlaySessionSceneId() != NULL_PROJECT_SCENE) ensureMonitor(ctx);
    Json data = w3::playStateJson(ctx);
    data["console_cursor"] = Out::lastLogId();
    PlayToolsState& s = state();
    std::string text = "Play state: " + data.value("state", std::string("?"));
    if (data.contains("scene")) text += " (\"" + data["scene"].value("name", std::string()) + "\")";
    text += ".";
    if (s.current.active) {
        text += " Session: " + std::to_string((int)secondsSince(s.current.startTime)) + " s, " +
                std::to_string(s.current.errors) + " error(s) logged.";
        if (!s.current.crash.empty()) text += " CRASHED: " + s.current.crash;
        text += " Script coroutines: " + std::to_string(data.value("coroutines", 0)) + ", timers: " +
                std::to_string(data.value("timers", 0)) + ".";
        // paused by a breakpoint or Debug.breakPlay() (script-debugging R42): only the pause a hit
        // asked for, not a Pause after one
        std::string pauseReason;
        uint64_t pauseHit = 0;
        if (data.value("state", std::string()) == "paused" && PlayBreak::pausedBy(&pauseReason, &pauseHit)) {
            text += " Paused by " + pauseReason + ".";
            Json pause = {{"reason", pauseReason}};
            if (pauseHit) pause["hit"] = pauseHit;
            data["paused_by"] = pause;
            if (pauseHit) {
                data["next"] = "breakpoint_hits (id " + std::to_string(pauseHit) + ") holds the locals, upvalues, self and traceback "
                               "at that line (as of that line; the frame ran on). play {action: \"resume\"} goes on, "
                               "{action: \"step\"} runs one frame.";
            }
        }
    } else if (s.last.serial != 0) {
        text += " Last session: " + sessionSummaryText(s.last);
    }
    call->ok(text, data);
}

// ================================================================== tool: eval_lua

// a console result's text for the reply: its lines (and value), or the error with the fix
std::string consoleResultText(const Json& command) {
    std::string text;
    if (command.value("ok", false)) {
        if (command.contains("lines") && command["lines"].is_array())
            for (const Json& printed : command["lines"]) text += (text.empty() ? "" : "\n") + printed.get<std::string>();
        if (text.empty()) text = "OK (no output).";
        if (command.contains("value") && !command["value"].is_null()) text += "\nvalue: " + command["value"].dump();
    } else {
        const std::string status = command.value("status", "");
        text = command.value("error", "");
        if (command.contains("usage")) text += " Usage: " + command.value("usage", "");
        if (status == "unknown") text += " eval_lua {command: \"help\"} lists the commands.";
        if (status == "disabled")
            text += " Turn them on: set_project_settings {values: {\"debug.console_commands\": \"development\"}}.";
        if (command.contains("log") && command["log"].is_array())
            for (const Json& entry : command["log"]) text += "\n" + entry.value("level", "") + ": " + entry.value("message", "");
    }
    if (text.size() > 20000) text = text.substr(0, 20000) + " ... (see structuredContent)";
    return text;
}

// eval_lua {command}: a console line run as the developer typed it (console::Source::Agent)
void evalConsoleCommand(const CallPtr& call, const std::string& line) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    if (line.find_first_not_of(" \t") == std::string::npos) {
        call->fail("command is empty. Example: {\"command\": \"help\"} lists the game's console commands.");
        return;
    }
    if (project->getPlaySessionSceneId() == NULL_PROJECT_SCENE) {
        call->fail("Console commands run in the playing game: start it with play {action: \"start\"} first.");
        return;
    }
    const uint64_t cursor = Out::lastLogId();
    const console::Result result = console::execute(line, console::Source::Agent);

    w3::ConsoleQuery query;
    query.since = cursor;
    query.limit = 50;
    w3::ConsoleResult lines = w3::queryConsole(query);

    const Json command = console::resultJson(result);
    Json data = {{"mode", "play"}, {"command", command}, {"console", lines.entries}, {"next_cursor", lines.nextCursor}};
    // a clamped variable: where its range is (console-variables-and-remote-console R28)
    const std::string hint = console::clampHint(command);
    if (!hint.empty()) data["next"] = hint;
    std::string text = consoleResultText(command);
    observeSession(ctx);
    if (project->getPlaySessionSceneId() == NULL_PROJECT_SCENE) text += "\nPlay ended: " + sessionSummaryText(state().last);
    if (result.ok()) call->ok(text, data);
    else call->fail(text, data);
}

// eval_lua {command, device}: the line through the remote console of a game a device run keeps
// going (console-variables-and-remote-console R29); the device answers off the main thread
void evalDeviceCommand(const CallPtr& call, const std::string& line, const std::string& deviceId) {
    if (line.find_first_not_of(" \t") == std::string::npos) {
        call->fail("command is empty. Example: {\"command\": \"help\", \"device\": \"" + deviceId + "\"} lists the game's console commands.");
        return;
    }
    std::vector<platform::DeviceRuns::Run> running;
    for (const platform::DeviceRuns::Run& run : platform::DeviceRuns::get().runs())
        if (run.state.running) running.push_back(run);
    std::string ids;
    for (const platform::DeviceRuns::Run& run : running) ids += (ids.empty() ? "" : ", ") + run.device.id;
    if (running.empty()) {
        call->fail("No game runs on a device: start one with run_build {device: \"host\", keep_running: true} (or another device), "
                   "then pass its device id.");
        return;
    }
    const platform::DeviceRuns::Run* target = nullptr;
    if (deviceId == "auto") {
        if (running.size() > 1) {
            call->fail("device auto: several games run (" + ids + "): pass one of their ids.");
            return;
        }
        target = &running.front();
    } else {
        for (const platform::DeviceRuns::Run& run : running)
            if (run.device.id == deviceId) target = &run;
        if (!target) {
            call->fail("No game runs on device '" + deviceId + "': running now: " + ids + " (run_build {device: \"" + deviceId +
                       "\", keep_running: true} starts one there).");
            return;
        }
    }
    struct Outcome {
        std::atomic<bool> done{false};
        bool ok = false;
        Json answer;
        std::string error;
    };
    auto outcome = std::make_shared<Outcome>();
    const platform::RunDevice device = target->device;
    jasperengine::thread::spawnNamed("je-device-console", [outcome, device, line]() {
        outcome->ok = platform::DeviceRuns::get().console(device.id, Json{{"command", line}}, outcome->answer, outcome->error);
        outcome->done = true;
    }).detach();
    call->waitUntil([outcome]() { return outcome->done.load(); }, platform::DeviceRuns::CONSOLE_TIMEOUT_MS + 5000,
                    [call, outcome, device](bool timedOut) {
        if (timedOut || !outcome->ok) {
            call->fail(timedOut ? device.name + " did not answer (read_console categories [\"device\"] for its log)." : outcome->error + ".");
            return;
        }
        Json command;
        std::string error;
        if (!platform::deviceconsole::resultOf(outcome->answer, command, error)) {
            call->fail(device.name + ": " + error + ".");
            return;
        }
        Json data = {{"mode", "device"}, {"device", {{"id", device.id}, {"name", device.name}}}, {"command", command}};
        const std::string hint = console::clampHint(command);
        if (!hint.empty()) data["next"] = hint;
        const std::string text = "[" + device.name + "] " + consoleResultText(command);
        if (command.value("ok", false)) call->ok(text, data);
        else call->fail(text, data);
    });
}

void evalLuaTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    if (!project) {
        call->fail("No project is open.");
        return;
    }
    observeSession(ctx);
    const bool hasCode = args.contains("code") && !args["code"].is_null();
    const bool hasCommand = args.contains("command") && !args["command"].is_null();
    if (hasCode == hasCommand) {
        call->fail("Pass code (Lua) or command (a console line), not both.");
        return;
    }
    const bool hasDevice = args.contains("device") && args["device"].is_string();
    if (hasDevice && hasCode) {
        call->fail("device runs console commands: pass command, not code.");
        return;
    }
    if (hasCommand && hasDevice) {
        evalDeviceCommand(call, args["command"].is_string() ? args["command"].get<std::string>() : std::string(), args["device"].get<std::string>());
        return;
    }
    if (hasCommand) {
        evalConsoleCommand(call, args["command"].is_string() ? args["command"].get<std::string>() : std::string());
        return;
    }
    const std::string code = args.value("code", "");
    if (code.empty()) {
        call->fail("code is empty. Example: {\"code\": \"local gc = script('GameController'); return gc.state, gc.score\"}");
        return;
    }
    const bool allowEdit = args.value("allow_edit_mode", false);
    const double timeout = std::clamp(args.value("timeout_seconds", 5.0), 0.1, 60.0);
    const int maxDepth = std::clamp(args.value("max_depth", 4), 1, 12);
    const size_t maxItems = static_cast<size_t>(std::clamp(args.value("max_items", 200), 1, 5000));

    const uint32_t playId = project->getPlaySessionSceneId();
    SceneProject* scene = nullptr;
    bool editMode = false;
    std::string error;
    if (playId != NULL_PROJECT_SCENE) {
        scene = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
        if (!scene) {
            call->fail(error, w3::playStateJson(ctx));
            return;
        }
    } else {
        if (!allowEdit) {
            call->fail("eval_lua runs in the playing game: start it with play {action: \"start\"} first. To run Lua "
                       "against the edit-time scene pass allow_edit_mode: true (changes made that way are NOT undoable "
                       "and mark nothing modified).");
            return;
        }
        scene = McpRefs::resolveScene(project, args.contains("scene") ? args["scene"] : Json(), error);
        if (!scene) {
            call->fail(error);
            return;
        }
        editMode = true;
    }

    const uint64_t cursor = Out::lastLogId();
    LuaEvalResult result;
    {
        // while playing the chunk is game code: its loads are checked as the game's (PlayContentCheck, D8)
        std::optional<StrippedAssets::GameScope> gameScope;
        if (!editMode) gameScope.emplace();
        result = runLua(project, scene, code, timeout, maxDepth, maxItems);
    }
    if (editMode && scene) scene->needUpdateRender = true;

    w3::ConsoleQuery query;
    query.since = cursor;
    query.limit = 50;
    w3::ConsoleResult console = w3::queryConsole(query);

    Json data = {
        {"mode", editMode ? "edit" : "play"},
        {"scene", McpRefs::sceneJson(project, *scene)},
        {"values", result.values},
        {"printed", result.printed},
        {"console", console.entries},
        {"next_cursor", console.nextCursor}
    };
    std::string text;
    if (!result.ok) {
        data["error"] = result.error;
        text = "Lua error: " + result.error;
    } else if (result.values.empty()) {
        text = "OK (no return value).";
    } else if (result.values.size() == 1) {
        text = "=> " + result.values[0].dump();
    } else {
        text = "=> " + result.values.dump();
    }
    if (text.size() > 20000) text = text.substr(0, 20000) + " ... (see structuredContent)";
    if (!result.printed.empty()) {
        text += "\nprinted:";
        for (const std::string& line : result.printed) text += "\n" + line;
    }
    if (!console.entries.empty()) text += "\nconsole:\n" + w3::formatConsoleText(console.entries, 3000);
    if (editMode) text += "\n(edit mode: changes to the scene are not undoable)";
    observeSession(ctx);
    if (playId != NULL_PROJECT_SCENE && project->getPlaySessionSceneId() == NULL_PROJECT_SCENE) {
        text += "\nPlay ended: " + sessionSummaryText(state().last);
    }
    if (result.ok) call->ok(text, data);
    else call->fail(text, data);
}

// ================================================================== runtime entities

std::string componentNameOf(ComponentType type) {
    return lowerCopy(Catalog::getComponentName(type, true));
}

void listRuntimeEntitiesTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    std::string error;
    SceneProject* sp = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sp) {
        call->fail(error);
        return;
    }
    const std::string nameFilter = lowerCopy(args.value("name_contains", ""));
    const bool createdOnly = args.value("created_only", false);
    const bool withComponents = args.value("with_components", false);
    const size_t limit = static_cast<size_t>(std::clamp(args.value("limit", 200), 1, 5000));
    bool hasComponentFilter = false;
    ComponentType componentFilter = ComponentType::Transform;
    if (args.contains("component")) {
        if (!McpRefs::resolveComponent(args["component"], componentFilter, error)) {
            call->fail(error);
            return;
        }
        hasComponentFilter = true;
    }

    const std::vector<Entity> created = project->getPlayCreatedEntities(sp);
    const std::set<Entity> createdSet(created.begin(), created.end());
    EntityPath::Cache cache;
    Json list = Json::array();
    size_t matched = 0;
    for (Entity entity : w3::liveEntities(project, sp)) {
        if (!sp->scene->isEntityCreated(entity)) continue;
        const bool isCreated = createdSet.count(entity) > 0;
        if (createdOnly && !isCreated) continue;
        const std::string name = sp->scene->getEntityName(entity);
        if (!nameFilter.empty() && lowerCopy(name).find(nameFilter) == std::string::npos) continue;
        std::vector<ComponentType> components;
        if (hasComponentFilter || withComponents) components = Catalog::findComponents(sp->scene, entity);
        if (hasComponentFilter && std::find(components.begin(), components.end(), componentFilter) == components.end()) continue;
        matched++;
        if (list.size() >= limit) continue;
        Json item = {{"id", entity}, {"name", name}, {"path", EntityPath::of(sp->scene, entity, &cache)}};
        if (isCreated) item["created_at_runtime"] = true;
        if (withComponents) {
            Json names = Json::array();
            for (ComponentType type : components) names.push_back(componentNameOf(type));
            item["components"] = names;
        }
        list.push_back(item);
    }
    Json data = {{"scene", McpRefs::sceneJson(project, *sp)}, {"entities", list}, {"total", matched},
                 {"created_at_runtime", created.size()}, {"running_scenes", runningScenesJson(project)}};
    std::string text = std::to_string(matched) + " GameObject(s) in the running scene \"" + sp->name + "\" (" +
                       std::to_string(created.size()) + " created at runtime)";
    if (matched > list.size()) text += ", first " + std::to_string(list.size()) + " listed";
    text += ":";
    for (const Json& item : list) {
        text += "\n" + std::to_string(item["id"].get<Entity>()) + " " + item["path"].get<std::string>() +
                (item.contains("created_at_runtime") ? " (runtime)" : "");
        if (text.size() > 8000) {
            text += "\n... (see structured entities)";
            break;
        }
    }
    call->ok(text, data);
}

// A C++ script's DPROPERTY member, read live through the pointer the generated bindings set
Json cppMemberJson(Project* project, SceneProject* sp, const ScriptProperty& prop) {
    void* member = prop.memberPtr;
    switch (prop.type) {
        case ScriptPropertyType::Bool: return *static_cast<bool*>(member);
        case ScriptPropertyType::Int: return *static_cast<int*>(member);
        case ScriptPropertyType::Float: return McpValues::number(*static_cast<float*>(member));
        case ScriptPropertyType::String:
        case ScriptPropertyType::Enum: return *static_cast<std::string*>(member);
        case ScriptPropertyType::Vector2: return McpValues::toJson(*static_cast<Vector2*>(member));
        case ScriptPropertyType::Vector3:
        case ScriptPropertyType::Color3: return McpValues::toJson(*static_cast<Vector3*>(member));
        case ScriptPropertyType::Vector4:
        case ScriptPropertyType::Color4: return McpValues::toJson(*static_cast<Vector4*>(member));
        case ScriptPropertyType::EntityReference: {
            // a pointer member (Sprite*, a script class...): null, or the GameObject it was bound to
            if (*static_cast<void**>(member) == nullptr) return nullptr;
            if (!std::holds_alternative<EntityReference>(prop.value)) return Json{{"bound", true}};
            return McpValues::entityReferenceToJson(project, sp, std::get<EntityReference>(prop.value));
        }
        case ScriptPropertyType::Prefab: {
            const std::string& path = static_cast<PrefabAsset*>(member)->getPath();
            return path.empty() ? Json(nullptr) : Json(path);
        }
        case ScriptPropertyType::Asset: {
            const AssetRef& ref = *static_cast<AssetRef*>(member);
            if (!ref.isSet()) return nullptr;
            return Json{{"path", ref.path}, {"guid", ref.guid.str()}};
        }
        case ScriptPropertyType::List:
            // a Lua property type: no C++ member holds one
            break;
    }
    return nullptr;
}

// what a script's coroutines wait for and its pending timers (ScriptScheduler)
Json coroutinesJson(const void* owner) {
    Json list = Json::array();
    for (const ScriptCoroutineInfo& co : ScriptScheduler::coroutinesOf(owner)) {
        Json item = {{"id", co.id}, {"status", co.status}, {"origin", co.origin}};
        if (!co.waiting.empty()) item["waiting"] = co.waiting;
        if (!co.method.empty()) item["method"] = co.method;
        list.push_back(item);
    }
    return list;
}

Json timersJson(const void* owner) {
    Json list = Json::array();
    for (const ScriptTimerInfo& timer : ScriptScheduler::timersOf(owner)) {
        list.push_back({{"id", timer.id}, {"remaining", round3(timer.remaining)}, {"interval", round3(timer.interval)},
                        {"unscaled", timer.unscaled}, {"callback", timer.callback}});
    }
    return list;
}

Json scriptStateJson(Project* project, SceneProject* sp, Entity entity, int maxDepth) {
    Json scripts = Json::array();
    ScriptComponent* component = sp->scene->findComponent<ScriptComponent>(entity);
    if (!component) return scripts;
    lua_State* L = LuaBinding::getLuaState();
    for (ScriptEntry& entry : component->scripts) {
        // the lifecycle (script-lifecycle 6.1): init ran, start ran, onEnable ran and no onDisable since
        const ScriptState* state = ScriptRuntime::getState(entry.instance);
        Json item = {{"class", entry.className}, {"type", entry.type == ScriptType::LUA ? "lua" : "cpp"},
                     {"enabled", entry.enabled}, {"initialized", state && state->initialized}, {"started", state && state->started},
                     {"active_and_enabled", entry.instance && entry.enabled && !(state && state->destroyed) &&
                                            sp->scene->isEntityActiveInHierarchy(entity)}};
        if (!entry.instance) item["running"] = false;
        if (entry.type == ScriptType::LUA && entry.instance && L) {
            const int top = lua_gettop(L);
            lua_rawgeti(L, LUA_REGISTRYINDEX, static_cast<lua_Integer>(reinterpret_cast<intptr_t>(entry.instance)));
            LuaSerializer serializer{L, project, maxDepth, 100};
            Json fields = serializer.toJson(-1, 0);
            if (fields.is_object()) {
                for (const char* hidden : {"__name", "__scriptRef", "__released", "scene"}) fields.erase(hidden);
            }
            item["state"] = fields;
            lua_settop(L, top);
            item["coroutines"] = coroutinesJson(entry.instance);
            item["timers"] = timersJson(entry.cppScript ? static_cast<const void*>(entry.cppScript) : entry.instance);
        } else if (entry.type == ScriptType::CPP && entry.instance) {
            // C++ has no reflection: the DPROPERTY members (what the Inspector shows)
            Json fields = Json::object();
            for (const ScriptProperty& prop : entry.properties) {
                if (prop.memberPtr) fields[prop.name] = cppMemberJson(project, sp, prop);
            }
            item["state"] = fields;
            // ScriptBase::invoke timers (owner: the script object)
            item["timers"] = timersJson(entry.instance);
        }
        scripts.push_back(item);
    }
    return scripts;
}

// what a component holds at runtime besides its properties (the last move and step of a
// character controller), read only
void addRuntimeState(Scene* scene, Entity entity, ComponentType type, const std::set<std::string>& onlyProps, Json& props) {
    auto put = [&](const char* name, Json value) {
        if (onlyProps.empty() || onlyProps.count(name)) props[name] = std::move(value);
    };
    auto vec2 = [](const Vector2& v) { return Json::array({v.x, v.y}); };
    if (type == ComponentType::CharacterController2DComponent) {
        const CharacterController2DComponent* c = scene->findComponent<CharacterController2DComponent>(entity);
        if (!c) return;
        put("isGrounded", c->isGrounded);
        put("isOnSteepSlope", c->isOnSteepSlope);
        put("collisionFlags", c->collisionFlags);
        put("velocity", vec2(c->velocity));
        put("groundNormal", vec2(c->groundNormal));
        put("groundEntity", c->groundEntity == NULL_ENTITY ? Json() : Json(c->groundEntity));
        put("groundVelocity", vec2(c->groundVelocity));
        put("refusedWithRigidbody", c->refusedWithRigidbody);
    }
    if (type == ComponentType::CharacterControllerComponent) {
        const CharacterControllerComponent* c = scene->findComponent<CharacterControllerComponent>(entity);
        if (!c) return;
        auto vec3 = [](const Vector3& v) { return Json::array({v.x, v.y, v.z}); };
        put("isGrounded", c->isGrounded);
        put("isOnSteepSlope", c->isOnSteepSlope);
        put("collisionFlags", c->collisionFlags);
        put("velocity", vec3(c->velocity));
        put("groundNormal", vec3(c->groundNormal));
        put("groundEntity", c->groundEntity == NULL_ENTITY ? Json() : Json(c->groundEntity));
        put("groundVelocity", vec3(c->groundVelocity));
        put("refusedWithRigidbody", c->refusedWithRigidbody);
    }
    if (type == ComponentType::NavMeshAgentComponent) {
        // what the crowd says (S19 R37)
        const NavMeshAgentComponent* c = scene->findComponent<NavMeshAgentComponent>(entity);
        if (!c) return;
        auto vec3 = [](const Vector3& v) { return Json::array({v.x, v.y, v.z}); };
        put("destination", vec3(c->destination));
        put("pathStatus", nav::pathStatusName(c->pathStatus));
        put("pathPending", c->pathPending);
        put("remainingDistance", c->remainingDistance);
        put("velocity", vec3(c->velocity));
        put("desiredVelocity", vec3(c->desiredVelocity));
        put("isOnNavMesh", c->isOnNavMesh);
        put("isOnOffMeshLink", c->isOnOffMeshLink);
        // ---- S76 agents (R44)
        put("stuckTime", c->stuckTime);
        put("lastPathFailure", nav::pathFailureName(c->lastPathFailure));
        if (NavigationSystem* navigation = scene->getSystem<NavigationSystem>().get()) {
            put("isPathStale", navigation->isAgentPathStale(entity));
            put("steeringTarget", vec3(navigation->getSteeringTarget(entity)));
        }
    }
    // S76 R44: link, modifier and obstacle state the navigation system holds
    NavigationSystem* navigation = scene->getSystem<NavigationSystem>().get();
    if (type == ComponentType::NavMeshLinkComponent && navigation && scene->findComponent<NavMeshLinkComponent>(entity))
        put("occupied", navigation->isLinkOccupied(entity));
    if (type == ComponentType::NavMeshModifierComponent && navigation && scene->findComponent<NavMeshModifierComponent>(entity))
        put("appliedPolygons", navigation->getModifierAppliedPolygons(entity));
    if (type == ComponentType::NavMeshObstacleComponent && navigation && scene->findComponent<NavMeshObstacleComponent>(entity)) {
        const Vector3 v = navigation->getObstacleVelocity(entity);
        put("velocity", Json::array({v.x, v.y, v.z}));
    }
}

// camera shake spec 10: a Camera Shaker's play state and a Camera Follow's motion (read only)
Json shakerRuntimeJson(const CameraShakerComponent& shaker) {
    Json instances = Json::array();
    float trauma = 0.0f;
    Vector3 position(0, 0, 0), rotation(0, 0, 0);
    if (const camera::ShakerRuntime* runtime = shaker.runtime.get()) {
        for (const camera::ShakerInstanceEntry& entry : runtime->instances) {
            const char* state = "stopped";
            switch (entry.instance.getState()) {
                case camera::ShakeState::FadingIn: state = "fading_in"; break;
                case camera::ShakeState::Sustained: state = "sustained"; break;
                case camera::ShakeState::FadingOut: state = "fading_out"; break;
                default: break;
            }
            if (entry.instance.isPaused() && !entry.instance.isFinished()) state = "paused";
            instances.push_back({{"preset", entry.presetName}, {"state", state},
                                 {"strength", McpValues::number(entry.instance.getCurrentStrength())}});
        }
        trauma = runtime->trauma.trauma;
        position = runtime->offsetPosition;
        rotation = runtime->offsetRotation;
    }
    return {{"instances", instances}, {"trauma", McpValues::number(trauma)},
            {"offset_position", McpValues::toJson(position)}, {"offset_rotation", McpValues::toJson(rotation)}};
}

Json followRuntimeJson(Scene* scene, const CameraFollowComponent& follow) {
    Json runtime = {{"velocity", McpValues::toJson(follow.velocity)}, {"desired", McpValues::toJson(follow.desired)},
                    {"placed", follow.placed}};
    if (follow.foreignWriteDetected) runtime["foreign_write"] = true;
    if (follow.targetPersistent) runtime["target_persistent"] = true;
    // obstacle avoidance: what blocks the view now, and how far from the target the camera is
    if (follow.avoidObstacles) {
        runtime["obstructed"] = follow.obstructed;
        if (follow.obstructed && follow.obstructedBy != NULL_ENTITY && scene->isEntityCreated(follow.obstructedBy))
            runtime["obstructed_by"] = {{"entity", follow.obstructedBy}, {"name", scene->getEntityName(follow.obstructedBy)}};
        runtime["distance"] = McpValues::number(follow.currentDistance);
        runtime["desired_distance"] = McpValues::number(follow.desiredDistance);
    }
    return runtime;
}

// a World Marker this frame (indicators-camera-avoidance-stick-response R11): where its pivot is on
// the canvas, on screen or clamped to the edge, the arrow's angle, the distance, the fade and age
Json worldMarkerRuntimeJson(const WorldMarkerComponent& marker) {
    Json runtime = {{"resolved", marker.resolved}, {"on_screen", marker.onScreen}, {"clamped", marker.clamped}, {"behind", marker.behind},
                    {"screen_position", {McpValues::number(marker.screenPosition.x), McpValues::number(marker.screenPosition.y)}},
                    {"arrow_angle", McpValues::number(marker.arrowAngle)}, {"distance", McpValues::number(marker.distance)},
                    {"alpha", McpValues::number(marker.alpha)}};
    if (marker.lifetime > 0.0f) runtime["age"] = McpValues::number(marker.age);
    if (marker.targetScene) runtime["target_in_other_scene"] = true;
    return runtime;
}

// the live state of a 2D joint (Unity's read-outs): forces N, torques N m, points, engine angle units
Json joint2DReadoutsJson(Scene* scene, Entity entity) {
    Joint2D joint(scene, entity);
    static const char* limitStates[] = {"inactive", "lower", "upper", "equal"};
    Json out = {{"live", joint.isLive()}, {"broken", joint.isBroken()}};
    if (!joint.isLive()) return out;
    const Vector2 force = joint.getReactionForce();
    out["reaction_force"] = {force.x, force.y};
    out["reaction_torque"] = joint.getReactionTorque();
    out["joint_angle"] = joint.getJointAngle();
    out["joint_speed"] = joint.getJointSpeed();
    out["joint_translation"] = joint.getJointTranslation();
    out["joint_linear_speed"] = joint.getJointLinearSpeed();
    out["motor_torque"] = joint.getMotorTorque();
    out["motor_force"] = joint.getMotorForce();
    out["current_length"] = joint.getCurrentLength();
    out["limit_state"] = limitStates[(int)joint.getLimitState()];
    out["reference_angle"] = joint.getReferenceAngle();
    return out;
}

// the live state of a Rigidbody 2D: mass, velocities, the Box2D shapes of each collider
Json rigidbody2DReadoutsJson(Scene* scene, Entity entity) {
    Rigidbody2DComponent& component = scene->getComponent<Rigidbody2DComponent>(entity);
    if (!b2Body_IsValid(component.body)) return Json{{"live", false}};
    Rigidbody2D body(scene, entity);
    const Vector2 velocity = body.getLinearVelocity();
    const Vector2 center = body.getCenterOfMass();
    Json pieces = Json::array();
    for (size_t i = 0; i < component.colliders.size(); i++) pieces.push_back(body.getBox2DShapes(i).size());
    return Json{{"live", true}, {"mass", body.getMass()}, {"inertia", body.getRotationalInertia()},
                {"center_of_mass", {center.x, center.y}}, {"linear_velocity", {velocity.x, velocity.y}},
                {"angular_velocity", body.getAngularVelocity()}, {"awake", body.isAwake()}, {"collider_shapes", pieces}};
}

// physics.contacts [{other, other_path, collider, other_collider, trigger, since_step, asleep}]
// and physics.callbacks (the contact methods its scripts define), for bodies and listeners
Json physicsContactsJson(SceneProject* sp, Entity entity) {
    Json out = Json::object();
    Scene* scene = sp->scene;
    std::vector<ContactSummary> contacts;
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    bool hasBody = false;
#ifdef JASPERENGINE_PHYSICS_2D
    if (scene->findComponent<Rigidbody2DComponent>(entity)) {
        hasBody = true;
        contacts = physics->getContactSummary2D(entity);
    }
#endif
#ifdef JASPERENGINE_PHYSICS_3D
    if (scene->findComponent<RigidbodyComponent>(entity)) {
        hasBody = true;
        const std::vector<ContactSummary> contacts3D = physics->getContactSummary3D(entity);
        contacts.insert(contacts.end(), contacts3D.begin(), contacts3D.end());
    }
#endif
    const std::vector<std::string> callbacks = ScriptMessages::describeReceivers(scene, entity, PhysicsCallbacks::ALL_3D | PhysicsCallbacks::ALL_2D);
    // docs/specs/physics-gameplay-volumes.md R18: the effectors that acted on it in the last step
    // (bodies and Character Controllers)
    const std::vector<Entity> effectors = physics->getVolumes().effectorsOn(entity);
    if (!effectors.empty()) {
        Json list = Json::array();
        for (Entity effector : effectors) {
            if (scene->isEntityCreated(effector)) list.push_back({{"entity", effector}, {"path", EntityPath::of(scene, effector)}});
        }
        out["effectors"] = list;
    }
    if (!hasBody && callbacks.empty()) return out;
    if (hasBody) {
        Json list = Json::array();
        for (const ContactSummary& contact : contacts) {
            Json item = {{"other", contact.other}, {"collider", contact.collider}, {"other_collider", contact.otherCollider},
                         {"trigger", contact.trigger}, {"asleep", contact.asleep}};
            if (scene->isEntityCreated(contact.other)) item["other_path"] = EntityPath::of(scene, contact.other);
            item["since_step"] = contact.sinceStep > 0 ? Json(contact.sinceStep) : Json(nullptr);
            list.push_back(item);
        }
        out["contacts"] = list;
    }
    out["callbacks"] = callbacks;
    return out;
}

Json vec3Json(const Vector3& v) {
    return Json::array({v.x, v.y, v.z});
}

// docs/specs/physics-gameplay-volumes.md R18: a Launch Pad's last solve and launches, an
// effector's bodies of the last step
Json launchPadReadoutJson(Scene* scene, const LaunchPadRuntime& runtime, bool is2D) {
    auto vec = [is2D](const Vector3& v) { return is2D ? Json::array({v.x, v.y}) : vec3Json(v); };
    Json out = {{"target_point", vec(runtime.targetPoint)}, {"reachable", runtime.reachable}, {"velocity", vec(runtime.velocity)},
                {"flight_time", runtime.flightTime}, {"min_speed", runtime.minSpeed}, {"launches", runtime.launches}};
    out["last_launched"] = runtime.lastLaunched != NULL_ENTITY && scene->isEntityCreated(runtime.lastLaunched)
        ? Json(EntityPath::of(scene, runtime.lastLaunched)) : Json(nullptr);
    return out;
}

Json effectorReadoutJson(Scene* scene, const EffectorRuntime& runtime) {
    Json bodies = Json::array();
    for (Entity body : runtime.bodies) {
        if (scene->isEntityCreated(body)) bodies.push_back({{"entity", body}, {"path", EntityPath::of(scene, body)}});
    }
    return Json{{"bodies", bodies}};
}

Json rigidbody3DReadoutsJson(Scene* scene, Entity entity) {
    RigidbodyComponent& component = scene->getComponent<RigidbodyComponent>(entity);
    if (component.body.IsInvalid()) return Json{{"live", false}};
    Rigidbody body(scene, entity);
    return Json{{"live", true}, {"type", component.type == BodyType::DYNAMIC ? "dynamic" : (component.type == BodyType::KINEMATIC ? "kinematic" : "static")},
                {"mass", body.getMass()}, {"center_of_mass_world", vec3Json(body.getCenterOfMassPosition())},
                {"linear_velocity", vec3Json(body.getLinearVelocity())}, {"angular_velocity", vec3Json(body.getAngularVelocity())},
                {"sleeping", body.isSleeping()}, {"colliders", component.colliders.size()}};
}

Json joint3DReadoutsJson(Scene* scene, Entity entity) {
    Joint3D joint(scene, entity);
    const Joint3DComponent& component = scene->getComponent<Joint3DComponent>(entity);
    Json out = {{"live", joint.isLive()}, {"broken", joint.isBroken()}};
    if (!joint.isLive()) return out;
    out["current_force"] = vec3Json(joint.getCurrentForce());
    out["current_torque"] = vec3Json(joint.getCurrentTorque());
    if (component.type == Joint3DType::HINGE) {
        out["angle"] = joint.getAngle();
        out["velocity"] = joint.getVelocity();
    } else if (component.type == Joint3DType::PRISMATIC) {
        out["position"] = joint.getPosition();
        out["speed"] = joint.getSpeed();
    } else if (component.type == Joint3DType::DISTANCE) {
        out["current_length"] = joint.getCurrentLength();
    }
    return out;
}

void getRuntimeEntityTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    std::string error;
    SceneProject* sp = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sp) {
        call->fail(error);
        return;
    }
    if (!args.contains("entity")) {
        call->fail("entity is required (id or path); list_runtime_entities lists them.");
        return;
    }
    const Entity entity = w3::resolveLiveEntity(project, sp, args["entity"], error);
    if (entity == NULL_ENTITY) {
        call->fail(error);
        return;
    }
    std::set<ComponentType> only;
    if (args.contains("components") && args["components"].is_array()) {
        for (const Json& name : args["components"]) {
            ComponentType type;
            if (!McpRefs::resolveComponent(name, type, error)) {
                call->fail(error);
                return;
            }
            only.insert(type);
        }
    }
    std::set<std::string> onlyProps;
    if (args.contains("properties") && args["properties"].is_array()) {
        for (const Json& name : args["properties"]) if (name.is_string()) onlyProps.insert(name.get<std::string>());
    }

    Json components = Json::object();
    for (ComponentType type : Catalog::findComponents(sp->scene, entity)) {
        if (!only.empty() && !only.count(type)) continue;
        Json props = Json::object();
        McpValues::ReadContext ctx;
        ctx.project = project;
        ctx.scene = sp;
        ctx.entity = entity;
        ctx.component = type;
        if (type != ComponentType::ScriptComponent || !onlyProps.empty() || !only.empty()) {
            for (const auto& [name, property] : Catalog::findEntityProperties(sp->scene, entity, type)) {
                if (!onlyProps.empty() && !onlyProps.count(name)) continue;
                try {
                    // context reads give enum names and resolvable entity refs; custom values stay
                    // out of this listing (they can be large)
                    props[name] = property.type == PropertyType::Custom ? McpValues::toJson(project, type, name, property)
                                                                         : McpValues::readProperty(ctx, name, property);
                } catch (const std::exception&) {
                    props[name] = "<unreadable>";
                }
            }
            addRuntimeState(sp->scene, entity, type, onlyProps, props);
            // the world pose as a script's getWorldPosition() reads it now (S95 REQ-6), not the last
            // transform pass's: what eval_lua or set_runtime_property moved since shows
            if (type == ComponentType::Transform) {
                // (through GameObject: Transform.h here would rebuild one editor unit too many, check_fanout)
                const GameObject object(sp->scene, entity);
                Vector3 position = object.getWorldPosition();
                Quaternion rotation = object.getWorldRotation();
                Vector3 scale = object.getWorldScale();
                auto world = [&](const char* name, PropertyType kind, void* value) {
                    if (!onlyProps.empty() && !onlyProps.count(name)) return;
                    PropertyData data{kind, 0, nullptr, value};
                    props[name] = McpValues::readProperty(ctx, name, data);
                };
                world("worldPosition", PropertyType::Vector3, &position);
                world("worldRotation", PropertyType::Quat, &rotation);
                world("worldScale", PropertyType::Vector3, &scale);
            }
        }
        if (type == ComponentType::CameraShakerComponent) {
            props["runtime"] = shakerRuntimeJson(sp->scene->getComponent<CameraShakerComponent>(entity));
        } else if (type == ComponentType::CameraFollowComponent) {
            props["runtime"] = followRuntimeJson(sp->scene, sp->scene->getComponent<CameraFollowComponent>(entity));
        } else if (type == ComponentType::WorldMarkerComponent) {
            props["runtime"] = worldMarkerRuntimeJson(sp->scene->getComponent<WorldMarkerComponent>(entity));
        }
        components[componentNameOf(type)] = props;
    }

    const std::vector<Entity> created = project->getPlayCreatedEntities(sp);
    Json data = McpRefs::entityJson(sp, entity);
    data["path"] = EntityPath::of(sp->scene, entity);
    data["scene"] = McpRefs::sceneJson(project, *sp);
    data["created_at_runtime"] = std::find(created.begin(), created.end(), entity) != created.end();
    // activeSelf / activeInHierarchy (what a clip's gameobject.active keys or a script set)
    data["active"] = sp->scene->isEntityActive(entity);
    data["active_in_hierarchy"] = sp->scene->isEntityActiveInHierarchy(entity);
    // in the DontDestroyOnLoad scene, or marked to move there
    if (project->isPersistentPlayScene(sp->id) || SceneManager::isPersistent(sp->scene, entity)) data["persistent"] = true;
    data["components"] = components;
    // a fluid's runtime state (read only; FluidStats, the matching preset)
    if (only.empty() || only.count(ComponentType::FluidSimulationComponent)) {
        const Json fluid = McpValues::fluidStatsToJson(sp->scene, entity);
        if (!fluid.is_null()) data["fluid_stats"] = fluid;
    }
    // the Canvas Groups over a UI element (inherited alpha, interactable, click-through)
    const Json groupState = McpValues::canvasGroupStateToJson(sp->scene, entity);
    if (!groupState.is_null()) data["canvas_group_state"] = groupState;
    // a Button's state, selection and navigation
    const Json selectable = McpValues::selectableToJson(sp->scene, entity, true);
    if (!selectable.is_null()) data["selectable"] = selectable;
    // a Video Player's playback
    if (only.empty() || only.count(ComponentType::VideoPlayerComponent)) {
        const Json video = McpValues::videoStatusToJson(sp->scene, entity);
        if (!video.is_null()) data["video"] = video;
    }
    // physics read-outs (joint forces and angles, body mass and velocities)
    if ((only.empty() || only.count(ComponentType::Joint2DComponent)) && sp->scene->findComponent<Joint2DComponent>(entity)) {
        data["joint2d"] = joint2DReadoutsJson(sp->scene, entity);
    }
    if ((only.empty() || only.count(ComponentType::Rigidbody2DComponent)) && sp->scene->findComponent<Rigidbody2DComponent>(entity)) {
        data["rigidbody2d"] = rigidbody2DReadoutsJson(sp->scene, entity);
    }
    if ((only.empty() || only.count(ComponentType::Joint3DComponent)) && sp->scene->findComponent<Joint3DComponent>(entity)) {
        data["joint3d"] = joint3DReadoutsJson(sp->scene, entity);
    }
    if ((only.empty() || only.count(ComponentType::RigidbodyComponent)) && sp->scene->findComponent<RigidbodyComponent>(entity)) {
        data["rigidbody"] = rigidbody3DReadoutsJson(sp->scene, entity);
    }
    if (const LaunchPadComponent* pad = sp->scene->findComponent<LaunchPadComponent>(entity)) {
        data["launch_pad"] = launchPadReadoutJson(sp->scene, pad->runtime, false);
    }
    if (const LaunchPad2DComponent* pad = sp->scene->findComponent<LaunchPad2DComponent>(entity)) {
        data["launch_pad"] = launchPadReadoutJson(sp->scene, pad->runtime, true);
    }
    if (const AreaEffectorComponent* effector = sp->scene->findComponent<AreaEffectorComponent>(entity)) {
        data["effector"] = effectorReadoutJson(sp->scene, effector->runtime);
    }
    if (const AreaEffector2DComponent* effector = sp->scene->findComponent<AreaEffector2DComponent>(entity)) {
        data["effector"] = effectorReadoutJson(sp->scene, effector->runtime);
    }
    if (const SurfaceEffectorComponent* effector = sp->scene->findComponent<SurfaceEffectorComponent>(entity)) {
        data["effector"] = effectorReadoutJson(sp->scene, effector->runtime);
    }
    if (const SurfaceEffector2DComponent* effector = sp->scene->findComponent<SurfaceEffector2DComponent>(entity)) {
        data["effector"] = effectorReadoutJson(sp->scene, effector->runtime);
    }
    // physics-contacts: what the body touches now and the contact callbacks its scripts define
    {
        const Json physics = physicsContactsJson(sp, entity);
        if (!physics.empty()) data["physics"] = physics;
    }
    if (args.value("include_script_state", true)) {
        data["scripts"] = scriptStateJson(project, sp, entity, std::clamp(args.value("max_depth", 2), 1, 8));
    }
    std::string text = "Live GameObject " + std::to_string(entity) + " \"" + data["path"].get<std::string>() + "\" in \"" +
                       sp->name + "\": " + data["components"].dump();
    if (data.contains("scripts") && !data["scripts"].empty()) text += "\nscripts: " + data["scripts"].dump();
    if (data.contains("fluid_stats")) text += "\nfluid_stats: " + data["fluid_stats"].dump();
    if (data.contains("canvas_group_state")) text += "\ncanvas_group_state: " + data["canvas_group_state"].dump();
    if (data.contains("selectable")) text += "\nselectable: " + data["selectable"].dump();
    if (data.contains("video")) text += "\nvideo: " + data["video"].dump();
    if (data.contains("joint2d")) text += "\njoint2d: " + data["joint2d"].dump();
    if (data.contains("launch_pad")) text += "\nlaunch_pad: " + data["launch_pad"].dump();
    if (data.contains("effector")) text += "\neffector: " + data["effector"].dump();
    if (data.contains("rigidbody2d")) text += "\nrigidbody2d: " + data["rigidbody2d"].dump();
    if (data.contains("physics")) text += "\nphysics: " + data["physics"].dump();
    if (data.contains("joint3d")) text += "\njoint3d: " + data["joint3d"].dump();
    if (data.contains("rigidbody")) text += "\nrigidbody: " + data["rigidbody"].dump();
    if (text.size() > 12000) text = text.substr(0, 12000) + " ... (see structuredContent)";
    call->ok(text, data);
}

void setRuntimePropertyTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    std::string error;
    SceneProject* sp = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sp) {
        call->fail(error + " (set_runtime_property changes the running game; for edit-time values use the component tools.)");
        return;
    }
    if (!args.contains("entity") || !args.contains("component")) {
        call->fail("entity and component are required, plus property + value or values {name: value}.");
        return;
    }
    const Entity entity = w3::resolveLiveEntity(project, sp, args["entity"], error);
    if (entity == NULL_ENTITY) {
        call->fail(error);
        return;
    }
    ComponentType component;
    if (!McpRefs::resolveComponent(args["component"], component, error)) {
        call->fail(error);
        return;
    }
    const std::vector<ComponentType> has = Catalog::findComponents(sp->scene, entity);
    if (std::find(has.begin(), has.end(), component) == has.end()) {
        std::string names;
        for (ComponentType type : has) names += " " + componentNameOf(type);
        call->fail("The GameObject has no " + componentNameOf(component) + " component. It has:" + names + ".");
        return;
    }
    Json values = Json::object();
    if (args.contains("values") && args["values"].is_object()) values = args["values"];
    if (args.contains("property")) {
        if (!args.contains("value")) {
            call->fail("property needs a value.");
            return;
        }
        values[args.value("property", "")] = args["value"];
    }
    if (values.empty()) {
        call->fail("Pass property + value, or values {name: value}.");
        return;
    }

    // a Video Player's playback (spec 6.10): state play | pause | stop | prepare, time (seconds,
    // seeks), frame (seeks to it); its fields go on below as any component's
    if (component == ComponentType::VideoPlayerComponent) {
        std::shared_ptr<VideoPlayerSystem> videos = sp->scene->findSystem<VideoPlayerSystem>();
        if (!videos) {
            call->fail("The scene has no Video Player system.");
            return;
        }
        const bool seeks = values.contains("time") || values.contains("frame");
        if (values.contains("state")) {
            const Json& value = values["state"];
            const std::string state = value.is_string() ? value.get<std::string>() : std::string();
            if (state == "play") videos->play(entity);
            else if (state == "pause") videos->pause(entity);
            else if (state == "stop") videos->stop(entity);
            else if (state == "prepare") videos->prepare(entity);
            else {
                call->fail("state must be play, pause, stop or prepare.");
                return;
            }
            values.erase("state");
        }
        if (seeks && !videos->getStatus(entity).prepared) {
            call->fail("time and frame seek a prepared player: state prepare (or play), then wait until video.prepared.");
            return;
        }
        if (values.contains("time")) {
            if (!values["time"].is_number() || values["time"].get<double>() < 0.0) {
                call->fail("time must be a number of seconds >= 0.");
                return;
            }
            videos->setTime(entity, values["time"].get<double>());
            values.erase("time");
        }
        if (values.contains("frame")) {
            if (!values["frame"].is_number_integer() || values["frame"].get<int64_t>() < 0) {
                call->fail("frame must be an integer >= 0.");
                return;
            }
            videos->setFrame(entity, values["frame"].get<int64_t>());
            values.erase("frame");
        }
        if (values.empty()) {
            Json data = McpRefs::entityJson(sp, entity);
            data["component"] = componentNameOf(component);
            const Json video = McpValues::videoStatusToJson(sp->scene, entity);
            data["video"] = video;
            call->ok("Video Player of \"" + data.value("path", std::string()) + "\": " + video.dump() +
                     " (the next frames show it; get_runtime_entity reads it again).", data);
            return;
        }
    }

    // a Button overwrites what its transition owns (ui-components decision 13)
    if (component == ComponentType::UIComponent){
        if (const ButtonComponent* button = sp->scene->findComponent<ButtonComponent>(entity)){
            const bool color = values.contains("color") && UISystem::buttonOwnsUIColor(*button);
            const bool texture = values.contains("texture") && UISystem::buttonOwnsUITexture(*button);
            if (color || texture){
                call->fail(std::string("ui.") + (color ? "color" : "texture") + " of this GameObject is set by its Button's transition: set button." +
                           (color ? "colorNormal (or the state you want)" : "textureNormal (or the state you want)") +
                           ", or set button.transition to none first.");
                return;
            }
        }
    }

    const std::map<std::string, PropertyData> properties = Catalog::findEntityProperties(sp->scene, entity, component);
    auto multi = new MultiPropertyCmd();
    std::vector<std::string> names;
    for (auto it = values.begin(); it != values.end(); ++it) {
        auto prop = properties.find(it.key());
        if (prop == properties.end()) {
            delete multi;
            std::string valid;
            for (const auto& [name, data] : properties) valid += " " + name;
            call->fail("No property \"" + it.key() + "\" on " + componentNameOf(component) + ". Properties:" + valid + ".");
            return;
        }
        Command* cmd = McpValues::buildPropertyCommand(project, sp->id, entity, component, it.key(), prop->second,
                                                       it.value(), error);
        if (!cmd) {
            delete multi;
            call->fail(error);
            return;
        }
        multi->addCommand(std::unique_ptr<Command>(cmd));
        names.push_back(it.key());
    }
    multi->setNoMerge();
    if (!CommandHandle::get(sp->id)->addCommand(multi)) {
        call->fail("The change was rejected by the editor.");
        return;
    }
    sp->needUpdateRender = true;

    Json after = Json::object();
    McpValues::ReadContext readCtx;
    readCtx.project = project;
    readCtx.scene = sp;
    readCtx.entity = entity;
    readCtx.component = component;
    for (const auto& [name, property] : Catalog::findEntityProperties(sp->scene, entity, component)) {
        if (values.contains(name)) after[name] = McpValues::readProperty(readCtx, name, property);
    }
    Json data = McpRefs::entityJson(sp, entity);
    data["component"] = componentNameOf(component);
    data["values"] = after;
    call->ok("Set " + componentNameOf(component) + " " + after.dump() + " on the live GameObject \"" +
             data.value("path", std::string()) + "\". Play-time change: reverted when play stops.", data);
}

// ================================================================== tool: send_input

// The events of a call (or a script file) run by the engine's input interpreter
// (engine/core/input/InputScript.h), advanced one frame at a time by the call running it
// (send_input, or wait with input). The editor adds what depends on it: the Game view's pointer,
// UI Document targets, Lua conditions in the game's state, shots of the Game view.
struct InputRun {
    CallPtr call;
    std::shared_ptr<input::ScriptPlayer> player;
    uint32_t playId = NULL_PROJECT_SCENE;
    uint64_t cursor = 0;
    Clock::time_point start;
    std::string error;
    uint64_t gameFrame = 0;         // Engine::getTotalGameFrames() when the run last advanced
    uint64_t frameIndex = 0;        // the frames the run has seen (its player's count)
    bool finished = false;
    bool fromFile = false;          // send_input {file}: errors name the event
    std::shared_ptr<Advance> advance = std::make_shared<Advance>();
    std::shared_ptr<int> shotsPending = std::make_shared<int>(0);
    std::shared_ptr<Json> shots = std::make_shared<Json>(Json::array());   // {name, path} (or error)

    size_t stepsDone() const { return player->report().actionsDone; }
    size_t stepsTotal() const { return player->script().actions.size(); }
    int framesAfter = 0;            // send_input frames_after, once the steps are done
    int frames() const { return static_cast<int>(player->report().frames) + framesAfter; }
};

// Runs the steps due now: once when the run starts (newFrame false), then once per frame.
// True when every step ran or one failed (error).
bool advanceInput(InputRun& run, bool newFrame) {
    if (run.finished) return true;
    // the game frames that ran since the run last advanced (a call is polled once per editor
    // frame, which need not run exactly one game frame)
    const uint64_t gameFrame = Engine::getTotalGameFrames();
    uint64_t elapsed = newFrame ? gameFrame - run.gameFrame : 0;
    run.gameFrame = gameFrame;
    // an app paused by an `app` event does not update (as on a device): the editor's frames
    // drive the steps meanwhile, so a later resume step still runs
    if (newFrame && elapsed == 0 && Engine::isPaused()) elapsed = 1;
    run.frameIndex += elapsed;
    if (run.player->beforeFrame(run.frameIndex)) return false;
    run.finished = true;
    if (run.player->report().failed) run.error = run.fromFile ? run.player->errorText() : run.player->report().error;
    return true;
}

// The input can keep running this frame; otherwise sets run.error when the game paused
bool inputPlayable(McpContext& ctx, InputRun& run) {
    Project* project = ctx.project();
    SceneProject* sp = project->getScene(run.playId);
    if (project->getPlaySessionSceneId() != run.playId || !sp || run.call->cancelled()) return false;
    if (sp->playState != ScenePlayState::PLAYING) {
        if (run.error.empty() && sp->playState == ScenePlayState::PAUSED) run.error = "the game was paused";
        return false;
    }
    return true;
}

// A wait ended before its input: drop the remaining steps and release what they pressed
// (what was held before the run stays held)
bool cutInputShort(InputRun& run) {
    if (run.finished) return false;
    run.finished = true;
    return run.player->cutShort();
}

// A `shot` step: the Game view as Recordings/Input/<stem>/<name>.png, the game held until it is read
bool takeInputShot(const CallPtr& call, const std::shared_ptr<int>& pending, const std::shared_ptr<Json>& shots,
                   const std::string& stem, const std::string& name, std::string& error) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const std::string relative = "Recordings/Input/" + stem + "/" + name + ".png";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(project->getProjectPath()) / "Recordings" / "Input" / stem, ec);
    if (ec) {
        error = "shot \"" + name + "\": cannot create Recordings/Input/" + stem + ": " + ec.message();
        return false;
    }
    w3::CaptureRequest request;
    request.view = "game";
    request.maxWidth = 0;
    request.deviceOverlay = false;
    request.focus = true;
    request.savePath = relative;
    (*pending)++;
    state().time.shotHolds++;
    applyHold(ctx);
    w3::captureView(call, request, [call, pending, shots, name, relative](w3::CaptureResult capture) {
        (*pending)--;
        state().time.shotHolds = std::max(0, state().time.shotHolds - 1);
        applyHold(call->ctx());
        Json item = {{"name", name}, {"path", relative}};
        if (!capture.ok) item["error"] = capture.error;
        shots->push_back(item);
    });
    return true;
}

// The editor's side of the interpreter for a call
input::PlayerHost editorInputHost(const CallPtr& call, const std::shared_ptr<int>& shotsPending, const std::shared_ptr<Json>& shots,
                                  const std::string& shotStem) {
    McpContext* c = &call->ctx();
    input::PlayerHost host;
    host.resolveTarget = [c](const std::string& selector, const Json& document, Vector2& point, std::string& error, Json* found) {
        double x = 0, y = 0;
        if (!htmlui_mcp::elementCenter(*c, document, selector, x, y, error, found)) return false;
        point = Vector2(static_cast<float>(x), static_cast<float>(y));
        return true;
    };
    host.evalCondition = [c](const std::string& condition, bool& truthy, std::string& error) {
        Project* p = c->project();
        SceneProject* scene = p ? p->getScene(p->getPlaySessionSceneId()) : nullptr;
        if (!scene) {
            error = "nothing is playing";
            return false;
        }
        LuaEvalResult r = runLua(p, scene, condition, 2.0, 3, 50);
        if (!r.ok) {
            error = "until failed: " + r.error;
            return false;
        }
        truthy = luaTruthy(r.values.empty() ? Json(nullptr) : r.values[0]);
        return true;
    };
    host.shot = [call, shotsPending, shots, shotStem](const std::string& name, uint64_t, std::string& error) {
        return takeInputShot(call, shotsPending, shots, shotStem, name, error);
    };
    host.busy = [shotsPending]() { return *shotsPending > 0; };
    host.pointerInjected = [c](bool injected) {
        if (PlayInput* input = c->playInput()) input->setPointerInjected(injected);
    };
    // the window hidden (minimized) and shown again: the game updates without drawing meanwhile
    host.appHidden = [](bool hidden) {
        Platform::setGameHiddenSimulated(hidden);
        return std::string();
    };
    // the running scenes' view lost and loaded again (an Android window, a lost WebGL context, S95
    // REQ-18): their GPU objects go and come back, what the game made stays. A device loses it only
    // in the background, so a playing app is paused through the loss
    host.appViewLost = [c](bool lost) -> std::string {
        if (lost == Platform::isViewLostSimulated())
            return lost ? "the view is already lost: send {type: \"app\", action: \"view_restored\"}"
                        : "the view is not lost: send {type: \"app\", action: \"view_lost\"} first";
        if (!c->project()) return "No project is open.";
        std::vector<Scene*> scenes;
        for (SceneProject* sp : runningScenes(c->project())) {
            if (sp->scene) scenes.push_back(sp->scene);
        }
        if (lost) {
            const bool pause = !Engine::isPaused();
            if (pause) Engine::systemPause();
            Engine::releaseScenesGpu(scenes);
            Platform::setViewLostSimulated(true, pause);
        } else {
            const bool resume = Platform::isViewLossPaused();
            Engine::restoreScenesGpu(scenes);
            Platform::setViewLostSimulated(false);
            if (resume) Engine::systemResume();
        }
        return std::string();
    };
    // the simulated device turned (configure_game_view device)
    host.appOrientation = [c](const std::string& name) -> std::string {
        ScreenOrientation orientation;
        PlatformRules::parseOrientationName(name, orientation);
        const DeviceProfile* device = Platform::getSimulation().device;
        if (!device) return "app orientation needs a simulated device: configure_game_view {device: \"iphone_15_pro\"}";
        GameWindow* gw = c->gameWindow();
        const uint8_t allowed = gw ? gw->getRotatableOrientations() : profileOrientationMask(*device);
        if (!(allowed & PlatformRules::orientationBit(orientation))) {
            std::string text = std::string(device->name) + " cannot show " + PlatformRules::orientationName(orientation) + " now (allowed:";
            for (ScreenOrientation o : {ScreenOrientation::Portrait, ScreenOrientation::PortraitUpsideDown,
                                        ScreenOrientation::LandscapeLeft, ScreenOrientation::LandscapeRight}) {
                if (allowed & PlatformRules::orientationBit(o)) text += std::string(" ") + PlatformRules::orientationName(o);
            }
            return text + "; the game sets them with Screen.orientation / Screen.autorotateTo*)";
        }
        Platform::setSimulatedOrientation(orientation);
        return std::string();
    };
    return host;
}

std::shared_ptr<InputRun> newInputRun(const CallPtr& call, std::shared_ptr<const input::ParsedScript> script, const std::string& shotStem,
                                      bool fromFile) {
    McpContext& ctx = call->ctx();
    auto run = std::make_shared<InputRun>();
    run->call = call;
    run->playId = ctx.project()->getPlaySessionSceneId();
    run->cursor = Out::lastLogId();
    run->start = Clock::now();
    run->gameFrame = Engine::getTotalGameFrames();
    run->fromFile = fromFile;
    input::PlayOptions options;
    options.simulateTouch = ctx.project()->isSimulateTouch();
    options.msFixedFps = state().time.fixedFps;
    options.actionSource = kMcpInputSource;
    options.held = state().held;
    // a call's presses outlive it (a key held down until a later call's up); a file's end with it
    options.releaseAtEnd = fromFile;
    run->player = std::make_shared<input::ScriptPlayer>(std::move(script), editorInputHost(call, run->shotsPending, run->shots, shotStem),
                                                        options);
    return run;
}

// events (+ space, gap_frames) of a call → a run; false after failing the call
std::shared_ptr<InputRun> buildInputRun(const CallPtr& call, const Json& events, const std::string& argName) {
    const Json& args = call->args();
    if (!events.is_array() || events.empty()) {
        call->fail(argName + " must be a non-empty array, e.g. [{\"type\":\"key\",\"key\":\"space\"}, "
                   "{\"type\":\"mouse\",\"action\":\"click\",\"x\":640,\"y\":360}].");
        return nullptr;
    }
    if (events.size() > 500) {
        call->fail("At most 500 events per call.");
        return nullptr;
    }
    input::EventParseOptions options;
    options.live = true;
    if (!input::parseSpace(lowerCopy(args.value("space", "canvas")), options.space)) {
        call->fail("space must be canvas, normalized, safe_area or view.");
        return nullptr;
    }
    options.gapFrames = std::clamp(args.value("gap_frames", 1), 0, 1000);
    auto script = std::make_shared<input::ParsedScript>();
    std::string error;
    size_t index = 0;
    if (!input::parseEventList(events, options, *script, error, index)) {
        call->fail(argName + "[" + std::to_string(index) + "]: " + error + ".");
        return nullptr;
    }
    return newInputRun(call, script, "send_input", false);
}

// send_input {file}: a script file's events, as if passed in events (R22); false after failing the call
std::shared_ptr<InputRun> buildFileInputRun(const CallPtr& call, const std::string& file) {
    Project* project = call->ctx().project();
    std::filesystem::path path(file);
    if (path.is_relative()) path = std::filesystem::path(project->getProjectPath()) / path;
    std::string text;
    std::ifstream in(path, std::ios::binary);
    if (in) text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (!in) {
        call->fail("No input file at " + path.string() + " (file is project-relative or absolute).");
        return nullptr;
    }
    auto script = std::make_shared<input::ParsedScript>();
    std::string error;
    if (!input::parseScript(text, *script, error)) {
        call->fail(file + ": " + error + ".");
        return nullptr;
    }
    if (script->header.kind == input::ScriptKind::Recording) {
        call->fail("A recording replays from Play's start: play {action: \"start\", input: \"" + file + "\"}.");
        return nullptr;
    }
    std::string stem = path.filename().string();
    for (const char* suffix : {".json", ".input"}) {
        if (stem.size() > std::strlen(suffix) && stem.compare(stem.size() - std::strlen(suffix), std::string::npos, suffix) == 0)
            stem.resize(stem.size() - std::strlen(suffix));
    }
    return newInputRun(call, script, stem, true);
}

// what a run resolved and shot, for the reply
void addInputRunResults(const InputRun& run, Json& data) {
    Json targets = Json::array();
    for (const input::ResolvedTarget& t : run.player->report().targets) {
        targets.push_back({{"event", t.event}, {"target", t.selector}, {"point", Json::array({t.canvas.x, t.canvas.y})},
                           {"document", t.document}});
    }
    if (!targets.empty()) data["targets"] = targets;
    // app back: who took the Back (the last one)
    if (!run.player->report().backs.empty()) data["back"] = run.player->report().backs.back().route;
    if (!run.shots->empty()) data["shots"] = *run.shots;
}

void finishInputRun(const std::shared_ptr<InputRun>& run) {
    run->advance->release();
    const CallPtr& call = run->call;
    McpContext& ctx = call->ctx();
    observeSession(ctx);
    w3::ConsoleQuery query;
    query.since = run->cursor;
    query.limit = 50;
    w3::ConsoleResult console = w3::queryConsole(query);
    Json data = w3::playStateJson(ctx);
    data["events_done"] = run->stepsDone();
    data["steps_total"] = run->stepsTotal();
    data["frames"] = run->frames();
    data["held_input"] = heldInputJson();
    data["console"] = console.entries;
    data["next_cursor"] = console.nextCursor;
    addInputRunResults(*run, data);

    const bool ended = ctx.project()->getPlaySessionSceneId() != run->playId;
    std::string text;
    bool isError = false;
    if (!run->error.empty()) {
        text = "Input stopped at step " + std::to_string(run->stepsDone()) + ": " + run->error;
        isError = true;
    } else if (ended) {
        text = "Play ended during the input: " + sessionSummaryText(state().last);
        isError = true;
    } else {
        text = "Sent " + std::to_string(run->stepsTotal()) + " input step(s) over " + std::to_string(run->frames()) + " frame(s).";
        if (Engine::isSimulationHeld()) text += " Held again (auto_pause).";
        state().inputEnd = {state().current.serial, Engine::getTotalGameFrames(), Engine::getTotalGameTime()};
    }
    if (!state().held->empty()) text += " Still held: " + heldInputJson().dump() + " (released at stop or with release_all).";
    for (const Json& target : data.value("targets", Json::array())) {
        text += "\nTarget \"" + target["target"].get<std::string>() + "\" (event " + target["event"].dump() + ") at canvas " +
                target["point"].dump() + " in " + target["document"].value("html", std::string("?")) + ".";
    }
    for (const input::BackTaken& back : run->player->report().backs)
        text += "\nBack (event " + std::to_string(back.event) + "): " + back.route + ".";
    for (const Json& shot : *run->shots) {
        text += "\nShot \"" + shot["name"].get<std::string>() + "\": " +
                (shot.contains("error") ? "failed: " + shot["error"].get<std::string>() : shot["path"].get<std::string>());
    }
    if (!console.entries.empty()) text += "\nConsole:\n" + w3::formatConsoleText(console.entries, 4000);
    replyWithOptionalScreenshot(call, isError ? ToolResult::error(text, data) : ToolResult::success(text, data));
}

void sendInputTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    if (!project) {
        call->fail("No project is open.");
        return;
    }
    observeSession(ctx);
    const uint32_t playId = project->getPlaySessionSceneId();
    SceneProject* sp = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
    if (!sp || sp->playState != ScenePlayState::PLAYING) {
        call->fail(sp ? "The game is " + McpRefs::playStateName(sp->playState) + "; input only reaches a playing game (resume it)." +
                            (sp->playState == ScenePlayState::PAUSED
                                 ? " To hold the game between calls and still send input, use play {action: \"set\", auto_pause: "
                                   "true} instead of pause: send_input runs it and it holds again after."
                                 : "")
                      : "Nothing is playing: start the game with play {action: \"start\"} first.",
                   w3::playStateJson(ctx));
        return;
    }
    const bool hasEvents = args.contains("events") && !args["events"].is_null();
    const std::string file = args.value("file", "");
    if (hasEvents == !file.empty()) {
        call->fail(hasEvents ? "Pass events or file, not both." : "Pass events (an array of input events) or file (a script .input.json).");
        return;
    }
    state().inputEnd = {};
    std::shared_ptr<InputRun> run = hasEvents ? buildInputRun(call, args["events"], "events") : buildFileInputRun(call, file);
    if (!run) return;
    ensureMonitor(ctx);
    run->advance->acquire(ctx);

    const int after = std::clamp(args.value("frames_after", 1), 0, 100000);
    auto afterLeft = std::make_shared<int>(after);
    advanceInput(*run, false);
    if (run->finished && *run->shotsPending == 0 && (!run->error.empty() || after == 0)) {
        finishInputRun(run);
        return;
    }
    // no wall-clock deadline: the steps take the frames (and real-time ms) they ask for, however
    // slowly the game runs; a game that stops advancing ends the run (FrameProgress)
    auto progress = std::make_shared<FrameProgress>();
    call->waitUntil([call, run, afterLeft, progress]() {
        McpContext& c = call->ctx();
        observeSession(c);
        if (!inputPlayable(c, *run)) return true;
        if (!Engine::isPaused() && progress->stalled()) {
            run->error = "the game did not advance for " + std::to_string((int)kStallSeconds) + " s (is it rendering?)";
            return true;
        }
        if (!run->finished) {
            if (!advanceInput(*run, true) || !run->error.empty()) return !run->error.empty() && *run->shotsPending == 0;
            return *afterLeft == 0 && *run->shotsPending == 0;
        }
        // frames_after: game frames after the last step
        const uint64_t gameFrame = Engine::getTotalGameFrames();
        int elapsed = static_cast<int>(gameFrame - run->gameFrame);
        run->gameFrame = gameFrame;
        if (elapsed == 0 && Engine::isPaused()) elapsed = 1;
        if (*afterLeft > 0 && elapsed > 0) {
            const int counted = std::min(*afterLeft, elapsed);
            *afterLeft -= counted;
            run->framesAfter += counted;
        }
        return *afterLeft == 0 && *run->shotsPending == 0;
    }, 0, [run](bool timedOut) {
        if (timedOut && run->error.empty()) run->error = "timed out (is the game rendering?)";
        finishInputRun(run);
    });
}

// ================================================================== tool: wait

void waitTool(const CallPtr& call) {
    const Json& args = call->args();
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    if (!project) {
        call->fail("No project is open.");
        return;
    }
    observeSession(ctx);
    // the game runs on purpose now: a screenshot after it is not the one right after an input
    state().inputEnd = {};
    const double seconds = std::clamp(args.value("seconds", 0.0), 0.0, 600.0);
    const double gameSeconds = std::clamp(args.value("game_seconds", 0.0), 0.0, 3600.0);
    const int frames = std::clamp(args.value("frames", 0), 0, 1000000);
    const std::string until = args.value("until", "");
    const bool hasInput = args.contains("input") && !args["input"].is_null();
    if (seconds <= 0.0 && gameSeconds <= 0.0 && frames <= 0 && until.empty() && !hasInput) {
        call->fail("Pass seconds, game_seconds, frames or until (a Lua condition), e.g. {\"frames\": 60} or "
                   "{\"until\": \"script('GameController').state == 'playing'\", \"timeout_seconds\": 10}; input "
                   "events run during the wait.");
        return;
    }
    // until alone: 30 s of wall clock. A frames / game_seconds cap of a playing game has no
    // wall-clock deadline: the wait runs them however slowly the game runs (under load a fixed_fps
    // game must still reach the same frame), and ends early only when the game stops advancing
    // (FrameProgress). An explicit timeout_seconds is a wall-clock cap.
    const bool frameCapped = gameSeconds > 0.0 || frames > 0;
    const bool capped = frameCapped || seconds > 0.0;
    const bool explicitTimeout = args.contains("timeout_seconds") && args["timeout_seconds"].is_number();
    const int pollEvery = std::clamp(args.value("poll_frames", 1), 1, 600);

    const uint32_t playId = project->getPlaySessionSceneId();
    SceneProject* sp = playId != NULL_PROJECT_SCENE ? project->getScene(playId) : nullptr;
    const bool playing = sp && isRunningState(sp->playState);
    if ((!until.empty() || gameSeconds > 0.0 || hasInput) && !playing) {
        call->fail(std::string(!until.empty() ? "until" : gameSeconds > 0.0 ? "game_seconds" : "input") +
                   " needs the game running (play start first).", w3::playStateJson(ctx));
        return;
    }
    if (hasInput && sp->playState != ScenePlayState::PLAYING) {
        call->fail("The game is paused; input only reaches a playing game (play resume).", w3::playStateJson(ctx));
        return;
    }
    if (!until.empty()) {
        // syntax check up front
        lua_State* L = LuaBinding::getLuaState();
        const std::string expr = "return " + until;
        if (L) {
            const int top = lua_gettop(L);
            if (luaL_loadbufferx(L, expr.c_str(), expr.size(), "=until", "t") != LUA_OK) {
                lua_settop(L, top);
                if (luaL_loadbufferx(L, until.c_str(), until.size(), "=until", "t") != LUA_OK) {
                    const std::string error = LuaBinding::getLuaStackErrorString(L, -1);
                    lua_settop(L, top);
                    call->fail("until is not valid Lua: " + error);
                    return;
                }
            }
            lua_settop(L, top);
        }
    }
    std::shared_ptr<InputRun> input;
    if (hasInput) {
        input = buildInputRun(call, args["input"], "input");
        if (!input) return;
    }

    // a replay paused at a point already (replay-transport-and-benchmark.md R29): a wait for a
    // condition ends at once with the pause; frames alone still step it
    const bool replayHeld = recordinput::RecordInput::get().pausedAtLastPause() && (!until.empty() || (gameSeconds > 0.0 && frames <= 0));
    const bool pausedSteps = sp && sp->playState == ScenePlayState::PAUSED && frames > 0 && !replayHeld;
    const bool stallGuard = playing && frameCapped && !explicitTimeout;
    double timeout = args.value("timeout_seconds", until.empty() || capped ? 0.0 : 30.0);
    if (timeout <= 0.0) timeout = std::max({seconds + 30.0, frames / 10.0 + 30.0, gameSeconds * 10.0 + 30.0});
    timeout = std::clamp(timeout, 0.5, 3600.0);
    if (playing) ensureMonitor(ctx);

    struct WaitState {
        uint64_t cursor = 0;
        uint64_t serial = 0;
        Clock::time_point start;
        uint64_t engineFrames = 0;
        double engineTime = 0.0;
        int ticks = 0;
        int frames = 0;
        int polls = 0;
        std::string reason;
        Json conditionValue;
        std::string conditionError;
        bool stepping = false;
        bool inputCut = false;
        bool stallGuard = false;
        FrameProgress progress;
        double progressGameTime = 0.0;      // a game_seconds cap: the game time must advance too
        Clock::time_point progressGameAt;
        Clock::time_point timeScaleZeroAt;  // since when the time scale is 0 (epoch: it is not)
        Clock::time_point progressSentAt;   // the last notifications/progress
        uint64_t replayPauses = 0;          // the replay transport's pauses when the wait began
        Advance advance;
    };
    auto ws = std::make_shared<WaitState>();
    ws->replayPauses = recordinput::RecordInput::get().pauseCount();
    if (replayHeld) ws->replayPauses--;
    ws->cursor = Out::lastLogId();
    ws->serial = state().current.serial;
    ws->start = Clock::now();
    ws->engineFrames = Engine::getTotalGameFrames();
    ws->engineTime = Engine::getTotalGameTime();
    ws->stepping = pausedSteps;
    ws->stallGuard = stallGuard;
    ws->progressGameTime = Engine::getTotalGameTime();
    ws->progressGameAt = ws->start;
    ws->progressSentAt = ws->start;
    if (playing) ws->advance.acquire(ctx);
    if (pausedSteps) project->step(playId);
    if (input) advanceInput(*input, false);

    call->waitUntil([call, ws, seconds, gameSeconds, frames, until, playId, pollEvery, playing, input]() {
        McpContext& c = call->ctx();
        observeSession(c);
        Project* p = c.project();
        ws->ticks++;
        // a long wait streams how far it got, once a second (notifications/progress, to a client that
        // sent a progressToken): a client may reset its own timeout on it (#507)
        if (secondsSince(ws->progressSentAt) >= 1.0) {
            ws->progressSentAt = Clock::now();
            const double done = playing ? static_cast<double>(Engine::getGameFrames() - ws->engineFrames) : ws->ticks;
            call->progress(done, frames > 0 ? frames : 0.0,
                           std::to_string(static_cast<long long>(done)) + " frame(s), game time +" +
                               std::to_string(std::max(0.0, Engine::getGameTime() - ws->engineTime)).substr(0, 6) + " s, " +
                               std::to_string(static_cast<int>(secondsSince(ws->start))) + " s waited");
        }
        if (playing && (p->getPlaySessionSceneId() != playId || state().current.serial != ws->serial)) {
            ws->reason = "play_ended";
            return true;
        }
        if (recordinput::RecordInput::get().pauseCount() > ws->replayPauses) {
            ws->reason = "replay_paused";
            return true;
        }
        // A game_seconds-only wait into a game whose own pause set the time scale to 0 has not
        // failed: after 1 s of a zero scale it ends with that reason instead of stalling for 60 s.
        if (playing && gameSeconds > 0.0 && frames <= 0 && seconds <= 0.0 && until.empty()) {
            if (Engine::getTimeScale() > 0.0f) {
                ws->timeScaleZeroAt = Clock::time_point();
            } else if (ws->timeScaleZeroAt == Clock::time_point()) {
                ws->timeScaleZeroAt = Clock::now();
            } else if (secondsSince(ws->timeScaleZeroAt) >= 1.0) {
                ws->reason = "time_scale_zero";
                return true;
            }
        }
        if (ws->stallGuard) {
            bool stalled = ws->progress.stalled();
            // a game_seconds cap alone also needs the game time to run (time scale 0 stops it)
            if (gameSeconds > 0.0 && frames <= 0) {
                if (Engine::getTotalGameTime() != ws->progressGameTime) {
                    ws->progressGameTime = Engine::getTotalGameTime();
                    ws->progressGameAt = Clock::now();
                } else if (secondsSince(ws->progressGameAt) >= kStallSeconds) {
                    stalled = true;
                }
            }
            if (stalled) {
                ws->reason = "stalled";
                return true;
            }
        }
        if (ws->stepping) {
            // a paused game advances one frame per step
            if (p->isStepPending(playId)) return false;
            ws->frames++;
            if (ws->frames >= frames) {
                ws->reason = "frames";
                return true;
            }
            p->step(playId);
            return false;
        }
        // game frames while it plays; editor frames otherwise
        ws->frames = playing ? static_cast<int>(Engine::getTotalGameFrames() - ws->engineFrames) : ws->ticks;
        // the condition first: with it, seconds / game_seconds / frames are caps
        const bool capReached = (frames > 0 && ws->frames >= frames) || (seconds > 0.0 && secondsSince(ws->start) >= seconds) ||
                                (gameSeconds > 0.0 && Engine::getTotalGameTime() - ws->engineTime >= gameSeconds - 1e-9);
        if (!until.empty() && ((++ws->polls % pollEvery) == 0 || capReached)) {
            SceneProject* scene = p->getScene(playId);
            if (scene && scene->playState == ScenePlayState::PLAYING) {
                LuaEvalResult r = runLua(p, scene, until, 2.0, 3, 50);
                if (!r.ok) {
                    ws->reason = "condition_error";
                    ws->conditionError = r.error;
                    return true;
                }
                ws->conditionValue = r.values.empty() ? Json(nullptr) : r.values[0];
                if (luaTruthy(ws->conditionValue)) {
                    ws->reason = "condition";
                    return true;
                }
            }
        }
        if (frames > 0 && ws->frames >= frames) {
            ws->reason = "frames";
            return true;
        }
        if (seconds > 0.0 && secondsSince(ws->start) >= seconds) {
            ws->reason = "seconds";
            return true;
        }
        if (gameSeconds > 0.0 && Engine::getTotalGameTime() - ws->engineTime >= gameSeconds - 1e-9) {
            ws->reason = "game_seconds";
            return true;
        }
        // the input's events for the next frame, once this one ran its checks
        if (input && !input->finished) {
            if (!inputPlayable(c, *input)) {
                ws->reason = "input_error";
                if (input->error.empty()) input->error = "the game stopped playing";
                return true;
            }
            advanceInput(*input, true);
            if (!input->error.empty()) {
                ws->reason = "input_error";
                return true;
            }
        }
        if (input && input->finished && frames <= 0 && seconds <= 0.0 && gameSeconds <= 0.0 && until.empty()) {
            ws->reason = "input_done";
            return true;
        }
        return false;
    }, stallGuard ? 0 : static_cast<int>(timeout * 1000.0), [call, ws, until, input, frames, gameSeconds](bool timedOut) {
        // hold again first: nothing may run between the condition and the reply
        ws->advance.release();
        if (input) ws->inputCut = cutInputShort(*input);
        McpContext& c = call->ctx();
        observeSession(c);
        if (timedOut && ws->reason.empty()) ws->reason = "timeout";
        const Json& a = call->args();
        w3::ConsoleQuery query;
        query.since = ws->cursor;
        query.limit = static_cast<size_t>(std::clamp(a.value("console_limit", 50), 0, 1000));
        query.onlyProblems = a.value("only_problems", false);
        w3::ConsoleResult console = query.limit > 0 ? w3::queryConsole(query) : w3::ConsoleResult();
        if (query.limit == 0) console.nextCursor = Out::lastLogId();

        Json data = w3::playStateJson(c);
        const double gameAdvanced = Engine::getTotalGameTime() - ws->engineTime;
        data["reason"] = ws->reason;
        data["elapsed_seconds"] = round3(secondsSince(ws->start));
        data["frames"] = ws->frames;
        data["game_seconds"] = round3(std::max(0.0, gameAdvanced));
        data["console"] = console.entries;
        data["console_more"] = console.more;
        data["next_cursor"] = console.nextCursor;
        if (!until.empty()) data["condition_value"] = ws->conditionValue;
        if (input) {
            data["input"] = {{"steps_done", input->stepsDone()}, {"steps_total", input->stepsTotal()}, {"cut_short", ws->inputCut}};
            if (!input->error.empty()) data["input"]["error"] = input->error;
            addInputRunResults(*input, data["input"]);
            data["held_input"] = heldInputJson();
        }

        const std::string elapsed = std::to_string(data["elapsed_seconds"].get<double>()).substr(0, 5) + " s, " +
                                    std::to_string(ws->frames) + " frame(s), game time +" +
                                    std::to_string(data["game_seconds"].get<double>()).substr(0, 5) + " s";
        std::string text;
        bool isError = false;
        if (ws->reason == "play_ended") {
            const SessionRecord& last = state().last;
            text = "Play ended while waiting: " + sessionSummaryText(last);
            isError = true;
            if (!last.crash.empty()) data["crash"] = last.crash;
        } else if (ws->reason == "condition") {
            text = "Condition became true (" + elapsed + "): " + ws->conditionValue.dump() + ".";
        } else if (ws->reason == "condition_error") {
            text = "The until condition failed: " + ws->conditionError;
            data["condition_error"] = ws->conditionError;
            isError = true;
        } else if (ws->reason == "input_error") {
            text = "Input stopped at step " + std::to_string(input ? input->stepsDone() : 0) + ": " + (input ? input->error : std::string());
            isError = true;
        } else if (ws->reason == "stalled") {
            text = "The game stopped advancing: no frame" + std::string(gameSeconds > 0.0 && frames <= 0 ? " or game time" : "") +
                   " for " + std::to_string((int)kStallSeconds) + " s (" + elapsed + "; " +
                   (Platform::isViewLostSimulated() ? "the view is lost: send_input {type: \"app\", action: \"view_restored\"}"
                    : Engine::isPaused() ? "the app is paused by an app event: send_input {type: \"app\", action: \"resume\"}"
                                         : "is it rendering, or the time scale 0?") + ").";
            isError = true;
        } else if (ws->reason == "replay_paused" && recordinput::RecordInput::get().lastPause()) {
            const recordinput::PauseReport& pause = *recordinput::RecordInput::get().lastPause();
            data["replay_paused"] = pause.toJson();
            data["next"] = pause.next();
            text = "The replay paused at frame " + std::to_string(pause.frame) + " (" + pause.reason +
                   (pause.marker.empty() ? std::string() : " " + pause.marker) + ", " + elapsed + "). Next: " + pause.next();
        } else if (ws->reason == "time_scale_zero") {
            data["next"] = "the time scale is 0: wait with seconds or frames, or unpause";
            text = "Waited " + elapsed + "; the time scale is 0, so game time does not advance: wait with seconds or "
                   "frames, or unpause.";
        } else if (ws->reason == "timeout") {
            text = until.empty() ? "Timed out (" + elapsed + ")." : "Timed out (" + elapsed + "); the condition is still " +
                   ws->conditionValue.dump() + ".";
            // a frames / game_seconds wait cut short by the wall clock did not do what it was asked
            if (until.empty() && (frames > 0 || gameSeconds > 0.0))
                text += " The frames / game_seconds asked for did not run.";
            isError = !until.empty() || frames > 0 || gameSeconds > 0.0;
        } else if (!until.empty() && (ws->reason == "frames" || ws->reason == "seconds" || ws->reason == "game_seconds")) {
            text = "Reached the " + ws->reason + " cap (" + elapsed + "); the condition is still " + ws->conditionValue.dump() + ".";
            isError = true;
        } else {
            text = "Waited " + elapsed + ".";
        }
        if (ws->inputCut) text += " The wait ended before its input: the rest was skipped and its presses released.";
        if (Engine::isSimulationHeld() && !isError) text += " Held (auto_pause).";
        if (data.value("state", "") == "stopped" && ws->reason != "play_ended") text += " (Not playing: the editor just waited.)";
        if (data.value("state", "") == "paused" && ws->reason == "seconds") text += " (Paused: the game did not advance.)";
        if (!console.entries.empty()) {
            text += "\nConsole (" + std::to_string(console.errors) + " error(s)):\n" + w3::formatConsoleText(console.entries, 5000);
        } else {
            text += " No new console output.";
        }
        ToolResult result = isError ? ToolResult::error(text, data) : ToolResult::success(text, data);
        replyWithOptionalScreenshot(call, std::move(result));
    });
}

} // namespace

// ================================================================== registration

// ================================================================== Play Mode Changes

// The scene a review is pending for: the one asked, else the only one, else the selected
const PlayChangeReview::Pending* pendingReview(const CallPtr& call, std::string& error) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    PlayChangeReview& review = PlayChangeReview::get();
    if (args.contains("scene") && !args["scene"].is_null()) {
        SceneProject* scene = McpRefs::resolveScene(project, args["scene"], error);
        if (!scene) return nullptr;
        if (const PlayChangeReview::Pending* pending = review.pending(scene->id)) return pending;
        error = "No play-mode changes are waiting for scene \"" + scene->name + "\".";
        return nullptr;
    }
    const std::vector<uint32_t> scenes = review.pendingScenes();
    if (scenes.size() == 1) return review.pending(scenes.front());
    if (const PlayChangeReview::Pending* pending = review.pending(project->getSelectedSceneId())) return pending;
    error = scenes.empty() ? std::string("No play-mode changes are waiting: they are listed after a Stop (play stop).")
                           : std::string("Several scenes have play-mode changes waiting: pass scene.");
    return nullptr;
}

Json playChangeJson(const KeepRow& row) {
    Json item = {
        {"id", row.id},
        {"kind", [&]() -> std::string {
            switch (row.kind) {
                case KeepRow::Kind::Property: return "property";
                case KeepRow::Kind::Transform: return "transform";
                case KeepRow::Kind::Component: return "component";
                case KeepRow::Kind::AddComponent: return "add_component";
                case KeepRow::Kind::RemoveComponent: return "remove_component";
                case KeepRow::Kind::Name: return "name";
                case KeepRow::Kind::State: return "state";
                case KeepRow::Kind::Created: return "created";
                case KeepRow::Kind::Deleted: return "deleted";
                case KeepRow::Kind::Unsupported: return "unsupported";
            }
            return "property";
        }()},
        {"game_object", row.entity == NULL_ENTITY ? Json(nullptr) : Json{{"id", row.entity}, {"name", row.gameObject}}},
        {"component", row.hasComponent ? Json(McpRefs::componentName(row.component)) : Json(nullptr)},
        {"property", row.property},
        {"edit_value", row.editValue},
        {"play_value", row.playValue},
        {"source", row.source},
        {"keepable", row.keepable}
    };
    if (!row.reason.empty()) item["reason"] = row.reason;
    return item;
}

void getPlayChangesTool(const CallPtr& call) {
    std::string error;
    const PlayChangeReview::Pending* pending = pendingReview(call, error);
    if (!pending) {
        call->fail(error, Json{{"rows", Json::array()}});
        return;
    }
    Json rows = Json::array();
    std::string text;
    for (const KeepRow& row : pending->rows) {
        rows.push_back(playChangeJson(row));
        text += "\n" + std::to_string(row.id) + ". " + (row.entity == NULL_ENTITY ? std::string() : row.gameObject + " ") +
                (row.hasComponent ? CommandNames::component(row.component) + " " : std::string()) + row.property +
                ": " + row.editValue + " -> " + row.playValue + (row.keepable ? "" : " (can't keep: " + row.reason + ")");
    }
    call->ok(std::to_string(rows.size()) + " play-mode change(s) for scene \"" + pending->sceneName + "\":" + text,
             Json{{"scene_id", pending->sceneId}, {"rows", rows}});
}

void applyPlayChangesTool(const CallPtr& call) {
    std::string error;
    const PlayChangeReview::Pending* pending = pendingReview(call, error);
    if (!pending) {
        call->fail(error);
        return;
    }
    const Json& args = call->args();
    const bool all = args.value("all", false);
    std::vector<uint64_t> ids;
    if (args.contains("ids") && args["ids"].is_array()) {
        for (const Json& id : args["ids"]) ids.push_back(id.get<uint64_t>());
    }
    if (!all && ids.empty()) {
        call->fail("Pass ids (row ids from get_play_changes) or all: true. Rows not listed are discarded.");
        return;
    }
    const uint32_t sceneId = pending->sceneId;
    PlayChangeReview::ApplyResult result = PlayChangeReview::get().apply(call->ctx().project(), sceneId, all ? nullptr : &ids);
    Json skipped = Json::array();
    for (const auto& [id, why] : result.skipped) skipped.push_back({{"id", id}, {"reason", why}});
    Json data = {{"scene_id", sceneId}, {"kept", result.kept}, {"skipped", skipped}};
    if (result.entryId != 0) data["undo"] = {{"id", result.entryId}, {"name", result.entryName}};
    if (result.kept.empty()) {
        call->fail("No play-mode change was kept." + std::string(skipped.empty() ? "" : " Skipped: " + skipped.dump()), data);
        return;
    }
    call->ok("Kept " + std::to_string(result.kept.size()) + " play-mode change(s) as one undo step" +
             (result.entryName.empty() ? std::string(".") : " \"" + result.entryName + "\".") +
             (skipped.empty() ? std::string() : " " + std::to_string(skipped.size()) + " skipped."), data);
}

void discardPlayChangesTool(const CallPtr& call) {
    std::string error;
    const PlayChangeReview::Pending* pending = pendingReview(call, error);
    if (!pending) {
        call->fail(error);
        return;
    }
    const size_t count = pending->rows.size();
    PlayChangeReview::get().discard(pending->sceneId);
    call->ok("Discarded " + std::to_string(count) + " play-mode change(s).");
}

void registerPlayTools(McpRegistry& registry) {
    using namespace schema;

    const Json screenshotOption = w3::screenshotArgSchema();
    const Json maxWidth = w3::maxWidthArgSchema(4096, 768);
    // the played scene by default: the instructions' Addressing says so once for every tool
    const Json runtimeScene = sceneRef();

    {
        ToolDef tool;
        tool.name = "play";
        tool.activity = ToolActivity::Control;  // busy policy (McpServer::busyRefusal)
        tool.title = "Play Mode";
        tool.description =
            "start: saves only your scenes, builds C++; returns state + problems (isError: "
            "build/script errors).\nClock (any action; set = only it; kept): time_scale, fixed_fps, auto_pause "
            "(holds the game between calls for short effects; send_input/wait/step run it), render.";
        tool.inputSchema = object({
            {"action", stringEnum("", {"start", "stop", "restart", "pause", "resume", "step", "set"})},
            {"scene", sceneRef("start: default start scene.")},
            {"wait", withDefault(boolean("start; false: a job."), true)},
            {"timeout_seconds", withDefault(number("start/stop: then a job.", 1, 3600), 120)},
            {"frames", integer("", 1, 600)},
            {"time_scale", number("", 0, 100)},
            {"fixed_fps", integer("0 = real time.", 0, 1000)},
            {"auto_pause", boolean("")},
            {"render", boolean("")},
            {"screenshot", screenshotOption},
            {"max_width", maxWidth},
            {"keep_changes", stringEnum("stop: keep all or no play edits.",
                                        {"none", "all"})},
            {"input", string("start: replay a .input.json.")},
            {"pause_at", Json{{"type", Json::array({"integer", "string"})},
                              {"description", "Pause at a frame or marker."}}},
            {"pause_on_divergence", boolean("")},
            {"data", string("start: project, clean or a snapshot.")},
            {"owner", string("start: claim the session (others need it, or force).")},
            {"force", boolean("")}
        }, {"action"});
        tool.handler = playTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "get_play_state";
        tool.title = "Get Play State";
        tool.description =
            "Play state: played and running scenes (child scenes are copies with own ids), the session and how the "
            "last one ended, input, audio, the clock, safe_area; stopped: play_would_start.";
        tool.inputSchema = object({});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getPlayStateTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "get_play_changes";
        tool.group = "editor_ux";  // S31 tool groups: listed once enabled, callable always
        tool.title = "Get Play Mode Changes";
        tool.description =
            "After play stop: the edits made while playing that can be kept, rows {id, kind, game_object, component, "
            "property, edit_value, play_value, source step, keepable, reason}. Script-made GameObjects can't be kept.";
        tool.inputSchema = object({{"scene", sceneRef()}});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getPlayChangesTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "apply_play_changes";
        tool.group = "editor_ux";  // S31 tool groups: listed once enabled, callable always
        tool.title = "Apply Play Mode Changes";
        tool.description =
            "Keep chosen play-mode changes (ids from get_play_changes, or all) as one undo step on the restored scene; "
            "the other rows are discarded. Returns undo {id, name} and the skipped rows.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"ids", Json{{"type", "array"}, {"items", Json{{"type", "integer"}}}}},
            {"all", withDefault(boolean(""), false)}
        });
        tool.handler = applyPlayChangesTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "discard_play_changes";
        tool.group = "editor_ux";  // S31 tool groups: listed once enabled, callable always
        tool.title = "Discard Play Mode Changes";
        tool.description = "Drop the play-mode changes waiting after a Stop.";
        tool.inputSchema = object({{"scene", sceneRef()}});
        tool.annotations.idempotent = true;
        tool.handler = discardPlayChangesTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "wait";
        tool.title = "Wait / Run Game";
        tool.description =
            "Let the game run `seconds` (wall clock), `game_seconds`, `frames` (steps a paused game) or until "
            "the Lua `until` is truthy (checked between frames; the others cap it). input: send_input events from "
            "the first frame; "
            "ends at its condition or when the input is done.";
        tool.inputSchema = object({
            {"seconds", number("", 0, 600)},
            {"game_seconds", number("", 0, 3600)},
            {"frames", integer("", 0, 1000000)},
            {"until", string("Lua condition (eval_lua helpers).")},
            {"input", Json{{"type", "array"}, {"maxItems", 500}, {"items", anyObject("")}}},
            {"space", withDefault(stringEnum("", {"canvas", "normalized", "view"}), "canvas")},
            {"timeout_seconds", number("Wall clock. Default: 30 (until alone); frames/game_seconds run in full "
                                       "(error if no frame for 60 s).", 0.5, 3600)},
            {"poll_frames", withDefault(integer("until: check every N frames.", 1, 600), 1)},
            {"console_limit", withDefault(integer("", 0, 1000), 50)},
            {"only_problems", withDefault(boolean(""), false)},
            {"screenshot", screenshotOption},
            {"max_width", maxWidth}
        });
        tool.handler = waitTool;
        // runs the game, changes nothing (busy policy: McpServer::busyRefusal)
        tool.activity = ToolActivity::Control;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "eval_lua";
        tool.title = "Evaluate Lua";
        tool.description =
            "Run Lua in the game: values as JSON, print(), console lines. Helpers: scene, script(ref "
            "[,class]) -> self, object(ref [,type]) -> handle, entity(ref) -> id, getScene(name). Globals persist; "
            "changes revert at stop. Stopped: needs allow_edit_mode (NOT undoable).";
        tool.inputSchema = object({
            {"code", string("Expression or chunk with return.")},
            {"command", string("A console command instead of code (help lists them).")},
            {"device", string("run_build device id (or auto) to run command on.")},
            {"scene", runtimeScene},
            {"allow_edit_mode", withDefault(boolean(""), false)},
            {"timeout_seconds", withDefault(number("", 0.1, 60), 5)},
            {"max_depth", withDefault(integer("Table nesting.", 1, 12), 4)},
            {"max_items", withDefault(integer("Entries per table.", 1, 5000), 200)}
        });
        tool.annotations.destructive = true;
        tool.handler = evalLuaTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "list_runtime_entities";
        tool.title = "List Runtime GameObjects";
        tool.description =
            "GameObjects of the running game (id, name, path), runtime-spawned ones included (created_at_runtime), "
            "and the running scenes. Only while playing.";
        tool.inputSchema = object({
            {"scene", runtimeScene},
            {"name_contains", string("Case-insensitive.")},
            {"component", componentName("")},
            {"created_only", withDefault(boolean("Runtime-spawned only."), false)},
            {"with_components", withDefault(boolean(""), false)},
            {"limit", withDefault(integer("", 1, 5000), 200)}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = listRuntimeEntitiesTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "get_runtime_entity";
        tool.title = "Get Runtime GameObject";
        tool.description =
            "Live values of a running GameObject (runtime-spawned too): components this frame, script state (Lua "
            "fields, C++ DPROPERTY members; coroutines with their waits, timers), physics contacts and callbacks. "
            "Only while playing.";
        tool.inputSchema = object({
            {"scene", runtimeScene},
            {"entity", entityRef()},
            {"components", array(string(""), "")},
            {"properties", array(string(""), "")},
            {"include_script_state", withDefault(boolean(""), true)},
            {"max_depth", withDefault(integer("Script table nesting.", 1, 8), 2)}
        }, {"entity"});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getRuntimeEntityTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "set_runtime_property";
        tool.title = "Set Runtime Property";
        tool.description =
            "Set component properties of a GameObject in the running game, live: property + value, or values {name: "
            "value}. Reverted at stop, never saved; only while playing. Lua script fields: eval_lua. videoplayer also: "
            "state play|pause|stop|prepare, time, frame.";
        tool.inputSchema = object({
            {"scene", runtimeScene},
            {"entity", entityRef()},
            {"component", componentName()},
            {"property", string("")},
            {"value", any("")},
            {"values", anyObject("")}
        }, {"entity", "component"});
        tool.annotations.idempotent = true;
        tool.handler = setRuntimePropertyTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        // free-form events; the UI Document keys are declared so clients see their names
        Json eventItem = anyObject("");
        eventItem["properties"] = {{"target", string("")}, {"to_target", string("")}, {"document", entityRef()}};
        tool.name = "send_input";
        tool.title = "Send Input";
        tool.description =
            "Input into the running game. events in order, {type, ...} (first action default):\nkey: key "
            "(space, a, f1), action press|down|up, hold_frames (2; 0: same frame), hold_ms, mods "
            "[shift,ctrl,alt,super]\ntext: text, per_unit (UTF-16 units); ime: text, cursor; ime_commit: text; ime_cancel\n"
            "mouse_leave, mouse_enter\nmouse: action click|double_click|down|up|move|drag|scroll, x, y (default "
            "pointer), button left|right|middle, to [x,y], steps (drag), dx, dy (scroll; move w/o x, y)\ntouch: action "
            "tap|start|move|end|cancel|swipe, pointer, x, y, to\ntarget/to_target: UI CSS selector"
            "\ngamepad: gamepad (0), button (a, dpad_up) + action, or axis (left_x..right_trigger) + "
            "value, x, y/target: warp cursor, or action connect|disconnect\ninput_action: name Map/Action, action press|down|up|value, value\naction|axis|axis_delta: name + "
            "phase (press|down|up)|value|delta\napp: action pause|resume|focus_lost|focus_gained|low_memory|hide|show|view_lost|view_restored|orientation "
            "(+orientation)|back\naccelerometer: x, y, z (g)\nwait: frames, ms, or until (Lua; frames caps)\nshot: name. release_all.\n"
            "space: canvas px, normalized/safe_area 0..1, view = Game view px. "
            "down holds until up.";
        tool.inputSchema = object({
            {"events", Json{{"type", "array"}, {"minItems", 1}, {"maxItems", 500}, {"items", eventItem}}},
            {"file", string("Script .input.json.")},
            {"space", withDefault(stringEnum("", {"canvas", "normalized", "safe_area", "view"}), "canvas")},
            {"gap_frames", withDefault(integer("Between events.", 0, 1000), 1)},
            {"frames_after", withDefault(integer("Before replying.", 0, 100000), 1)},
            {"screenshot", screenshotOption},
            {"max_width", maxWidth}
        });
        tool.handler = sendInputTool;
        // input into the running game, changes nothing (busy policy: McpServer::busyRefusal)
        tool.activity = ToolActivity::Control;
        registry.addTool(std::move(tool));
    }
}

}
