// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTINGTYPES_H
#define LIGHTINGTYPES_H

// The enums of baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md): what a Light,
// the baker, the runtime, the reflection tables and the Lua bindings share. The effect names and
// the pattern names follow Dynamic Lighting by Henry de Jongh (MIT; see NOTICE.md).

#include <cstdint>

namespace jasperengine {

    // Light > Mode (S105 R10). Stored as ints: append only.
    enum class LightBakeMode : int {
        REALTIME,  // lit and shadowed at run time, as every light was before S105
        MIXED      // lit at run time; its shadows from static geometry come from the scene's bake
    };

    // Where a light stands against the scene's bake (S105 R12). Runtime only, never saved in a
    // scene; a .lightbake keeps BAKED or OVERFLOWED per light. Stored as ints there: append only.
    // (The spec's OVERFLOW is OVERFLOWED here: OVERFLOW is a macro of MSVC's <math.h>.)
    enum class LightBakeState : int {
        NONE,       // a Realtime light
        NOT_BAKED,  // Mixed, and the scene's bake has no entry for it
        BAKED,      // Mixed, with an entry that still matches: the only state that samples baked data
        STALE,      // Mixed, with an entry, and a bake input or a contributor in range changed
        OVERFLOWED  // Mixed, and the bake found no free shadow mask channel for it
    };

    // Light > Effect (S105 R2): an animated multiplier on the light's intensity. Stored as ints:
    // append only.
    enum class LightEffect : int {
        NONE,
        PULSE,
        FLICKER,
        RANDOM,
        STROBE,
        CANDLE,
        FIRE,
        GENERATOR,
        LIGHTNING,
        PULSAR,
        FLUORESCENT_STARTER,
        FLUORESCENT_CLICKER,
        FLUORESCENT_RANDOM,
        CLOUDY,
        OVERCAST
    };
    inline constexpr int LIGHT_EFFECT_COUNT = static_cast<int>(LightEffect::OVERCAST) + 1;

    // Light > Pattern (S105 R42): a per-pixel animated shape on a point or spot light's radiance.
    // Stored as ints: append only.
    enum class LightPattern : int {
        NONE,
        WAVE,
        INTERFERENCE,
        ROTOR,
        SHOCK,
        DISCO,
        DISCOBALL,
        WATER_SHIMMER,
        FIRE_SHIMMER
    };
    inline constexpr int LIGHT_PATTERN_COUNT = static_cast<int>(LightPattern::FIRE_SHIMMER) + 1;

    // The quality of a bake (S105 R26)
    enum class LightBakeQuality : uint8_t {
        PREVIEW,  // 1 sample a texel, no bounce light
        FINAL     // 16 samples a texel, bounce light
    };

    // Lighting window > Light Probes (docs/specs/baked-probes-and-indirect.md R10): which probes a bake
    // places. Stored as ints: append only.
    enum class LightProbeBakeMode : uint8_t {
        OFF,     // no light probes
        GROUPS,  // the Light Probe Groups' grids alone
        AUTO     // a sparse grid over the bake's bounds, plus the groups
    };

    // Mesh > Lighting > Light Probes (R16, Unity's MeshRenderer.lightProbeUsage). Stored as ints: append only.
    enum class LightProbeUsage : int {
        BLEND_PROBES,   // a moving mesh takes its ambient from the probes near it
        OFF             // it keeps the scene ambient
    };

    // The limits of the scene's bake settings (S105 R83; SceneSettings holds the values)
    namespace bakedlighting {
        inline constexpr float MIN_TEXELS_PER_METER = 1.0f;
        inline constexpr float MAX_TEXELS_PER_METER = 256.0f;
        inline constexpr int MAX_PAGES = 8;                 // atlas pages of one bake (R20)
        inline constexpr int RECEIVER_PADDING = 2;          // texels around a receiver's square (R20)
        inline constexpr int MIN_RECEIVER_SIZE = 4;         // texels a side (R20)
        inline constexpr int MAX_MASK_CHANNELS = 16;        // overlapping Mixed lights at a texel (R22)
        inline constexpr int MAX_BOUNCE_CHANNELS = 8;       // overlapping bounce lights at a texel (R47)
        inline constexpr int MAX_DEPTH_ATLAS_SIZE = 2048;   // texels a side (R37)
        inline constexpr int FINAL_SAMPLES = 16;            // visibility rays a texel and light (R21)
        inline constexpr int PREVIEW_SAMPLES = 1;
        inline constexpr float POSITION_TOLERANCE = 0.01f;  // metres a baked light may sit off its baked place (R11)

        // docs/specs/baked-probes-and-indirect.md R1, R10, R23
        inline constexpr int MAX_INDIRECT_BOUNCES = 4;
        inline constexpr int MIN_SKY_SAMPLES = 16;
        inline constexpr int MAX_SKY_SAMPLES = 1024;
        inline constexpr float MIN_INDIRECT_RESOLUTION = 0.5f;   // gather points a metre
        inline constexpr float MAX_INDIRECT_RESOLUTION = 32.0f;
        inline constexpr float MIN_PROBE_SPACING = 0.5f;         // metres
        inline constexpr float MAX_PROBE_SPACING = 16.0f;
        inline constexpr int MIN_MAX_PROBES = 64;
        inline constexpr int MAX_MAX_PROBES = 16384;
        inline constexpr int MIN_REFLECTION_BOUNCES = 1;
        inline constexpr int MAX_REFLECTION_BOUNCES = 3;
        inline constexpr int PROBE_BLEND_COUNT = 8;              // probes a renderer blends (R17)
    }

}

#endif
