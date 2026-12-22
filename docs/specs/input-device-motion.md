# Input Device Motion: the accelerometer as Unity's Input.acceleration, on every target

Issue #967 (the Dou port: two tilt-controlled minigames). Builds on the platform services
(`Input.deviceOrientation`, `Screen.orientation`) and the input recorder
(`input-recorder-and-input-scripts.md`). Paths are relative to the repository root.

## 1. Goal

A Unity game that steers with `Input.acceleration` cannot be ported: the engine reads no motion
sensor. This spec adds the accelerometer with Unity's units, axes and orientation compensation on
Android, iOS and the web, a zero vector and `Input.hasAccelerometer == false` elsewhere, so a game
can check for it. It costs nothing until a game reads it. The editor and agents can tilt a
simulated device in Play, and recordings replay what the sensor gave.

## 2. Scope

**In scope**
- Lua `Input.acceleration`, `Input.accelerationEventCount`, `Input.hasAccelerometer`,
  `Input.compensateSensors`.
- Platforms: Android (NDK sensor queue), iOS (CoreMotion), HTML5 (`devicemotion`), and the desktops
  (none).
- Editor: the Game view's Tilt for a simulated device. MCP: `send_input {type: "accelerometer"}`,
  `get_play_state.platform.acceleration`. Input scripts and recordings carry the event.

**Out of scope (default decisions)**
- The gyroscope (`Input.gyro`: rotation rate, attitude, gravity, user acceleration). It is a
  separate Unity object whose attitude and gravity need sensor fusion (Android's rotation vector,
  CoreMotion's device motion), and the web reports rotation in degrees with other axis names. No
  port asked for it.
- `Input.accelerationEvents` (each sample's value and time): the count is there, the values are not.
- A Player setting for the sampling rate (Unity's iOS "Accelerometer Frequency"): 60 Hz everywhere.
- Desktop sensors (Windows' sensor API on convertibles, none on macOS).

## 3. Current state (before this spec)

No sensor was read anywhere. `Input.deviceOrientation` existed: Android's
`OrientationEventListener` (`engine/platform/android/java/.../JasperPlatform.java`), iOS's
`UIDevice.orientation` (`engine/platform/apple/JasperEngineApple.mm`). `docs/engine-gaps/GAP-REPORT.md`
listed device motion as out of scope for the arcade port.

## 4. Reference

Unity's documented behaviour, from its pages, not its code:
- Manual, Mobile device input: values in g; held upright, x is positive to the right, y up, z
  toward you; "Unity samples the hardware at a frequency of 60Hz".
- Scripting API, `Input.compensateSensors`: "controls if input sensors should be compensated for
  screen orientation" (accelerometer, compass, gyroscope).
- Input System package, `InputSettings.compensateForScreenOrientation` (the migration guide maps
  `Input.compensateSensors` to it): on by default; values unchanged in Portrait, turned 180 degrees
  around z in PortraitUpsideDown, 90 in LandscapeLeft, 270 in LandscapeRight.
- Android `SensorEvent` (`TYPE_ACCELEROMETER`, m/s^2, the device's natural frame, face up +9.81 on
  z), Apple `CMAcceleration` (g, face up -1 on z), W3C DeviceOrientation Event
  (`accelerationIncludingGravity`, m/s^2, as Android's).

## 5. Requirements

### Functional
- **R1 Units and axes.** `Input.acceleration` is a Vector3 in g in Unity's convention: x right, y up,
  z toward the viewer, and the reading at rest points along gravity (face up (0, 0, -1), upright in
  portrait (0, -1, 0)). Android and the web divide their m/s^2 by -9.80665
  (`PlatformRules::accelerationFromReaction`); iOS's CMAcceleration is in that convention already.
- **R2 Compensation.** `Input.compensateSensors` (default true, read/write, back to true at each
  Play start in the editor) turns the device-frame reading into the frame of the interface: the
  interface shown r degrees counterclockwise from the device's natural orientation gives
  (x, y) -> (-y, x) at 90, (-x, -y) at 180, (y, -x) at 270 (`PlatformRules::compensateAcceleration`).
  On a natural-portrait phone r is `PlatformRules::rotationOf(Screen.orientation)` (LandscapeLeft
  90), the same as Unity's rule. Android passes its display rotation, so a natural-landscape tablet
  reads the screen's frame too. Off: the device's frame as it is.
- **R3 Feature check.** `Input.hasAccelerometer` is true when the platform has the sensor (asking
  does not start it) or once a sample has come (the web knows only then; input scripts and the
  editor's simulation). Without one, `Input.acceleration` reads (0, 0, 0).
- **R4 Level and count.** A sample goes into the input window (`Engine::systemAcceleration`); the
  latch takes the window's last one, and a window without a sample keeps the previous value.
  `Input.accelerationEventCount` counts the window's samples.
- **R5 First read.** The first read of `acceleration` or `accelerationEventCount` starts the sensor,
  takes at once a sample the platform already has (none, usually), and reads (0, 0, 0) until the
  first sample, a few frames later on a device. A game that calibrates a baseline waits for
  `accelerationEventCount > 0` (guide and Lua API say so).

### Platform & backends
- **R6 Android.** `ASensorManager` (looked up by name: `getInstanceForPackage` on API 26+, the older
  `getInstance` before, so the minSdk 24 build links and warns about neither), its default
  accelerometer, an event queue on the game thread's looper whose callback drains it, 60 Hz (under
  Android 12's 200 Hz cap, so no permission).
- **R7 iOS.** `CMMotionManager` in pull mode (no handler): `accelerometerData` read once per
  running frame, 60 Hz. No permission and no Info.plist key (only motion activity and the pedometer
  need `NSMotionUsageDescription`). CoreMotion is linked by the CMake iOS app, the Xcode workspace's
  iOS target and the Xcode export (`Exporter::appleEngineFrameworks`). macOS has none.
- **R8 Web.** A `devicemotion` listener added only while the sensor runs. iOS Safari asks the player
  (`DeviceMotionEvent.requestPermission`) at the first tap, click or key after the read. Browsers
  send it in a secure context (https) only. The display rotation is `screen.orientation.angle`
  (`window.orientation` where it is missing).
- **R9 Desktops.** No sensor: `hasAccelerometer` false, (0, 0, 0).

### Performance
- **R10 Free when unused.** Nothing starts and nothing is polled before the first read. The sensor
  stops when the game has not read it for 3 unscaled seconds (`Input::ACCELEROMETER_IDLE_SECONDS`),
  when the app pauses (it starts again on resume when it ran), and when Play stops in the editor.
  While it runs, one poll per running frame.

### Editor UX (human)
- **R11 Tilt.** The Game view's device menu has "Tilt..." when a device is simulated: X, Y, Z
  sliders in g (the device's frame) and Face Up / Upright. A simulated device lies face up
  (0, 0, -1) until moved; the game's first read gets the Tilt's value, and a change goes to the game
  at once while it reads. It is a simulation value of the session, not a stored setting (no undo).

### Agent UX (MCP, Lua, CLI)
- **R12** `send_input {type: "accelerometer", x, y, z}` (g, device frame, at most 16 each) sets the
  sample, through the interpreter, so `.input.json` scripts, `Test`-run scripts and Lua
  `InputRecording.play({kind = "script", events = {...}})` take it too. It works with no simulated
  device (and makes `hasAccelerometer` true for that Play).
- **R13** `get_play_state.platform.acceleration`: `value` (what `Input.acceleration` reads, without
  starting the sensor), `device`, `has`, `active`, `compensate`.

### Data & compatibility
- **R14 Recording.** `Engine::systemAcceleration` is a recorder site (input-recorder R10): one
  `accelerometer` event per frame at most (the frame's last sample), none when it repeats the last
  value at 4 decimals. A replay applies them and blocks the real sensor (R16 there). No project
  setting, no stored key, no version bump.

## 6. Design constraints & decisions

- The platform layer turns its reading into the device-frame g of R1 and calls
  `Engine::systemAcceleration`; compensation happens at the read (`Input::getAcceleration`), with
  `System::getDisplayRotation()`, so a recording stores the device frame and replays it on any
  orientation and flag.
- `System`: `hasAccelerometer()`, `setAccelerometerActive(bool)`, `pollAccelerometer()` (before the
  input latch, only while active), `getDisplayRotation()`.

## 7. Acceptance criteria

- **AC1** R1, R2 per orientation and flag: `PlatformRules.AccelerationOfTheEmulatorRows`,
  `PlatformRules.AccelerationTurnsByTheDisplayRotation` (editor/tests/PlatformServicesTest.cpp).
- **AC2** R3-R5, R10: `PlatformServicesTest.AccelerometerRunsOnlyWhileTheGameReadsIt`,
  `AccelerometerStopsWhileTheAppIsPaused`, `AccelerometerOfDesktopsAndInjectedSamples`.
- **AC3** R11: `EditorPlatform.SimulatedDeviceHasAnAccelerometer`.
- **AC4** R12, R14: `InputScriptFormat.RoundTripsEveryEventType`, `RejectsBadFilesNamingTheFix`,
  `InputScriptPlayerTest.AccelerometerIsALevelTheNextLatchTakes`,
  `InputRecorderTest.RecordsTheAccelerometerOncePerFrame` (engine/tests/core/input).
- **AC5** R12, R13 in editor Play: `test_platform_services.py::test_simulated_accelerometer`.
- **AC6** R6-R8 on devices (not run by CI, which compiles them): on the Android emulator,
  `adb emu sensor set acceleration x:y:z` sets m/s^2 in the natural frame of the (natural-portrait)
  phone, gravity included; with compensateSensors on, each screen orientation reads, within 0.01:

  | Screen orientation | injected | `Input.acceleration` |
  |---|---|---|
  | Portrait | `0:9.81:0` | (0, -1, 0) |
  | Portrait | `-4.905:8.496:0` | (0.5, -0.866, 0) |
  | LandscapeLeft | `9.81:0:0` | (0, -1, 0) |
  | LandscapeLeft | `8.496:4.905:0` | (0.5, -0.866, 0) |
  | PortraitUpsideDown | `0:-9.81:0` | (0, -1, 0) |
  | PortraitUpsideDown | `4.905:-8.496:0` | (0.5, -0.866, 0) |
  | LandscapeRight | `-9.81:0:0` | (0, -1, 0) |
  | LandscapeRight | `-8.496:-4.905:0` | (0.5, -0.866, 0) |
  | any | `0:0:9.81` | (0, 0, -1) |

  With compensateSensors off every row reads (-x, -y, -z) / 9.80665. `hasAccelerometer` is true,
  `accelerationEventCount > 0` within a few frames of the first read, and samples flow again after
  Home and back.

## 8. Dependencies & conflicts

`engine/core/Input.*`, `engine/core/Engine.cpp` (pause and resume), the input script format and
recorder, the platform `System` classes, `editor/Platform.*`, the Game view toolbar, `send_input`.

## 9. Risks & defaults

- **Legacy Unity's default.** The `Input.compensateSensors` page states no default; on is the Input
  System's documented default, taken here (inferred for the legacy class).
- **Natural-landscape tablets, compensation off.** This engine returns the raw natural frame. Whether
  Unity's legacy value turns such a tablet into a portrait frame first is unknown (untested).
- **Web.** That `screen.orientation.angle` 90 is Android's ROTATION_90, and that older iOS Safari
  reports `accelerationIncludingGravity` with the W3C sign, are assumptions no device here tested:
  a tester checks that a phone lying face up reads z near -1 and that tilting its right edge down
  gives x > 0 in portrait and in landscape. Inside a cross-origin iframe (game portals) the page
  must allow the `accelerometer` feature for the event to come.

## Deviations
