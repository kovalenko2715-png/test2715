# Pose animation: hand shapes

Issue #117. Status: implemented.

## 1. Goal

A key pose of a `.poseanim` can shape each hand: fingers curled into a fist, relaxed, spread open or
pointing. Today fingers keep the model's rest pose (straight on Mixamo rigs) in every pose, the Pose
Animation window always shows straight fingers, and a fist needs a script or a fingers-only clip on
an avatar-mask layer under the Pose Animator.

## 2. Scope

In scope: per pose and per hand, a curl for each finger and a spread, rig-independent; sampled with
the pose's timing; shown everywhere a pose is shown (Scene view posing and preview, thumbnails,
`render_pose_animation`, bakes) and played by the Pose Animator; edited in the window (presets and
sliders, undo), through MCP (`add_pose` / `update_pose` `hands`) and in the file.

Out of scope (follow-ups): extra-bone and tail springs (a Lua jiggle script stays the way); eyes and
the jaw; reading hand shapes from a clip's finger tracks (`add_pose {from_clip}` keeps the fingers at
rest); hand shapes in the built-in templates.

## 3. Current state

- `engine/core/pose/PoseTypes.h`: `BodyPose` is 22 slots x 3 joint angles plus the hips offset;
  `HumanPose` 22 local rotations plus the hips position. No finger data.
- `engine/core/pose/HumanExtraBones.h`: the 30 finger joints are mapped per model (Avatar, sidecar
  `extra_bones`) for humanoid clips; the pose tool does not use them.
- `engine/core/pose/PoseRig.cpp` FK keeps every non-slot bone at its rest local rotation.
- `engine/core/subsystem/PoseAnimatorSystem.cpp` writes the 22 slot bones only, so a clip under the
  Pose Animator can drive the fingers (the workaround of the issue).

## 4. Reference

None (no OpenEngine counterpart). Unity's Humanoid has per-finger "Spread" and "Stretched" muscles;
the hand shape here is the same idea at the pose level: a curl per finger and one spread per hand.

## 5. Requirements

Functional
- R1. A hand shape is six values per hand: `thumb`, `index`, `middle`, `ring`, `little` (curl, 0 =
  the rest pose, 1 = fully curled) and `spread` (0 = rest, 1 = fingers fanned apart). All 0 is the
  rest pose: an existing animation looks exactly as before.
- R2. The curl and spread axes come from each rig's own hand: the palm's normal from the hand and the
  index and little (else ring, else middle) finger bases, the curl axis of a joint perpendicular to
  its finger and the normal, so a curl bends toward the palm on every rig (Mixamo, Blender, VRM, any
  rest pose). A joint curls by at most 80 / 95 / 65 degrees (proximal / intermediate / distal; thumb
  35 / 45 / 60); spread turns the proximal joints in the palm's plane (index 12 degrees toward the
  thumb, ring 8 and little 16 away, thumb 15 out).
- R3. Hand values interpolate with the hand's own timing (its transition, overlap, choppiness), and
  with the Auto curve smoothly through the poses like the joint angles. Mirroring swaps the hands.
- R4. A Pose Animator whose animation has no hand shape anywhere never writes the finger bones (a
  clip under it keeps driving them); one with a hand shape writes every mapped finger joint, blended
  by its weight, and gives the fingers back when it stops, like the slot bones.

Editor UX
- R5. Pose tab: a Hands section with a preset per hand (Rest, Relaxed, Open, Fist, Point) and the six
  sliders, multi-edit over the selected poses, one undo step per change.

Agent UX
- R6. `add_pose` / `update_pose` take `hands: {left, right}`: a preset name or a partial object of
  the six values; values clamp to 0..1 (echoed in `clamped`). `get_pose_animation` lists `hands` of a
  pose that has one. `mirror_pose` and `blend_to` include them.

Data & compatibility
- R7. The `.poseanim` pose gets an optional `"hands"` object, written only for a hand with a non-zero
  value; no version bump. An older engine warns about the unknown key and shows rest fingers.

## 6. Design constraints and decisions

- `BodyPose::hands` and `HumanPose::hands` (12 floats, left then right, R1's order): carried through
  realisation, sampling, frames and the runtime's frame interpolation as plain numbers; the rig turns
  them into finger rotations only in FK (`PoseRig::localRotationPrecise`) and when writing bones.
- `PoseRig::setFingers(extraMap)` (after `build`, before the rig is shared) computes per finger joint
  its skeleton bone, rest rotation and the two axes in the bone's local frame; a hand without the
  needed fingers gets no shape (its fingers stay at rest).
- Presets (left and right alike): Relaxed {0.25, 0.3, 0.35, 0.4, 0.45, 0.1}, Open {0, 0, 0, 0, 0,
  0.6}, Fist {0.8, 1, 1, 1, 1, 0}, Point {0.8, 0, 1, 1, 1, 0}.

## 7. Acceptance criteria

- AC1. `PoseRig.HandShapeCurlsTowardThePalm` (engine unit test): on the T-pose test rig a curl moves
  every finger tip toward the palm's side, spread fans index and middle apart, all 0 leaves every
  bone at rest, mirror swaps the hands.
- AC2. `PoseSampler.HandShapesFollowTheHandsTiming` and `PoseIO` round trip: hands interpolate, the
  file writes them only when set, an old file reads with zeros.
- AC3. `PoseRuntime` test: an animation without hand shapes leaves the finger bones untouched; with
  one, the runtime writes them.
- AC4. MCP `test_pose_animation.py::test_hand_shapes`: a preset and a partial object, clamping, read
  back, mirror.

## 8. Dependencies and conflicts

Touches the pose core (PoseTypes, PoseRig, PoseSampler, PoseAnimationIO, PoseRanges), the runtime
(PoseAnimatorRuntime, PoseAnimatorSystem), the editor's rig provider, session, window and the MCP
pose tools: the same files as #114/#115/#116 in this change.

## 9. Risks and defaults

- A rig with odd finger bones (no index finger, fingers not under the hand): its hands get no shape
  (the fingers stay at rest), like a rig without fingers.
- Finger skinning on low-poly characters may look blocky at full curl: the presets stay below 1 on
  the thumb.

## Deviations

- **Out of scope, tail springs.** Extra-bone and tail springs are no longer a job for a Lua jiggle script: the
  Spring Bones component of `skeleton-sharing-spring-bones-variations.md` covers them (on any rig, after the Pose
  Animator). Hand shapes themselves are unchanged.
