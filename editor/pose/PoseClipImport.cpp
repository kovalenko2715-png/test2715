// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PoseClipImport.h"

#include "Project.h"
#include "animation/AnimationClip.h"
#include "animation/ModelSubClips.h"
#include "pool/AnimationClipPool.h"
#include "pose/PoseDofs.h"
#include "pose/PoseMath.h"
#include "pose/PoseRanges.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace jasperengine;

namespace {

    bool poseClipFail(std::string* error, const std::string& message){
        if (error) *error = message;
        return false;
    }

    // "walk" for "assets/anim/walk.anim", "Walk" for "assets/models/hero.fbx#Walk"
    std::string clipDisplayName(const std::string& reference){
        anim::SubClipReference sub;
        if (anim::parseSubClipReference(reference, sub)) return sub.clip;
        return editor::FileUtils::pathToUtf8(editor::FileUtils::pathFromUtf8(reference).stem());
    }

    anim::HumanoidSample clipSampleAt(const editor::poseclip::ClipPoses& clip, float time){
        anim::HumanoidSample sample;
        clip.reader.sample(*clip.clip, std::min(std::max(time, 0.0f), clip.length), nullptr, false, sample);
        return sample;
    }

    // how far the body moves between two samples: the summed joint rotation (degrees) and the
    // hips' travel (humanScale units, weighted like auto timing's motion)
    double clipSampleDistance(const anim::HumanoidSample& a, const anim::HumanoidSample& b){
        double degrees = 0.0;
        for (int s = 0; s < pose::HUMAN_BONE_COUNT; s++){
            if (!a.hasE[(size_t)s] || !b.hasE[(size_t)s]) continue;
            degrees += pose::radToDeg(pose::angleBetween(pose::Quatd(a.E[(size_t)s]).normalized(), pose::Quatd(b.E[(size_t)s]).normalized()));
        }
        if (a.hasHips && b.hasHips){
            degrees += 100.0 * (pose::Vec3d(b.hips) - pose::Vec3d(a.hips)).length();
        }
        return degrees;
    }

}

std::string editor::poseclip::poolReference(Project* project, const std::string& projectRelative){
    anim::SubClipReference sub;
    if (anim::parseSubClipReference(projectRelative, sub)){
        return FileUtils::pathToGenericUtf8(project->normalizeToAssetsRelative(project->getProjectPath() / FileUtils::pathFromUtf8(sub.model))) +
               "#" + sub.clip;
    }
    return FileUtils::pathToGenericUtf8(project->normalizeToAssetsRelative(project->getProjectPath() / FileUtils::pathFromUtf8(projectRelative)));
}

std::string editor::poseclip::poolReferenceOfTyped(Project* project, const std::string& typed){
    anim::SubClipReference sub;
    const std::string file = anim::parseSubClipReference(typed, sub) ? sub.model : typed;
    std::error_code ec;
    if (!file.empty() && std::filesystem::is_regular_file(project->getProjectPath() / FileUtils::pathFromUtf8(file), ec)){
        return poolReference(project, typed);
    }
    return typed;
}

bool editor::poseclip::open(const std::string& reference, ClipPoses& out, std::string* error){
    std::string loadError;
    std::shared_ptr<const AnimationClip> clip = AnimationClipPool::getOrLoad(reference, &loadError);
    if (!clip){
        return poseClipFail(error, "the clip '" + reference + "' does not load" + (loadError.empty() ? std::string() : ": " + loadError));
    }
    return open(clip, reference, out, error);
}

bool editor::poseclip::open(const std::shared_ptr<const AnimationClip>& clip, const std::string& reference, ClipPoses& out,
                            std::string* error){
    out = ClipPoses();
    out.reference = reference;
    out.clip = clip;
    if (!clip) return poseClipFail(error, "no clip");
    if (clip->isHumanoid()){
        out.reader.bind(*clip, nullptr);
    }else{
        std::string sourceError;
        std::shared_ptr<const anim::RetargetSource> source = anim::clipRetargetSource(*clip, reference, &sourceError);
        if (!source){
            return poseClipFail(error, "the clip '" + reference + "' is not humanoid and its model is no usable humanoid" +
                                       (sourceError.empty() ? std::string() : " (" + sourceError + ")") +
                                       ": map its model's bones (set_humanoid) or convert the clip to a humanoid clip");
        }
        out.reader.bind(*clip, source);
    }
    if (!out.reader.active || !out.reader.slots.any()){
        return poseClipFail(error, "the clip '" + reference + "' moves no humanoid body part");
    }
    out.length = std::max(clip->getLength(), 0.0f);
    out.frameRate = clip->getFrameRate() > 0.0f ? clip->getFrameRate() : 30.0f;
    out.loop = clip->getWrap() == ClipWrapMode::Loop || clip->getWrap() == ClipWrapMode::PingPong;
    return true;
}

pose::BodyPose editor::poseclip::bodyAt(const ClipPoses& clip, float time, float* hipsHeight){
    pose::BodyPose body;
    if (hipsHeight) *hipsHeight = 0.0f;
    if (!clip.clip) return body;
    const anim::HumanoidSample sample = clipSampleAt(clip, time);
    for (int s = 0; s < pose::HUMAN_BONE_COUNT; s++){
        if (!sample.hasE[(size_t)s]) continue;
        pose::jointAngles(pose::boneAt(s), pose::Quatd(sample.E[(size_t)s]).normalized(), &body.angles[(size_t)(s * pose::DOFS_PER_BONE)]);
    }
    if (sample.hasHips){
        body.offset = Vector3(sample.hips.x, 0.0f, sample.hips.z);
        if (hipsHeight) *hipsHeight = sample.hips.y;
    }
    pose::distributeHandTwist(body);
    return body;
}

void editor::poseclip::groundedOnRig(const pose::PoseRig* rig, const pose::BodyPose& body, float hipsHeight, bool& grounded, float& lift){
    grounded = true;
    lift = 0.0f;
    if (!rig || !rig->valid()) return;
    // where grounding puts the hips (above the neutral hips, humanScale units)
    const pose::HumanPose realised = rig->fromBodyPose(body, nullptr, true, 0.0f);
    const Vector3 up = rig->characterUp();
    const float groundedHeight = (rig->hipsWorldPosition(realised) - rig->neutralHipsWorldPosition()).dotProduct(up) / rig->humanScale();
    const float above = hipsHeight - groundedHeight;
    if (above > AIRBORNE_HEIGHT){
        grounded = false;
        lift = std::min(above, pose::ranges::LIFT_MAX);
    }
}

pose::PoseKey editor::poseclip::poseAt(const ClipPoses& clip, float time, const pose::PoseRig* rig){
    pose::PoseKey key;
    float hipsHeight = 0.0f;
    key.body = bodyAt(clip, time, &hipsHeight);
    groundedOnRig(rig, key.body, hipsHeight, key.grounded, key.lift);
    char name[48];
    std::snprintf(name, sizeof(name), " %.2fs", static_cast<double>(std::min(std::max(time, 0.0f), clip.length)));
    key.name = clipDisplayName(clip.reference) + name;
    return key;
}

bool editor::poseclip::keyTimes(const ClipPoses& clip, const ImportOptions& options, std::vector<float>& times, bool& loop, std::string* error){
    times.clear();
    loop = false;
    if (!clip.clip) return poseClipFail(error, "no clip");
    const float end = options.end < 0.0f ? clip.length : std::min(options.end, clip.length);
    const float start = std::min(std::max(options.start, 0.0f), end);
    const float range = end - start;
    if (!(range > 1e-4f)){
        return poseClipFail(error, "the clip range is empty (start " + std::to_string(start) + " s, end " + std::to_string(end) +
                                   " s; the clip is " + std::to_string(clip.length) + " s long)");
    }
    if (options.poses == 1 || options.poses < 0){
        return poseClipFail(error, "poses must be 2 or more");
    }
    if (options.step < 0.0f){
        return poseClipFail(error, "step must be positive (seconds between poses)");
    }
    // a looping clip imported whole loops: the last pose moves back to the first
    loop = clip.loop && start <= 1e-4f && end >= clip.length - 1e-4f;

    if (!options.extremes){
        int count = options.poses;
        if (count == 0){
            const float step = options.step > 0.0f ? options.step : range / 8.0f;
            count = static_cast<int>(std::lround(range / step)) + (loop ? 0 : 1);
        }
        count = std::max(count, 2);
        for (int i = 0; i < count; i++){
            times.push_back(start + range * static_cast<float>(i) / static_cast<float>(loop ? count : count - 1));
        }
        return true;
    }

    // the extremes: the frames where the body moves slowest (it turns or pauses there)
    const double fps = std::max(30.0, static_cast<double>(clip.frameRate));
    const int frames = std::max(2, static_cast<int>(std::ceil(range * fps)));
    std::vector<anim::HumanoidSample> samples((size_t)frames + 1);
    for (int f = 0; f <= frames; f++){
        samples[(size_t)f] = clipSampleAt(clip, start + range * static_cast<float>(f) / static_cast<float>(frames));
    }
    std::vector<double> speed((size_t)frames + 1, 0.0);
    for (int f = 1; f < frames; f++){
        speed[(size_t)f] = 0.5 * (clipSampleDistance(samples[(size_t)f - 1], samples[(size_t)f]) + clipSampleDistance(samples[(size_t)f], samples[(size_t)f + 1]));
    }
    std::vector<int> minima;
    for (int f = 1; f < frames; f++){
        if (speed[(size_t)f] <= speed[(size_t)f - 1] && speed[(size_t)f] < speed[(size_t)f + 1]) minima.push_back(f);
    }
    std::sort(minima.begin(), minima.end(), [&](int a, int b){ return speed[(size_t)a] < speed[(size_t)b] || (speed[(size_t)a] == speed[(size_t)b] && a < b); });
    const float gap = options.step > 0.0f ? options.step : 0.1f;
    auto frameTime = [&](int f){ return start + range * static_cast<float>(f) / static_cast<float>(frames); };
    times.push_back(start);
    if (!loop) times.push_back(end);
    const size_t cap = options.poses > 0 ? static_cast<size_t>(options.poses) : static_cast<size_t>(-1);
    for (int f : minima){
        if (times.size() >= cap) break;
        const float t = frameTime(f);
        bool apart = loop ? end - t >= gap - 1e-4f : true;
        for (float other : times) apart = apart && std::fabs(other - t) >= gap - 1e-4f;
        if (apart) times.push_back(t);
    }
    std::sort(times.begin(), times.end());
    if (times.size() < 2){
        // a loop without a turn in it: its start and its middle
        times.push_back(start + range * 0.5f);
    }
    return true;
}

std::vector<pose::PoseKey> editor::poseclip::importPoses(const ClipPoses& clip, const std::vector<float>& times, bool loop, const ImportOptions& options,
                                                         const pose::PoseRig* rig, pose::Transition& uniformTransition, bool& uniform){
    std::vector<pose::PoseKey> keys;
    uniform = true;
    if (times.empty() || !clip.clip) return keys;
    const float end = options.end < 0.0f ? clip.length : std::min(options.end, clip.length);
    // the travel over the range: the hips' horizontal offset at its ends (a loop's last pose
    // moves on to the clip's end, the first pose's instant of the next cycle)
    const float t0 = times.front();
    const float t1 = loop ? end : times.back();
    const Vector3 o0 = bodyAt(clip, t0).offset;
    const Vector3 o1 = bodyAt(clip, t1).offset;
    std::vector<float> gaps;
    for (size_t i = 0; i < times.size(); i++){
        pose::PoseKey key = poseAt(clip, times[i], rig);
        const float u = t1 > t0 ? (times[i] - t0) / (t1 - t0) : 0.0f;
        key.body.offset.x -= o0.x + (o1.x - o0.x) * u;
        key.body.offset.z -= o0.z + (o1.z - o0.z) * u;
        keys.push_back(std::move(key));
        if (i + 1 < times.size()) gaps.push_back(times[i + 1] - times[i]);
        else if (loop) gaps.push_back(end - times[i] + (times.front() - std::max(options.start, 0.0f)));
    }
    for (float g : gaps) uniform = uniform && std::fabs(g - gaps.front()) <= 1e-4f;
    for (size_t i = 0; i < keys.size(); i++){
        pose::PoseKey& key = keys[i];
        if (i >= gaps.size()){
            key.hold = 0.0f;   // a one-shot's last pose
            continue;
        }
        pose::Transition transition;
        transition.curve = pose::TransitionCurve::Auto;
        transition.duration = std::min(std::max(gaps[i], pose::ranges::DURATION_MIN), pose::ranges::DURATION_MAX);
        transition.overshoot = 0.0f;
        transition.anticipation = 0.0f;
        // a gap longer than a transition can be: the rest is held
        key.hold = std::min(std::max(gaps[i] - transition.duration, 0.0f), pose::ranges::HOLD_MAX);
        if (uniform){
            uniformTransition = transition;
        }else{
            key.customTransition = true;
            key.transition = transition;
        }
    }
    return keys;
}

bool editor::poseclip::importInto(pose::PoseAnimationData& data, const ClipPoses& clip, const ImportOptions& options, bool append,
                                  const pose::PoseRig* rig, size_t maxPoses, std::vector<float>& times, bool& loop, std::string* error){
    if (!keyTimes(clip, options, times, loop, error)) return false;
    const size_t first = append ? data.poses.size() : 0;
    if (first + times.size() > maxPoses){
        return poseClipFail(error, std::to_string(times.size()) + " poses would make more than " + std::to_string(maxPoses) +
                                   " (fewer poses, a larger step or a shorter range)");
    }
    if (append) loop = false;
    pose::Transition uniformTransition;
    bool uniform = false;
    std::vector<pose::PoseKey> keys = importPoses(clip, times, loop, options, rig, uniformTransition, uniform);
    if (append){
        // the animation's feel stays: the appended poses carry their own timing
        for (pose::PoseKey& key : keys){
            if (uniform && &key != &keys.back()){
                key.customTransition = true;
                key.transition = uniformTransition;
            }
        }
        data.poses.insert(data.poses.end(), keys.begin(), keys.end());
        return true;
    }
    data.poses = std::move(keys);
    data.settings.loop = loop;
    if (uniform){
        data.settings.transition = uniformTransition;
    }else{
        data.settings.transition.curve = pose::TransitionCurve::Auto;
    }
    return true;
}
