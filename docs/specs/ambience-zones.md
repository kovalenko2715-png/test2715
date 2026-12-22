# Ambience Zones — scattered Sound Events and zones that crossfade a level's background

**Wave / Depends on.** Sound follow-up (spec-first). Builds on Sound Events (S37: `.soundevent`, `startEvent`, free
voices and `SoundHandle`), the deterministic audio driver, the capture and `audio_session` checks (S35), the mixer and
its snapshots, and Audio Reverb Zones (S104: the listener and its zone test). Owner area:
`engine/core/audio/SoundEvent*` (the `scatter` block), `engine/core/audio/Ambience.*` (new),
`engine/core/component/AmbienceZoneComponent.h` (new), `engine/core/subsystem/AudioSystem.*` (scattered free plays,
the zone pass), `editor/reflect/components/CameraAudioReflect.cpp`, `editor/render/gizmo/ZoneGizmo*` (new),
`editor/window/InspectorSoundEvent.cpp`, `editor/audio/SoundEventDocument.cpp`, `editor/audio/AudioQa.cpp`,
`editor/mcp/tools/PlayTools.cpp`, `docs/mcp/guide/sound.md`.

## 1. Goal

A level should sound alive without a script: a forest hums and a bird calls somewhere around the player every few
seconds, a cave drips, and walking from one to the other crossfades the two. Today an agent or a designer writes a Lua
loop of `Audio.play` calls and a zone check by hand. This spec adds two parts that compose: an optional **scatter**
block on a Sound Event, so a playing event keeps firing its picks at random times and places round the listener, and an
**Ambience Zone** component that picks the active zone round the listener and crossfades its events and mixer snapshot.
Both are deterministic under the audio test driver, so agents can check them with captures.

## 2. Scope

**In scope**
- `.soundevent` `scatter` block (`interval_s`, `radius`, `height`), its validation, the runtime of a scattered play
  (`Audio.play`, Ambience Zones), its RNG, the 2D (XY plane) variant.
- The **Ambience Zone** component (sphere or box, Priority, Require Line Of Sight, Events, Snapshot, Fade Time), the zone
  choice, the crossfade that keeps shared events playing, the fade out when no zone holds the listener, the snapshot
  and its revert.
- Lua `Audio.setAmbience` / `Audio.getAmbience`, the component's Lua fields and `GameObject` add/get/remove.
- Editor: the component's Inspector rows (reflection, undo), the Sound Event Inspector's Scatter rows (undo), Scene view
  gizmos with editable handles for Ambience Zones **and for Audio Reverb Zones** (§6 D9: the same code draws both, so
  S104's zone gizmos come free; S104 Deviations records the reversal), Add Component > Audio > Ambience Zone.
- MCP: `edit_sound_event` `values.scatter`; `add_component ambiencezone` / `set_properties` (reflection);
  `get_play_state` `audio.ambience`; `audio_session` capture lines and the `repetition` and `silence` checks on
  scattered and ambience starts.
- Module detection (S34 `soundlayer`), cooked fields (`RuntimeFields.gen.inc`), docs.

**Out of scope**
- A new play mode: scatter composes with `random`, `shuffle`, `sequence` and `layer`.
- Scatter on an **Audio Source** (its main voice, its one-shots, its triggers) and on music: a source plays one pick at
  its own position (the event's pick, ranges and limits as always) and the engine warns once per event per Play; the
  Audio Source Inspector says so. A source's lifetime (`isPlaying`, `onStop`, the natural end) is one instance's, which
  an endless scatter does not have. `Audio.play` and Ambience Zones play scattered events.
- Named scatter positions the level fills in, nested soundscapes, trigger-volume switching, blending two zones' volumes
  by distance (the highest-priority zone wins outright, §9).
- Occlusion of ambience voices (S104 occludes Audio Sources only).
- Nothing on the do-not-copy list applies.

## 3. Current state

- **Sound Events** (`engine/core/audio/SoundEvent.h`, `SoundEventIO.cpp`, `SoundEventLibrary.cpp`): `SoundEventMode` is
  the clip-pick strategy (Random, Shuffle, Sequence, Layer); a play draws pitch, volume and delay once
  (`SoundEventLibrary::pick`), `delay_ms` applies once at the start. No interval or position draw exists. `loop` loops
  every voice. Unknown keys are kept on write (`SoundEventUnknownKeys`).
- **Starting an event** is `AudioSystem::startEvent` (`AudioSystem.cpp`): cooldown, instance limit with steal, pick,
  voices through `startVoice`. **Free voices** (`Audio::play` → `AudioSystem::playFree` / `startFree` /
  `updateFreeVoices`) hold a `FreePlay` per handle; it ends when none of its voices is valid (`freePlayLive`). Fades of a
  free play (`freeFadeTo`, `freeFadeOut`) run on game time in `updateFreeVoices`.
- **Listener and zones** (S104): `listenerViewOf` (main scene's Audio Listener, else the persistent scene's, else the
  main camera); `updateReverbZones` walks the main and persistent scenes' `AudioReverbZoneComponent`s each update of
  the main scene's AudioSystem, only when `reverbZonesWanted()`. Line-of-sight code exists as `occludedBetween`
  (Physics / Physics2D raycast, triggers and Ignore Raycast ignored). No box zone, no priority, no ambience.
- **Snapshots** (`engine/core/audio/AudioMixer.h`): `transitionTo(name, seconds)`, `getCurrentSnapshot()`.
  `AudioSnapshotComponent` (S40 R18) reverts only when the mixer still shows its own snapshot.
- **Captures and checks** (S35, `engine/core/audio/AudioCapture.cpp`, `editor/audio/AudioQa.cpp`): `voice_start` lines
  carry `owner`, `cause`, `event`; `repetition` groups starts per source or event; `silence` measures gaps after the
  first music voice only and SKIPs without music.
- **Gizmos**: Fog Zones and Local Volumetric Fog draw their shapes as line batches in `SceneRender3D` without handles;
  S104 §2 left Reverb Zone gizmos out. `editor/render/gizmo/FieldGizmoView.cpp` (S106) is the pattern for handles drawn
  over the Scene view and dragged into one `PropertyCmd` undo step.
- **Inspector**: `editor/window/InspectorDefault.cpp` draws a reflected component (enums, `visibleIf`, arrays of
  `AssetRef` with asset pickers, undo); `InspectorSoundEvent.cpp` draws the `.soundevent` view with `DragFloatRange2`
  ranges committed through `SoundEventDocument::commit`.

## 4. Reference

Public concepts only: the "soundscape" idea of level editors (looping beds plus random one-shots round the player,
chosen by position and visibility, with loops shared across a switch kept playing) and Unity's Audio Reverb Zone and
`AudioMixerSnapshot.TransitionTo`. No code from another engine. JasperEngine code built on: `AudioSystem::startEvent`,
`playFree` and `updateFreeVoices`, `listenerViewOf`, `updateReverbZones`, `occludedBetween`, `SoundEventRng`,
`AudioMixer::transitionTo`, `FieldGizmoView`, `InspectorDefault`.

## 5. Requirements

### Functional — scatter on Sound Events

- **R1. Format.** A `.soundevent` may hold, after `type` in the key order, `"scatter": {"interval_s": [min, max],
  "radius": [min, max], "height": [min, max]}`. Absent = no scatter (every existing file). A present block writes all
  three keys; a missing key reads as its default: `interval_s` [2, 8], `radius` [5, 20], `height` [0, 4]. Ranges:
  `interval_s` 0.05–600 s, `radius` 0–10,000 units, `height` −1,000–1,000 units, each `min ≤ max`. `scatter` with
  `loop: true` is a validation problem ("a scattered event fires one-shots: set loop false"). `format` stays
  `jasperengine.soundevent` version 1: an older engine keeps the block as an unknown key and plays the event unscattered.
- **R2. A scattered play.** `Audio.play` of an event with `scatter` starts no voice at once. It keeps an emitter that
  waits a drawn interval, then fires: one `startEvent` of the event (owner of the play, `scatter` set on its lines) at a
  drawn place round the listener, then waits the next drawn interval, until the handle stops, fades out, or its owner
  scene stops. Each fire goes through the event's cooldown, instance limit and steal, pick, ranges and the voice budget
  exactly as any start (S37 R6); a rejected fire is logged as such and the emitter goes on.
- **R3. Place.** Around the listener's pose at the fire (S104 `listenerViewOf`; a mapped layer scene: its own camera):
  angle θ uniform in [0, 2π), distance r uniform in `radius`, height h uniform in `height`. A perspective listener
  (3D): world position + (r cos θ, h, r sin θ) (Y up). An orthographic or UI listener (a 2D scene): position +
  (r cos θ, r sin θ, 0), `height` unused. Each fire's voices are 3D voices fixed at that place (the play's distance
  model). Without a listener they play 2D. `target` and `position` options are ignored for a scattered event.
- **R4. Time and draws.** Intervals run on the owner scene's game time (scaled; `unscaled` option: unscaled), paused
  with the play (its scene's pause, `pause()`, the listener pause). A fire's start lands inside the frame's mix at its
  exact time (`delayFrames`, as S40 cues). Draw n of an event is `drawScatter(scatter, seed, key, n)`:
  `SoundEventRng(seed, "scatter:" + key, n)` drawn in the order interval, angle, radius, height; n counts the event's
  draws since the runtime reset (Play start). Fire k of a play waits its draw's interval after fire k-1 (or the play's
  start) and fires at that draw's angle, radius and height. Under the deterministic driver (`audio.seed`) a run repeats
  every fire's time, place and pick, at any frame rate: each fire is judged (cooldown, instance limit) at its own time
  on the event clock (the play's start cursor plus its fire time), and a scattered fire's instance lives until its
  clip's end on that clock. The listener's pose is read once a frame: a moving listener's fires are placed round the
  pose of the frame they fall in.
- **R5. Handle.** A scattered play's `SoundHandle` is valid and `isPlaying` from `Audio.play` until stopped;
  `voiceCount` counts its sounding one-shots; `stop()` ends the emitter and its voices; `fadeOut` fades the sounding
  voices and the later fires' volume, then stops; `volume`, `pitch`, `pause`/`resume` apply to the emitter's fires.
- **R6. Audio Source.** A source whose event scatters (main, one-shot, trigger) plays one pick at the source and logs
  once per event per Play: "Sound Event '<path>' scatters: an Audio Source plays one pick; play it with Audio.play or an
  Ambience Zone".

### Functional — the Ambience Zone

- **R7. Component** `AmbienceZoneComponent` (Unity-like display name **Ambience Zone**, key `ambiencezone`):

  | Field | Type | Default | Meaning |
  |---|---|---|---|
  | `enabled` | bool | true | |
  | `shape` | `AmbienceZoneShape` `SPHERE`, `BOX` | `SPHERE` | |
  | `radius` | float ≥ 0 | 10 | sphere: local units × the largest absolute world scale |
  | `size` | Vector3 ≥ 0 | (20, 10, 20) | box: local size × the world scale, rotated with the Transform, centred on it |
  | `priority` | int | 0 | higher wins |
  | `requireLineOfSight` | bool | false | the zone counts only with a clear ray from the listener to its centre |
  | `events` | list of `AssetRef` (Sound Event) | empty | looping beds, scattered events, or once-only events |
  | `snapshot` | string | "" | a mixer snapshot reached while the zone is active; "" none |
  | `fadeTime` | float ≥ 0 s | 2 | the crossfade into this zone (and out of it into no zone) |

- **R8. Containment** (the listener test of S104: the listener of `listenerViewOf`, zones of the main and persistent
  scenes, enabled, on an active GameObject with a Transform): a perspective listener is inside a sphere within
  `radius × max|scale|` of the zone's world position, inside a box when its position in the zone's frame lies within
  half the scaled `size` on every axis. An orthographic listener (2D) tests in the XY plane only (z ignored): circle and
  rectangle.
- **R9. The active zone**: among the zones holding the listener, the highest `priority`; on a tie the nearest centre;
  then the main scene before the persistent one, then the lowest entity id. A zone with `requireLineOfSight` is
  skipped while a ray from the listener to its centre is blocked (`occludedBetween` in the listener's scene: the 3D and
  2D worlds, triggers and Ignore Raycast ignored, the listener's and the zone's GameObjects and their parents ignored);
  the ray is cast when the zone first holds the listener and then at most every 0.25 s per zone (game time, staggered
  by entity), and the last answer is used between rays. Only zones that could still win cast one: none below the
  active zone, none under an override. The centre must be in open space (a centre inside a collider is always
  blocked), and a third-person game puts its Audio Listener on the player, so the player's own body is ignored.
- **R10. Playing a zone.** Each resolved event of the active zone plays once as a free play owned by the main scene
  (owner and cause `ambience` in the voice lines): a looping event loops, a scattered one scatters (R2), any other
  plays once when the zone becomes active. Duplicate events in one list play once. An event that does not resolve is
  skipped with one warning per Play and reported as `missing`. The wanted set is reconciled with what plays at every
  evaluation: an event added to the active zone's list starts, one removed fades out, and a looping or scattered event
  whose voices ended (a steal, a clip that did not load) starts again one second (game time) later. A once-only event
  plays once per choice. A reload of the main scene (its sounds torn down) starts the ambience afresh.
- **R11. Crossfade.** When the active zone changes (another zone, or a Lua override, R14) over `fadeTime` of the new
  zone (game time): events of the old set not in the new fade out and stop; events in both **keep their voice**
  (no `voice_stop`, no new `voice_start`; one fading out is faded back to full); new events start at volume 0 and fade
  in. The new zone's `snapshot`, when not empty, is transitioned to over the same time.
- **R12. Leaving.** When no zone holds the listener, every ambience event fades out over the last active zone's
  `fadeTime` and stops. The snapshot the ambience set reverts to the snapshot shown before the ambience's first
  transition, over the same time, only if the mixer still shows the ambience's (a script's or a timeline's own
  transition since then is kept), and likewise when the new zone has no snapshot.
- **R13. Cost when unused.** With no Ambience Zone in the main and persistent scenes, no override and nothing fading,
  the pass reads two component counts and returns: no ray, no allocation, no voice, no snapshot change.
  `AudioSystem.stopAll()` stops the ambience as a whole (its beds and its scattered events): nothing plays again until
  the choice changes (another zone, none, an override) or a script calls `Audio.setAmbience`. `Audio.stopAll([group])`
  stops `Audio.play`'s voices and leaves the ambience playing.
- **R14. Lua override.** `Audio.setAmbience(events [, opts])` replaces the zones' choice with `events` (a Sound Event
  name, or a list of them; an empty list is silence) and `opts.snapshot`, crossfaded over `opts.fade` (seconds,
  default 1), until `Audio.setAmbience(nil [, opts])` hands back to the zones (crossfaded over `opts.fade`, default the
  active zone's `fadeTime`). The override outlives scene loads and ends at Play stop; its plays belong to the main
  scene, so a scene load cuts them and they fade in again over `opts.fade` in the new scene. `Audio.getAmbience()` returns
  `{zone = GameObject or nil, events = {path...}, fading = boolean, override = boolean, snapshot = string}`.

### Performance (Release, one core of the CI Linux runner)

- **R15.** The zone pass with 16 zones (4 with line of sight) ≤ 20 µs a frame between rays; a fire of a scattered
  event ≤ S37 R22's `startEvent` budget + 5 µs. While the listener stays in its zones the pass allocates nothing a frame
  (events are looked up when the choice, its list or the library changes). With no zone: R13.
- **R16.** Voices: a zone costs its beds plus its scattered events' live instances (bounded by each event's
  `max_instances`); a crossfade holds the old and the new set for `fadeTime`. The guide tells mobile and web projects to
  give scattered events `max_instances` 2–4.

### Platform

- **R17.** Audio only, CPU only, main thread: identical on GL 4.1, GLES3/WebGL2, Metal, D3D11 and Vulkan, and on Windows,
  Linux, macOS, Android, iOS and HTML5 (no threads needed; the deterministic driver mixes on the main thread). The
  component is cooked through `RuntimeFields.gen.inc`; a scene with a zone needs the `soundlayer` module (S34 detection),
  which every prebuilt variant has (S37 §6.6).

### Editor UX (human)

- **R18. Inspector.** Add Component > Audio > Ambience Zone. Rows from reflection with undo: Shape, Radius (sphere),
  Size (box), Priority, Require Line Of Sight, Events (a list of Sound Event pickers), Snapshot, Fade Time.
- **R19. Sound Event Inspector.** A **Scatter Around Listener** checkbox adds or removes the block; under it Interval
  (s), Radius and Height as two-handle ranges. Each edit is one undo step ("Set Sound Event Scatter"). The Audio Source
  Inspector shows a warning row when its event scatters (R6).
- **R20. Scene view gizmos.** A selected Ambience Zone draws its sphere (three circles) or box (12 edges) and six
  handles (sphere: the radius on ±X, ±Y, ±Z; box: each face's centre). Dragging a handle along its axis sets `radius`
  or that axis of `size` (symmetric about the centre), live, and the release makes one undo step; Esc cancels the drag.
  A selected Audio Reverb Zone draws its `minDistance` and `maxDistance` spheres with handles that set them the same
  way. In a 2D scene the same shapes are drawn through the 2D view. Nothing is drawn or read in Play, or without a
  selected zone.

### Agent UX (MCP, Lua)

- **R21. `edit_sound_event`** `values.scatter`: `{interval_s, radius, height}` (each `[min, max]`, missing keys their
  defaults) or `null` (no scatter); the result's `values` report it; R1's problems are in `problems`.
- **R22. Components through reflection.** `add_component ambiencezone`, `set_properties {ambiencezone: {shape:
  "box", events: ["sounds/forest.soundevent", "<guid>"], ...}}`, `get_entity`, `list_component_types`. No core tool
  gains a parameter.
- **R23. `get_play_state` `audio.ambience`** (during Play, when the pass ran or anything plays): `zone` (`{id, path}` or
  null), `override` (bool), `snapshot`, `fade_time`, `events` (≤ 16: `{event, state: "in" | "playing" | "out" |
  "missing", volume, scatter, voices}`), `candidates` (≤ 8 containing zones that are not active: `{zone, reason:
  "lower_priority" | "farther" | "tied" | "no_line_of_sight" | "overridden"}`; `tied`: the same priority and distance
  as the active zone, which won on order).
- **R24. Capture and checks.** `voice_start` lines of a scattered fire add `"scatter": true`; ambience voices have owner
  and cause `ambience`. `repetition`: scattered starts are grouped per event as today, and a scattered run's
  `limited_by` says "scattered" with a fix hint for the event's clips and `interval_s`. `silence`: without music, from
  the first ambience or scattered start, a gap below −60 dBFS longer than `audio.qa.max_silence_seconds` WARNs ("the
  ambience is silent"; fix: a looping bed or a narrower `interval_s`); with music the music rule stays as it is (FAIL).
- **R25. Lua.** `Audio.setAmbience`, `Audio.getAmbience` (R14); `GameObject:addAmbienceZone()`, `getAmbienceZone()`,
  `removeAmbienceZone()`; `AmbienceZoneComponent` fields `enabled`, `shape` (`AmbienceZoneShape.SPHERE` / `BOX`),
  `radius`, `size`, `priority`, `requireLineOfSight`, `events` (a table of paths; assigning one resolves paths or
  GUIDs), `snapshot`, `fadeTime`. Bound under `JASPERENGINE_SOUND_LAYER` (S34 reads it). Stubs and
  `docs/mcp/guide/lua-api.md` with a `lua run` block.
- **R26. Docs.** `docs/mcp/guide/sound.md` "Ambience" section (scatter keys, zones, the choice, crossfade, recipes:
  forest bed plus birds, a cave with a snapshot, a 2D variant), the Checks table rows, `docs/mcp/guide/audio.md`
  zone notes, `docs/features.md`, `docs/unity-glossary.md`.

### Data & compatibility

- **R27.** New optional key and new component with defaults: no version bump, no migration. Old `.soundevent` files and
  scenes re-save byte-identically; the component's fields are written only when not default (except `shape`, `radius`,
  `size`, `priority`, `fadeTime`, written as the Reverb Zone's are).

## 6. Design constraints & decisions

- **D1. Scatter is a block, not a mode** (owner decision): it composes with the pick modes and the limits.
- **D2. Scatter lives in the free play.** A `FreePlay` gains an emitter (next fire time, draw count, its fires'
  voices); `freePlayLive` keeps it alive while the emitter runs. `startEvent` is unchanged but for the `scatter` flag on
  its lines (`AudioVoiceExtras::scatter`).
- **D3. The ambience pass** is `engine/core/audio/Ambience.{h,cpp}`, called by the main scene's `AudioSystem::update`
  after the reverb zones, through public calls only: `AudioSystem::playAmbience` (a free play owned `ambience`),
  `SoundHandle` fades and stops, `AudioSystem::getListenerStatus()` (gains `perspective`), `AudioSystem::raycastClear`
  (the S104 ray, made public), `AudioMixer::transitionTo`.
- **D4. Fades are the free play's** (`fadeTo` from 0 to 1, `fadeOut`), game time; a kept event's handle is the same.
- **D5. One active zone**, no volume blending between zones (the reverb zones' rule).
- **D6. The override is global** (like the music), the zones per main scene: a new main scene restarts the
  ambience from its zones.
- **D7. No new MCP tool**: `edit_sound_event` gains a key, `get_play_state` a block, reflection does the rest.
- **D8. The capture format stays `jasperengine.audio-events` v1**: `scatter` is an added optional key.
- **D9. One gizmo module for zones**: `ZoneGizmos` (pure: shapes and handles of the selected Ambience and Reverb Zones,
  a drag's new value) and `ZoneGizmoView` (draws over the Scene view, drags, one `PropertyCmd`), so Reverb Zone gizmos
  cost a table row.

API sketch:

```cpp
namespace jasperengine {
    struct SoundEventScatter { float intervalMin = 2, intervalMax = 8, radiusMin = 5, radiusMax = 20, heightMin = 0, heightMax = 4; };
    // SoundEventDef gains: std::optional<SoundEventScatter> scatter;
    struct SoundEventScatterDraw { double interval, angle, radius, height; };
    SoundEventScatterDraw drawScatter(const SoundEventScatter&, uint64_t seed, const std::string& key, uint64_t index);

    enum class AmbienceZoneShape { SPHERE, BOX };
    struct AmbienceZoneComponent { bool enabled = true; AmbienceZoneShape shape = AmbienceZoneShape::SPHERE; float radius = 10;
        Vector3 size = {20, 10, 20}; int priority = 0; bool requireLineOfSight = false; std::vector<AssetRef> events;
        std::string snapshot; float fadeTime = 2; };

    namespace Ambience {
        void update(double dt);                       // the main scene's AudioSystem
        void setOverride(const std::vector<std::string>* events, const std::string& snapshot, float fade);
        struct Status { Scene* scene; Entity zone; bool override; std::string snapshot; float fadeTime;
                        std::vector<EventStatus> events; std::vector<Candidate> candidates; bool fading; };
        Status status();
        void reset();                                 // Play start and stop (resetSoundEventRuntime)
    }
}
```

Lua:

```lua
Audio.setAmbience({"sounds/cave_bed.soundevent", "sounds/drips.soundevent"}, {fade = 3, snapshot = "Cave"})
local now = Audio.getAmbience()   -- {zone, events, fading, override, snapshot}
Audio.setAmbience(nil)            -- the zones choose again
```

## 7. Acceptance criteria

| AC | Verification |
|---|---|
| AC1 (R1, R27) | `engine/tests/core/audio/SoundEventIOTest.cpp`: `SoundEventIO.ScatterRoundTripsAfterType`, `ScatterMissingKeysTakeDefaults`, `ScatterValidationNamesEveryPath` (ranges, min > max, loop with scatter), `ScatterParseErrorsNameTheirPath`; an event without the block writes no `scatter` (existing round-trip tests unchanged). |
| AC2 (R2, R4, R5) | `editor/tests/audio/SoundEventRuntimeTest.cpp` `AudioScatterTest.FiresAtDrawnIntervalsUntilStopped` (no voice at the start; fire times equal the drawn intervals within a frame; `stop()` ends the fires; the handle stays valid between fires), `RepeatsUnderTheSeed` (two runs, same times, places and picks; `drawScatter` gives them), `ComposesWithShuffle` (a shuffle bag of 4 over 8 fires). |
| AC3 (R2 limits) | `AudioScatterTest.RespectsCooldownAndInstanceLimit`: a cooldown longer than the interval rejects fires with `cooldown`; `max_instances 1`, `steal none` rejects with `instance_limit`; the emitter goes on. |
| AC4 (R3) | `AudioScatterTest.PlacesRoundTheListenerIn3D` (every fire's position within `radius` horizontally and `height` vertically of an Audio Listener) and `ScattersInXYUnderAnOrthographicCamera` (z = the listener's, distance in XY within `radius`). |
| AC5 (R6) | `AudioScatterTest.AnAudioSourcePlaysOnePickAndWarnsOnce`. |
| AC6 (R7, R8) | `AmbienceZoneTest.SphereAndRotatedScaledBoxHoldTheListener`, `TwoDZonesTestInXY`. |
| AC7 (R9) | `AmbienceZoneTest.HighestPriorityWinsNearestOnATie` (status candidates give `lower_priority`, `farther`); `LineOfSightSkipsABlockedZone` (3D physics: a wall makes `no_line_of_sight`, removed the zone becomes active within 0.25 s). |
| AC8 (R10, R11) | `AmbienceZoneTest.CrossfadeKeepsASharedEventsVoice`: zone A {bed1, bed2} → zone B {bed2, bed3}: bed2's voice handle is the same, no `voice_stop` or new `voice_start` for it; bed1 stops with `fade_out` after `fadeTime`; bed3 starts once and reaches volume 1 after `fadeTime`; the snapshot moves to B's. |
| AC9 (R12) | `AmbienceZoneTest.LeavingEveryZoneFadesOutAndRevertsTheSnapshot`, `AScriptsOwnSnapshotIsKept`. |
| AC10 (R13) | `AmbienceZoneTest.NoZoneNothingRuns`: no status, no voice line, no snapshot change, no free play. |
| AC11 (R14) | `AmbienceZoneTest.AnOverrideReplacesTheZonesUntilCleared` (C++ `Ambience::setOverride`); Lua through `docs/mcp/guide/lua-api.md`'s `lua run` block (doc test) and AC14. |
| AC12 (R15) | `editor/tests/audio/SoundEventRuntimeTest.cpp` `AmbienceBench.SixteenZonesPerFrame` and `SoundEventBenchTest.cpp` `SoundEventBench.ScatterFireAbovePlay`: budgets enforced under `JASPER_TEST_PERF_SLACK`, printed otherwise; `engine/tests/core/audio/AmbienceTest.cpp` `Ambience.NoAllocationAFrameInSteadyState`. |
| AC13 (R18–R20) | `editor/tests/render/SceneRenderGizmosTest.cpp` (`ZoneGizmos.*`): the handles of a sphere, a rotated and scaled box and a Reverb Zone sit where R20 says; a drag along a handle's axis gives the radius or size R20 says; nothing is gathered without a selected zone. `tools/mcp/tests/test_audio_ambience.py::test_zone_handle_drag_is_one_undo_step` (Xvfb, UI probe): a drag of the probed handle changes `radius`, one undo step, undo puts it back; screenshots of the zone and Reverb Zone gizmos and of both Inspectors in the evidence. |
| AC14 (R21–R23, R25) | `test_audio_ambience.py`: `add_component ambiencezone` and `set_properties` events by path and GUID; `edit_sound_event` `scatter` set, reported, a range reset with null, removed with null, refused with `loop` and out of range; during Play `get_play_state` `audio.ambience` reports the zone, its events playing, a lower-priority zone's candidate reason, and a Lua `Audio.setAmbience` override (`override: true`, the override's events), then `Audio.getAmbience()` read through `eval_lua`. |
| AC15 (R24) | `tools/mcp/tests/test_audio_qa.py::test_scattered_repetition_and_ambience_silence`: a scattered one-clip event WARNs `repetition` with "scattered" and the oracle's count; a scattered event with long intervals WARNs `silence` from its first start (the oracle's gap within 0.02 s); a looping bed in the same zone PASSes; the capture's scattered lines carry `scatter: true` and owner `ambience`. |
| AC16 (R17) | `editor/tests/players/ModuleUsageTest.cpp` `ModuleUsageSoundLayer.AnAmbienceZoneNeedsIt`; `RuntimeFields.gen.inc` regenerated; the reflection fixtures (catalog snapshot, AllComponents scene and goldens, parity) hold the component as additions only. |
| AC17 (MCP text) | `tools/mcp/eval/cases.py` case for `scatter` in `edit_sound_event`; `tool_budget.py --check`; `gen_tool_docs.py`. |

## 8. Dependencies & conflicts

- Depends on S37, S35, S104, the mixer (all on `main`).
- Merge hotspots: `AudioSystem.cpp` (S37, S39, S40, S104), `Catalog.h`, `Registry.cpp`, `EntityRegistry.cpp`,
  `EntityCloner.cpp` (append-only component lists), `ComponentAddDialog.cpp`, `ECSClassesLua.cpp`,
  `GameObjectClassesLua.cpp`, the reflection fixtures and goldens, `RuntimeFields.gen.inc`, `docs/mcp/TOOLS.md`,
  `tools/mcp/budget.json`, `docs/specs/README.md` (row after S37).

## 9. Risks & defaults

- **Overlapping zones of equal priority**: the nearest centre wins (no error); `candidates` says `farther`, and the
  guide says to set priorities.
- **Voice spikes during a crossfade**: both sets play for `fadeTime`; default 2 s, and the guide's `max_instances`
  advice (R16).
- **First fire**: after one drawn interval, so entering a zone does not fire every scattered event at once.
- **Radius draw** is uniform in distance (more fires near `radius.min` than an area-uniform draw would give): simple,
  predictable and what the Inspector's rows say.
- **A Lua override with an unknown event**: it plays the others and reports it `missing`, as a zone does.
- **Line of sight in a 2D scene** uses the 2D world with the positions' x and y (S104's rule).

## Deviations

- **The review's cases** (AudioScatterTest `SameSeedSameFiresAtAnyFrameRate`, `PauseAndTimeScaleZeroHoldTheFires`,
  `VolumePitchAndFadeOutOfAScatteredHandle`, `AGoneTargetDoesNotStopAScatteredPlay`, `SceneTeardownLeavesNoVoiceOrTimer`;
  AmbienceZoneTest `StopAllSilencesTheAmbienceUntilTheChoiceChanges`, `ARemovedEventAndAStolenBedPlayAgain`,
  `ASceneReloadedAtTheSameAddressPlaysAgain`, `CrossingBackMidFadeKeepsTheVoice`,
  `AZoneDisabledOrDestroyedWhilePlayingFadesOut`, `ATieOnPriorityAndDistanceIsTied`,
  `AnOverridesSnapshotMissingEventAndInstantHandBack`; `test_audio_ambience.py` checkbox undo, Esc cancel, warning row)
  add to the ACs above; R4, R9, R10, R13, R14 and R23 say what they check.
- **A snapshot is a text row**, as the Mixer Snapshot action's, not a picker of the mixer's snapshots.
