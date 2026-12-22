// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R87, AC32)
// - Purpose: Variations: a seeded variant of a Visual Effect (edit_vfx's randomize, the Designer's
//   grid of nine).
// - Layer fields: every field whose FieldDesc::variation is not 0 is multiplied by
//   1 + u * variation * amount, u = a hash of (seed, layer id, field key) in [-1, 1): one factor per
//   field (a vector's components keep their proportions), so zero stays zero, then clamped to the
//   field's hard range (and rounded for an Int). Seed-flagged fields take a new seed from 1 to 98.
//   Colours, timing, placement, paths and curves are never touched: the tables give them no
//   variation.
// - Particles layers (inline emitters only; a referenced .particles is not read here): the layer's
//   `overrides` merge patch (the keyed form ParticleEffectCodec::applyMergePatch takes) gains the
//   varied values of this short list, each read from the override already there, else the
//   inline emitter (a value the emitter leaves at its default is not varied):
//     main.startSpeed 20%, main.startSize 18%, main.startLifetime 12% (at least 0.001),
//     emission.rateOverTime 15%, emission.bursts[].count 15% (whole, at least 1 when it was),
//     shape.radius 20%.
//   A number is scaled; a {mode, constant, constantMax} value has those two scaled. An emitter
//   with a fixed seed (not 0) is re-seeded through overrides.seed.
// - Locks and filters name a field by key ("width"), by layer ("<layer id>.width"), or a whole
//   layer ("<layer id>"); particle fields by their key ("startSpeed"). `fields`, when not empty,
//   limits the change to those names.
// - Determinism: the same document, seed, amount and locks give the same bytes; the hash is
//   vfx::hashFloat (VfxRandom.h), so adding a layer never changes another layer's variant.
// - Thread-safety: pure functions.

#pragma once

#include "vfx/VfxDocument.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // one emitter value Variations vary
    struct VfxParticleVariation {
        const char* module;         // "main", "emission", "shape"
        const char* key;            // "startSpeed"; "bursts" means every burst's count
        float variation;            // the +/- fraction
    };
    const std::vector<VfxParticleVariation>& vfxParticleVariations();

    struct VfxVariationOptions {
        uint32_t seed = 1;
        float amount = 1.0f;                    // scales every field's variation (0: none)
        std::vector<std::string> fields;        // only these (empty: all)
        std::vector<std::string> locked;        // never these
    };

    // the variant (the input is not changed)
    vfx::VfxDocument randomize(const vfx::VfxDocument& doc, const VfxVariationOptions& options);
    vfx::VfxDocument randomize(const vfx::VfxDocument& doc, uint32_t seed, float amount, const std::vector<std::string>& locked);

    // `count` distinct non-zero seeds for a grid of variants of `doc` from `baseSeed` (the
    // Designer shows nine): the same document and base seed give the same seeds
    std::vector<uint32_t> variationGrid(const vfx::VfxDocument& doc, uint32_t baseSeed, size_t count = 9);

}
