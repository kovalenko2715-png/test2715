// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxTiming.h"

#include "particles/ParticleEffectCodec.h"
#include "particles/ParticleEffectLibrary.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    using VfxTimingJson = nlohmann::ordered_json;

    VfxTimingJson vfxTimingTime(float t) {
        return std::isinf(t) ? VfxTimingJson(nullptr) : VfxTimingJson(particles::ParticleEffectCodec::jsonFloat(t));
    }

    float vfxTimingShift(float t, float by) {
        return std::isinf(t) ? t : t + by;
    }

    // the latest end of the rows (infinite when one emits for ever)
    float vfxTimingLatestEnd(const std::vector<ParticleTimingRow>& rows) {
        float latest = 0.0f;
        for (const ParticleTimingRow& row : rows) latest = std::max(latest, row.end);
        return latest;
    }

    void vfxTimingParticles(const vfx::Layer& layer, const vfxedit::VfxTimingTable::Resolver& resolve, vfxedit::VfxTimingRow& row) {
        row.particles = true;
        row.effect = layer.effect;
        particles::ParticleEffectDocument emitter;
        if (!vfxedit::VfxTimingTable::emitterOf(layer, resolve, emitter, row.emitterError)) {
            row.emitterMissing = true;
            row.emitStart = row.emitEnd = row.start;
            return;
        }
        row.looping = emitter.looping;
        row.analytic = emitter.simulationMode == particles::SimulationMode::Analytic;

        particles::ParticleEffectDocument played = vfxedit::VfxTimingTable::asPlayed(layer, emitter);
        ParticleTimingSystem system;
        system.name = row.name;
        system.effect = layer.effect;
        system.document = &played;
        std::vector<ParticleTimingRow> rows = ParticleEffectTiming::compute({system}, resolve);
        if (rows.empty()) {
            row.emitterMissing = true;
            row.emitterError = "the emitter has no timing";
            row.emitStart = row.emitEnd = row.start;
            return;
        }
        const ParticleTimingRow& root = rows.front();
        row.lifetimeMin = root.lifetimeMin;
        row.lifetimeMax = root.lifetimeMax;
        const float latest = vfxTimingLatestEnd(rows);
        if (!std::isinf(latest)) {
            row.tail = std::max(0.0f, latest - root.emitEnd);
        } else {
            // a looping stream: the tail of one emission, from the same emitter played once
            particles::ParticleEffectDocument once = played;
            once.looping = false;
            ParticleTimingSystem single = system;
            single.document = &once;
            const std::vector<ParticleTimingRow> onceRows = ParticleEffectTiming::compute({single}, resolve);
            if (!onceRows.empty()) row.tail = std::max(0.0f, vfxTimingLatestEnd(onceRows) - onceRows.front().emitEnd);
        }
        row.emitStart = row.start + root.start;
        row.emitEnd = vfxTimingShift(root.emitEnd, row.start);
        row.activeStart = row.emitStart;
        row.activeEnd = vfxTimingShift(latest, row.start);
        for (ParticleTimingRow& child : rows) {
            child.start += row.start;
            child.startMax += row.start;
            child.emitEnd = vfxTimingShift(child.emitEnd, row.start);
            child.end = vfxTimingShift(child.end, row.start);
            for (float& t : child.bursts) t += row.start;
        }
        row.emitterRows = std::move(rows);
    }

}

const vfxedit::VfxTimingRow* vfxedit::VfxTiming::find(const std::string& id) const {
    for (const VfxTimingRow& row : rows) {
        if (row.id == id) return &row;
    }
    return nullptr;
}

bool vfxedit::VfxTimingTable::emitterOf(const vfx::Layer& layer, const Resolver& resolve, particles::ParticleEffectDocument& out, std::string& error) {
    if (layer.type != vfx::LayerType::Particles) {
        error = "not a Particles layer";
        return false;
    }
    std::vector<particles::Diagnostic> diagnostics;
    if (layer.inlineEmitter.is_object()) {
        out = particles::ParticleEffectDocument();
        if (!particles::ParticleEffectCodec::fromJson(layer.inlineEmitter, out, diagnostics) || particles::ParticleEffectCodec::hasErrors(diagnostics)) {
            error = "its inline emitter does not read: " + particles::ParticleEffectCodec::format(diagnostics);
            return false;
        }
    } else if (!layer.effect.empty()) {
        const particles::ParticleEffectDocument* document = nullptr;
        if (resolve) document = resolve(layer.effect);
        else document = particles::ParticleEffectLibrary::get(layer.effect).document.get();
        if (!document) {
            error = "its emitter " + layer.effect + " does not read";
            return false;
        }
        out = *document;
    } else {
        error = "it has no emitter (neither effect nor inline)";
        return false;
    }
    if (layer.overrides.is_object() && !layer.overrides.empty()) {
        diagnostics.clear();
        if (!particles::ParticleEffectCodec::applyMergePatch(out, layer.overrides, diagnostics)) {
            error = "its overrides do not apply: " + particles::ParticleEffectCodec::format(diagnostics);
            return false;
        }
    }
    return true;
}

particles::ParticleEffectDocument vfxedit::VfxTimingTable::asPlayed(const vfx::Layer& layer, const particles::ParticleEffectDocument& emitter) {
    particles::ParticleEffectDocument played = emitter;
    if (layer.hasDuration) {
        float delayLo = 0.0f, delayHi = 0.0f;
        emitter.startDelay.range(delayLo, delayHi);
        const float stopAt = std::max(0.0f, layer.duration - std::max(0.0f, std::max(delayLo, delayHi)));
        played.duration = emitter.looping ? stopAt : std::min(emitter.duration, stopAt);
        played.looping = false;
    }
    return played;
}

double vfxedit::vfxRunEnd(const VfxTiming& timing) {
    if (timing.loop || !std::isfinite(timing.span)) return (double)timing.duration;
    return (double)std::max(timing.duration, timing.span);
}

vfxedit::VfxTiming vfxedit::VfxTimingTable::compute(const vfx::VfxDocument& doc, const Resolver& resolve) {
    VfxTiming timing;
    timing.duration = doc.duration;
    timing.loop = doc.loop;
    timing.span = doc.duration;
    for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
        if (!layer->known()) continue;
        VfxTimingRow row;
        row.id = layer->id;
        row.name = layer->name.empty() ? layer->id : layer->name;
        row.type = layer->type;
        row.enabled = layer->enabled;
        if (layer->start.attached()) {
            float markerAt = 0.0f;
            row.marker = layer->start.marker;
            row.offset = layer->start.offset;
            row.markerMissing = !vfx::markerTime(doc, layer->start.marker, markerAt);
        }
        row.start = vfx::resolveStart(doc, *layer);
        row.end = vfx::layerEnd(doc, *layer);
        row.activeStart = row.start;
        row.activeEnd = row.end;
        if (layer->type == vfx::LayerType::Occluder && vfx::boolOf(*layer, "alwaysOn")) {
            row.activeStart = std::min(0.0f, row.start);
            row.activeEnd = std::max(doc.duration, row.end);
        }
        if (layer->type == vfx::LayerType::Particles) vfxTimingParticles(*layer, resolve, row);

        timing.span = std::max(timing.span, row.end);
        if (!std::isinf(row.activeEnd)) timing.span = std::max(timing.span, row.activeEnd);
        // a stream that never ends shows two of its lifetimes
        else timing.span = std::max(timing.span, row.emitStart + std::max(row.tail, row.lifetimeMax) * 2.0f);
        timing.rows.push_back(std::move(row));
    }
    return timing;
}

nlohmann::ordered_json vfxedit::VfxTimingTable::toJson(const VfxTiming& timing) {
    VfxTimingJson rows = VfxTimingJson::array();
    for (const VfxTimingRow& row : timing.rows) {
        VfxTimingJson item = {
            {"id", row.id},
            {"name", row.name},
            {"type", vfx::layerTypeKey(row.type)},
            {"enabled", row.enabled},
            {"start", vfxTimingTime(row.start)},
            {"end", vfxTimingTime(row.end)},
            {"active", {vfxTimingTime(row.activeStart), vfxTimingTime(row.activeEnd)}},
        };
        if (!row.marker.empty()) {
            item["marker"] = {{"id", row.marker}, {"offset", vfxTimingTime(row.offset)}};
            if (row.markerMissing) item["marker"]["missing"] = true;
        }
        if (row.particles) {
            VfxTimingJson p = {{"effect", row.effect}};
            if (row.emitterMissing) {
                p["missing"] = true;
                p["error"] = row.emitterError;
            } else {
                p["looping"] = row.looping;
                p["analytic"] = row.analytic;
                p["emit"] = {vfxTimingTime(row.emitStart), vfxTimingTime(row.emitEnd)};
                p["tail"] = vfxTimingTime(row.tail);
                p["lifetime"] = {vfxTimingTime(row.lifetimeMin), vfxTimingTime(row.lifetimeMax)};
                p["emitters"] = ParticleEffectTiming::toJson(row.emitterRows)["rows"];
            }
            item["particles"] = p;
        }
        rows.push_back(item);
    }
    return {{"duration", vfxTimingTime(timing.duration)}, {"loop", timing.loop}, {"span", vfxTimingTime(timing.span)}, {"rows", rows}};
}
