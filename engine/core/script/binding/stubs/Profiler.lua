---@meta _
-- Hand-written: Profiler is bound with the Lua C API (engine/core/script/binding/ProfilerClassesLua.cpp),
-- which the generator does not read.

---The last frame's statistics (Profiler.frameStats)
---@class ProfilerFrameStats
---@field drawCalls integer
---@field setPassCalls integer # pipelines applied (Unity's SetPass calls)
---@field instances integer
---@field triangles integer
---@field cpuMs number # the frame's CPU work, presenting and waiting excluded
---@field fps number
---@field gpuMs? number # the game frame's GPU time, while GPU timing runs (it arrives a few frames late)
---@field gpuPasses? ProfilerGpuPass[] # with Profiler.gpuTiming: the passes of the newest timed frame
---@field gcAllocBytes? integer # while the profiler records: the Lua memory the last recorded frame allocated (GC Alloc)
---@field gcAllocCalls? integer # ... and its new allocations

---One render pass's GPU time (Profiler.frameStats().gpuPasses)
---@class ProfilerGpuPass
---@field name string # the pass label, as get_gpu_passes names it
---@field ms number

---The last load's timing (Profiler.lastLoadTiming): a scene load from its request, or the startup
---@class ProfilerLoadTiming
---@field kind string # "scene" or "startup" (a player's launch; Play's start in the editor)
---@field scene string
---@field firstFrameMs? number # to the present of the first frame drawn after the load (release builds keep this alone); nil when none was presented (a hidden window)
---@field firstSimulatedMs? number # to the first frame that ran after the load, drawn or not
---@field totalMs? number # to the scenes loaded
---@field mainStallMs? number # the main thread's time in the load's own phases and blocked reads
---@field settledMs? number # to the frame nothing was left uploading or loading (absent: not within 10 s)
---@field phases? ProfilerLoadPhase[]

---One phase of a load (Profiler.lastLoadTiming().phases)
---@class ProfilerLoadPhase
---@field name string # Engine Init, Project Init, Play Start, Cover, Unload, Build Scenes, Read Scenes, Start Scripts, Load Assets, Renderer Setup, First Frame
---@field startMs number # from the load's request
---@field ms number

---The CPU profiler (Window > Analysis > Profiler). Samples are scopes in the profiler's CPU
---Usage and Hierarchy; in a release game (no profiler) every function does nothing, enabled
---stays false, and frameStats still works.
---@class Profiler
---@field enabled boolean # whether the profiler records (setting it starts or stops recording)
---@field gpuTiming boolean # times every render pass on the GPU while true; stays false where the backend or a release build has no GPU timer
Profiler = {}

---Opens a sample; close it with Profiler.endSample (samples nest)
---@param name string
function Profiler.beginSample(name) end

---Closes the innermost sample; one without a beginSample is ignored (logged once)
function Profiler.endSample() end

---Calls fn(...) inside a sample named name and returns what fn returns (an error in fn is rethrown)
---@param name string
---@param fn function
---@param ... any
---@return any ...
function Profiler.sample(name, fn, ...) end

---Sets a monitor's value for this frame (the Profiler's Monitors module, get_frame_times monitors)
---@param name string
---@param value number
function Profiler.counter(name, value) end

---The last frame's draw calls, instances, triangles, CPU ms, fps and (while timed) GPU ms
---@return ProfilerFrameStats
function Profiler.frameStats() end

---The timing of the last load that reached its first frame, or nil before any
---@return ProfilerLoadTiming?
function Profiler.lastLoadTiming() end
