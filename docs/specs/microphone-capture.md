# Microphone capture: permission, recording, clips, on every platform

Issue #968 (the Dou port: a Talking-Tom style voice repeater). Builds on S35 (the deterministic audio
driver and its captures), S97 (clip lifetime) and S30 (player configuration). Every file named here
was written or read for this spec; what no test runs is marked *(inferred)*.

## 1. Goal

A game can ask for the microphone, record what the player says into a buffer, read its level each
frame to tell speech from silence, and turn the recording into a clip a normal Audio Source plays,
higher or lower with its `pitch`. It works on Windows, Linux, macOS, Android, iOS and the Web, and a
game that does not use it gains nothing: no permission, no manifest entry, no usage string, no code
path that touches a microphone API at run time.

## 2. Scope

**In scope:** Lua `Microphone` (Unity's `Microphone` with a permission of its own), one recording at
a time, mono, 8-48 kHz, at most 60 s; clips made from a recording; the project declaration (Player >
Microphone Usage Description) and what each export writes for it; a deterministic test source for
editors without a device; `audio_session`'s `microphone` action.

**Out of scope:** several microphones at once, stereo, echo cancellation or noise suppression
(voice-processing modes), background recording (no background mode is declared), streaming a
recording to disk or over the network (a game's own code does that with the file and Http APIs),
speech recognition.

## 3. Current state (before)

SoLoud plays through miniaudio on every target (`-DWITH_MINIAUDIO`, `engine/CMakeLists.txt`) and
opens only a playback device (`engine/libs/soloud/src/backend/miniaudio/soloud_miniaudio.cpp`).
`engine/core/audio/AudioCapture` records the engine's own mix for tests (S35), not a device. No code
asked for a runtime permission. The Android permission key `record_audio` existed in Project
Settings > Android but nothing used the device.

## 4. Reference

Unity's `Microphone` (devices, Start, End, IsRecording, GetPosition) and its iOS "Microphone Usage
Description"; the vendors' documentation for AVAudioSession / AVAudioApplication record permission,
AVCaptureDevice authorization, Android's `RECORD_AUDIO` runtime permission and `getUserMedia`. No
other engine's code is copied.

## 5. Requirements

Functional
- **R1** `Microphone.permission`: `granted`, `denied`, `undetermined`, `not_declared`, `unavailable`.
- **R2** `Microphone.requestPermission(cb)` shows the OS prompt only when undetermined; `cb(granted,
  permission)` runs on a later frame, also when the answer was known; concurrent requests share one prompt.
- **R3** `Microphone.start{device, seconds, loop, sampleRate}` returns true or false and the reason; at
  most `MAX_SECONDS` (60) and 8000-48000 Hz (0: the output's); a recording in progress is replaced.
- **R4** A recording writes mono float frames into `MicrophoneBuffer` from the device's audio thread
  with no lock and no allocation; the buffer is allocated at start and freed at shutdown.
- **R5** Without `loop` the buffer stops when full (`onStopped("full")`); with `loop` it keeps the last
  `seconds`, and a copy never returns frames the writer went over.
- **R6** `level` and `peak` are the RMS and the largest magnitude of the last block written (0..1).
- **R7** `createClip(name, from, length)` copies what the buffer holds into an in-memory clip
  `microphone:<name>` (SoundPool memory clip, at most 8, pinned until `releaseClip` or the end of the
  Play/game) that `AudioSource:loadSound` plays; `pitch` changes its speed and pitch.
- **R8** A pause of the app (Engine::systemPause), a lost device or a full buffer stops the recording
  and calls `onStopped(reason)` on the next frame; `stop()` does not.

Platform & backends (`createPlatformMicrophoneBackend`, one file per platform)
- **R9** Windows, Linux: `core/audio/MicrophoneDesktop.cpp`, miniaudio capture (WASAPI, PulseAudio/
  ALSA); permission granted until the system refuses the device, then denied.
- **R10** Android: `platform/android/MicrophoneAndroid.cpp` and `JasperPlatform.java` (RECORD_AUDIO
  through ActivityCompat; "asked" remembered to tell undetermined from denied); AAudio/OpenSL capture.
- **R11** macOS: `platform/apple/MicrophoneApple.mm`, AVCaptureDevice authorization; Core Audio capture.
- **R12** iOS: the engine calls no microphone API. The export adds `platform/apple/ios/
  MicrophoneSessionIOS.m` to a declaring game; it registers the permission and the session switch
  (PlayAndRecord with DefaultToSpeaker and A2DP for the recording, then exactly the category, mode
  and options the game had; nothing changes when the category was PlayAndRecord already).
- **R13** Web: `platform/emscripten/MicrophoneWeb.cpp`, `getUserMedia` into a ScriptProcessorNode of
  an AudioContext at the asked rate; the tracks stop when the recording stops (miniaudio's Web capture
  leaves them running); not a secure context: unavailable.
- **R14** The capture device is miniaudio's through a patch of the SoLoud backend (its ledger in
  `engine/libs/soloud/CMakeLists.txt`): one device, its own context (on iOS one that leaves the
  session's category alone).

Agent UX and Lua
- **R15** Lua `Microphone` (AudioClassesLua.cpp, stub `stubs/Microphone.lua`, `docs/mcp/guide/lua-api.md`).
- **R21** `audio_session` action `microphone`: the state (declared, permission, source, recording,
  seconds, position, sample rate, level, peak, stop reason, clips with their lengths), and `feed`
  ({hz, level, seconds} or {sound}, and `permission`: what the test source's prompt answers), in Play.
  No field carries samples. The tool stays in the default 1500-character budget: the feed's keys are
  the handler's, said in its error and in the result's `next`.

Data, exports and privacy
- **R16** `application.microphoneUsageDescription` in project.yaml, optional, default empty (no
  version bump); game.json `audio.microphone`, written only when true; undeclared, every call answers
  `not_declared` and no platform layer is made. Editor Play declares what the project declares.
- **R17** iOS and macOS Info.plists get `NSMicrophoneUsageDescription` (the text) only when declared;
  macOS signatures get `com.apple.security.device.audio-input` (prebuilt: codesign `--entitlements`;
  source export: the App Sandbox entitlements of its engine copy) only when declared.
- **R18** Android manifests (prebuilt package, Gradle template, source export) get RECORD_AUDIO only
  when declared; `record_audio` listed without a declaration warns `W-MICROPHONE-UNDECLARED`.
- **R19** The iOS bridge is written into the Xcode build's `plugins/native/ios` only when declared and
  removed otherwise; a runtime without the `microphone` feature builds a declaring game through Compile.
- **R20** The macOS editor's Info.plist has a usage string and its entitlements audio-input, so Play
  can record; the editor opens a device only when the open project declares microphone use and a
  script starts a recording.
- **R22** Nothing recorded is written to disk or logged by the engine; no real device opens on the
  deterministic driver or during an audio capture, and a real recording is not made into a clip
  while a capture runs: an S35 capture can only hold the test source.

Performance
- **R23** Nothing records: `Microphone::update` is one test a frame and allocates nothing; no device,
  no buffer.

## 6. Design decisions

- Declaration through the usage description, no separate checkbox: the text Apple needs is the
  switch everywhere (owner decision on #968's design).
- `position` counts frames since start and does not wrap (Unity's GetPosition wraps in a loop).
- The test source (`Microphone::feedTestSource`, `setBackendForTesting`) is compiled with
  `JASPERENGINE_AUDIO_CAPTURE` only: the editor, the unit tests and desktop development players.

## 7. Acceptance criteria

- **AC1-AC5** `engine/tests/core/audio/MicrophoneTest.cpp`: the buffer (full, loop, level), the
  permission state machine with a fake platform layer (undeclared touches nothing, granted, denied,
  limits, stop reasons, shutdown, clip names), an idle frame allocates nothing.
- **AC6-AC9** `editor/tests/audio/MicrophonePlaybackTest.cpp`: Lua records the test source on the
  deterministic driver and its 1 s clip plays at pitch 1.5 for 2/3 s at 660 Hz; undeclared Lua answers
  not_declared; nothing a real (fake) device recorded reaches the MCP report, the log or a capture.
- **AC10** Exports: `MacBundleTest`, `BuildMethodTest` (AndroidPackage, BuildMethod), `AppleTemplatesTest`,
  `GameConfigTest` with and without the declaration.
- **AC11** MCP: `tools/mcp/tests/test_audio_session.py` microphone round trip *(see the file)*.
- **AC12** Device check (the Dou team, Android emulator x86_64 API 34): the checklist in the PR.

## 8. Dependencies & conflicts

S35 (captures), S97 (SoundPool lifetime). Files other streams touch: `JasperPlatform.java`,
`NativeEngine.cpp` (platform services), `Exporter.cpp`, `AudioClassesLua.cpp`.

## Deviations

- The pre-existing iOS default: a game on the default "iOS Audio Session" runs in miniaudio's default
  category, PlayAndRecord with DefaultToSpeaker (`miniaudio.h`, `ma_context_init__coreaudio`), whether
  or not it records. Not changed here; reported for a decision.
