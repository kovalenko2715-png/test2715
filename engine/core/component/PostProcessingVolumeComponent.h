// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef POST_PROCESSING_VOLUME_COMPONENT_H
#define POST_PROCESSING_VOLUME_COMPONENT_H

#include "math/Vector3.h"
#include "asset/AssetRef.h"

namespace jasperengine{

    // Stored as ints: append only
    enum class PostProcessingVolumeShape{
        GLOBAL,
        BOX,
        SPHERE
    };

    // A place with a post-processing look of its own (docs/specs/scene-rendering-controls.md R1):
    // Global everywhere, or a box or sphere of size (local, times the Transform's scale, rotated
    // with it, as a Fog Zone) whose profile's ticked blendable fields blend over the scene's
    // Post-processing settings by where the main camera is. The weight is weight x clamp(1 - d /
    // blendDistance, 0, 1), d the camera's distance to the shape (0 inside); Global weighs `weight`.
    // Volumes apply in ascending priority, ties by entity id. CPU only: the renderer sees the
    // resolved values (render/PostProcessingResolve.h).
    struct JASPERENGINE_API PostProcessingVolumeComponent{
        PostProcessingVolumeShape shape = PostProcessingVolumeShape::GLOBAL;
        Vector3 size = Vector3(10.0f, 10.0f, 10.0f);
        float blendDistance = 5.0f;
        int priority = 0;
        float weight = 1.0f;
        // a Post-processing Profile (.postprofile, assets-relative); none: no effect
        AssetRef profile;
    };

}

#endif // POST_PROCESSING_VOLUME_COMPONENT_H
