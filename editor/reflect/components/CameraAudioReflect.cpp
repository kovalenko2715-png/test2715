// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Cameras and audio sources (docs/specs/S08-reflection.md P1). Field order is the YAML key order.

#include "reflect/Components.h"

#include "audio/SoundEvent.h"
#include "pool/SoundPool.h"
#include "component/AudioListenerComponent.h"
#include "component/AudioReverbZoneComponent.h"
#include "component/AmbienceZoneComponent.h"
#include "component/AudioSnapshotComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/CameraComponent.h"

#include <cmath>

namespace jasperengine::editor::reflect {

namespace {

    // upstream's audio-mixer load types (SoundPool::loadTypeName's tokens)
    constexpr EnumItem kAudioLoadTypeItems[] = {
        {static_cast<int>(AudioLoadType::Auto), "auto", "Auto", "AudioLoadType::Auto"},
        {static_cast<int>(AudioLoadType::DecompressOnLoad), "decompress_on_load", "Decompress On Load", "AudioLoadType::DecompressOnLoad"},
        {static_cast<int>(AudioLoadType::CompressedInMemory), "compressed_in_memory", "Compressed In Memory", "AudioLoadType::CompressedInMemory"},
        {static_cast<int>(AudioLoadType::Streaming), "streaming", "Streaming", "AudioLoadType::Streaming"},
    };
    const EnumDesc kAudioLoadType{"AudioLoadType", kAudioLoadTypeItems, static_cast<int>(AudioLoadType::Auto)};

    // ---------------------------------------------------------------- Camera

    bool cameraUsesTarget(const void* camera) { return static_cast<const CameraComponent*>(camera)->useTarget; }
    bool cameraPerspective(const void* camera) { return static_cast<const CameraComponent*>(camera)->type == CameraType::CAMERA_PERSPECTIVE; }
    bool cameraOrthographic(const void* camera) {
        const CameraType type = static_cast<const CameraComponent*>(camera)->type;
        return type == CameraType::CAMERA_ORTHO || type == CameraType::CAMERA_UI;
    }
    bool cameraRendersToTexture(const void* camera) { return static_cast<const CameraComponent*>(camera)->renderToTexture; }
    bool cameraUpdatesOnInterval(const void* camera) {
        const CameraComponent* component = static_cast<const CameraComponent*>(camera);
        return component->renderToTexture && component->updateMode == CameraUpdateMode::INTERVAL;
    }
    bool cameraOrderIndependent(const void* camera) {
        return static_cast<const CameraComponent*>(camera)->transparencyMode == TransparencyMode::ORDER_INDEPENDENT;
    }
    // its clips and aspect are the canvas's, set when it becomes the scene's camera and each
    // time the canvas changes (RenderSystem::updateCameraSizeForCanvas): in the editor, the size
    // of the view that drew last
    // S94 F28: an Orthographic Size centres them on every canvas and render target
    bool cameraOrthographicSized(const void* camera) {
        const CameraComponent* component = static_cast<const CameraComponent*>(camera);
        return component->type == CameraType::CAMERA_ORTHO && component->orthographicSize > 0.0f;
    }
    bool cameraSizedByCanvas(const void* camera) {
        const CameraComponent* component = static_cast<const CameraComponent*>(camera);
        return (component->autoResize && !component->renderToTexture) || cameraOrthographicSized(camera);
    }
    bool cameraOrthoOnly(const void* camera) { return static_cast<const CameraComponent*>(camera)->type == CameraType::CAMERA_ORTHO; }

    constexpr uint64_t kCamera = UpdateFlags_Camera;

    constexpr FieldDesc kCameraFields[] = {
        JE_FIELD(CameraComponent, enabled),
        JE_FIELD(CameraComponent, type, .enumDesc = &enums::kCameraType, .updateFlags = kCamera),
        // read by RenderSystem when the camera draws
        JE_FIELD(CameraComponent, cullingMask, .ops = &ops::LayerMask, .uiOrder = 1),
        // written only when finite; the base made finite when absent (Stream::encodeFiniteVector3)
        JE_FIELD(CameraComponent, target, .ops = &ops::FiniteVector3Always, .flags = OmitIfNonFinite, .updateFlags = kCamera,
                 .visibleIf = &cameraUsesTarget, .uiOrder = 3),
        JE_FIELD(CameraComponent, up, .ops = &ops::FiniteVector3Always, .flags = OmitIfNonFinite, .updateFlags = kCamera, .drawer = "direction",
                 .uiOrder = 4),
        JE_FIELD_NAMED(CameraComponent, leftClip, "left", .yamlKey = "leftClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .visibleIf = &cameraOrthographic, .uiOrder = 7, .derivedIf = &cameraSizedByCanvas),
        JE_FIELD_NAMED(CameraComponent, rightClip, "right", .yamlKey = "rightClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .visibleIf = &cameraOrthographic, .uiOrder = 8, .derivedIf = &cameraSizedByCanvas),
        JE_FIELD_NAMED(CameraComponent, bottomClip, "bottom", .yamlKey = "bottomClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .visibleIf = &cameraOrthographic, .uiOrder = 9, .derivedIf = &cameraSizedByCanvas),
        JE_FIELD_NAMED(CameraComponent, topClip, "top", .yamlKey = "topClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .visibleIf = &cameraOrthographic, .uiOrder = 10, .derivedIf = &cameraSizedByCanvas),
        JE_FIELD(CameraComponent, yfov, .ops = &ops::PositiveFiniteFloatAlways, .updateFlags = kCamera, .unit = Unit::Radians,
                 .step = 0.01f, .format = "%.3f", .label = "Y FOV", .visibleIf = &cameraPerspective, .uiOrder = 5),
        JE_FIELD(CameraComponent, aspect, .ops = &ops::PositiveFiniteFloatAlways, .updateFlags = kCamera, .visibleIf = &cameraPerspective,
                 .uiOrder = 6, .derivedIf = &cameraSizedByCanvas),
        JE_FIELD_NAMED(CameraComponent, nearClip, "near", .yamlKey = "nearClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .unit = Unit::Meters, .uiOrder = 11),
        JE_FIELD_NAMED(CameraComponent, farClip, "far", .yamlKey = "farClip", .ops = &ops::FiniteFloatAlways, .flags = OmitIfNonFinite,
                       .updateFlags = kCamera, .unit = Unit::Meters, .uiOrder = 12),
        JE_FIELD(CameraComponent, renderToTexture, .flags = Hidden, .updateFlags = kCamera),
        JE_FIELD(CameraComponent, transparentSort, .flags = Hidden),
        JE_FIELD(CameraComponent, depthTest, .uiOrder = 13),
        JE_FIELD(CameraComponent, useTarget, .updateFlags = kCamera, .uiOrder = 2),
        JE_FIELD(CameraComponent, autoResize, .updateFlags = kCamera, .uiOrder = 14),
        // S94 F28: Unity's Size, written only when set (0: off)
        JE_FIELD(CameraComponent, orthographicSize, .ops = &ops::NonNegativeFiniteFloat, .flags = OmitIfDefault,
                 .updateFlags = kCamera, .unit = Unit::Meters, .min = 0.0f, .label = "Size",
                 .tooltip = "Half the view's height in world units; the width follows the aspect. 0: off, the clips stay as set.",
                 .visibleIf = &cameraOrthoOnly, .uiOrder = 7),
        // applied by RenderSystem::update (no update flag needed)
        JE_FIELD(CameraComponent, framebufferWidth, .step = 1.0f, .label = "Width", .group = "Render Target", .visibleIf = &cameraRendersToTexture,
                 .uiOrder = 15),
        JE_FIELD(CameraComponent, framebufferHeight, .step = 1.0f, .label = "Height", .group = "Render Target",
                 .visibleIf = &cameraRendersToTexture, .uiOrder = 16),
        // render-target framebuffers have no mipmaps
        JE_FIELD(CameraComponent, framebufferFilter, .enumDesc = &enums::kTextureFilter, .label = "Filter", .group = "Render Target",
                 .visibleIf = &cameraRendersToTexture, .uiOrder = 17,
                 .enumMask = enums::bit((int)TextureFilter::NEAREST) | enums::bit((int)TextureFilter::LINEAR)),
        // scene-rendering-controls R15: read by RenderSystem::drawCameras each frame, written only
        // away from their defaults (a scene saved before them: Every Frame, with shadows)
        JE_FIELD(CameraComponent, updateMode, .enumDesc = &enums::kCameraUpdateMode, .flags = OmitIfDefault, .label = "Update Mode",
                 .tooltip = "Every Frame renders each frame. When Visible renders when something drawn last frame showed its "
                            "texture, or one showing it comes into view. Interval renders every Interval seconds of real time. "
                            "Via Scripting renders only after camera:render(). A skipped frame keeps the last image.",
                 .group = "Render Target", .visibleIf = &cameraRendersToTexture, .uiOrder = 20),
        JE_FIELD(CameraComponent, updateInterval, .flags = OmitIfDefault, .unit = Unit::Seconds, .min = 0.001f, .label = "Interval",
                 .tooltip = "Seconds between renders, unscaled: it keeps going at edit time and at time scale 0.", .group = "Render Target",
                 .visibleIf = &cameraUpdatesOnInterval, .uiOrder = 21),
        JE_FIELD(CameraComponent, renderShadows, .flags = OmitIfDefault, .label = "Render Shadows",
                 .tooltip = "Off: its image shows no shadows and it makes no shadow map of its own.", .group = "Render Target",
                 .visibleIf = &cameraRendersToTexture, .uiOrder = 22),
        // S57 R4: read by RenderSystem each frame (it reloads the variants itself), written only
        // away from their defaults
        JE_FIELD(CameraComponent, transparencyMode, .enumDesc = &enums::kTransparencyMode, .flags = OmitIfDefault,
                 .tooltip = "Sorted draws blended renderers back to front. Order Independent draws alpha-blended materials through "
                            "weighted blended OIT: one extra pass into RGBA16F+R16F targets and a fullscreen resolve; Sorted on "
                            "devices without half-float targets.",
                 .uiOrder = 18),
        JE_FIELD(CameraComponent, oitWeightScale, .flags = OmitIfDefault, .min = 0.0001f, .label = "OIT Weight Scale",
                 .tooltip = "Multiplies the view depths the OIT weight takes: lower it for large scenes, so far layers keep their weight.",
                 .visibleIf = &cameraOrderIndependent, .uiOrder = 19),
    };

    // ---------------------------------------------------------------- Audio Source

    constexpr uint64_t kAudio = UpdateFlags_AudioSource;

    // what was loaded came from the old path
    void audioFileMoved(void* owner) {
        AudioSourceComponent& audio = *static_cast<AudioSourceComponent*>(owner);
        audio.loaded = false;
        audio.loadFailed = false;
    }

    // AudioPlayOn flags: a list of names in scenes and MCP ([ui_click, collision_3d]), the flags
    // in cooked scenes and exported code
    YAML::Node playOnToYaml(const FieldDesc&, const void* value, const EncodeContext&) {
        const uint32_t flags = *static_cast<const uint32_t*>(value);
        YAML::Node node(YAML::NodeType::Sequence);
        node.SetStyle(YAML::EmitterStyle::Flow);
        for (uint32_t flag = 1; flag <= AudioPlayOn_Sensor3D; flag <<= 1) {
            if (flags & flag) node.push_back(audioPlayOnName(flag));
        }
        return node;
    }

    bool playOnFromYaml(const FieldDesc&, const YAML::Node& node, void* value, const DecodeContext&, std::string& reason) {
        if (!node.IsSequence()) {
            reason = "expected a list of names (ui_click, collision_3d...)";
            return false;
        }
        uint32_t flags = 0;
        for (const YAML::Node& item : node) {
            const uint32_t flag = item.IsScalar() ? audioPlayOnFromName(item.Scalar()) : 0;
            if (flag == 0) {
                reason = "unknown trigger '" + (item.IsScalar() ? item.Scalar() : std::string()) + "'";
                return false;
            }
            flags |= flag;
        }
        *static_cast<uint32_t*>(value) = flags;
        return true;
    }

    Json playOnSchema(const FieldDesc&) {
        Json names = Json::array();
        for (uint32_t flag = 1; flag <= AudioPlayOn_Sensor3D; flag <<= 1) names.push_back(audioPlayOnName(flag));
        return Json{{"type", "array"}, {"items", Json{{"type", "string"}, {"enum", names}}}};
    }

    constexpr TypeOps audioPlayOnOps() {
        TypeOps result = ops::UInt;
        result.toYaml = &playOnToYaml;
        result.fromYaml = &playOnFromYaml;
        result.schema = &playOnSchema;
        result.scalar = nullptr;
        return result;
    }
    constexpr TypeOps kAudioPlayOnOps = audioPlayOnOps();

    // ---------------------------------------------------------------- a source's effects (S97 REQ-1)

    using AudioEffectParams = std::map<std::string, float>;

    // the parameters an effect sets, {cutoff: 500}: any name is kept (an unknown one does nothing)
    YAML::Node effectParamsToYaml(const FieldDesc& field, const void* value, const EncodeContext& ctx) {
        YAML::Node node(YAML::NodeType::Map);
        node.SetStyle(YAML::EmitterStyle::Flow);
        for (const auto& [name, param] : *static_cast<const AudioEffectParams*>(value)) {
            node[name] = detail::floatToYaml(field, &param, ctx);
        }
        return node;
    }

    bool effectParamsFromYaml(const FieldDesc& field, const YAML::Node& node, void* value, const DecodeContext& ctx, std::string& reason) {
        if (!node.IsMap()) {
            reason = "expected a map of parameter names to numbers ({cutoff: 500})";
            return false;
        }
        AudioEffectParams params;
        for (auto it = node.begin(); it != node.end(); ++it) {
            float param = 0.0f;
            std::string why;
            // a value that does not read, or is not finite, is left out: the effect's default plays
            if (!it->first.IsScalar() || !detail::floatFromYaml(field, it->second, &param, ctx, why) || !std::isfinite(param)) continue;
            params[it->first.Scalar()] = param;
        }
        *static_cast<AudioEffectParams*>(value) = std::move(params);
        return true;
    }

    Json effectParamsSchema(const FieldDesc&) {
        return Json{{"type", "object"}, {"additionalProperties", Json{{"type", "number"}}}};
    }

    constexpr TypeOps kEffectParamsOps{"AudioEffectParams", Kind::Custom, PropertyType::Custom, sizeof(AudioEffectParams),
        &detail::construct<AudioEffectParams>, &detail::destroy<AudioEffectParams>, &detail::copy<AudioEffectParams>,
        &detail::equalByOperator<AudioEffectParams>, &effectParamsToYaml, &effectParamsFromYaml, nullptr, nullptr, nullptr, false,
        &effectParamsSchema};

    constexpr FieldDesc kAudioSourceEffectFields[] = {
        JE_FIELD(AudioSourceEffectDef, type, .updateFlags = kAudio,
                 .tooltip = "A mixer effect: lowpass, highpass, bandpass, echo, reverb, equalizer, distortion, flanger, lofi, bassboost, pitchshift or chorus."),
        JE_FIELD(AudioSourceEffectDef, bypass, .flags = OmitIfDefault, .updateFlags = kAudio),
        JE_FIELD(AudioSourceEffectDef, wet, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite,
                 .updateFlags = kAudio, .min = 0.0f, .max = 1.0f, .step = 0.01f, .format = "%.2f"),
        JE_FIELD(AudioSourceEffectDef, params, .ops = &kEffectParamsOps, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .tooltip = "The parameters it sets; a missing one is the effect's default."),
    };

    constexpr TypeOps kAudioSourceEffectListOps = ops::Array<AudioSourceEffectDef>;

}

JE_REFLECT_STRUCT_TRAITS(AudioSourceEffectDef, kAudioSourceEffectStruct);
const StructDesc kAudioSourceEffectStruct = JE_STRUCT_DESC(AudioSourceEffectDef, "AudioSourceEffectDef", kAudioSourceEffectFields);

namespace {

    bool audioHasCollisionFlag(const void* audio) {
        return static_cast<const AudioSourceComponent*>(audio)->playOn & (AudioPlayOn_Collision2D | AudioPlayOn_Collision3D);
    }
    bool audioClipMode(const void* audio) { return static_cast<const AudioSourceComponent*>(audio)->event.empty(); }

    constexpr FieldDesc kAudioSourceFields[] = {
        JE_FIELD(AudioSourceComponent, enabled),
        JE_FIELD(AudioSourceComponent, state, .ops = &ops::Enum<AudioSourceState>, .enumDesc = &enums::kAudioSourceState, .updateFlags = kAudio),
        JE_FIELD(AudioSourceComponent, filename, .ops = &ops::AssetRefIfSet, .updateFlags = kAudio, .asset = AssetKind::Audio, .label = "Audio Clip", .assetMoved = &audioFileMoved),
        JE_FIELD(AudioSourceComponent, enableClocked, .updateFlags = kAudio, .label = "Clocked", .group = "Playback", .uiOrder = 7),
        JE_FIELD(AudioSourceComponent, volume, .ops = &ops::FiniteDouble, .flags = OmitIfNonFinite, .updateFlags = kAudio, .min = 0.0f,
                 .step = 0.01f, .format = "%.3f", .group = "Playback", .uiOrder = 1),
        JE_FIELD(AudioSourceComponent, speed, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio, .min = 0.0f,
                 .step = 0.01f, .format = "%.3f", .group = "Playback", .uiOrder = 2),
        JE_FIELD(AudioSourceComponent, pan, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio, .step = 0.01f,
                 .format = "%.3f", .tooltip = "-1 left, 0 center, 1 right", .group = "Playback", .uiOrder = 3),
        JE_FIELD(AudioSourceComponent, looping, .updateFlags = kAudio, .group = "Playback", .uiOrder = 4),
        JE_FIELD(AudioSourceComponent, loopingPoint, .ops = &ops::FiniteDouble, .flags = OmitIfNonFinite, .updateFlags = kAudio, .unit = Unit::Seconds,
                 .min = 0.0f, .step = 0.01f, .format = "%.3f", .label = "Loop Point", .group = "Playback", .uiOrder = 5),
        JE_FIELD(AudioSourceComponent, protectVoice, .updateFlags = kAudio, .group = "Playback", .uiOrder = 6),
        JE_FIELD(AudioSourceComponent, inaudibleBehaviorMustTick, .updateFlags = kAudio, .label = "Inaudible Must Tick", .group = "Playback",
                 .uiOrder = 8),
        JE_FIELD(AudioSourceComponent, inaudibleBehaviorKill, .updateFlags = kAudio, .label = "Inaudible Kill", .group = "Playback", .uiOrder = 9),
        JE_FIELD(AudioSourceComponent, minDistance, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio, .unit = Unit::Meters,
                 .min = 0.0f, .step = 0.01f, .format = "%.3f", .group = "3D Audio Source Settings", .uiOrder = 10),
        JE_FIELD(AudioSourceComponent, maxDistance, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio, .unit = Unit::Meters,
                 .min = 0.0f, .step = 0.01f, .format = "%.3f", .group = "3D Audio Source Settings", .uiOrder = 11),
        JE_FIELD(AudioSourceComponent, attenuationModel, .enumDesc = &enums::kAudioSourceAttenuation, .updateFlags = kAudio, .label = "Attenuation",
                 .group = "3D Audio Source Settings", .uiOrder = 12),
        JE_FIELD(AudioSourceComponent, attenuationRolloffFactor, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio,
                 .min = 0.0f, .step = 0.01f, .format = "%.3f", .label = "Rolloff", .group = "3D Audio Source Settings", .uiOrder = 13),
        JE_FIELD(AudioSourceComponent, dopplerFactor, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .updateFlags = kAudio, .min = 0.0f,
                 .step = 0.01f, .format = "%.3f", .label = "Doppler", .group = "3D Audio Source Settings", .uiOrder = 14),
        // the loaded clip's: read only
        // upstream (audio-mixer): written only when not their default; the priority and the voice
        // limit read clamped into their range (upstream's decode)
        // the group: the "outputGroup" property is its name (upstream's Catalog and the Inspector's
        // Output row set it, "" = Master); the update resolves the id (Catalog::updateEntity), saved
        // as upstream's "outputGroup" key and reached as outputGroupId
        JE_FIELD_NAMED(AudioSourceComponent, outputGroup, "outputGroupId", .yamlKey = "outputGroup",
                       .flags = OmitIfDefault | Hidden | NotListed, .updateFlags = kAudio),
        JE_FIELD_NAMED(AudioSourceComponent, outputGroupName, "outputGroup", .yamlKey = "outputGroupName",
                       .flags = OmitIfDefault, .updateFlags = kAudio, .label = "Output"),
        JE_FIELD(AudioSourceComponent, loadType, .enumDesc = &kAudioLoadType, .flags = OmitIfDefault, .updateFlags = kAudio),
        JE_FIELD(AudioSourceComponent, priority, .ops = &ops::IntClampedOnRead, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .min = 0.0f, .max = 256.0f),
        JE_FIELD(AudioSourceComponent, maxVoices, .ops = &ops::IntClampedOnRead, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .min = 1.0f, .max = 64.0f),
        JE_FIELD(AudioSourceComponent, ignoreListenerPause, .flags = OmitIfDefault, .updateFlags = kAudio),
        // Sound Events and triggers (docs/specs/S37-sound-events.md R9), after upstream's fields
        JE_FIELD(AudioSourceComponent, event, .ops = &ops::AssetRefIfSet, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .asset = AssetKind::SoundEvent, .label = "Event"),
        JE_FIELD(AudioSourceComponent, playOn, .ops = &kAudioPlayOnOps, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .label = "Play On", .group = "Triggers"),
        JE_FIELD(AudioSourceComponent, minImpactSpeed, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .unit = Unit::MetersPerSecond, .min = 0.0f, .step = 0.1f, .format = "%.2f", .group = "Triggers", .visibleIf = &audioHasCollisionFlag),
        JE_FIELD(AudioSourceComponent, fullVolumeImpactSpeed, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .unit = Unit::MetersPerSecond, .min = 0.0f, .step = 0.1f, .format = "%.2f", .tooltip = "0 = no scaling", .group = "Triggers", .visibleIf = &audioHasCollisionFlag),
        JE_FIELD(AudioSourceComponent, pitchRandomSemitones, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .min = 0.0f, .max = 24.0f, .step = 0.1f, .format = "%.2f", .label = "Random Pitch", .tooltip = "Each start: +- this many semitones (clip mode)", .group = "Variation", .visibleIf = &audioClipMode),
        JE_FIELD(AudioSourceComponent, volumeRandomDb, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .unit = Unit::Decibels, .min = 0.0f, .max = 60.0f, .step = 0.1f, .format = "%.2f", .label = "Random Volume", .tooltip = "Each start: -this .. 0 dB, never louder (clip mode)", .group = "Variation", .visibleIf = &audioClipMode),
        // S97 (docs/specs/S97-audio-gaps.md), after the earlier fields: written only when set
        JE_FIELD(AudioSourceComponent, effects, .ops = &kAudioSourceEffectListOps, .flags = OmitIfDefault | ListWhole | ListTemplate,
                 .updateFlags = kAudio, .tooltip = "Up to 4 effects on this source's voices, in order, before its output group."),
        JE_FIELD(AudioSourceComponent, spatialBlend, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite,
                 .updateFlags = kAudio, .min = 0.0f, .max = 1.0f, .step = 0.01f, .format = "%.2f", .tooltip = "0 = 2D, 1 = 3D"),
        JE_FIELD(AudioSourceComponent, slot, .flags = OmitIfDefault | Hidden, .updateFlags = kAudio, .min = 0.0f,
                 .tooltip = "A further Audio Source of its parent GameObject (1, 2, ...); 0 = the GameObject's own."),
        // S104 (docs/specs/S104-audio-listener-occlusion-reverb.md R4, R5), written only when set
        JE_FIELD(AudioSourceComponent, occlusion, .flags = OmitIfDefault, .updateFlags = kAudio,
                 .tooltip = "A collider between the listener and this source muffles it (a ray a few times a second)."),
        JE_FIELD(AudioSourceComponent, occlusionVolume, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .min = 0.0f, .max = 1.0f, .step = 0.01f, .format = "%.2f", .label = "Occluded Volume",
                 .tooltip = "Its volume factor when fully occluded."),
        JE_FIELD(AudioSourceComponent, occlusionCutoff, .ops = &ops::FiniteFloat, .flags = OmitIfDefault | OmitIfNonFinite, .updateFlags = kAudio,
                 .unit = Unit::Hertz, .min = 10.0f, .max = 22000.0f, .step = 10.0f, .format = "%.0f", .label = "Occluded Cutoff",
                 .tooltip = "The cutoff its Low Pass effect falls to when fully occluded (add a Low Pass effect for it to muffle)."),
        JE_FIELD(AudioSourceComponent, length, .flags = Transient | NoDefault | ReadOnly | Hidden, .unit = Unit::Seconds),
        JE_FIELD(AudioSourceComponent, playingTime, .flags = Transient | NoDefault | ReadOnly | Hidden, .unit = Unit::Seconds),
    };

    // ---------------------------------------------------------------- Audio Listener, Audio Reverb Zone (S104)

    constexpr FieldDesc kAudioListenerFields[] = {
        JE_FIELD(AudioListenerComponent, enabled),
    };

    constexpr FieldDesc kAudioReverbZoneFields[] = {
        JE_FIELD(AudioReverbZoneComponent, enabled),
        JE_FIELD(AudioReverbZoneComponent, minDistance, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Meters, .min = 0.0f,
                 .step = 0.1f, .format = "%.2f", .tooltip = "The full effect within this distance of the GameObject."),
        JE_FIELD(AudioReverbZoneComponent, maxDistance, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Meters, .min = 0.0f,
                 .step = 0.1f, .format = "%.2f", .tooltip = "No effect past this distance; it fades in between."),
        JE_FIELD(AudioReverbZoneComponent, outputGroup, .flags = OmitIfDefault, .label = "Output",
                 .tooltip = "The mixer group (by name; empty: Master) whose Reverb effect the zone sets. Add a Reverb effect to it."),
        JE_FIELD(AudioReverbZoneComponent, wet, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .min = 0.0f, .max = 1.0f, .step = 0.01f,
                 .format = "%.2f", .tooltip = "The Reverb's wet level at full effect."),
        JE_FIELD(AudioReverbZoneComponent, roomSize, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .min = 0.0f, .max = 1.0f, .step = 0.01f,
                 .format = "%.2f"),
        JE_FIELD(AudioReverbZoneComponent, damp, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .min = 0.0f, .max = 1.0f, .step = 0.01f,
                 .format = "%.2f"),
        JE_FIELD(AudioReverbZoneComponent, width, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .min = 0.0f, .max = 1.0f, .step = 0.01f,
                 .format = "%.2f"),
    };

    // ---------------------------------------------------------------- Ambience Zone (docs/specs/ambience-zones.md R7, R18)

    bool ambienceZoneSphere(const void* zone) { return static_cast<const AmbienceZoneComponent*>(zone)->shape == AmbienceZoneShape::SPHERE; }
    bool ambienceZoneBox(const void* zone) { return static_cast<const AmbienceZoneComponent*>(zone)->shape == AmbienceZoneShape::BOX; }

    constexpr FieldDesc kAmbienceZoneFields[] = {
        JE_FIELD(AmbienceZoneComponent, enabled),
        JE_FIELD(AmbienceZoneComponent, shape, .enumDesc = &enums::kAmbienceZoneShape,
                 .tooltip = "A sphere or a box round the GameObject: its Transform moves, turns and scales it. A 2D scene tests it in XY."),
        JE_FIELD(AmbienceZoneComponent, radius, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Meters, .min = 0.0f,
                 .step = 0.1f, .format = "%.2f", .tooltip = "The sphere's radius before the Transform's largest scale.",
                 .visibleIf = &ambienceZoneSphere),
        JE_FIELD(AmbienceZoneComponent, size, .unit = Unit::Meters, .min = 0.0f, .tooltip = "The box's size before the Transform's scale, centred on it.",
                 .visibleIf = &ambienceZoneBox),
        JE_FIELD(AmbienceZoneComponent, priority,
                 .tooltip = "Of the zones the listener is in, the highest priority plays (the nearest centre on a tie)."),
        JE_FIELD(AmbienceZoneComponent, requireLineOfSight, .flags = OmitIfDefault, .label = "Require Line Of Sight",
                 .tooltip = "It counts only while no collider is between the listener and its centre (a ray four times a second)."),
        JE_FIELD(AmbienceZoneComponent, events, .flags = OmitIfDefault | ListWhole, .asset = AssetKind::SoundEvent,
                 .label = "Events",
                 .tooltip = "Sound Events it plays: looping beds, scattered events (Scatter Around Listener), or one-shots once on entry."),
        JE_FIELD(AmbienceZoneComponent, snapshot, .flags = OmitIfDefault, .label = "Snapshot",
                 .tooltip = "A mixer snapshot reached while the zone plays; empty: none. Leaving gives back the one before."),
        JE_FIELD(AmbienceZoneComponent, fadeTime, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Seconds, .min = 0.0f,
                 .step = 0.05f, .format = "%.2f", .label = "Fade Time",
                 .tooltip = "Seconds of the crossfade into this zone, and out of it when the listener leaves every zone."),
    };

    // ---------------------------------------------------------------- Mixer Snapshot action (S40 R18)

    constexpr FieldDesc kAudioSnapshotFields[] = {
        JE_FIELD(AudioSnapshotComponent, snapshot, .flags = OmitIfDefault, .label = "Snapshot"),
        JE_FIELD(AudioSnapshotComponent, seconds, .flags = OmitIfDefault, .unit = Unit::Seconds, .min = 0.0f, .step = 0.05f,
                 .label = "Transition"),
        JE_FIELD(AudioSnapshotComponent, unscaled, .flags = OmitIfDefault, .label = "Unscaled Time"),
        JE_FIELD(AudioSnapshotComponent, revert, .flags = OmitIfDefault, .label = "Revert On Stop"),
        JE_FIELD(AudioSnapshotComponent, revertSeconds, .flags = OmitIfDefault, .unit = Unit::Seconds, .min = -1.0f, .step = 0.05f,
                 .label = "Revert Transition", .tooltip = "-1: the same as Transition"),
    };

    void audioSnapshotPostDecode(void* comp, const DecodeContext& ctx) {
        // the runtime state stays with the component (an Inspector edit in Play keeps what it reverts to)
        AudioSnapshotComponent& snapshot = *static_cast<AudioSnapshotComponent*>(comp);
        if (const AudioSnapshotComponent* old = static_cast<const AudioSnapshotComponent*>(ctx.old)) {
            snapshot.previousSnapshot = old->previousSnapshot;
            snapshot.applied = old->applied;
        }
    }

    // The loaded sample stays while the file is the same; any other runtime state starts afresh
    void audioSourcePostDecode(void* comp, const DecodeContext& ctx) {
        AudioSourceComponent& audio = *static_cast<AudioSourceComponent*>(comp);
        const AudioSourceComponent* old = static_cast<const AudioSourceComponent*>(ctx.old);
        const std::string oldFilename = old ? old->filename.path : std::string();
        // (upstream's audio-mixer rules) a sample is "<file>#<load type>": another load type is
        // another sample
        const bool keepLoadedSample = old && oldFilename == audio.filename && old->sample && old->loaded &&
                                      old->loadType == audio.loadType;
        if (!keepLoadedSample && old && !old->sampleKey.empty()) {
            audio.sample.reset();
            SoundPool::release(old->sampleKey);
        }
        if (!keepLoadedSample) {
            audio.sample.reset();
            audio.sampleKey.clear();
        }
        // the voices stay with the component (an Inspector edit or an undo in Play does not leave
        // one playing on its own): the system applies the new values to them, stops them when the
        // state says Stopped, and when the file changed (no sample) before it loads the new one
        audio.groupWarned = false;
        audio.lastVolumeApplied = -1;
        audio.loaded = keepLoadedSample;
        audio.loadFailed = false;
        audio.length = keepLoadedSample ? old->length : 0;
        audio.playingTime = 0;
        audio.lastPosition = Vector3(0, 0, 0);
        audio.positionTracked = false;
        audio.lastVelocity = Vector3(0, 0, 0);
        audio.startTrigger = false;
        audio.pauseTrigger = false;
        audio.stopTrigger = false;
        audio.needUpdate = true;
    }

}

const ComponentDesc kCameraDesc{
    .type = ComponentType::CameraComponent, .cppName = "CameraComponent", .key = "camera", .displayName = "Camera", .icon = ICON_FA_VIDEO,
    .body = JE_STRUCT_DESC(CameraComponent, "CameraComponent", kCameraFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(CameraComponent),
};

const ComponentDesc kAudioSnapshotDesc{
    .type = ComponentType::AudioSnapshotComponent, .cppName = "AudioSnapshotComponent", .key = "audiosnapshot", .displayName = "Mixer Snapshot Action",
    .icon = ICON_FA_SLIDERS,
    .body = JE_STRUCT_DESC(AudioSnapshotComponent, "AudioSnapshotComponent", kAudioSnapshotFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(AudioSnapshotComponent),
    .postDecode = &audioSnapshotPostDecode,
};

const ComponentDesc kAudioListenerDesc{
    .type = ComponentType::AudioListenerComponent, .cppName = "AudioListenerComponent", .key = "audiolistener", .displayName = "Audio Listener",
    .icon = ICON_FA_HEADPHONES,
    .body = JE_STRUCT_DESC(AudioListenerComponent, "AudioListenerComponent", kAudioListenerFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(AudioListenerComponent),
};

const ComponentDesc kAudioReverbZoneDesc{
    .type = ComponentType::AudioReverbZoneComponent, .cppName = "AudioReverbZoneComponent", .key = "audioreverbzone",
    .displayName = "Audio Reverb Zone", .icon = ICON_FA_TOWER_BROADCAST,
    .body = JE_STRUCT_DESC(AudioReverbZoneComponent, "AudioReverbZoneComponent", kAudioReverbZoneFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(AudioReverbZoneComponent),
};

const ComponentDesc kAmbienceZoneDesc{
    .type = ComponentType::AmbienceZoneComponent, .cppName = "AmbienceZoneComponent", .key = "ambiencezone", .displayName = "Ambience Zone",
    .icon = ICON_FA_TREE,
    .body = JE_STRUCT_DESC(AmbienceZoneComponent, "AmbienceZoneComponent", kAmbienceZoneFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(AmbienceZoneComponent),
};

const ComponentDesc kAudioSourceDesc{
    .type = ComponentType::AudioSourceComponent, .cppName = "AudioSourceComponent", .key = "audiosource", .displayName = "Audio Source",
    .icon = ICON_FA_VOLUME_HIGH,
    .body = JE_STRUCT_DESC(AudioSourceComponent, "AudioSourceComponent", kAudioSourceFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(AudioSourceComponent),
    .postDecode = &audioSourcePostDecode,
};

}
