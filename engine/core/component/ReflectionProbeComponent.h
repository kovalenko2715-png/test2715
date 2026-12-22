// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef REFLECTION_PROBE_COMPONENT_H
#define REFLECTION_PROBE_COMPONENT_H

#include "math/Vector3.h"
#include "texture/Texture.h"
#include "registry/TagManager.h"

namespace jasperengine{

    enum class ReflectionProbeMode{
        STATIC,
        DYNAMIC,
        // captured by the editor's bake from the static scene (docs/specs/baked-probes-and-indirect.md
        // R22): bakedTexture, never a capture at run time
        BAKED
    };

    enum class ReflectionProbeUpdateMode{
        ON_LOAD,
        ON_MOVE,
        INTERVAL,
        MANUAL
    };

    // Local, box-shaped specular environment. Static probes use an authored
    // cubemap when supplied, otherwise they capture once at runtime. Dynamic
    // probes capture according to their update mode. The forward renderer picks
    // one probe per renderable (using its world-bounds center), not per fragment.
    // GPU state is owned by RenderSystem rather than serialized here.
    struct JASPERENGINE_API ReflectionProbeComponent{
        ReflectionProbeMode mode = ReflectionProbeMode::STATIC;
        ReflectionProbeUpdateMode updateMode = ReflectionProbeUpdateMode::ON_LOAD;

        // Local-space influence center. Rotation and scale affect this offset;
        // the resulting influence volume remains a world-axis-aligned box.
        // Runtime captures are taken from the entity origin, not this offset.
        Vector3 boxOffset = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 boxSize = Vector3(10.0f, 10.0f, 10.0f);
        float blendDistance = 1.0f;
        float intensity = 1.0f;
        int priority = 0;

        unsigned int resolution = 128;
        float nearClip = 0.1f;
        float farClip = 100.0f;
        float updateInterval = 1.0f;
        bool includeSky = true;
        // Unity ReflectionProbe.cullingMask: layers the capture draws
        uint32_t cullingMask = LAYER_MASK_EVERYTHING;

        // Six-face cubemap used by static probes. Dynamic probes ignore it.
        Texture texture;
        // the cube texture the scene's bake wrote for a Baked probe (R22, R26): set by the bake,
        // not by an edit
        Texture bakedTexture;

        // Runtime invalidation only; deliberately not serialized.
        bool needUpdate = true;
        unsigned int captureRevision = 0;
    };

}

#endif // REFLECTION_PROBE_COMPONENT_H
