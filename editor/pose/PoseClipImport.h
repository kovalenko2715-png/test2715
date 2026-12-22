// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Key poses from an animation clip (#115): the MCP ops add_pose {from_clip, time} and
// import_clip, and the Pose Animation window's Add Pose from Clip / Import Poses from Clip.
//
// A clip is read as humanoid samples (animation/AnimatorRetarget's RetargetBinding: a humanoid
// clip's tracks, or a generic clip through its source model's rig), so a slot's value is its joint
// rotation E and the pose's angles are pose::jointAngles of it exactly. Each hand's twist moves
// into its lower arm (pose::distributeHandTwist): rigs like Mixamo's keep the forearm roll in the
// hand bone, beyond the hand's twist limit. The hips' horizontal offset is the clip's, minus its
// travel over the imported range (pose animations play in place); airborne frames (the clip's
// hips higher than grounding puts them on the preview rig) become lifted poses.
//
// Main thread only (the clip pool's editor use).

#pragma once

#include "animation/AnimatorRetarget.h"
#include "pose/PoseRig.h"
#include "pose/PoseTypes.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine{
    class AnimationClip;
}

namespace jasperengine::editor{
    class Project;
}

namespace jasperengine::editor::poseclip{

    // a frame counts as airborne when the clip's hips are this far (humanScale units) above where
    // grounding puts them (PoseMetrics' contact height)
    constexpr float AIRBORNE_HEIGHT = 0.02f;

    // A clip opened for reading poses
    struct ClipPoses{
        std::string reference;                      // as given
        std::shared_ptr<const AnimationClip> clip;
        anim::RetargetBinding reader;
        float length = 0.0f;
        float frameRate = 30.0f;
        bool loop = false;                          // the clip's wrap is Loop (or Ping-Pong)
    };

    // The clip pool's form of a project-relative clip reference ("assets/anim/walk.anim",
    // "assets/models/hero.fbx#Walk"): asset-relative, '/' separated
    std::string poolReference(Project* project, const std::string& projectRelative);
    // What the user typed (the Pose window's clip field): project-relative when its file is there
    // under the project folder (then poolReference), else already the pool's asset-relative form.
    // Never tries a reference that does not exist (a missed model load logs an error).
    std::string poolReferenceOfTyped(Project* project, const std::string& typed);

    // Opens a clip by its pool reference (poolReference); false with `error` when it does not load,
    // has no humanoid motion (a generic clip whose model is no humanoid) or is empty
    bool open(const std::string& reference, ClipPoses& out, std::string* error);
    // the same for a loaded clip (`reference` names its source model for a generic clip)
    bool open(const std::shared_ptr<const AnimationClip>& clip, const std::string& reference, ClipPoses& out, std::string* error);

    // The body pose at `time` (clamped to the clip): the angles of every slot the clip has (the
    // others 0), hand twists moved into the lower arms, the hips' horizontal offset (no travel
    // removed). `hipsHeight` (optional) gets the clip's hips height above the neutral hips in
    // humanScale units (0 without a hips track).
    pose::BodyPose bodyAt(const ClipPoses& clip, float time, float* hipsHeight = nullptr);

    // grounded and lift of `body` with the clip's hips height on `rig` (airborne above
    // AIRBORNE_HEIGHT); without a rig every pose is grounded
    void groundedOnRig(const pose::PoseRig* rig, const pose::BodyPose& body, float hipsHeight, bool& grounded, float& lift);

    // The pose at `time` as a key: bodyAt, grounded on `rig`, named "<clip name> <time>s"
    pose::PoseKey poseAt(const ClipPoses& clip, float time, const pose::PoseRig* rig);

    struct ImportOptions{
        int poses = 0;              // evenly spaced: this many keys (0: every `step` seconds)
        float step = 0.0f;          // seconds between keys (0 and poses 0: 8 keys)
        bool extremes = false;      // keys where the motion turns or pauses (the slowest moments), at least `step` apart
        float start = 0.0f;         // the clip range to import, seconds
        float end = -1.0f;          // < 0: the clip's end
    };

    // The key times of an import, ascending: evenly spaced over [start, end] (a looping clip
    // imported whole: over [start, end) with the loop closing back to the first), or the extremes
    // (the local minima of the summed joint speed, at least `step` apart, the deepest first up to
    // `poses`, plus the range's ends). False with `error` for an empty range or bad counts.
    bool keyTimes(const ClipPoses& clip, const ImportOptions& options, std::vector<float>& times, bool& loop, std::string* error);

    // The imported poses for `times` (keyTimes): each pose's hold and own transition time it to
    // reach the next key at its clip time with an Auto (smooth) transition; `uniform` (out) is set
    // when every gap is the same, the animation's transition then fits them all (the poses keep
    // no own transition). The horizontal travel over the range is taken out linearly.
    std::vector<pose::PoseKey> importPoses(const ClipPoses& clip, const std::vector<float>& times, bool loop, const ImportOptions& options,
                                           const pose::PoseRig* rig, pose::Transition& uniformTransition, bool& uniform);

    // An import into `data`: replace (the poses, `loop` and an Auto animation transition fitting
    // even spacing) or append (after the poses, each with its own transition: the feel stays).
    // False with `error` (keyTimes' errors, more than `maxPoses` poses). `times` gets the key times.
    bool importInto(pose::PoseAnimationData& data, const ClipPoses& clip, const ImportOptions& options, bool append,
                    const pose::PoseRig* rig, size_t maxPoses, std::vector<float>& times, bool& loop, std::string* error);

}
