---@meta _
-- Hand-written shapes of the Microphone's arguments (engine/core/script/binding/AudioClassesLua.cpp,
-- docs/specs/microphone-capture.md), appended to the generated stubs. Rules: docs/mcp/guide/audio.md.

---The microphone permission: requestPermission asks when "undetermined"; "not_declared" until Project
---Settings > Player > Microphone Usage Description is set; "unavailable" where there is no microphone API
---@alias MicrophonePermission "granted"|"denied"|"undetermined"|"not_declared"|"unavailable"

---Why a recording ended
---@alias MicrophoneStopReason "none"|"stopped"|"paused"|"device_lost"|"full"|"play_stopped"

---Options of Microphone.start
---@class MicrophoneStartOptions
---@field device? string # a name of Microphone.devices (default the system's)
---@field seconds? number # the buffer, up to Microphone.maxSeconds (default 10)
---@field loop? boolean # keep the last `seconds` instead of stopping when full (default false)
---@field sampleRate? integer # 8000 to 48000; 0 (default) the audio output's
