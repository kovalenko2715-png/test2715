// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R2, R3, R10, R64, R91)
// - Purpose: the analytic timing table of a Visual Effect, read from the document alone (no
//   evaluation, no simulation): per layer its resolved bar (start, end), the window it can draw in
//   (`active`), and for a Particles layer the window its emitter emits in and the tail its particles
//   outlive emission by (the Timeline's thin tail, R64). get_vfx returns it as JSON (toJson), the
//   effect report reads it for its `active` rows and its analytic checks.
// - Particles (R10): the layer's start offsets the emitter's clock and, when the layer has a duration,
//   emission stops at that local time; the layer is live until its last particle dies. The emitter's
//   own times come from ParticleEffectTiming on the inline emitter (its `overrides` applied) or the
//   referenced `.particles` file, so a sub-emitter's lifetime is part of the tail.
// - A looping emitter without a layer duration emits for ever: its emission end and active end are
//   infinite (null in JSON); its tail is still finite.
// - An Occluder with Always On is active over the whole clip (VfxEvaluator.h).
// - Thread-safety: pure functions; the default resolver reads ParticleEffectLibrary (main thread).

#pragma once

#include "particles/ParticleEffect.h"
#include "util/ParticleEffectTiming.h"
#include "vfx/VfxDocument.h"

#include "json.hpp"

#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    struct VfxTimingRow {
        std::string id;
        std::string name;
        vfx::LayerType type = vfx::LayerType::Ribbon;
        bool enabled = true;
        std::string marker;         // the marker the start is attached to, "" for none
        float offset = 0.0f;        // seconds after the marker
        bool markerMissing = false; // attached to a marker the document lacks (it counts as time 0)
        float start = 0.0f;         // the bar, seconds of the clip (markers resolved)
        float end = 0.0f;           // start + duration
        float activeStart = 0.0f;   // when it can draw
        float activeEnd = 0.0f;     // until when (infinite: for ever)

        // Particles
        bool particles = false;
        bool emitterMissing = false;    // no emitter, or the emitter does not read
        std::string emitterError;
        std::string effect;             // the referenced .particles, "" for inline
        bool looping = false;
        bool analytic = false;          // the emitter runs in Analytic mode (exact seeks)
        float emitStart = 0.0f;         // the first emission, seconds of the clip
        float emitEnd = 0.0f;           // the last (infinite: for ever)
        float tail = 0.0f;              // seconds the particles outlive emission (the longest lifetime chain)
        float lifetimeMin = 0.0f;       // the root emitter's Start Lifetime range
        float lifetimeMax = 0.0f;
        // the emitter and its sub-emitter children, times in the clip's seconds
        std::vector<ParticleTimingRow> emitterRows;

        static constexpr float kForever = std::numeric_limits<float>::infinity();
    };

    struct VfxTiming {
        float duration = 1.0f;
        bool loop = false;
        std::vector<VfxTimingRow> rows;     // draw order (orderedLayers), layers of unknown type left out
        // the latest finite time of the rows, at least the duration (a timeline's default span)
        float span = 1.0f;

        const VfxTimingRow* find(const std::string& id) const;
    };

    // R43, R59: the seconds one whole run lasts, what a still's busiest frame, a hover strip and a
    // bake's default range cover: a loop's duration; a one-shot's duration or, when later, its
    // span (its layers' last drawn time, a Particles layer's last particle, which a one-shot plays
    // out; a stream that never ends counts two of its lifetimes)
    double vfxRunEnd(const VfxTiming& timing);

    class VfxTimingTable {
    public:
        // a referenced .particles' document (null: unreadable); the default reads ParticleEffectLibrary
        using Resolver = ParticleEffectTiming::Resolver;

        // The emitter a Particles layer plays: its inline one, or its file's, with the layer's
        // `overrides` merge patch applied. False with `error` when it has none or it does not read.
        static bool emitterOf(const vfx::Layer& layer, const Resolver& resolve, particles::ParticleEffectDocument& out, std::string& error);
        // The emitter as the layer plays it (R10): with a layer duration, emission stops at that local
        // time (the emitter no longer loops); without one, the emitter unchanged
        static particles::ParticleEffectDocument asPlayed(const vfx::Layer& layer, const particles::ParticleEffectDocument& emitter);

        static VfxTiming compute(const vfx::VfxDocument& doc, const Resolver& resolve = {});

        // {duration, loop, span, rows: [{id, name, type, enabled, start, end, active: [start, end],
        // marker?: {id, offset, missing?}, particles?: {effect, looping, analytic, emit: [start, end],
        // tail, lifetime: [min, max], emitters: ParticleEffectTiming rows, missing?}}]};
        // infinite times are null
        static nlohmann::ordered_json toJson(const VfxTiming& timing);
    };

}
