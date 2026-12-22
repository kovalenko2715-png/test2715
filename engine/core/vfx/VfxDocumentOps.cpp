// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxDocumentOps.h"

#include "VfxLayerFields.h"
#include "VfxPaths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    void opsIssue(std::vector<Issue>& issues, bool error, const char* code, const std::string& path, const std::string& layer,
                  const std::string& message){
        Issue issue;
        issue.error = error;
        issue.code = code;
        issue.path = path;
        issue.layer = layer;
        issue.message = message;
        issues.push_back(std::move(issue));
    }

    // a number as a person writes it: 1.5, not 1.500000
    std::string vfxOpsNumber(float value){
        char text[32];
        std::snprintf(text, sizeof(text), "%g", (double)value);
        return text;
    }

    std::string opsQuoted(const std::string& text){
        return "\"" + text + "\"";
    }

    std::string opsLayerName(const Layer& layer){
        return opsQuoted(layer.name.empty() ? layer.id : layer.name);
    }

    template<class T>
    std::string opsUniqueId(const OrderedMap<T>& map, std::string_view prefix){
        const std::string base = prefix.empty() ? std::string("id") : std::string(prefix);
        for (size_t n = 1;; n++){
            const std::string id = base + std::to_string(n);
            if (!map.contains(id))
                return id;
        }
    }

    // A placement on a layer drawn in screen space does nothing (R18): the message names the fix
    const char* opsScreenPlacementMessage(const Layer& layer){
        switch (layer.type){
            case LayerType::Screen:
                return "Screen layers draw on the screen and have no placement: remove it.";
            case LayerType::Overlay:
                if (tokenOf(layer, "anchor") != "world")
                    return "A Screen-anchored Overlay ignores its placement: set Anchor to World to place it in the scene, or remove the placement.";
                return nullptr;
            case LayerType::Lettering:
                if (tokenOf(layer, "space") == "screen")
                    return "Screen-space Lettering ignores its placement: set Space to World to place it in the scene, or remove the placement.";
                return nullptr;
            default:
                return nullptr;
        }
    }

    bool opsExposableKindFits(ExposedType type, const FieldDesc& field){
        switch (type){
            case ExposedType::Float:
                return field.type == FieldType::Number || field.type == FieldType::Int || field.type == FieldType::Vector2 ||
                       field.type == FieldType::Vector3;
            case ExposedType::Color:
                return field.type == FieldType::Color;
            case ExposedType::Gradient:
                return false;
        }
        return false;
    }

    void opsValidateExposed(const VfxDocument& doc, std::vector<Issue>& issues){
        for (const auto& entry : doc.exposed){
            const Exposed& e = entry.value;
            const std::string base = "exposed." + entry.id;
            if (!e.unknownType.empty())
                continue;
            if (e.type == ExposedType::Gradient){
                if (!doc.gradients.contains(e.role))
                    opsIssue(issues, false, "missing_role", base + ".role", "",
                             "exposed " + opsQuoted(entry.id) + " replaces the gradient role " + opsQuoted(e.role) +
                             ", which the document does not have: add it to gradients or pick another role");
                continue;
            }
            for (size_t i = 0; i < e.targets.size(); i++){
                const ExposedTarget& target = e.targets[i];
                const std::string at = base + ".targets[" + std::to_string(i) + "]";
                const Layer* layer = doc.layers.find(target.layer);
                if (!layer || !layer->known()){
                    opsIssue(issues, false, "exposed_target_missing", at + ".layer", target.layer,
                             "exposed " + opsQuoted(entry.id) + " targets the layer " + opsQuoted(target.layer) + ", which the document does not have");
                    continue;
                }
                const FieldDesc* field = findField(layer->type, target.field);
                if (!field || !field->has(FieldFlag_Exposable) || !opsExposableKindFits(e.type, *field)){
                    opsIssue(issues, false, "exposed_target_missing", at + ".field", target.layer,
                             "exposed " + opsQuoted(entry.id) + " targets " + opsQuoted(target.field) + ", which is not an exposable " +
                             exposedTypeKey(e.type) + " field of " + layerTypeLabel(layer->type) + " layers");
                }
            }
        }
    }

    void opsValidateFieldRefs(const VfxDocument& doc, const Layer& layer, const std::string& base, std::vector<Issue>& issues){
        for (const FieldDesc& field : fieldsOf(layer.type)){
            const auto it = layer.values.find(field.key);
            if (it == layer.values.end())
                continue;
            const std::string* token = std::get_if<std::string>(&it->second);
            if (!token || token->empty())
                continue;
            if (field.type == FieldType::PathRef && !doc.paths.contains(*token)){
                opsIssue(issues, false, "missing_path", base + "." + field.key, layer.id,
                         opsLayerName(layer) + " " + field.label + " names the path " + opsQuoted(*token) +
                         ", which the document does not have: pick one of its paths, or use Draw Path");
            }else if ((field.type == FieldType::RoleRef || field.type == FieldType::Gradient) && !doc.gradients.contains(*token)){
                opsIssue(issues, false, "missing_role", base + "." + field.key, layer.id,
                         opsLayerName(layer) + " " + field.label + " names the gradient role " + opsQuoted(*token) +
                         ", which the document does not have: add it to gradients, or pick another role");
            }
        }
    }

    void opsValidateLayer(const VfxDocument& doc, const std::string& id, const Layer& layer, std::vector<Issue>& issues){
        const std::string base = "layers." + id;
        if (layer.id != id)
            opsIssue(issues, false, "layer_id_mismatch", base, id, "the layer's id " + opsQuoted(layer.id) + " is not its key " + opsQuoted(id));
        if (!layer.known()){
            opsIssue(issues, false, "unknown_type", base + ".type", id,
                     "the layer type " + opsQuoted(layer.unknownType) + " is not known to this build: the layer is kept and not drawn");
            return;
        }
        if (layer.start.attached() && !doc.markers.contains(layer.start.marker)){
            opsIssue(issues, false, "missing_marker", base + ".start.at", id,
                     opsLayerName(layer) + " starts at the marker " + opsQuoted(layer.start.marker) +
                     ", which the document does not have: it starts at its offset from 0 until the marker is added");
        }
        if (layer.hasDuration && !(layer.duration > 0.0f && std::isfinite(layer.duration))){
            opsIssue(issues, true, "bad_duration", base + ".duration", id, opsLayerName(layer) + " needs a duration above 0 seconds");
        }else{
            const float start = resolveStart(doc, layer);
            const float end = layerEnd(doc, layer);
            if (end <= 0.0f || start >= doc.duration){
                opsIssue(issues, false, "layer_out_of_range", base + ".start", id,
                         opsLayerName(layer) + " plays outside the effect's 0 to " + vfxOpsNumber(doc.duration) +
                         " seconds and is never seen: move it inside, or lengthen the effect");
            }
        }

        if (layer.hasPlacement){
            const Placement& p = layer.placement;
            if (!p.path.empty() && !doc.paths.contains(p.path)){
                opsIssue(issues, false, "missing_path", base + ".placement.path", id,
                         opsLayerName(layer) + " is placed on the path " + opsQuoted(p.path) +
                         ", which the document does not have: pick one of its paths, or use Draw Path");
            }
            if (const char* message = opsScreenPlacementMessage(layer))
                opsIssue(issues, false, "screen_placement", base + ".placement", id, message);
            if (layer.type == LayerType::Particles && placementMode(p) == PlacementMode::Travelling){
                opsIssue(issues, true, "particles_travelling", base + ".placement", id,
                         opsLayerName(layer) + ": a Particles layer cannot travel along a path (its emitter never moves). "
                         "Pin it with \"at\" (0 to 1), or emit along the path: set the layer's Path to " + opsQuoted(p.path) +
                         " and give the emitter the Path shape.");
            }
        }

        if (layer.type == LayerType::Ribbon){
            if (!layer.hasPlacement || layer.placement.path.empty())
                opsIssue(issues, false, "ribbon_needs_path", base + ".placement.path", id, "A Ribbon needs a path. Pick one, or use Draw Path.");
            const uint32_t vertices = ribbonVertexCount(layer);
            if (vertices > kRibbonMaxVertices){
                const int strands = (int)numberOf(layer, "strands");
                const int segments = (int)numberOf(layer, "segments");
                opsIssue(issues, true, "ribbon_vertex_cap", base, id,
                         opsLayerName(layer) + " needs " + std::to_string(vertices) + " vertices (Strands " + std::to_string(strands) +
                         " x (Segments " + std::to_string(segments) + " + 1) x 2), more than " + std::to_string(kRibbonMaxVertices) +
                         ": lower Strands or Segments");
            }
        }

        if (layer.type == LayerType::Particles){
            const bool hasEffect = !layer.effect.empty();
            const bool hasInline = !layer.inlineEmitter.is_null();
            if (!hasEffect && !hasInline)
                opsIssue(issues, false, "particles_emitter", base, id,
                         opsLayerName(layer) + " has no emitter: set effect (a .particles file) or inline (one emitter)");
            else if (hasEffect && hasInline)
                opsIssue(issues, false, "particles_emitter", base, id,
                         opsLayerName(layer) + " has both an effect and an inline emitter: keep one");
        }

        opsValidateFieldRefs(doc, layer, base, issues);
    }

}

bool markerTime(const VfxDocument& doc, std::string_view marker, float& out){
    const Marker* m = doc.markers.find(marker);
    if (!m)
        return false;
    out = m->time;
    return true;
}

float resolveStart(const VfxDocument& doc, const Layer& layer){
    if (!layer.start.attached())
        return layer.start.seconds;
    float time = 0.0f;
    markerTime(doc, layer.start.marker, time);
    return time + layer.start.offset;
}

float layerDuration(const Layer& layer){
    return layer.hasDuration ? layer.duration : layerDefaultDuration(layer.type);
}

float layerEnd(const VfxDocument& doc, const Layer& layer){
    return resolveStart(doc, layer) + layerDuration(layer);
}

std::vector<const Layer*> orderedLayers(const VfxDocument& doc){
    std::vector<const Layer*> layers;
    layers.reserve(doc.layers.size());
    for (const auto& entry : doc.layers)
        layers.push_back(&entry.value);
    std::stable_sort(layers.begin(), layers.end(), [](const Layer* a, const Layer* b){ return a->order < b->order; });
    return layers;
}

std::string uniqueLayerId(const VfxDocument& doc, std::string_view prefix){
    return opsUniqueId(doc.layers, prefix);
}

std::string uniquePathId(const VfxDocument& doc, std::string_view prefix){
    return opsUniqueId(doc.paths, prefix);
}

uint32_t ribbonVertexCount(const Layer& layer){
    if (!layer.known() || layer.type != LayerType::Ribbon)
        return 0;
    const float strands = std::max(numberOf(layer, "strands"), 0.0f);
    const float segments = std::max(numberOf(layer, "segments"), 0.0f);
    return (uint32_t)strands * ((uint32_t)segments + 1u) * 2u;
}

bool validate(const VfxDocument& doc, std::vector<Issue>& issues){
    const size_t first = issues.size();
    if (!(doc.duration > 0.0f && std::isfinite(doc.duration)))
        opsIssue(issues, true, "bad_duration", "duration", "", "the effect needs a duration above 0 seconds");

    for (const auto& entry : doc.markers){
        if (entry.value.time < 0.0f || entry.value.time > doc.duration){
            opsIssue(issues, false, "marker_out_of_range", "markers." + entry.id, "",
                     "the marker " + opsQuoted(entry.id) + " is outside the effect's 0 to " + vfxOpsNumber(doc.duration) + " seconds");
        }
    }

    for (const auto& entry : doc.paths){
        const Path& path = entry.value;
        const std::string base = "paths." + entry.id;
        if (path.isTemplate()){
            if (!findPathTemplate(path.templateKey)){
                opsIssue(issues, false, "unknown_template", base + ".template", "",
                         "the path template " + opsQuoted(path.templateKey) + " is not known to this build: the path is empty");
            }
        }else if (path.spline.knotCount() < spline::SplineData::MIN_KNOTS){
            opsIssue(issues, false, "degenerate_path", base + ".knots", "",
                     "the path " + opsQuoted(entry.id) + " has fewer than 2 knots, so nothing follows it: add knots, or use a template");
        }
    }

    opsValidateExposed(doc, issues);

    for (const auto& entry : doc.layers)
        opsValidateLayer(doc, entry.id, entry.value, issues);

    for (size_t i = first; i < issues.size(); i++){
        if (issues[i].error)
            return false;
    }
    return true;
}

}  // namespace jasperengine::vfx
