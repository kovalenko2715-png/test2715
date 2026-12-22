// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKEINPUT_H
#define LIGHTBAKEINPUT_H

// What the light baker reads (docs/specs/S105-baked-dynamic-lighting.md R18, and
// docs/specs/baked-probes-and-indirect.md R3-R6, R12, R24): a plain, immutable
// snapshot the main thread fills from the scene before the bake runs on the Background lane. It
// holds no ECS, GPU or editor type, so LightBaker::bake is a pure function of it and a unit test
// can build one by hand. Everything is in world space unless a field says otherwise; entity
// numbers are the ones the scene file stores (R85).

#include "ecs/Entity.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightingTypes.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "render/Render.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace jasperengine::editor {

    // One Mixed point or spot light: its bake inputs (R11)
    struct LightBakeLight {
        Entity entity = 0;
        Vector3 position;
        float range = 0.0f;             // the light's range, > 0 (a light with range 0 is refused)
        bool softShadows = false;       // with it, coverage aims at a disc of sourceRadius (R21)
        float sourceRadius = 0.0f;      // shadowSourceRadius, metres
        bool bakeBounce = false;        // R45
        bool spot = false;
        Vector3 direction = Vector3(0.0f, 0.0f, -1.0f);  // a spot light's forward, unit
        float outerConeCos = -1.0f;     // a spot light's outer cone (cos of the half angle)
    };

    // How a submesh's material treats alpha (the filler maps MaterialAlphaMode: AUTO resolved, then
    // ALPHA_OPAQUE to SOLID). (Not OPAQUE: wingdi.h defines that name.)
    enum class LightBakeAlphaMode : uint8_t {
        SOLID,  // occludes everywhere
        MASK,   // alpha tested: occludes where baseAlpha * the texture's alpha >= alphaCutoff
        BLEND   // blended: never occludes (R19)
    };

    // A material's base colour alpha on the CPU, for alpha-tested occluders (R19): one byte a
    // texel, rows top to bottom, sampled at the hit's UV0 with nearest filtering and repeat wrap
    struct LightBakeAlphaTexture {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> alpha;     // width * height
    };

    // AO cutouts only. Per triangle corner so painted faces can disagree at a
    // shared vertex. Only channels controlling opacity are stored, in RGBA order.
    struct LightBakeAOOpacity {
        unsigned int channels = 0;
        std::vector<float> values;
    };

    // A material's base colour on the CPU for a reflection capture (R24): linear RGB, at most 256
    // texels a side, rows top to bottom, sampled at the hit's UV0 like the alpha texture
    struct LightBakeColorTexture {
        int width = 0;
        int height = 0;
        std::vector<Vector3> rgb;       // width * height, linear
    };

    // The sky of a bake (R4): the radiance of a direction that leaves the scene's geometry
    struct LightBakeSky {
        enum class Kind : uint8_t {
            COLOR,      // Environment Lighting Color: `color` everywhere
            GRADIENT,   // sky above, equator at the horizon, ground below (AmbientGradient's radiance)
            CUBE        // a skybox that lights the scene (IBL): its cube, times `tint`
        };
        Kind kind = Kind::COLOR;
        Vector3 color;                  // linear
        Vector3 sky, equator, ground;   // linear
        // faces +X -X +Y -Y +Z -Z (IBLEnvironment's convention), each cubeSize^2 texels row after row,
        // linear RGB
        int cubeSize = 0;
        std::vector<float> cube;
        Vector3 tint = Vector3(1.0f, 1.0f, 1.0f);
        float rotation = 0.0f;          // radians about +Y (includes/ibl.glsl rotateEnv)
    };

    // A light as a reflection capture sees it (R24): every enabled light, at its colour times its
    // resolved intensity and its effect at time 0
    struct LightBakeCaptureLight {
        enum class Type : uint8_t { DIRECTIONAL, POINT, SPOT };
        Entity entity = 0;
        Type type = Type::POINT;
        Vector3 position;
        Vector3 direction = Vector3(0.0f, 0.0f, -1.0f);  // where it points, unit
        Vector3 color;                  // linear colour * intensity
        float range = 0.0f;             // 0: unlimited
        float innerConeCos = -2.0f;
        float outerConeCos = -2.0f;
        bool shadows = true;            // the light's own Shadows (a capture honours it; the bake's paths always trace)
    };

    // A Baked Reflection Probe to capture (R22-R25)
    struct LightBakeReflectionProbe {
        Entity entity = 0;
        Vector3 position;               // world, the capture point
        int resolution = 128;           // texels a face, a power of two
        float nearClip = 0.1f;
        float farClip = 100.0f;
        bool includeSky = true;
        uint32_t cullingMask = 0xFFFFFFFFu;
        Vector3 boxMin;                 // its world influence box (which probe a reflective hit shows)
        Vector3 boxMax;
        uint64_t inputsHash = 0;        // stored with its capture (R29)
    };

    // A Light Probe Group's box (R11)
    struct LightBakeProbeGroup {
        Entity entity = 0;
        Vector3 boxMin;                 // world
        Vector3 boxMax;
        float spacing = 1.0f;
    };

    // One submesh of a contributor: its triangles and what its material and flags say
    struct LightBakeSubmesh {
        std::vector<uint32_t> indices;  // 3 a triangle, into the contributor's vertex arrays
        bool occludes = false;          // the mesh's castShadows (R14)
        bool receives = false;          // the mesh's receiveShadows (R14); it also needs valid lightmap UVs

        // the material (R19)
        LightBakeAlphaMode alphaMode = LightBakeAlphaMode::SOLID;
        float alphaCutoff = 0.5f;
        float baseAlpha = 1.0f;         // the base colour factor's alpha
        std::shared_ptr<const LightBakeAlphaTexture> alphaTexture;   // null: no texture factor
        bool alphaUsesUV1 = false;     // Lit's base colour can sample the secondary UV set
        uint8_t opacityChannels = 0;   // vertex and instance colour channels feeding a cutout's opacity
        std::shared_ptr<const LightBakeAOOpacity> opacity;   // shared by all copies of the part
        TextureWrap alphaWrapU = TextureWrap::REPEAT;
        TextureWrap alphaWrapV = TextureWrap::REPEAT;
        Vector2 uvScale = Vector2(1.0f, 1.0f);    // the base colour texture's transform of UV0
        Vector2 uvOffset = Vector2(0.0f, 0.0f);

        // the luminance of the base colour (the factor times the texture's average colour), 0..1:
        // what this surface reflects of a bounce light (R46)
        float albedoLuminance = 0.5f;

        // docs/specs/baked-probes-and-indirect.md R5, R24: the base colour in colour, the emission of a
        // material whose Emission Global Illumination is Baked (else 0), and the specular inputs
        Vector3 albedo = Vector3(0.5f, 0.5f, 0.5f);     // linear, 0..1
        Vector3 emission;                               // linear radiance
        float metallic = 0.0f;
        float roughness = 1.0f;
        std::shared_ptr<const LightBakeColorTexture> colorTexture;   // null: albedo alone
        // the emissive texture times the emission (null: `emission` alone), sampled at UV0 as the colour
        std::shared_ptr<const LightBakeColorTexture> emissionTexture;
        // the side it emits from, as the GPU draws it (Culling Mode Front shows the back faces)
        bool emitsFromBack = false;
    };

    // Scene AO expands a batch in the worker's occluder tree. Its copies share a
    // single snapshot of the source vertices, indices and cutout images.
    struct LightBakeAOInstance {
        float worldTransform[16];      // entity world matrix times the instance's local TRS
        Vector2 uvScale;
        Vector2 uvOffset;
        Vector4 color;
    };

    // One mesh with Contribute Baked Lighting on. Each submesh that receives becomes one
    // BakedReceiver with its own square of the atlas.
    struct LightBakeContributor {
        Entity entity = 0;
        float worldTransform[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};   // column-major
        float lightmapScale = 1.0f;     // Scale In Lightmap (R14, R20)

        // Vertex arrays in the mesh's own space, shared by its submeshes (LOD0).
        std::vector<Vector3> positions;
        std::vector<Vector3> normals;       // one per position, or empty: face normals
        std::vector<Vector2> lightmapUVs;   // the second UV set, one per position, or empty: none (R15)
        std::vector<Vector2> uvs;           // UV0, one per position, or empty (needed by MASK materials)

        // The lightmap UV set's quantisation steps per axis in the coarsest platform family
        // (2^bits of the cook's rule, R17); 0: not quantised (a generated set is 16-bit: 65536).
        // A receiver's square is capped at a quarter of it.
        uint32_t lightmapUvLevels = 0;

        // R24: what a reflection capture sees of it
        bool renderInProbes = true;
        uint32_t layerBit = 1u;             // 1 << its layer

        std::vector<LightBakeSubmesh> submeshes;
        std::vector<LightBakeAOInstance> aoInstances;   // empty for an ordinary draw or a lighting bake
    };

    struct LightBakeInput {
        BakedLightingSettings settings;
        LightBakeQuality quality = LightBakeQuality::FINAL;
        int64_t bakedAt = 0;            // stored as BakedLightingData::bakedAt (the baker reads no clock)

        std::vector<LightBakeLight> lights;             // the scene's Mixed point and spot lights
        std::vector<LightBakeContributor> contributors;

        // Passed through to the result for staleness (R30): computed by whoever fills the input.
        std::vector<BakedContributorHash> contributorHashes;
        uint64_t settingsHash = 0;

        // A dirty bake (R25): the scene's current bake, and the lights whose bake inputs changed.
        // Lights in `lights` that `previous` lacks are re-traced too. The caller asks for a dirty
        // bake only when no contributor changed; the baker runs a full bake, and says why, when
        // the settings, the quality or the receivers' squares differ, or the stale lights do not
        // fit the kept layout.
        std::shared_ptr<const BakedLightingData> previous;
        std::vector<Entity> staleLights;

        // docs/specs/baked-probes-and-indirect.md: the sky, the Light Probe Groups, what reflection
        // captures see, and what a dirty bake may keep
        LightBakeSky sky;
        std::vector<LightBakeProbeGroup> probeGroups;
        std::vector<LightBakeCaptureLight> captureLights;
        std::vector<LightBakeReflectionProbe> reflectionProbes;     // the scene's Baked probes, by entity
        bool captureReflectionProbes = true;    // false: every probe keeps its previous entry (R31)
        bool reflectionProbesOnly = false;      // R31: the rest of `previous` is kept as it is
        // R32: the previous indirect layers and probes still match (no contributor, material, ambient
        // or setting changed), and the probes whose captures still match (by entity)
        bool keepIndirect = false;
        std::vector<Entity> freshReflectionProbes;
        std::vector<BakedContributorHash> materialHashes;   // passed through (R35)
        uint64_t ambientHash = 0;
        uint64_t captureHash = 0;
    };

}

#endif
