// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef POST_PROCESSING_RESOLVE_H
#define POST_PROCESSING_RESOLVE_H

// The post-processing look at a camera (docs/specs/scene-rendering-controls.md R3-R8): the
// scene's Post-processing settings (the base, script writes included) with the Post-processing
// Volumes applied in ascending priority, ties by entity id, each lerping its profile's ticked
// blendable fields by its weight at the camera. The pass and variant set
// (RenderSystem::getPostProcessingTiers) comes from postPassSettings: the base with every effect
// an active volume's profile turns on by a ticked strength switched on at an invisible strength,
// whatever the camera's position. The resolve starts from those values and never moves a value
// across a threshold that turns a pass on or off, so a blend never creates or destroys a pass.

#include "Export.h"
#include "render/PostProcessingProfile.h"
#include "component/PostProcessingVolumeComponent.h"
#include "ecs/Entity.h"
#include "math/Vector3.h"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace jasperengine{

    class Scene;
    struct CubeLut;
    struct Transform;

    // a volume as the resolve reads it
    struct PostVolumeSample{
        Entity entity = NULL_ENTITY;
        int priority = 0;
        float weight = 0.0f;                                // after the distance factor
        const PostProcessingProfileData* profile = nullptr;
    };

    // a volume weighing anything where a resolve ran
    struct PostVolumeWeight{
        Entity entity = NULL_ENTITY;
        float weight = 0.0f;
    };

    struct PostProcessingResolve{
        PostProcessingSettings resolved;
        // per field: the volume that last blended it, NULL_ENTITY for the scene's value
        std::array<Entity, POST_FIELD_COUNT> source{};
        // the ticked fields the resolve did not blend: base-only (R3) or of an effect no volume
        // can turn on that the base leaves off (R6), any volume's
        PostFieldSet ignoredBaseOnly;
        PostFieldSet ignoredEffectOff;
        // the fields the active volumes' profiles tick, wherever the camera is: what the pass
        // set holds of the volumes (postPassSettings)
        PostFieldSet volumeFields;
        // depth of field's strength (it has no field that blurs nothing): 1 when the scene's
        // settings run it, else 0 where no volume turning it on weighs anything, up to 1 inside;
        // it scales the blur's reach (RenderSystem::fillDepthOfField)
        float depthOfFieldAmount = 1.0f;
        // where it ran (PostProcessingScene::resolve) and the volumes weighing anything there
        Vector3 camera = Vector3(0.0f, 0.0f, 0.0f);
        std::vector<PostVolumeWeight> weights;

        // a volume's weight here (0 when it weighs nothing)
        float weightOf(Entity entity) const{
            for (const PostVolumeWeight& weight : weights)
                if (weight.entity == entity)
                    return weight.weight;
            return 0.0f;
        }
    };
    // "scene" or "volume:<entity>" (get_post_processing_status's `resolved`)
    JASPERENGINE_API std::string postFieldSourceName(Entity source);

    // R3, D2: the settings the pass and variant set comes from: `base` with every effect a ticked
    // strength of `volumeFields` feeds (exposure, a grade field, LUT contribution with a LUT,
    // an intensity, pixelate size, film damage intensity or gate weave) switched on at an
    // invisible strength where the base leaves it off. `base` itself without such a field.
    JASPERENGINE_API PostProcessingSettings postPassSettings(const PostProcessingSettings& base, const PostFieldSet& volumeFields,
                                                             const CubeLut* lut = nullptr);
    // the effects postPassSettings turns on that the base leaves off, by name, each once: the
    // passes a scene's volumes keep running everywhere in it
    JASPERENGINE_API std::vector<std::string> postVolumeEffects(const PostProcessingSettings& base, const PostFieldSet& volumeFields,
                                                                const CubeLut* lut = nullptr);

    // R4 on given inputs. Volumes in any order (sorted here by priority, then entity id); one of
    // weight <= 0 or without a profile does nothing. `lut`: the scene's loaded colour LUT (its
    // stage decides whether exposure or the grade owns it), null without one. `volumeFields`: what
    // the scene's volumes tick (null: the given volumes' profiles); the result starts from
    // postPassSettings(base, volumeFields). Allocates nothing for up to 64 volumes.
    JASPERENGINE_API void resolvePostProcessing(const PostProcessingSettings& base, std::span<const PostVolumeSample> volumes,
                                                PostProcessingResolve& out, const CubeLut* lut = nullptr,
                                                const PostFieldSet* volumeFields = nullptr);

    // R6: the field's effect is off in `settings` (pass them through postPassSettings first), so
    // a volume's value for it has no effect; the effect's name in `effect` (a base-only field is
    // never off: R3 covers it)
    JASPERENGINE_API bool postFieldEffectOff(const PostProcessingSettings& settings, size_t index, const CubeLut* lut = nullptr,
                                             std::string* effect = nullptr);
    // R6's warning for an effect no volume can turn on
    JASPERENGINE_API std::string postEffectOffWarning(const std::string& effect);

    // the camera's distance to a volume's shape (0 inside, and always for Global), and its
    // weight there (Fog Zone's measure, R1)
    JASPERENGINE_API float postVolumeDistance(const PostProcessingVolumeComponent& volume, const Transform& transform, const Vector3& camera);
    JASPERENGINE_API float postVolumeWeight(const PostProcessingVolumeComponent& volume, float distance);

    // a volume's state at a camera (get_post_processing_status's `volumes`, the Inspector)
    struct PostVolumeState{
        Entity entity = NULL_ENTITY;
        PostProcessingVolumeShape shape = PostProcessingVolumeShape::GLOBAL;
        int priority = 0;
        float distance = 0.0f;
        float weight = 0.0f;            // what it blends with: 0 without a readable profile
        std::string profileKey;         // as the volume names it ("" none)
        bool profileMissing = false;    // named, but missing or unreadable
    };

    // The resolve on a scene's data. Main thread only.
    class JASPERENGINE_API PostProcessingScene{
    public:
        // an active volume with a profile reference exists: the renderer resolves (R4, R48)
        static bool needsResolve(Scene* scene);
        // the look at a camera position over `base`; false (out.resolved = the pass settings) when
        // no volume weighs anything there
        static bool resolve(Scene* scene, const PostProcessingSettings& base, const Vector3& camera, PostProcessingResolve& out,
                            const CubeLut* lut = nullptr);
        // the fields the scene's active volumes with a readable profile tick (any weight, any place)
        static PostFieldSet volumeFields(Scene* scene);
        // postPassSettings of the scene's settings and its volumes (the export's variant
        // collection, the editor), with the scene's colour LUT
        static PostProcessingSettings passSettings(Scene* scene);
        // postVolumeEffects of the scene's settings and its volumes
        static std::vector<std::string> volumeEffects(Scene* scene);
        // every active volume's state at a camera position, by priority then entity id
        static std::vector<PostVolumeState> volumeStates(Scene* scene, const Vector3& camera);
        // the weight a volume blends with at the scene's camera now, or at `camera` (0 without a
        // readable profile)
        static float currentWeight(Scene* scene, Entity entity);
        static float currentWeight(Scene* scene, Entity entity, const Vector3& camera);
        // the weight the renderer drew the view of `camera` with (its own resolve, while it is at
        // the camera's place), else currentWeight at that camera (the Inspector's Weight now)
        static float drawnWeight(Scene* scene, Entity entity, Entity camera);
        // the warnings of R3 and R6 for a profile over the scene's settings (with what its volumes
        // and this profile turn on, and its colour LUT), one per field
        static std::vector<std::string> profileWarnings(Scene* scene, const PostProcessingProfileData& profile);
        static std::string profileKey(const PostProcessingVolumeComponent& volume);
    };

}

#endif // POST_PROCESSING_RESOLVE_H
