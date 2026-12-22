// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// add_layer's defaults (the active path, an Arc for a Ribbon with none, Overlay and Lettering at
// the playhead unless 0.3 s from the end, unique "Base 2" names, the new layer on top) follow
// VFX.LAB js/editor.js addLayer() and uniqueName(), MIT, (c) 2026 Spellbound Labs (NOTICE.md,
// "Visual Effects").

#include "VfxOps.h"

#include "VfxColorScheme.h"
#include "VfxStroke.h"
#include "VfxVariations.h"

#include "math/CurveJson.h"
#include "util/NearestName.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxPaths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace jasperengine::editor::vfxedit {

namespace {

    // R70: an Overlay or Lettering layer starts at 0 instead of the playhead this close to the end
    constexpr float VFX_OPS_LATE_START = 0.3f;
    // the shortest bar a fit or a clamp leaves
    constexpr float VFX_OPS_MIN_DURATION = 0.05f;
    // a refusal lists at most this many valid names
    constexpr size_t VFX_OPS_MAX_LISTED = 40;
    // TitleSfx's animation name: what a title from an sfx template plays
    constexpr const char* VFX_OPS_SFX_ANIMATION = "SFX";
    constexpr const char* VFX_OPS_SFX_FAMILY = "sfx/";

    std::string vfxOpsFormat(float value){
        char text[32];
        std::snprintf(text, sizeof(text), "%g", (double)value);
        return text;
    }

    std::string vfxOpsQuoted(const std::string& text){
        return "\"" + text + "\"";
    }

    struct VfxOpsRun {
        vfx::VfxDocument& doc;
        const VfxOpContext& ctx;
        VfxOpResult& result;
        int index = 0;
        std::string op;

        bool fail(const char* code, const std::string& field, const std::string& message, std::vector<std::string> valid = {},
                  const std::string& typed = std::string()){
            VfxOpError& e = result.error;
            e.opIndex = index;
            e.op = op;
            e.field = field;
            e.code = code;
            e.message = message;
            e.validHere = std::move(valid);
            e.nearest = typed.empty() ? std::string() : NearestIdentifier(typed, e.validHere);
            return false;
        }

        void note(const std::string& field, const std::string& text){
            result.notes.push_back("ops[" + std::to_string(index) + "] " + (field.empty() ? std::string() : field + ": ") + text);
        }
    };

    using VfxOpsHandler = bool (*)(VfxOpsRun&, const vfx::Json&);

    // ---------------------------------------------------------------- reading op members

    const vfx::Json* vfxOpsGet(const vfx::Json& op, const char* key){
        const auto it = op.find(key);
        return it == op.end() ? nullptr : &*it;
    }

    bool vfxOpsMembers(VfxOpsRun& run, const vfx::Json& op, std::initializer_list<const char*> allowed){
        for (auto it = op.begin(); it != op.end(); ++it){
            if (it.key() == "op") continue;
            bool known = false;
            for (const char* a : allowed){
                if (it.key() == a) known = true;
            }
            if (!known){
                std::vector<std::string> valid(allowed.begin(), allowed.end());
                return run.fail("unknown_member", it.key(), run.op + " has no member " + vfxOpsQuoted(it.key()) + ".", std::move(valid), it.key());
            }
        }
        return true;
    }

    // a non-empty string member; absent is fine unless required
    bool vfxOpsString(VfxOpsRun& run, const vfx::Json& op, const char* key, bool required, std::string& out){
        const vfx::Json* v = vfxOpsGet(op, key);
        if (!v){
            if (required) return run.fail("missing", key, run.op + " needs " + vfxOpsQuoted(key) + ".");
            return true;
        }
        if (!v->is_string() || v->get<std::string>().empty())
            return run.fail("bad_value", key, std::string(key) + " is a non-empty string.");
        out = v->get<std::string>();
        return true;
    }

    bool vfxOpsNumber(VfxOpsRun& run, const vfx::Json& v, const std::string& field, float& out){
        if (!v.is_number() || !std::isfinite(v.get<double>()))
            return run.fail("bad_value", field, field + " is a number.");
        out = v.get<float>();
        return true;
    }

    bool vfxOpsStrings(VfxOpsRun& run, const vfx::Json& v, const std::string& field, std::vector<std::string>& out){
        out.clear();
        if (!v.is_array())
            return run.fail("bad_value", field, field + " is an array of strings.");
        for (const vfx::Json& e : v){
            if (!e.is_string())
                return run.fail("bad_value", field, field + " is an array of strings.");
            out.push_back(e.get<std::string>());
        }
        return true;
    }

    // exactly one of the members
    bool vfxOpsOneOf(VfxOpsRun& run, const vfx::Json& op, std::initializer_list<const char*> members, std::string& which){
        which.clear();
        int count = 0;
        for (const char* m : members){
            if (op.contains(m)){
                which = m;
                count++;
            }
        }
        if (count == 1) return true;
        std::string list;
        for (const char* m : members) list += (list.empty() ? "" : " or ") + vfxOpsQuoted(m);
        return run.fail(count == 0 ? "missing" : "bad_value", count == 0 ? std::string(*members.begin()) : which,
                        run.op + " takes one of " + list + ".", std::vector<std::string>(members.begin(), members.end()));
    }

    // ---------------------------------------------------------------- names and ids

    std::vector<std::string> vfxOpsTypeKeys(){
        std::vector<std::string> keys;
        for (size_t i = 0; i < (size_t)vfx::LayerType::Count; i++)
            keys.push_back(vfx::layerTypeKey((vfx::LayerType)i));
        return keys;
    }

    template<class T>
    std::vector<std::string> vfxOpsIds(const vfx::OrderedMap<T>& map){
        std::vector<std::string> ids;
        for (const auto& e : map) ids.push_back(e.id);
        return ids;
    }

    // `base` when no entry has it, else base2, base3...
    template<class T>
    std::string vfxOpsFreshId(const vfx::OrderedMap<T>& map, const std::string& base){
        const std::string stem = base.empty() ? std::string("id") : base;
        if (!map.contains(stem)) return stem;
        for (size_t n = 2;; n++){
            const std::string id = stem + std::to_string(n);
            if (!map.contains(id)) return id;
        }
    }

    int vfxOpsTopOrder(const vfx::VfxDocument& doc){
        int top = -1;
        for (const auto& e : doc.layers) top = std::max(top, e.value.order);
        return top + 1;
    }

    // the layer names in draw order, a repeated name as "id:<id>"
    std::vector<std::string> vfxOpsLayerNames(const vfx::VfxDocument& doc){
        std::vector<std::string> names;
        std::map<std::string, int> counts;
        for (const auto& e : doc.layers) counts[e.value.name]++;
        for (const vfx::Layer* layer : vfx::orderedLayers(doc))
            names.push_back(counts[layer->name] == 1 && !layer->name.empty() ? layer->name : "id:" + layer->id);
        return names;
    }

    std::string vfxOpsLowerAscii(std::string_view text){
        std::string out(text);
        for (char& c : out){
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        }
        return out;
    }

    enum class VfxOpsMiss : uint8_t { None, Unknown, Ambiguous };

    const vfx::Layer* vfxOpsLookup(const vfx::VfxDocument& doc, std::string_view ref, VfxOpsMiss& miss, std::vector<std::string>& matches){
        miss = VfxOpsMiss::None;
        matches.clear();
        if (ref.substr(0, 3) == "id:"){
            if (const vfx::Layer* l = doc.layers.find(ref.substr(3))) return l;
            miss = VfxOpsMiss::Unknown;
            return nullptr;
        }
        if (const vfx::Layer* l = doc.layers.find(ref)) return l;
        for (int pass = 0; pass < 2; pass++){
            const vfx::Layer* found = nullptr;
            for (const auto& e : doc.layers){
                const bool same = pass == 0 ? e.value.name == ref : vfxOpsLowerAscii(e.value.name) == vfxOpsLowerAscii(ref);
                if (same){
                    found = &e.value;
                    matches.push_back("id:" + e.id);
                }
            }
            if (matches.size() == 1) return found;
            if (matches.size() > 1){
                miss = VfxOpsMiss::Ambiguous;
                return nullptr;
            }
        }
        miss = VfxOpsMiss::Unknown;
        return nullptr;
    }

    vfx::Layer* vfxOpsLayerRef(VfxOpsRun& run, const std::string& ref, const std::string& field){
        VfxOpsMiss miss = VfxOpsMiss::None;
        std::vector<std::string> matches;
        if (const vfx::Layer* l = vfxOpsLookup(run.doc, ref, miss, matches))
            return run.doc.layers.find(l->id);
        if (miss == VfxOpsMiss::Ambiguous){
            run.fail("ambiguous_layer", field, vfxOpsQuoted(ref) + " names " + std::to_string(matches.size()) + " layers: name one by its id.",
                     matches);
            return nullptr;
        }
        run.fail("unknown_layer", field, "The effect has no layer " + vfxOpsQuoted(ref) + ".", vfxOpsLayerNames(run.doc), ref);
        if (run.result.error.nearest.empty())
            run.result.error.nearest = NearestIdentifier(ref, vfxOpsIds(run.doc.layers));
        return nullptr;
    }

    vfx::Layer* vfxOpsLayer(VfxOpsRun& run, const vfx::Json& op, const char* key = "layer"){
        std::string ref;
        if (!vfxOpsString(run, op, key, true, ref)) return nullptr;
        return vfxOpsLayerRef(run, ref, key);
    }

    bool vfxOpsPathExists(VfxOpsRun& run, const std::string& id, const std::string& field){
        if (run.doc.paths.contains(id)) return true;
        return run.fail("unknown_path", field, "The effect has no path " + vfxOpsQuoted(id) + ": add it with add_path.", vfxOpsIds(run.doc.paths), id);
    }

    bool vfxOpsRoleExists(VfxOpsRun& run, const std::string& id, const std::string& field){
        if (run.doc.gradients.contains(id)) return true;
        return run.fail("unknown_role", field, "The effect has no gradient role " + vfxOpsQuoted(id) + ": add it with set_gradient.",
                        vfxOpsIds(run.doc.gradients), id);
    }

    bool vfxOpsMarkerExists(VfxOpsRun& run, const std::string& id, const std::string& field){
        if (run.doc.markers.contains(id)) return true;
        return run.fail("unknown_marker", field, "The effect has no marker " + vfxOpsQuoted(id) + ": add it with set_marker.",
                        vfxOpsIds(run.doc.markers), id);
    }

    bool vfxOpsNeedLibrary(VfxOpsRun& run, const std::string& field){
        if (run.ctx.library) return true;
        return run.fail("no_library", field, "The library is not available here.");
    }

    // the path R70 attaches to: the context's active path, else the first one ("" none)
    std::string vfxOpsActivePath(const VfxOpsRun& run){
        if (!run.ctx.activePath.empty() && run.doc.paths.contains(run.ctx.activePath)) return run.ctx.activePath;
        return run.doc.paths.empty() ? std::string() : run.doc.paths.entries().front().id;
    }

    // ---------------------------------------------------------------- layer members

    const char* vfxOpsExpected(const vfx::FieldDesc& field){
        switch (field.type){
            case vfx::FieldType::Bool: return "true or false";
            case vfx::FieldType::Number: return "a number";
            case vfx::FieldType::Int: return "a whole number";
            case vfx::FieldType::Enum: return "one of its options";
            case vfx::FieldType::Vector2: return "[x, y]";
            case vfx::FieldType::Vector3: return "[x, y, z]";
            case vfx::FieldType::Color: return "a colour [r, g, b], [r, g, b, a] (sRGB, 0 to 1) or \"#rrggbb\"";
            case vfx::FieldType::Text: return "a string";
            case vfx::FieldType::Asset: return "a project-relative asset path";
            case vfx::FieldType::PathRef: return "a path id";
            case vfx::FieldType::RoleRef: return "a gradient role name";
            case vfx::FieldType::Curve: return "a curve [[time, value, inTangent, outTangent], ...]";
            case vfx::FieldType::Gradient: return "a gradient role name or {colorKeys, alphaKeys}";
        }
        return "a value";
    }

    // a field's value from JSON, refused when it is not of the field's kind; a clamp is noted
    bool vfxOpsFieldValue(VfxOpsRun& run, const vfx::FieldDesc& field, const vfx::Json& json, const std::string& at, vfx::Value& out){
        if (field.type == vfx::FieldType::Enum && json.is_string() && !field.findOption(json.get<std::string>())){
            return run.fail("bad_value", at, vfxOpsQuoted(json.get<std::string>()) + " is not a " + field.label + " option.", field.optionTokens(),
                            json.get<std::string>());
        }
        std::vector<vfx::Issue> issues;
        const bool ok = vfx::VfxCodec::valueFromJson(field, json, out, issues, at);
        if (!ok) return run.fail("bad_value", at, std::string(field.key) + " takes " + vfxOpsExpected(field) + ".");
        for (const vfx::Issue& issue : issues){
            if (issue.code == "out_of_range"){
                run.note(at, "clamped to " + vfxOpsFormat(field.minValue) + " to " + vfxOpsFormat(field.maxValue));
            }else{
                return run.fail("bad_value", at, issue.message + ".");
            }
        }
        return true;
    }

    // a token naming a path or a role must name one the effect has
    bool vfxOpsTokenRefs(VfxOpsRun& run, const vfx::FieldDesc& field, const vfx::Value& value, const std::string& at){
        const std::string* token = std::get_if<std::string>(&value);
        if (!token || token->empty()) return true;
        if (field.type == vfx::FieldType::PathRef) return vfxOpsPathExists(run, *token, at);
        if (field.type == vfx::FieldType::RoleRef || field.type == vfx::FieldType::Gradient) return vfxOpsRoleExists(run, *token, at);
        return true;
    }

    bool vfxOpsStart(VfxOpsRun& run, const vfx::Json& v, const std::string& at, vfx::LayerStart& out){
        out = vfx::LayerStart();
        if (v.is_number()) return vfxOpsNumber(run, v, at, out.seconds);
        if (!v.is_object() || !v.contains("at") || !v["at"].is_string())
            return run.fail("bad_value", at, "start is seconds, or {\"at\": \"<marker>\", \"offset\": <seconds>}.");
        for (auto it = v.begin(); it != v.end(); ++it){
            if (it.key() != "at" && it.key() != "offset")
                return run.fail("unknown_member", at + "." + it.key(), "A start is {at, offset}.", {"at", "offset"}, it.key());
        }
        out.marker = v["at"].get<std::string>();
        if (!vfxOpsMarkerExists(run, out.marker, at + ".at")) return false;
        if (v.contains("offset") && !vfxOpsNumber(run, v["offset"], at + ".offset", out.offset)) return false;
        return true;
    }

    // a layer's start moved to `seconds` (resolved): a marker-attached layer keeps its marker
    void vfxOpsMoveStart(const vfx::VfxDocument& doc, vfx::Layer& layer, float seconds){
        if (layer.start.attached()){
            float markerAt = 0.0f;
            vfx::markerTime(doc, layer.start.marker, markerAt);
            layer.start.offset = seconds - markerAt;
        }else{
            layer.start.seconds = seconds;
        }
    }

    std::vector<std::string> vfxOpsLayerKeys(const vfx::Layer& layer){
        std::vector<std::string> keys = {"name", "enabled", "start", "duration", "order", "placement"};
        if (layer.type == vfx::LayerType::Particles){
            keys.push_back("effect");
            keys.push_back("inline");
            keys.push_back("overrides");
        }
        for (const vfx::FieldDesc& f : vfx::placementFields()) keys.push_back(f.key);
        for (const std::string& k : vfx::fieldKeysOf(layer.type)) keys.push_back(k);
        return keys;
    }

    bool vfxOpsSetMember(VfxOpsRun& run, vfx::Layer& layer, const std::string& key, const vfx::Json& v, const std::string& at){
        if (!layer.known())
            return run.fail("not_applicable", at, "The layer's type " + vfxOpsQuoted(layer.unknownType) + " is not known to this build: it cannot be edited.");
        const bool particles = layer.type == vfx::LayerType::Particles;
        if (key == "type")
            return run.fail("not_applicable", at, "A layer's type does not change: remove the layer and add one of the other type.");
        if (key == "name"){
            if (!v.is_string() || v.get<std::string>().empty()) return run.fail("bad_value", at, "name is a non-empty string.");
            layer.name = v.get<std::string>();
            return true;
        }
        if (key == "enabled"){
            if (!v.is_boolean()) return run.fail("bad_value", at, "enabled is true or false.");
            layer.enabled = v.get<bool>();
            return true;
        }
        if (key == "order"){
            if (!v.is_number_integer()) return run.fail("bad_value", at, "order is a whole number (move_layer reorders without numbers).");
            const long long order = v.get<long long>();
            if (order < 0 || order > std::numeric_limits<int>::max()) return run.fail("bad_value", at, "order is from 0 up.");
            layer.order = (int)order;
            return true;
        }
        if (key == "start") return vfxOpsStart(run, v, at, layer.start);
        if (key == "duration"){
            if (v.is_null() && particles){
                layer.hasDuration = false;
                layer.duration = vfx::layerDefaultDuration(layer.type);
                return true;
            }
            float d = 0.0f;
            if (!vfxOpsNumber(run, v, at, d)) return false;
            if (!(d > 0.0f)) return run.fail("bad_value", at, "duration is a number of seconds above 0.");
            layer.hasDuration = true;
            layer.duration = d;
            return true;
        }
        if (key == "placement"){
            if (v.is_null()){
                layer.hasPlacement = false;
                layer.placement = vfx::Placement();
                return true;
            }
            if (!v.is_object()) return run.fail("bad_value", at, "placement is {position, rotation, path, at, from, to, ease, align}.");
            std::vector<vfx::Issue> issues;
            vfx::Placement p;
            vfx::VfxCodec::placementFromJson(v, p, issues, at);
            for (const vfx::Issue& issue : issues){
                if (issue.code != "out_of_range") return run.fail("bad_value", issue.path, issue.message + ".");
                run.note(issue.path, issue.message);
            }
            if (!p.path.empty() && !vfxOpsPathExists(run, p.path, at + ".path")) return false;
            layer.placement = std::move(p);
            layer.hasPlacement = true;
            return true;
        }
        if (particles && key == "effect"){
            if (!v.is_string()) return run.fail("bad_value", at, "effect is the path of a .particles file (\"\" for none).");
            layer.effect = v.get<std::string>();
            return true;
        }
        if (particles && (key == "inline" || key == "overrides")){
            if (!v.is_null() && !v.is_object()) return run.fail("bad_value", at, key + " is an object, or null for none.");
            (key == "inline" ? layer.inlineEmitter : layer.overrides) = v;
            return true;
        }
        // the kind's own field first: a Particles layer's `path` is its emitter's path, not its placement's
        const vfx::FieldDesc* pf = vfx::findField(layer.type, key) ? nullptr : vfx::findPlacementField(key);
        if (pf){
            if (v.is_null()){
                if (key == "at"){
                    layer.placement.pinned = false;
                    layer.placement.at = 0.0f;
                }else{
                    vfx::setPlacementValue(layer.placement, key, pf->defaultValue);
                }
                return true;
            }
            vfx::Value value;
            if (!vfxOpsFieldValue(run, *pf, v, at, value) || !vfxOpsTokenRefs(run, *pf, value, at)) return false;
            vfx::setPlacementValue(layer.placement, key, value);
            layer.hasPlacement = true;
            return true;
        }
        if (const vfx::FieldDesc* field = vfx::findField(layer.type, key)){
            if (v.is_null()){
                vfx::resetValue(layer, key);
                return true;
            }
            vfx::Value value;
            if (!vfxOpsFieldValue(run, *field, v, at, value) || !vfxOpsTokenRefs(run, *field, value, at)) return false;
            const vfx::FieldSetResult set = vfx::setValue(layer, key, value);
            if (!set.ok) return run.fail("bad_value", at, set.error + ".");
            return true;
        }
        return run.fail("unknown_field", at, std::string(vfx::layerTypeLabel(layer.type)) + " layers have no field " + vfxOpsQuoted(key) + ".",
                        vfxOpsLayerKeys(layer), key);
    }

    bool vfxOpsSetDocument(VfxOpsRun& run, const vfx::Json& values){
        for (auto it = values.begin(); it != values.end(); ++it){
            const std::string at = "values." + it.key();
            if (it.key() == "duration"){
                float d = 0.0f;
                if (!vfxOpsNumber(run, *it, at, d)) return false;
                if (!(d > 0.0f)) return run.fail("bad_value", at, "duration is a number of seconds above 0.");
                run.doc.duration = d;
            }else if (it.key() == "loop"){
                if (!it->is_boolean()) return run.fail("bad_value", at, "loop is true or false.");
                run.doc.loop = it->get<bool>();
            }else if (it.key() == "seed"){
                if (!it->is_number_integer() || it->get<long long>() < 0 || it->get<long long>() > (long long)std::numeric_limits<uint32_t>::max())
                    return run.fail("bad_value", at, "seed is a whole number from 0 to 4294967295.");
                run.doc.seed = (uint32_t)it->get<long long>();
            }else{
                return run.fail("unknown_field", at, "Without a layer, set changes the effect's duration, loop or seed.", {"duration", "loop", "seed"},
                                it.key());
            }
        }
        return true;
    }

    // ---------------------------------------------------------------- paths

    bool vfxOpsParams(VfxOpsRun& run, const vfx::Json& params, vfx::Path& path){
        const vfx::PathTemplateDesc* t = vfx::findPathTemplate(path.templateKey);
        if (!params.is_object()) return run.fail("bad_value", "params", "params is an object of the template's parameters.");
        std::vector<std::string> keys;
        if (t){
            for (const vfx::PathParamDesc& p : t->params) keys.push_back(p.key);
        }
        for (auto it = params.begin(); it != params.end(); ++it){
            const std::string at = "params." + it.key();
            if (!t || !t->findParam(it.key()))
                return run.fail("unknown_field", at, "The " + path.templateKey + " template has no parameter " + vfxOpsQuoted(it.key()) + ".", keys,
                                it.key());
            float value = 0.0f;
            if (!vfxOpsNumber(run, *it, at, value)) return false;
            vfx::setPathParam(path, it.key(), value);
            if (vfx::pathParam(path, it.key()) != value) run.note(at, "clamped to " + vfxOpsFormat(vfx::pathParam(path, it.key())));
        }
        return true;
    }

    bool vfxOpsStroke(VfxOpsRun& run, const vfx::Json& stroke, vfx::Path& out){
        if (!stroke.is_object() || !stroke.contains("points"))
            return run.fail("bad_value", "stroke", "stroke is {points: [[x, y, z], ...], tolerance?, smooth?, closed?}.");
        for (auto it = stroke.begin(); it != stroke.end(); ++it){
            if (it.key() != "points" && it.key() != "tolerance" && it.key() != "smooth" && it.key() != "closed")
                return run.fail("unknown_member", "stroke." + it.key(), "A stroke is {points, tolerance, smooth, closed}.",
                                {"points", "tolerance", "smooth", "closed"}, it.key());
        }
        const vfx::Json& pts = stroke["points"];
        if (!pts.is_array()) return run.fail("bad_value", "stroke.points", "points is an array of [x, y, z].");
        std::vector<Vector3> points;
        for (const vfx::Json& p : pts){
            if (!p.is_array() || p.size() != 3 || !p[0].is_number() || !p[1].is_number() || !p[2].is_number())
                return run.fail("bad_value", "stroke.points", "points is an array of [x, y, z].");
            points.emplace_back(p[0].get<float>(), p[1].get<float>(), p[2].get<float>());
        }
        VfxStrokeOptions options;
        if (stroke.contains("tolerance")){
            if (!vfxOpsNumber(run, stroke["tolerance"], "stroke.tolerance", options.tolerance)) return false;
            if (!(options.tolerance > 0.0f)) return run.fail("bad_value", "stroke.tolerance", "tolerance is a distance above 0.");
        }
        if (stroke.contains("smooth")){
            const vfx::Json& s = stroke["smooth"];
            if (!s.is_number_integer() || s.get<long long>() < 0 || s.get<long long>() > 16)
                return run.fail("bad_value", "stroke.smooth", "smooth is a whole number from 0 to 16.");
            options.smooth = (uint32_t)s.get<long long>();
        }
        if (stroke.contains("closed")){
            if (!stroke["closed"].is_boolean()) return run.fail("bad_value", "stroke.closed", "closed is true or false (leave it out to close when the ends meet).");
            options.close = stroke["closed"].get<bool>() ? VfxStrokeClose::Closed : VfxStrokeClose::Open;
        }
        VfxStrokeResult r = strokeToPath(points, options);
        if (!r.ok) return run.fail("bad_value", "stroke.points", r.error);
        out = std::move(r.path);
        return true;
    }

    // a path from an add_path or set_path op (`existing` for set_path's params alone)
    bool vfxOpsBuildPath(VfxOpsRun& run, const vfx::Json& op, const vfx::Path* existing, vfx::Path& out){
        const bool hasTemplate = op.contains("template"), hasKnots = op.contains("knots"), hasStroke = op.contains("stroke");
        const bool hasParams = op.contains("params");
        const int forms = (hasTemplate ? 1 : 0) + (hasKnots ? 1 : 0) + (hasStroke ? 1 : 0);
        if (forms > 1) return run.fail("bad_value", "template", "A path is one of template (with params), knots or stroke.", {"template", "knots", "stroke"});
        if ((op.contains("type") || op.contains("closed")) && !hasKnots)
            return run.fail("not_applicable", op.contains("type") ? "type" : "closed", "type and closed go with knots.");
        if (hasParams && !hasTemplate && !(forms == 0 && existing && existing->isTemplate()))
            return run.fail("not_applicable", "params", "params set a template's parameters: give template too.");
        if (forms == 0){
            if (existing && hasParams){
                out = *existing;
                return vfxOpsParams(run, op["params"], out);
            }
            return run.fail("missing", "template", run.op + " needs a template, knots or a stroke.", {"template", "knots", "stroke"});
        }
        if (hasTemplate){
            std::string key;
            if (!vfxOpsString(run, op, "template", true, key)) return false;
            if (!vfx::findPathTemplate(key))
                return run.fail("unknown_template", "template", "There is no path template " + vfxOpsQuoted(key) + ".", vfx::pathTemplateKeys(), key);
            out = vfx::makeTemplatePath(key);
            return !hasParams || vfxOpsParams(run, op["params"], out);
        }
        if (hasKnots){
            vfx::Json j = vfx::Json::object();
            j["knots"] = op["knots"];
            if (op.contains("type")) j["type"] = op["type"];
            if (op.contains("closed")) j["closed"] = op["closed"];
            std::vector<vfx::Issue> issues;
            out = vfx::Path();
            vfx::VfxCodec::pathFromJson(j, out, issues, "");
            if (!issues.empty()){
                const std::string at = issues[0].path.empty() ? std::string("knots") : issues[0].path.substr(issues[0].path[0] == '.' ? 1 : 0);
                return run.fail("bad_value", at, issues[0].message + ".");
            }
            if (out.spline.knotCount() < spline::SplineData::MIN_KNOTS)
                return run.fail("bad_value", "knots", "A path needs at least 2 knots.");
            return true;
        }
        return vfxOpsStroke(run, op["stroke"], out);
    }

    // ---------------------------------------------------------------- scaling (use)

    void vfxOpsScaleLayer(vfx::Layer& layer, float s){
        if (layer.hasPlacement) layer.placement.position = layer.placement.position * s;
        if (!layer.known()) return;
        for (const char* key : {"size", "width", "helixRadius", "jitterAmplitude", "scale"}){
            const vfx::FieldDesc* field = vfx::findField(layer.type, key);
            const vfx::Value* v = vfx::valueOf(layer, key);
            if (!field || !v) continue;
            if (const float* f = std::get_if<float>(v)) vfx::setValue(layer, key, vfx::numberValue(*f * s));
            else if (const Vector3* v3 = std::get_if<Vector3>(v)) vfx::setValue(layer, key, vfx::vector3Value(*v3 * s));
        }
    }

    void vfxOpsScalePath(vfx::Path& path, float s){
        if (path.isTemplate()){
            for (const char* key : {"radius", "innerRadius", "length", "height", "base", "depth", "amplitude", "sway"}){
                const vfx::PathTemplateDesc* t = vfx::findPathTemplate(path.templateKey);
                if (t && t->findParam(key)) vfx::setPathParam(path, key, vfx::pathParam(path, key) * s);
            }
            return;
        }
        std::vector<spline::SplineKnot> knots = path.spline.knots();
        for (spline::SplineKnot& k : knots){
            k.position = k.position * s;
            k.tangentIn = k.tangentIn * s;
            k.tangentOut = k.tangentOut * s;
        }
        path.spline.setKnots(std::move(knots));
    }

    // ---------------------------------------------------------------- ops

    bool vfxOpSet(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer", "values"})) return false;
        const vfx::Json* values = vfxOpsGet(op, "values");
        if (!values || !values->is_object() || values->empty())
            return run.fail("missing", "values", "set needs \"values\": an object of the members to change.");
        if (!op.contains("layer")) return vfxOpsSetDocument(run, *values);
        vfx::Layer* layer = vfxOpsLayer(run, op);
        if (!layer) return false;
        for (auto it = values->begin(); it != values->end(); ++it){
            if (!vfxOpsSetMember(run, *layer, it.key(), *it, "values." + it.key())) return false;
        }
        return true;
    }

    std::string vfxOpsDirOf(const std::string& path){
        const size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    }

    // a title next to the effect: its file name ("slash.zan.titleart") in the effect's folder, under
    // the project (request.path, where it is written) and under the assets folder (request.title, what
    // the layer names: the runtime resolves asset paths from there)
    void vfxOpsTitlePath(const VfxOpsRun& run, const std::string& text, VfxTitleRequest& request){
        std::string slug;
        for (const char c : text){
            const char l = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
            if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9')) slug += l;
            else if (!slug.empty() && slug.back() != '_') slug += '_';
            if (slug.size() >= 24) break;
        }
        while (!slug.empty() && slug.back() == '_') slug.pop_back();
        if (slug.empty()) slug = "title";
        const std::string& effect = run.ctx.effectPath;
        const std::string& asset = run.ctx.effectAssetPath.empty() ? effect : run.ctx.effectAssetPath;
        std::string stem = effect.substr(vfxOpsDirOf(effect).size());
        const size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos) stem = stem.substr(0, dot);
        const std::string base = (stem.empty() ? std::string() : stem + ".") + slug;
        const std::string assetDir = vfxOpsDirOf(asset);
        std::set<std::string> taken;
        for (const auto& e : run.doc.layers){
            if (e.value.known() && e.value.type == vfx::LayerType::Lettering) taken.insert(vfx::tokenOf(e.value, "title"));
        }
        for (const VfxTitleRequest& r : run.result.titleRequests) taken.insert(r.title);
        std::string name = base + ".titleart";
        for (int n = 2; taken.count(assetDir + name); n++) name = base + "_" + std::to_string(n) + ".titleart";
        request.path = vfxOpsDirOf(effect) + name;
        request.title = assetDir + name;
    }

    bool vfxOpAddLayer(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"type", "preset", "name", "after", "values", "text", "template"})) return false;
        std::string which;
        if (!vfxOpsOneOf(run, op, {"type", "preset"}, which)) return false;
        vfx::VfxDocument& doc = run.doc;
        vfx::Layer layer;
        vfx::OrderedMap<Gradient> roles;
        std::string presetName;
        if (which == "type"){
            std::string key;
            if (!vfxOpsString(run, op, "type", true, key)) return false;
            vfx::LayerType type = vfx::LayerType::Ribbon;
            if (!vfx::layerTypeFromKey(key, type))
                return run.fail("unknown_type", "type", "There is no layer type " + vfxOpsQuoted(key) + ".", vfxOpsTypeKeys(), key);
            layer.type = type;
            layer.hasDuration = type != vfx::LayerType::Particles;
            layer.duration = vfx::layerDefaultDuration(type);
        }else{
            std::string id;
            if (!vfxOpsString(run, op, "preset", true, id) || !vfxOpsNeedLibrary(run, "preset")) return false;
            VfxLookupError lookup;
            const VfxLibraryEntry* entry = run.ctx.library->find(VfxLibraryKind::LayerPreset, id, &lookup);
            if (!entry) return run.fail("unknown_preset", "preset", lookup.message, lookup.valid, id);
            VfxLayerPreset preset;
            std::string error;
            if (!VfxLibrary::layerPreset(*entry, preset, &error))
                return run.fail("bad_value", "preset", "The Layer Preset " + vfxOpsQuoted(id) + " does not read: " + error + ".");
            layer = std::move(preset.layer);
            roles = std::move(preset.gradients);
            presetName = entry->name();
        }
        const vfx::LayerType type = layer.type;
        layer.id = vfx::uniqueLayerId(doc, vfx::layerTypeKey(type));

        std::string name;
        if (!vfxOpsString(run, op, "name", false, name)) return false;
        layer.name = uniqueLayerName(doc, !name.empty() ? name : (!presetName.empty() ? presetName : std::string(vfx::layerTypeLabel(type))));

        for (const auto& role : roles){
            if (!doc.gradients.contains(role.id)){
                doc.gradients.set(role.id, role.value);
                run.result.addedGradients.push_back(role.id);
            }
        }

        // R70: when it starts and how long it lasts
        if (layer.start.attached() && !doc.markers.contains(layer.start.marker)) layer.start = vfx::LayerStart();
        if (!layer.start.attached() && (type == vfx::LayerType::Overlay || type == vfx::LayerType::Lettering)){
            const float playhead = run.ctx.playhead;
            layer.start.seconds = playhead >= 0.0f && playhead <= doc.duration - VFX_OPS_LATE_START ? playhead : 0.0f;
        }
        if (layer.hasDuration){
            const float start = vfx::resolveStart(doc, layer);
            const float room = doc.duration - start;
            if (start + layer.duration > doc.duration && room >= VFX_OPS_MIN_DURATION) layer.duration = room;
        }

        // R70: what it follows
        const std::string active = vfxOpsActivePath(run);
        if (type == vfx::LayerType::Ribbon){
            std::string path = layer.hasPlacement ? layer.placement.path : std::string();
            if (path.empty() || !doc.paths.contains(path)) path = active;
            if (path.empty()){
                path = vfx::uniquePathId(doc, "arc");
                doc.paths.set(path, vfx::makeTemplatePath("arc"));
                run.result.addedPaths.push_back(path);
                run.note("", "added the Arc path " + vfxOpsQuoted(path) + " for the Ribbon to follow");
            }
            layer.hasPlacement = true;
            layer.placement.path = path;
        }else{
            if (layer.hasPlacement && !layer.placement.path.empty() && !doc.paths.contains(layer.placement.path))
                layer.placement.path = active;
            if (type == vfx::LayerType::Particles){
                // its Emitter Path reads the active path; its placement follows only where the
                // preset put the emitter on a path (attachLayerToPath, as Draw Path does)
                const std::string current = vfx::tokenOf(layer, "path");
                if (current.empty() || !doc.paths.contains(current)){
                    if (!active.empty()) attachLayerToPath(layer, active);
                    else vfx::resetValue(layer, "path");
                }
            }
        }

        // on top, or just in front of `after`
        if (op.contains("after")){
            const vfx::Layer* after = vfxOpsLayer(run, op, "after");
            if (!after) return false;
            const int order = after->order + 1;
            for (auto& e : doc.layers){
                if (e.value.order >= order) e.value.order++;
            }
            layer.order = order;
        }else{
            layer.order = vfxOpsTopOrder(doc);
        }

        // R17: lettering from text
        const bool hasText = op.contains("text"), hasTemplate = op.contains("template");
        if (hasText || hasTemplate){
            if (type != vfx::LayerType::Lettering)
                return run.fail("not_applicable", hasText ? "text" : "template", "text and template make a Lettering layer's title: use type \"lettering\".");
            if (!hasText || !hasTemplate)
                return run.fail("missing", hasText ? "template" : "text",
                                "A Lettering layer from text needs both \"text\" and \"template\" (an sfx title template such as \"sfx/impact\").");
            VfxTitleRequest request;
            if (!vfxOpsString(run, op, "text", true, request.text) || !vfxOpsString(run, op, "template", true, request.templateRef)) return false;
            if (request.templateRef.find('/') == std::string::npos) request.templateRef = VFX_OPS_SFX_FAMILY + request.templateRef;
            request.layer = layer.id;
            vfxOpsTitlePath(run, request.text, request);
            request.animation = VFX_OPS_SFX_ANIMATION;
            vfx::setValue(layer, "title", vfx::tokenValue(request.title));
            vfx::setValue(layer, "animation", vfx::tokenValue(request.animation));
            run.result.titleRequests.push_back(std::move(request));
        }

        const std::string id = layer.id;
        doc.layers.set(id, std::move(layer));
        vfx::Layer& added = *doc.layers.find(id);
        if (const vfx::Json* values = vfxOpsGet(op, "values")){
            if (!values->is_object()) return run.fail("bad_value", "values", "values is an object of the layer's members.");
            for (auto it = values->begin(); it != values->end(); ++it){
                if (!vfxOpsSetMember(run, added, it.key(), *it, "values." + it.key())) return false;
            }
        }
        run.result.addedLayers.push_back(id);

        const float start = vfx::resolveStart(doc, added);
        const float end = vfx::layerEnd(doc, added);
        if (run.ctx.playhead < start || run.ctx.playhead >= end) run.result.playhead = std::max(0.0f, start);
        return true;
    }

    bool vfxOpRemoveLayer(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer"})) return false;
        const vfx::Layer* layer = vfxOpsLayer(run, op);
        if (!layer) return false;
        const std::string id = layer->id;
        run.doc.layers.erase(id);
        for (auto& e : run.doc.exposed){
            std::vector<vfx::ExposedTarget>& targets = e.value.targets;
            const size_t before = targets.size();
            targets.erase(std::remove_if(targets.begin(), targets.end(), [&id](const vfx::ExposedTarget& t){ return t.layer == id; }), targets.end());
            if (targets.size() != before) run.note("", "the exposed " + vfxOpsQuoted(e.id) + " no longer targets the removed layer");
        }
        run.result.removedLayers.push_back(id);
        return true;
    }

    bool vfxOpDuplicateLayer(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer", "name"})) return false;
        const vfx::Layer* source = vfxOpsLayer(run, op);
        if (!source) return false;
        vfx::Layer copy = *source;
        std::string name;
        if (!vfxOpsString(run, op, "name", false, name)) return false;
        copy.id = vfx::uniqueLayerId(run.doc, copy.known() ? vfx::layerTypeKey(copy.type) : "layer");
        copy.name = uniqueLayerName(run.doc, name.empty() ? (copy.name.empty() ? copy.id : copy.name) + " copy" : name);
        copy.order = source->order + 1;
        for (auto& e : run.doc.layers){
            if (e.value.order >= copy.order) e.value.order++;
        }
        const std::string id = copy.id;
        run.doc.layers.set(id, std::move(copy));
        run.result.addedLayers.push_back(id);
        return true;
    }

    bool vfxOpMoveLayer(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer", "to", "before", "after"})) return false;
        std::string which;
        if (!vfxOpsOneOf(run, op, {"to", "before", "after"}, which)) return false;
        const vfx::Layer* layer = vfxOpsLayer(run, op);
        if (!layer) return false;
        const std::string id = layer->id;
        std::vector<std::string> others;
        for (const vfx::Layer* l : vfx::orderedLayers(run.doc)){
            if (l->id != id) others.push_back(l->id);
        }
        size_t index = 0;
        if (which == "to"){
            const vfx::Json& to = op["to"];
            if (!to.is_number_integer() || to.get<long long>() < 0)
                return run.fail("bad_value", "to", "to is a place in the draw order from 0 (drawn first, at the back).");
            index = std::min((size_t)to.get<long long>(), others.size());
        }else{
            const vfx::Layer* anchor = vfxOpsLayer(run, op, which.c_str());
            if (!anchor) return false;
            if (anchor->id == id) return run.fail("bad_value", which, "A layer does not move relative to itself.");
            index = (size_t)(std::find(others.begin(), others.end(), anchor->id) - others.begin()) + (which == "after" ? 1 : 0);
        }
        moveLayer(run.doc, id, index);
        return true;
    }

    bool vfxOpRetime(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer", "start", "duration", "scale"})) return false;
        if (!op.contains("start") && !op.contains("duration") && !op.contains("scale"))
            return run.fail("missing", "start", "retime needs start, duration or scale.", {"start", "duration", "scale"});
        std::vector<std::string> refs;
        const vfx::Json* layerJson = vfxOpsGet(op, "layer");
        if (!layerJson) return run.fail("missing", "layer", "retime needs \"layer\" (a layer, or an array of them).");
        if (layerJson->is_array()){
            if (!vfxOpsStrings(run, *layerJson, "layer", refs)) return false;
        }else if (layerJson->is_string()){
            refs.push_back(layerJson->get<std::string>());
        }else{
            return run.fail("bad_value", "layer", "layer is a layer name or id, or an array of them.");
        }
        for (const std::string& ref : refs){
            vfx::Layer* layer = vfxOpsLayerRef(run, ref, "layer");
            if (!layer) return false;
            if (const vfx::Json* start = vfxOpsGet(op, "start")){
                if (start->is_number()){
                    float s = 0.0f;
                    if (!vfxOpsNumber(run, *start, "start", s)) return false;
                    vfxOpsMoveStart(run.doc, *layer, s);
                }else if (!vfxOpsStart(run, *start, "start", layer->start)){
                    return false;
                }
            }
            if (const vfx::Json* duration = vfxOpsGet(op, "duration")){
                float d = 0.0f;
                if (!vfxOpsNumber(run, *duration, "duration", d)) return false;
                if (!(d > 0.0f)) return run.fail("bad_value", "duration", "duration is a number of seconds above 0.");
                layer->hasDuration = true;
                layer->duration = d;
            }
            if (const vfx::Json* scale = vfxOpsGet(op, "scale")){
                float s = 0.0f;
                if (!vfxOpsNumber(run, *scale, "scale", s)) return false;
                if (!(s > 0.0f)) return run.fail("bad_value", "scale", "scale is a factor above 0.");
                if (!layer->hasDuration)
                    return run.fail("not_applicable", "scale", vfxOpsQuoted(layer->name) + " takes its emitter's timing: give it a duration first.");
                layer->duration *= s;
            }
        }
        return true;
    }

    bool vfxOpAddPath(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id", "template", "params", "knots", "type", "closed", "stroke"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", false, id)) return false;
        if (!id.empty() && run.doc.paths.contains(id))
            return run.fail("exists", "id", "The effect already has the path " + vfxOpsQuoted(id) + ": change it with set_path.");
        vfx::Path path;
        if (!vfxOpsBuildPath(run, op, nullptr, path)) return false;
        if (id.empty()) id = vfx::uniquePathId(run.doc, path.isTemplate() ? path.templateKey : (op.contains("stroke") ? "stroke" : "path"));
        run.doc.paths.set(id, std::move(path));
        run.result.addedPaths.push_back(id);
        return true;
    }

    bool vfxOpSetPath(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id", "template", "params", "knots", "type", "closed", "stroke"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id) || !vfxOpsPathExists(run, id, "id")) return false;
        vfx::Path path;
        if (!vfxOpsBuildPath(run, op, run.doc.paths.find(id), path)) return false;
        run.doc.paths.set(id, std::move(path));
        return true;
    }

    bool vfxOpRemovePath(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id) || !vfxOpsPathExists(run, id, "id")) return false;
        run.doc.paths.erase(id);
        for (auto& e : run.doc.layers){
            vfx::Layer& layer = e.value;
            bool detached = false;
            if (layer.hasPlacement && layer.placement.path == id){
                layer.placement.path.clear();
                detached = true;
            }
            if (layer.known()){
                for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
                    if (field.type == vfx::FieldType::PathRef && vfx::tokenOf(layer, field.key) == id){
                        vfx::resetValue(layer, field.key);
                        detached = true;
                    }
                }
            }
            if (detached) run.note("", vfxOpsQuoted(layer.name) + " no longer follows the removed path");
        }
        return true;
    }

    bool vfxOpSetMarker(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id", "time", "sound"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id)) return false;
        vfx::Marker marker;
        const bool exists = run.doc.markers.contains(id);
        if (exists) marker = *run.doc.markers.find(id);
        if (const vfx::Json* time = vfxOpsGet(op, "time")){
            if (!vfxOpsNumber(run, *time, "time", marker.time)) return false;
            if (marker.time < 0.0f || marker.time > run.doc.duration)
                return run.fail("bad_value", "time", "time is from 0 to the effect's " + vfxOpsFormat(run.doc.duration) +
                                                         " seconds: lengthen the effect first (set {values: {duration}}).");
        }else if (!exists){
            return run.fail("missing", "time", "A new marker needs its time in seconds.");
        }
        if (const vfx::Json* sound = vfxOpsGet(op, "sound")){
            if (sound->is_null()) marker.sound.clear();
            else if (sound->is_string()) marker.sound = sound->get<std::string>();
            else return run.fail("bad_value", "sound", "sound is the path of a .soundevent, or null for none.");
        }
        run.doc.markers.set(id, std::move(marker));
        if (!exists) run.result.addedMarkers.push_back(id);
        return true;
    }

    bool vfxOpRemoveMarker(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id) || !vfxOpsMarkerExists(run, id, "id")) return false;
        for (auto& e : run.doc.layers){
            if (e.value.start.marker == id){
                const float seconds = vfx::resolveStart(run.doc, e.value);
                e.value.start = vfx::LayerStart();
                e.value.start.seconds = seconds;
            }
        }
        run.doc.markers.erase(id);
        return true;
    }

    bool vfxOpSetGradient(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id", "gradient", "preset"})) return false;
        std::string id, which;
        if (!vfxOpsString(run, op, "id", true, id) || !vfxOpsOneOf(run, op, {"gradient", "preset"}, which)) return false;
        Gradient g;
        if (which == "gradient"){
            std::vector<curvejson::Issue> issues;
            if (!curvejson::gradientFromJson(op["gradient"], g, issues) || !issues.empty()){
                const std::string message = issues.empty() ? std::string("gradient is {colorKeys: [[t, r, g, b], ...], alphaKeys: [[t, a], ...]}")
                                                           : issues[0].message;
                return run.fail("bad_value", "gradient" + (issues.empty() ? std::string() : issues[0].path), message + ".");
            }
        }else{
            std::string presetId;
            if (!vfxOpsString(run, op, "preset", true, presetId) || !vfxOpsNeedLibrary(run, "preset")) return false;
            VfxLookupError lookup;
            const VfxLibraryEntry* entry = run.ctx.library->find(VfxLibraryKind::Gradient, presetId, &lookup);
            if (!entry) return run.fail("unknown_preset", "preset", lookup.message, lookup.valid, presetId);
            std::string error;
            if (!VfxLibrary::gradient(*entry, g, &error)) return run.fail("bad_value", "preset", "The gradient " + vfxOpsQuoted(presetId) + " does not read: " + error + ".");
        }
        const bool exists = run.doc.gradients.contains(id);
        run.doc.gradients.set(id, std::move(g));
        if (!exists) run.result.addedGradients.push_back(id);
        return true;
    }

    bool vfxOpRemoveGradient(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id) || !vfxOpsRoleExists(run, id, "id")) return false;
        const Gradient ramp = *run.doc.gradients.find(id);
        for (auto& e : run.doc.layers){
            vfx::Layer& layer = e.value;
            if (!layer.known()) continue;
            for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
                if (vfx::tokenOf(layer, field.key) != id) continue;
                // a layer keeps the look of the role it named
                if (field.type == vfx::FieldType::Gradient) vfx::setValue(layer, field.key, vfx::gradientValue(ramp));
                else if (field.type == vfx::FieldType::RoleRef) vfx::resetValue(layer, field.key);
            }
        }
        std::vector<std::string> exposed;
        for (const auto& e : run.doc.exposed){
            if (e.value.unknownType.empty() && e.value.type == vfx::ExposedType::Gradient && e.value.role == id) exposed.push_back(e.id);
        }
        for (const std::string& e : exposed){
            run.doc.exposed.erase(e);
            run.note("", "removed the exposed " + vfxOpsQuoted(e) + ", which replaced the role");
        }
        run.doc.gradients.erase(id);
        return true;
    }

    // a document part read through the codec: `member` {id: value} (or the preview)
    bool vfxOpsReadPart(VfxOpsRun& run, const char* member, const std::string& id, const vfx::Json& value, const std::string& field,
                        vfx::VfxDocument& out){
        vfx::Json root = vfx::Json::object();
        root["format"] = vfx::kVfxFormat;
        root["version"] = vfx::VfxCodec::currentVersion();
        if (id.empty()){
            root[member] = value;
        }else{
            vfx::Json part = vfx::Json::object();
            part[id] = value;
            root[member] = std::move(part);
        }
        std::vector<vfx::Issue> issues;
        if (!vfx::VfxCodec::fromJson(std::move(root), out, issues) || !issues.empty()){
            const vfx::Issue* first = issues.empty() ? nullptr : &issues[0];
            return run.fail("bad_value", first ? first->path : field, (first ? first->message : std::string("does not read")) + ".");
        }
        return true;
    }

    bool vfxOpSetExposed(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id", "value"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id)) return false;
        const vfx::Json* value = vfxOpsGet(op, "value");
        if (!value || !value->is_object())
            return run.fail("missing", "value", "set_exposed needs \"value\": {type, default, min, max, targets} or {type: \"gradient\", role}.");
        vfx::VfxDocument parsed;
        if (!vfxOpsReadPart(run, "exposed", id, *value, "value", parsed)) return false;
        const vfx::Exposed* e = parsed.exposed.find(id);
        if (!e) return run.fail("bad_value", "value", "The exposed parameter does not read.");
        if (!e->unknownType.empty())
            return run.fail("bad_value", "value.type", "There is no exposed type " + vfxOpsQuoted(e->unknownType) + ".", {"float", "color", "gradient"},
                            e->unknownType);
        if (e->type == vfx::ExposedType::Gradient){
            if (!vfxOpsRoleExists(run, e->role, "value.role")) return false;
        }else{
            if (e->type == vfx::ExposedType::Float && e->min > e->max) return run.fail("bad_value", "value.min", "min is not above max.");
            for (size_t i = 0; i < e->targets.size(); i++){
                const vfx::ExposedTarget& t = e->targets[i];
                const std::string at = "value.targets[" + std::to_string(i) + "]";
                const vfx::Layer* layer = run.doc.layers.find(t.layer);
                if (!layer || !layer->known())
                    return run.fail("unknown_layer", at + ".layer", "A target names a layer by id; the effect has no layer " + vfxOpsQuoted(t.layer) + ".",
                                    vfxOpsIds(run.doc.layers), t.layer);
                std::vector<std::string> fits;
                for (const vfx::FieldDesc& f : vfx::fieldsOf(layer->type)){
                    const bool kind = e->type == vfx::ExposedType::Color ? f.type == vfx::FieldType::Color
                                                                         : (f.type == vfx::FieldType::Number || f.type == vfx::FieldType::Int ||
                                                                            f.type == vfx::FieldType::Vector2 || f.type == vfx::FieldType::Vector3);
                    if (kind && f.has(vfx::FieldFlag_Exposable)) fits.push_back(f.key);
                }
                if (std::find(fits.begin(), fits.end(), t.field) == fits.end())
                    return run.fail("unknown_field", at + ".field",
                                    std::string(vfx::layerTypeLabel(layer->type)) + " layers have no exposable " + vfx::exposedTypeKey(e->type) + " field " +
                                        vfxOpsQuoted(t.field) + ".",
                                    fits, t.field);
            }
        }
        run.doc.exposed.set(id, *e);
        return true;
    }

    bool vfxOpRemoveExposed(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"id"})) return false;
        std::string id;
        if (!vfxOpsString(run, op, "id", true, id)) return false;
        if (!run.doc.exposed.contains(id))
            return run.fail("unknown_field", "id", "The effect has no exposed parameter " + vfxOpsQuoted(id) + ".", vfxOpsIds(run.doc.exposed), id);
        run.doc.exposed.erase(id);
        return true;
    }

    bool vfxOpSetPreview(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"values"})) return false;
        const vfx::Json* values = vfxOpsGet(op, "values");
        if (!values || !values->is_object() || values->empty())
            return run.fail("missing", "values", "set_preview needs \"values\": {camera, background, figure, look, backdrop, foreground}.");
        const vfx::Json whole = vfx::VfxCodec::toJson(run.doc);
        vfx::Json merged = whole.contains("preview") ? whole["preview"] : vfx::Json::object();
        for (auto it = values->begin(); it != values->end(); ++it){
            if (it->is_null()){
                merged.erase(it.key());
            }else if (it->is_object() && merged.contains(it.key()) && merged[it.key()].is_object()){
                for (auto m = it->begin(); m != it->end(); ++m){
                    if (m->is_null()) merged[it.key()].erase(m.key());
                    else merged[it.key()][m.key()] = *m;
                }
            }else{
                merged[it.key()] = *it;
            }
        }
        vfx::VfxDocument parsed;
        if (!vfxOpsReadPart(run, "preview", std::string(), merged, "values", parsed)) return false;
        run.doc.preview = parsed.preview;
        return true;
    }

    bool vfxOpUse(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"starter", "kit", "at", "path", "scale", "role"})) return false;
        std::string which, id;
        if (!vfxOpsOneOf(run, op, {"starter", "kit"}, which) || !vfxOpsString(run, op, which.c_str(), true, id)) return false;
        const VfxUseSource source = which == "kit" ? VfxUseSource::Kit : VfxUseSource::Starter;
        const VfxLibraryKind kind = source == VfxUseSource::Kit ? VfxLibraryKind::Kit : VfxLibraryKind::Starter;
        const char* code = source == VfxUseSource::Kit ? "unknown_kit" : "unknown_starter";
        vfx::VfxDocument from;
        if (run.ctx.resolveDocument){
            VfxLookupError lookup;
            if (!run.ctx.resolveDocument(source, id, from, lookup))
                return run.fail(code, which, lookup.message.empty() ? "There is no " + which + " " + vfxOpsQuoted(id) + "." : lookup.message, lookup.valid, id);
        }else{
            if (!vfxOpsNeedLibrary(run, which)) return false;
            VfxLookupError lookup;
            const VfxLibraryEntry* entry = run.ctx.library->find(kind, id, &lookup);
            if (!entry) return run.fail(code, which, lookup.message, lookup.valid, id);
            std::string error;
            if (!VfxLibrary::document(*entry, from, &error)) return run.fail("bad_value", which, vfxOpsQuoted(id) + " does not read: " + error + ".");
        }

        VfxMergeOptions options;
        options.atTime = std::max(0.0f, run.ctx.playhead);
        if (const vfx::Json* at = vfxOpsGet(op, "at")){
            if (at->is_string()){
                options.atMarker = at->get<std::string>();
                if (!vfxOpsMarkerExists(run, options.atMarker, "at")) return false;
            }else{
                if (!vfxOpsNumber(run, *at, "at", options.atTime)) return false;
                if (options.atTime < 0.0f) return run.fail("bad_value", "at", "at is a marker of the effect, or seconds from 0.");
            }
        }
        if (!vfxOpsString(run, op, "path", false, options.path) || !vfxOpsString(run, op, "role", false, options.role)) return false;
        if (!options.path.empty() && !vfxOpsPathExists(run, options.path, "path")) return false;
        if (!options.role.empty() && !vfxOpsRoleExists(run, options.role, "role")) return false;
        if (const vfx::Json* scale = vfxOpsGet(op, "scale")){
            if (!vfxOpsNumber(run, *scale, "scale", options.scale)) return false;
            if (!(options.scale > 0.0f && options.scale <= 100.0f)) return run.fail("bad_value", "scale", "scale is a factor above 0, at most 100.");
        }
        VfxMergeResult merged = mergeDocument(run.doc, from, options);
        if (!merged.ok) return run.fail("bad_value", which, merged.error);
        run.result.addedLayers.insert(run.result.addedLayers.end(), merged.layers.begin(), merged.layers.end());
        run.result.addedPaths.insert(run.result.addedPaths.end(), merged.paths.begin(), merged.paths.end());
        run.result.addedMarkers.insert(run.result.addedMarkers.end(), merged.markers.begin(), merged.markers.end());
        run.result.addedGradients.insert(run.result.addedGradients.end(), merged.gradients.begin(), merged.gradients.end());
        return true;
    }

    bool vfxOpApplyStyle(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"layer", "style"})) return false;
        vfx::Layer* layer = vfxOpsLayer(run, op);
        if (!layer) return false;
        if (!layer->known() || (layer->type != vfx::LayerType::Ribbon && layer->type != vfx::LayerType::Mesh))
            return run.fail("not_applicable", "layer", "Surface Styles apply to Ribbon and Mesh layers; " + vfxOpsQuoted(layer->name) + " is not one.");
        std::string id;
        if (!vfxOpsString(run, op, "style", true, id) || !vfxOpsNeedLibrary(run, "style")) return false;
        VfxLookupError lookup;
        const VfxLibraryEntry* entry = run.ctx.library->find(VfxLibraryKind::SurfaceStyle, id, &lookup);
        if (!entry) return run.fail("unknown_style", "style", lookup.message, lookup.valid, id);
        VfxSurfaceStyle style;
        std::string error;
        if (!VfxLibrary::surfaceStyle(*entry, style, &error))
            return run.fail("bad_value", "style", "The Surface Style " + vfxOpsQuoted(id) + " does not read: " + error + ".");
        applySurfaceStyle(*layer, style);
        return true;
    }

    bool vfxOpApplyColorScheme(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"scheme", "hue", "saturation", "include_ink"})) return false;
        std::string which;
        if (!vfxOpsOneOf(run, op, {"scheme", "hue"}, which)) return false;
        VfxColorScheme scheme;
        if (which == "scheme"){
            std::string id;
            if (!vfxOpsString(run, op, "scheme", true, id) || !vfxOpsNeedLibrary(run, "scheme")) return false;
            VfxLookupError lookup;
            const VfxLibraryEntry* entry = run.ctx.library->find(VfxLibraryKind::ColorScheme, id, &lookup);
            if (!entry) return run.fail("unknown_scheme", "scheme", lookup.message, lookup.valid, id);
            std::string error;
            if (!VfxLibrary::colorScheme(*entry, scheme, &error))
                return run.fail("bad_value", "scheme", "The Color Scheme " + vfxOpsQuoted(id) + " does not read: " + error + ".");
        }else{
            if (!vfxOpsNumber(run, op["hue"], "hue", scheme.hue)) return false;
            scheme.keepSaturation = !op.contains("saturation");
        }
        if (const vfx::Json* saturation = vfxOpsGet(op, "saturation")){
            if (!vfxOpsNumber(run, *saturation, "saturation", scheme.saturation)) return false;
            if (scheme.saturation < 0.0f || scheme.saturation > 1.0f) return run.fail("bad_value", "saturation", "saturation is from 0 to 1.");
            scheme.keepSaturation = false;
        }
        bool ink = false;
        if (const vfx::Json* includeInk = vfxOpsGet(op, "include_ink")){
            if (!includeInk->is_boolean()) return run.fail("bad_value", "include_ink", "include_ink is true or false.");
            ink = includeInk->get<bool>();
        }
        const VfxRecolorReport report = applyColorScheme(run.doc, scheme, ink);
        if (report.colors == 0) run.note("", "the effect has no colours to change");
        return true;
    }

    bool vfxOpRandomize(VfxOpsRun& run, const vfx::Json& op){
        if (!vfxOpsMembers(run, op, {"seed", "amount", "fields", "locked"})) return false;
        VfxVariationOptions options;
        const vfx::Json* seed = vfxOpsGet(op, "seed");
        if (!seed) return run.fail("missing", "seed", "randomize needs \"seed\": the same seed gives the same variant.");
        if (!seed->is_number_integer() || seed->get<long long>() < 0 || seed->get<long long>() > (long long)std::numeric_limits<uint32_t>::max())
            return run.fail("bad_value", "seed", "seed is a whole number from 0 to 4294967295.");
        options.seed = (uint32_t)seed->get<long long>();
        if (const vfx::Json* amount = vfxOpsGet(op, "amount")){
            if (!vfxOpsNumber(run, *amount, "amount", options.amount)) return false;
            if (options.amount < 0.0f || options.amount > 2.0f) return run.fail("bad_value", "amount", "amount is from 0 to 2 (1: each field's own range).");
        }
        // the names a filter or a lock may use: layer ids, varied field keys, and both joined
        std::vector<std::string> names;
        const auto addName = [&names](const std::string& n){
            if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
        };
        for (const auto& e : run.doc.layers){
            addName(e.id);
            if (!e.value.known()) continue;
            for (const vfx::FieldDesc& f : vfx::fieldsOf(e.value.type)){
                if (f.variation != 0.0f || f.has(vfx::FieldFlag_Seed)){
                    addName(f.key);
                    addName(e.id + "." + f.key);
                }
            }
            if (e.value.type == vfx::LayerType::Particles){
                for (const VfxParticleVariation& pv : vfxParticleVariations()){
                    addName(pv.key);
                    addName(e.id + "." + pv.key);
                }
                addName("seed");
                addName(e.id + ".seed");
            }
        }
        for (const char* member : {"fields", "locked"}){
            const vfx::Json* list = vfxOpsGet(op, member);
            if (!list) continue;
            std::vector<std::string>& out = std::string_view(member) == "fields" ? options.fields : options.locked;
            if (!vfxOpsStrings(run, *list, member, out)) return false;
            for (const std::string& n : out){
                if (std::find(names.begin(), names.end(), n) == names.end())
                    return run.fail("unknown_field", member, vfxOpsQuoted(n) + " is not a layer id or a field Variations change.", names, n);
            }
        }
        run.doc = randomize(run.doc, options);
        return true;
    }

    struct VfxOpsEntry {
        const char* name;
        VfxOpsHandler handler;
    };

    const std::vector<VfxOpsEntry>& vfxOpsTable(){
        static const std::vector<VfxOpsEntry> table = {
            {"set", vfxOpSet},
            {"add_layer", vfxOpAddLayer},
            {"remove_layer", vfxOpRemoveLayer},
            {"duplicate_layer", vfxOpDuplicateLayer},
            {"move_layer", vfxOpMoveLayer},
            {"retime", vfxOpRetime},
            {"add_path", vfxOpAddPath},
            {"set_path", vfxOpSetPath},
            {"remove_path", vfxOpRemovePath},
            {"set_marker", vfxOpSetMarker},
            {"remove_marker", vfxOpRemoveMarker},
            {"set_gradient", vfxOpSetGradient},
            {"remove_gradient", vfxOpRemoveGradient},
            {"set_exposed", vfxOpSetExposed},
            {"remove_exposed", vfxOpRemoveExposed},
            {"set_preview", vfxOpSetPreview},
            {"use", vfxOpUse},
            {"apply_style", vfxOpApplyStyle},
            {"apply_color_scheme", vfxOpApplyColorScheme},
            {"randomize", vfxOpRandomize},
        };
        return table;
    }

    // the validation errors of a document, as code|path
    std::set<std::string> vfxOpsErrorKeys(const vfx::VfxDocument& doc, std::vector<vfx::Issue>* errors){
        std::vector<vfx::Issue> issues;
        vfx::validate(doc, issues);
        std::set<std::string> keys;
        for (vfx::Issue& issue : issues){
            if (!issue.error) continue;
            keys.insert(issue.code + "|" + issue.path);
            if (errors) errors->push_back(std::move(issue));
        }
        return keys;
    }

}

// ---------------------------------------------------------------- public

const std::vector<std::string>& vfxOpNames(){
    static const std::vector<std::string> names = []{
        std::vector<std::string> n;
        for (const VfxOpsEntry& e : vfxOpsTable()) n.push_back(e.name);
        return n;
    }();
    return names;
}

std::string vfxOpErrorText(const VfxOpError& error){
    std::string text = error.opIndex >= 0 ? "ops[" + std::to_string(error.opIndex) + "]" : std::string("ops");
    if (!error.op.empty()) text += " " + error.op;
    if (!error.field.empty()) text += " " + error.field;
    text += ": " + error.message;
    if (!error.validHere.empty()){
        text += " Valid here: ";
        const size_t shown = std::min(error.validHere.size(), VFX_OPS_MAX_LISTED);
        for (size_t i = 0; i < shown; i++) text += (i > 0 ? ", " : "") + error.validHere[i];
        if (shown < error.validHere.size()) text += ", and " + std::to_string(error.validHere.size() - shown) + " more";
        text += ".";
    }
    if (!error.nearest.empty()) text += " Did you mean " + vfxOpsQuoted(error.nearest) + "?";
    return text;
}

bool applyOps(vfx::VfxDocument& document, const vfx::Json& ops, const VfxOpContext& context, VfxOpResult& result){
    result = VfxOpResult();
    if (!ops.is_array()){
        result.error.code = "bad_value";
        result.error.field = "ops";
        result.error.message = "ops is an array of op objects {\"op\": \"<name>\", ...}.";
        return false;
    }
    vfx::VfxDocument working = document;
    VfxOpsRun run{working, context, result};
    const std::set<std::string> before = vfxOpsErrorKeys(working, nullptr);
    bool ok = true;
    for (size_t i = 0; i < ops.size() && ok; i++){
        run.index = (int)i;
        run.op.clear();
        const vfx::Json& op = ops[i];
        if (!op.is_object()){
            ok = run.fail("bad_value", "", "An op is an object {\"op\": \"<name>\", ...}.", vfxOpNames());
            break;
        }
        const vfx::Json* name = vfxOpsGet(op, "op");
        if (!name || !name->is_string()){
            ok = run.fail("missing", "op", "Every op names itself: {\"op\": \"<name>\", ...}.", vfxOpNames());
            break;
        }
        const std::string opName = name->get<std::string>();
        VfxOpsHandler handler = nullptr;
        for (const VfxOpsEntry& e : vfxOpsTable()){
            if (opName == e.name) handler = e.handler;
        }
        if (!handler){
            ok = run.fail("unknown_op", "op", "There is no op " + vfxOpsQuoted(opName) + ".", vfxOpNames(), opName);
            break;
        }
        run.op = opName;
        ok = handler(run, op);
        if (!ok) break;
        std::vector<vfx::Issue> errors;
        vfxOpsErrorKeys(working, &errors);
        for (const vfx::Issue& issue : errors){
            if (!before.count(issue.code + "|" + issue.path)){
                ok = run.fail("invalid", issue.path, issue.message);
                break;
            }
        }
    }
    if (!ok){
        const VfxOpError error = result.error;
        result = VfxOpResult();
        result.error = error;
        return false;
    }
    result.changed = vfx::VfxCodec::write(working) != vfx::VfxCodec::write(document);
    document = std::move(working);
    return true;
}

const vfx::Layer* findLayerRef(const vfx::VfxDocument& doc, std::string_view ref){
    VfxOpsMiss miss = VfxOpsMiss::None;
    std::vector<std::string> matches;
    return vfxOpsLookup(doc, ref, miss, matches);
}

bool retimeLayers(vfx::VfxDocument& doc, const std::vector<VfxLayerTiming>& timings, std::string* error){
    for (const VfxLayerTiming& t : timings){
        if (!doc.layers.contains(t.layer)){
            if (error) *error = "the effect has no layer \"" + t.layer + "\"";
            return false;
        }
        if ((t.start && !std::isfinite(*t.start)) || (t.duration && !(*t.duration > 0.0f && std::isfinite(*t.duration)))){
            if (error) *error = "a start is a number of seconds and a duration above 0";
            return false;
        }
    }
    for (const VfxLayerTiming& t : timings){
        vfx::Layer& layer = *doc.layers.find(t.layer);
        if (t.start) vfxOpsMoveStart(doc, layer, *t.start);
        if (t.duration){
            layer.hasDuration = true;
            layer.duration = *t.duration;
        }
    }
    return true;
}

bool moveLayer(vfx::VfxDocument& doc, const std::string& layerId, size_t drawIndex){
    if (!doc.layers.contains(layerId)) return false;
    std::vector<std::string> ids;
    for (const vfx::Layer* l : vfx::orderedLayers(doc)){
        if (l->id != layerId) ids.push_back(l->id);
    }
    ids.insert(ids.begin() + (std::ptrdiff_t)std::min(drawIndex, ids.size()), layerId);
    for (size_t i = 0; i < ids.size(); i++) doc.layers.find(ids[i])->order = (int)i;
    return true;
}

vfx::FieldSetResult setLayerValue(vfx::VfxDocument& doc, const std::string& layerId, std::string_view key, const vfx::Value& value){
    vfx::FieldSetResult r;
    vfx::Layer* layer = doc.layers.find(layerId);
    if (!layer){
        r.error = "the effect has no layer \"" + layerId + "\"";
        return r;
    }
    if (const vfx::FieldDesc* pf = vfx::findPlacementField(key)){
        if (!vfx::valueFits(*pf, value, &r.error)) return r;
        vfx::setPlacementValue(layer->placement, key, vfx::clampValue(*pf, value, &r.clamped));
        layer->hasPlacement = true;
        r.ok = true;
        return r;
    }
    return vfx::setValue(*layer, key, value);
}

bool setMarkerTime(vfx::VfxDocument& doc, const std::string& marker, float time){
    vfx::Marker* m = doc.markers.find(marker);
    if (!m || !std::isfinite(time)) return false;
    m->time = time;
    return true;
}

bool detachFromMarker(vfx::VfxDocument& doc, const std::string& layerId){
    vfx::Layer* layer = doc.layers.find(layerId);
    if (!layer || !layer->start.attached()) return false;
    const float seconds = vfx::resolveStart(doc, *layer);
    layer->start = vfx::LayerStart();
    layer->start.seconds = seconds;
    return true;
}

bool clampToDuration(vfx::VfxDocument& doc, float duration){
    if (!(duration > 0.0f && std::isfinite(duration))) return false;
    bool changed = duration != doc.duration;
    doc.duration = duration;
    for (auto& e : doc.layers){
        vfx::Layer& layer = e.value;
        if (!layer.known()) continue;
        if (layer.hasDuration && layer.duration > duration){
            layer.duration = duration;
            changed = true;
        }
        const float length = vfx::layerDuration(layer);
        const float start = vfx::resolveStart(doc, layer);
        // past the end, or too close to it to keep a usable bar: the bar moves to end there
        if (start >= duration || (layer.hasDuration && start + length > duration && duration - start < VFX_OPS_MIN_DURATION)){
            vfxOpsMoveStart(doc, layer, std::max(0.0f, duration - length));
            changed = true;
        }
        if (layer.hasDuration){
            const float s = vfx::resolveStart(doc, layer);
            if (s + layer.duration > duration){
                layer.duration = duration - std::max(0.0f, s);
                changed = true;
            }
        }
    }
    return changed;
}

VfxMergeResult mergeDocument(vfx::VfxDocument& target, const vfx::VfxDocument& source, const VfxMergeOptions& o){
    VfxMergeResult r;
    if (!(o.scale > 0.0f && std::isfinite(o.scale))){
        r.error = "scale is a factor above 0.";
        return r;
    }
    if (!o.atMarker.empty() && !target.markers.contains(o.atMarker)){
        r.error = "The effect has no marker \"" + o.atMarker + "\".";
        return r;
    }
    if (!o.path.empty() && !target.paths.contains(o.path)){
        r.error = "The effect has no path \"" + o.path + "\".";
        return r;
    }
    if (!o.role.empty() && !target.gradients.contains(o.role)){
        r.error = "The effect has no gradient role \"" + o.role + "\".";
        return r;
    }

    // the source's slots: named in library.slots, else its first marker, path and role
    const auto slot = [&source](const char* key, const std::vector<std::string>& ids){
        if (source.hasLibrary){
            const auto slots = source.library.unknown.find("slots");
            if (slots != source.library.unknown.end() && slots->is_object()){
                const auto s = slots->find(key);
                if (s != slots->end() && s->is_string() && std::find(ids.begin(), ids.end(), s->get<std::string>()) != ids.end())
                    return s->get<std::string>();
            }
        }
        return ids.empty() ? std::string() : ids.front();
    };
    const std::string anchor = slot("marker", vfxOpsIds(source.markers));
    const std::string pathSlot = slot("path", vfxOpsIds(source.paths));
    const std::string roleSlot = slot("role", vfxOpsIds(source.gradients));

    float anchorTime = 0.0f;
    if (!anchor.empty()) vfx::markerTime(source, anchor, anchorTime);
    float at = o.atTime;
    if (!o.atMarker.empty()) vfx::markerTime(target, o.atMarker, at);
    const float shift = at - anchorTime;

    std::map<std::string, std::string> markerMap, pathMap, roleMap, layerMap;
    float end = 0.0f;
    for (const auto& m : source.markers){
        if (m.id == anchor && !o.atMarker.empty()){
            markerMap[m.id] = o.atMarker;
            continue;
        }
        const std::string id = vfxOpsFreshId(target.markers, m.id);
        vfx::Marker copy = m.value;
        copy.time = std::max(0.0f, copy.time + shift);
        end = std::max(end, copy.time);
        target.markers.set(id, copy);
        markerMap[m.id] = id;
        r.markers.push_back(id);
    }
    for (const auto& p : source.paths){
        if (p.id == pathSlot && !o.path.empty()){
            pathMap[p.id] = o.path;
            continue;
        }
        const std::string id = vfxOpsFreshId(target.paths, p.id);
        vfx::Path copy = p.value;
        if (o.scale != 1.0f) vfxOpsScalePath(copy, o.scale);
        target.paths.set(id, std::move(copy));
        pathMap[p.id] = id;
        r.paths.push_back(id);
    }
    for (const auto& g : source.gradients){
        if (g.id == roleSlot && !o.role.empty()){
            roleMap[g.id] = o.role;
            continue;
        }
        const std::string id = vfxOpsFreshId(target.gradients, g.id);
        target.gradients.set(id, g.value);
        roleMap[g.id] = id;
        r.gradients.push_back(id);
    }

    const auto mapped = [](const std::map<std::string, std::string>& map, const std::string& id){
        const auto it = map.find(id);
        return it != map.end() ? it->second : id;
    };
    int order = vfxOpsTopOrder(target);
    for (const vfx::Layer* layer : vfx::orderedLayers(source)){
        vfx::Layer copy = *layer;
        copy.id = vfxOpsFreshId(target.layers, layer->id);
        copy.order = order++;
        copy.name = uniqueLayerName(target, layer->name.empty() ? copy.id : layer->name);
        if (copy.start.attached()){
            if (markerMap.count(copy.start.marker)){
                copy.start.marker = markerMap[copy.start.marker];
            }else{
                // a marker the source lacks counts as 0: the layer keeps that time
                copy.start.seconds = copy.start.offset + shift;
                copy.start.marker.clear();
                copy.start.offset = 0.0f;
            }
        }else{
            copy.start.seconds += shift;
        }
        if (copy.hasPlacement && !copy.placement.path.empty()) copy.placement.path = mapped(pathMap, copy.placement.path);
        if (copy.known()){
            for (const vfx::FieldDesc& field : vfx::fieldsOf(copy.type)){
                const auto it = copy.values.find(field.key);
                if (it == copy.values.end()) continue;
                std::string* token = std::get_if<std::string>(&it->second);
                if (!token || token->empty()) continue;
                if (field.type == vfx::FieldType::PathRef) *token = mapped(pathMap, *token);
                else if (field.type == vfx::FieldType::RoleRef || field.type == vfx::FieldType::Gradient) *token = mapped(roleMap, *token);
            }
        }
        if (o.scale != 1.0f) vfxOpsScaleLayer(copy, o.scale);
        layerMap[layer->id] = copy.id;
        const std::string id = copy.id;
        target.layers.set(id, std::move(copy));
        end = std::max(end, vfx::layerEnd(target, *target.layers.find(id)));
        r.layers.push_back(id);
    }
    for (const auto& e : source.exposed){
        vfx::Exposed copy = e.value;
        for (vfx::ExposedTarget& t : copy.targets) t.layer = mapped(layerMap, t.layer);
        if (!copy.role.empty()) copy.role = mapped(roleMap, copy.role);
        const std::string id = vfxOpsFreshId(target.exposed, e.id);
        target.exposed.set(id, std::move(copy));
        r.exposed.push_back(id);
    }
    if (end > target.duration) target.duration = end;
    r.ok = true;
    return r;
}

std::string uniqueLayerName(const vfx::VfxDocument& doc, const std::string& base){
    const auto taken = [&doc](const std::string& name){
        for (const auto& e : doc.layers){
            if (e.value.name == name) return true;
        }
        return false;
    };
    if (!taken(base)) return base;
    for (int n = 2;; n++){
        const std::string name = base + " " + std::to_string(n);
        if (!taken(name)) return name;
    }
}

bool applySurfaceStyle(vfx::Layer& layer, const VfxSurfaceStyle& style){
    if (!layer.known() || (layer.type != vfx::LayerType::Ribbon && layer.type != vfx::LayerType::Mesh)) return false;
    for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
        const std::string_view key = field.key;
        if (std::string_view(field.group) != "Surface" || key == "softIntersection" || key == "patternTexture") continue;
        if (key == "gradient" && style.keepsGradient) continue;
        const auto it = std::find_if(style.values.begin(), style.values.end(), [key](const auto& v){ return v.first == key; });
        if (it != style.values.end()) vfx::setValue(layer, key, it->second);
        else vfx::resetValue(layer, key);
    }
    return true;
}

bool attachLayerToPath(vfx::Layer& layer, const std::string& pathId){
    if (!layer.known() || !vfx::layerTakesPlacement(layer.type) || layer.type == vfx::LayerType::Overlay) return false;
    if (layer.type == vfx::LayerType::Particles){
        if (!vfx::setValue(layer, "path", vfx::tokenValue(pathId)).ok) return false;
        if (layer.hasPlacement && !layer.placement.path.empty()) layer.placement.path = pathId;
        return true;
    }
    layer.hasPlacement = true;
    layer.placement.path = pathId;
    return true;
}

}  // namespace jasperengine::editor::vfxedit
