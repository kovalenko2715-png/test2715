# S104 — Audio Listener, Audio Reverb Zones and occlusion

**Wave / Depends on.** Audio follow-up to S37 (free voices), S97 (per-source effects, Spatial Blend)
and the audio mixer (group effects, `setTarget`). Issue #613 (IT HEARS THE WATER SPLASH ledger WS58).

**Owner area.** `engine/core/component/AudioListenerComponent.h`, `AudioReverbZoneComponent.h`, the
occlusion fields of `AudioSourceComponent.h`, `engine/core/subsystem/AudioSystem.*`,
`engine/core/audio/SourceEffects.cpp`, their reflection in `editor/reflect/components/CameraAudioReflect.cpp`,
the Audio Source inspector, `get_play_state`, `docs/mcp/guide/audio.md`.

## 1. Goal

A game built on where sounds are needs three things the engine lacks. The listener is hard-wired to
the main scene's camera, so a third-person camera skews every 3D sound around the character. A
monster behind a wall sounds the same as one in the open. And a cave or a hall cannot sound like
one without a script driving mixer snapshots. This spec adds Unity's Audio Listener and Audio
Reverb Zone components and an opt-in occlusion on the Audio Source, cheap enough for mobile and the
web, and free when unused.

## 2. Scope

**In scope**
- **Audio Listener** component: the 3D listener at its GameObject (position, facing), instead of the
  main camera. Without one, the camera hears as before.
- **Audio Reverb Zone** component: a sphere (min and max distance) that drives the Reverb effect of
  a mixer group by how far the listener is inside it (Unity's zones are listener-based too).
- **Occlusion** on the Audio Source: a ray from the listener to the source through the physics
  world, a few times a second; when blocked, the source's volume drops and the cutoff of its Low
  Pass effect falls, both smoothed.
- Editor UI (Add Component > Audio, the Audio Source's 3D rows), Lua, MCP (`add_component`,
  `set_properties`, `get_play_state`), docs.

**Out of scope**
- Reverb presets (Unity's Reverb Preset list), box-shaped zones, per-source reverb sends and
  `reverbZoneMix`: a zone drives one group's existing Reverb effect.
- Occlusion of free voices (`Audio.play`), of `playClipAtPoint` voices, and diffraction or
  transmission by material: occlusion is a binary ray test, smoothed.
- Scene view gizmos for zones.

## 3. Current state

- `AudioSystem.cpp` `cameraPose` / `listenerViewOf`: "One listener, the main scene's camera"; a
  layer scene maps its sources through its own camera.
- No occlusion code anywhere in `engine/core/audio` or `AudioSystem`.
- S97 §2 put reverb zones out of scope; S97 gave per-source effects (a Low Pass among them) and the
  mixer has a Reverb effect per group.

## 4. Reference

Unity: `AudioListener` (one active listener; a warning when there are more), `AudioReverbZone`
(minDistance, maxDistance, a preset; the listener's position decides). No OpenEngine code applies.

## 5. Requirements

Functional
- **R1** An enabled Audio Listener on an active GameObject with a Transform is where every 3D voice
  is heard from: its world position, forward = rotation x (0, 0, -1), up = rotation x (0, 1, 0). The
  main scene's first one wins, then the persistent scene's (a DontDestroyOnLoad player); more than
  one enabled in a scene logs one warning. Without one the main scene's camera hears, as before.
- **R2** Doppler measures the listener's speed from where it heard last frame, as for the camera; a
  change of listener (another GameObject) has no speed that frame.
- **R3** An Audio Reverb Zone with `minDistance` <= `maxDistance` weighs 1 within `minDistance` of its
  GameObject, 0 past `maxDistance`, linear between. The strongest zone (main and persistent scenes)
  sets the first Reverb effect of its `outputGroup` (a name; "" = Master): `wet` = zone wet x weight,
  and its `roomSize`, `damp` and `width`. Outside every zone those values go back to the mixer's
  (asset or snapshot). A group without a Reverb effect logs one warning naming the fix.
- **R4** An Audio Source with `occlusion` on and a position the listener hears (3D or blended) casts a
  ray from the listener to it at most 10 times a second (staggered by entity), on the 3D world and
  the 2D world where they are built, ignoring triggers, the Ignore Raycast layer, the source's own
  GameObject and its parents, and the listener's GameObject. Its occlusion amount moves toward 1
  (blocked) or 0 over 0.15 s.
- **R5** At amount a, the source's voices play at volume x (1 + (`occlusionVolume` - 1) x a), and its
  first Low Pass effect's cutoff is at most the log-frequency mix of 22000 Hz and `occlusionCutoff`
  by a. A source with occlusion and a Low Pass effect keeps its voices on the effect chain so the
  cutoff can move while they play.

Performance
- **R6** No listener component, no zone and no occluding source: no extra work per frame beyond
  reading three component counts; the voices play their samples directly (S97 REQ-4).
- **R7** Occlusion: at most one ray per occluding source per 100 ms.

Editor UX
- **R8** Add Component > Audio > Audio Listener and Audio Reverb Zone; their rows draw from the
  reflection tables with undo. The Audio Source's 3D section has Occlusion, Occluded Volume and
  Occluded Cutoff, and says when occlusion has no Low Pass to drive.

Agent UX
- **R9** `add_component` / `set_properties` take `audiolistener`, `audioreverbzone` and the source's
  `occlusion`, `occlusionVolume`, `occlusionCutoff`. `get_play_state` `audio` reports `listener`
  (`camera` or `audio_listener`, its entity and position), `reverb_zone` (entity, weight, group) and
  `occluded` (sources with an amount above 0, at most 16).
- **R10** Lua: `GameObject:addAudioListener()`, `getAudioListener()`, `removeAudioListener()`, the same
  for `AudioReverbZone`; the `AudioListenerComponent` and `AudioReverbZoneComponent` fields; the
  occlusion fields on `AudioSourceComponent`.

Data & compatibility
- **R11** New fields and components with defaults: no version bump; an old scene loads unchanged and
  sounds the same.

## 6. Design constraints & decisions

- The listener pose replaces the camera pose in `listenerViewOf`, `placeListener` and the free
  voices' 3D test; a layer scene still maps its sources through its own camera.
- Zones write the effect's values through `AudioMixer::setTarget` (an override, as a script's
  `setParameter`), moving over the frame; they clear what they set. A zone owns those parameters
  while the listener is inside it: a snapshot of the same parameters is not heard there.
- Occlusion queries `Physics::raycast` / `Physics2D::raycast` (module-guarded) from the main thread in
  the audio update. Its cutoff reaches the voices through the source's effect chain values
  (`SourceEffects`), its gain through the voice volume.

## 7. Acceptance criteria

- **AC1** `AudioListenerTest`-style unit test (editor suite, `SoundEventRuntimeTest` /
  `AudioSpatialTest`): with a listener component the SoLoud listener is at its GameObject, not the camera;
  without it, at the camera.
- **AC2** A zone at distance between min and max sets the group's Reverb wet to wet x weight; leaving
  clears it (unit test on the null driver).
- **AC3** An occluding box between listener and source brings the amount to 1, the voice volume to
  `occlusionVolume` and the Low Pass cutoff to `occlusionCutoff` (unit test with a 3D physics world).
- **AC4** MCP: `add_component audiolistener` / `audioreverbzone`, `set_properties` occlusion, and
  `get_play_state` reports listener, zone and occlusion during Play.

## 8. Dependencies & conflicts

`AudioSystem.cpp` (S37, S97, S40 hotspots), `Catalog.h` and `Registry.cpp` (append-only component
lists), the reflection fixtures (catalog snapshot, AllComponents scenes).

## 9. Risks & defaults

- Two zones overlapping: the strongest wins, no blend (Unity blends; a default kept simple).
- Occlusion on a 2D game uses the 2D world with the x and y of the positions.
- The Reverb effect is Freeverb on one bus: its cost is the group's, already paid when it exists.

## Deviations

- R4 holds while the source sounds (a voice, or a play or one-shot starting that frame). A silent or
  disabled source casts no ray and its amount opens; the first frame of its next sound casts one and
  starts at its answer instead of fading in from open (owner request 2026-12-09: a source that does
  not play costs nothing per frame).
- **Scene view gizmos for Audio Reverb Zones are in, from `ambience-zones.md`** (R20, D9), reversing §2's out-of-scope
  line: the Ambience Zone gizmo code draws a selected Reverb Zone's `minDistance` and `maxDistance` spheres with handles
  that set them, one undo step a drag, at the cost of a table row.
