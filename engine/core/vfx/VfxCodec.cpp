// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxCodec.h"

#include "VfxLayerFields.h"
#include "VfxMigrations.h"
#include "VfxPaths.h"

#include "math/CurveJson.h"
#include "spline/SplineJson.h"
#include "util/NearestName.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    // ---------------------------------------------------------------- issues

    void codecIssue(std::vector<Issue>& issues, bool error, const char* code, const std::string& path, const std::string& message,
                    const std::string& layer = std::string()){
        Issue issue;
        issue.error = error;
        issue.code = code;
        issue.path = path;
        issue.message = message;
        issue.layer = layer;
        issues.push_back(std::move(issue));
    }

    void codecWarn(std::vector<Issue>& issues, const char* code, const std::string& path, const std::string& message,
                   const std::string& layer = std::string()){
        codecIssue(issues, false, code, path, message, layer);
    }

    void codecUnknown(std::vector<Issue>& issues, const std::string& path, const std::string& key, const char* what,
                      const std::vector<std::string>& known, const std::string& layer = std::string()){
        Issue issue;
        issue.error = false;
        issue.code = "unknown_key";
        issue.path = path;
        issue.message = std::string("unknown ") + what + " member \"" + key + "\", kept as it is" + NearestNameSuffix(key, known);
        issue.layer = layer;
        issue.unknownKey = true;
        issues.push_back(std::move(issue));
    }

    // curvejson's and SplineJson's issues, under `path`. A value read past is recovered (it takes
    // its default), so they arrive here as warnings.
    void codecTakeIssues(const std::vector<curvejson::Issue>& from, const std::string& path, std::vector<Issue>& issues,
                         const std::string& layer){
        for (const curvejson::Issue& i : from){
            Issue issue;
            issue.error = false;
            issue.code = i.unknownKey ? "unknown_key" : "bad_value";
            issue.path = path + i.path;
            issue.message = i.message;
            issue.layer = layer;
            issue.unknownKey = i.unknownKey;
            issues.push_back(std::move(issue));
        }
    }

    // a number as a person writes it: 0.99, not 0.990000
    std::string codecNumber(float value){
        char text[32];
        std::snprintf(text, sizeof(text), "%g", (double)value);
        return text;
    }

    std::string codecMember(const std::string& path, const std::string& key){
        return path.empty() ? key : path + "." + key;
    }

    std::string codecIndexed(const std::string& path, size_t index){
        return path + "[" + std::to_string(index) + "]";
    }

    const std::vector<std::string>& codecDocumentMembers(){
        static const std::vector<std::string> members = {"format", "version", "guid", "duration", "loop", "seed", "fromStarter", "markers",
                                                         "paths", "gradients", "exposed", "layers", "preview", "library"};
        return members;
    }

    const std::vector<std::string>& codecLayerStructural(){
        static const std::vector<std::string> members = {"name", "type", "enabled", "order", "start", "duration", "placement",
                                                         "effect", "inline", "overrides"};
        return members;
    }

    std::vector<std::string> codecLayerMembers(LayerType type){
        std::vector<std::string> members = codecLayerStructural();
        for (const std::string& key : fieldKeysOf(type))
            members.push_back(key);
        return members;
    }

    // ---------------------------------------------------------------- scalars

    Json codecFloat(float value){
        return Json(curvejson::jsonFloat(value));
    }

    Json codecVector2(const Vector2& v){
        return Json::array({codecFloat(v.x), codecFloat(v.y)});
    }

    Json codecVector3(const Vector3& v){
        return Json::array({codecFloat(v.x), codecFloat(v.y), codecFloat(v.z)});
    }

    // opaque colours as [r, g, b]
    Json codecColor(const Vector4& c){
        Json j = Json::array({codecFloat(c.x), codecFloat(c.y), codecFloat(c.z)});
        if (c.w != 1.0f)
            j.push_back(codecFloat(c.w));
        return j;
    }

    bool codecReadFloat(const Json& j, float& out){
        if (!j.is_number())
            return false;
        const float v = j.get<float>();
        if (!std::isfinite(v))
            return false;
        out = v;
        return true;
    }

    bool codecReadFloats(const Json& j, float* out, size_t count){
        if (!j.is_array() || j.size() != count)
            return false;
        for (size_t i = 0; i < count; i++){
            if (!codecReadFloat(j[i], out[i]))
                return false;
        }
        return true;
    }

    bool codecReadVector3(const Json& j, Vector3& out){
        float v[3] = {0.0f, 0.0f, 0.0f};
        if (!codecReadFloats(j, v, 3))
            return false;
        out = Vector3(v[0], v[1], v[2]);
        return true;
    }

    // [r, g, b], [r, g, b, a] (sRGB-encoded) or "#rrggbb" / "#rrggbbaa"
    bool codecReadColor(const Json& j, Vector4& out){
        if (j.is_string()){
            std::string hex = j.get<std::string>();
            if (!hex.empty() && hex[0] == '#') hex.erase(0, 1);
            if (hex.size() != 6 && hex.size() != 8) return false;
            float v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            for (size_t i = 0; i < hex.size() / 2; i++){
                const std::string pair = hex.substr(i * 2, 2);
                char* end = nullptr;
                const long byte = std::strtol(pair.c_str(), &end, 16);
                if (!end || *end != '\0') return false;
                v[i] = (float)byte / 255.0f;
            }
            out = Vector4(v[0], v[1], v[2], v[3]);
            return true;
        }
        if (!j.is_array() || (j.size() != 3 && j.size() != 4))
            return false;
        float v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        for (size_t i = 0; i < j.size(); i++){
            if (!codecReadFloat(j[i], v[i]))
                return false;
        }
        out = Vector4(v[0], v[1], v[2], v[3]);
        return true;
    }

    bool codecReadWhole(const Json& j, long long& out){
        if (j.is_number_integer()){
            out = j.get<long long>();
            return true;
        }
        if (j.is_number_float()){
            const double d = j.get<double>();
            if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9.0e15){
                out = (long long)d;
                return true;
            }
        }
        return false;
    }

    // ---------------------------------------------------------------- canonical text

    bool codecIsScalar(const Json& j){
        return !j.is_object() && !j.is_array();
    }

    void codecPrintScalar(const Json& j, std::string& out){
        if (j.is_number_float()){
            const double d = j.get<double>();
            // whole numbers without a fraction (and -0 as 0): "duration": 2, not 2.0
            if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 1.0e15){
                out += std::to_string((long long)d);
                return;
            }
            out += j.dump();
            return;
        }
        if (j.is_string()){
            out += j.dump(-1, ' ', false, Json::error_handler_t::replace);
            return;
        }
        out += j.dump();
    }

    void codecPrint(const Json& j, int indent, std::string& out){
        const std::string pad((size_t)indent + 2, ' ');
        if (j.is_object()){
            if (j.empty()){
                out += "{}";
                return;
            }
            out += "{\n";
            bool firstMember = true;
            for (auto it = j.begin(); it != j.end(); ++it){
                if (!firstMember) out += ",\n";
                firstMember = false;
                out += pad;
                codecPrintScalar(Json(it.key()), out);
                out += ": ";
                codecPrint(*it, indent + 2, out);
            }
            out += "\n" + std::string((size_t)indent, ' ') + "}";
            return;
        }
        if (j.is_array()){
            if (j.empty()){
                out += "[]";
                return;
            }
            const bool flat = std::all_of(j.begin(), j.end(), [](const Json& e){ return codecIsScalar(e); });
            if (flat){
                out += "[";
                for (size_t i = 0; i < j.size(); i++){
                    if (i > 0) out += ", ";
                    codecPrintScalar(j[i], out);
                }
                out += "]";
                return;
            }
            out += "[\n";
            for (size_t i = 0; i < j.size(); i++){
                if (i > 0) out += ",\n";
                out += pad;
                codecPrint(j[i], indent + 2, out);
            }
            out += "\n" + std::string((size_t)indent, ' ') + "]";
            return;
        }
        codecPrintScalar(j, out);
    }

    // ---------------------------------------------------------------- members

    bool codecReadStart(const Json& j, LayerStart& start, std::vector<Issue>& issues, const std::string& path, const std::string& layer){
        start = LayerStart();
        float seconds = 0.0f;
        if (codecReadFloat(j, seconds)){
            start.seconds = seconds;
            return true;
        }
        if (!j.is_object() || !j.contains("at") || !j["at"].is_string() || j["at"].get<std::string>().empty()){
            codecWarn(issues, "bad_value", path, "start is a number of seconds or {\"at\": \"<marker>\", \"offset\": <seconds>}: 0", layer);
            return false;
        }
        start.marker = j["at"].get<std::string>();
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            if (key == "at") continue;
            if (key == "offset"){
                float offset = 0.0f;
                if (codecReadFloat(*it, offset))
                    start.offset = offset;
                else
                    codecWarn(issues, "bad_value", path + ".offset", "offset is a number of seconds: 0", layer);
                continue;
            }
            Issue issue;
            issue.error = false;
            issue.code = "unknown_key";
            issue.path = path + "." + key;
            issue.message = "unknown start member \"" + key + "\", read past (a start is {at, offset})";
            issue.layer = layer;
            issue.unknownKey = true;
            issues.push_back(std::move(issue));
        }
        return true;
    }

    Json codecStart(const LayerStart& start){
        if (!start.attached())
            return codecFloat(start.seconds);
        Json j = Json::object();
        j["at"] = start.marker;
        if (start.offset != 0.0f)
            j["offset"] = codecFloat(start.offset);
        return j;
    }

    bool codecReadMarker(const Json& j, Marker& marker, std::vector<Issue>& issues, const std::string& path){
        marker = Marker();
        float time = 0.0f;
        if (codecReadFloat(j, time)){
            marker.time = time;
            return true;
        }
        if (!j.is_object()){
            codecWarn(issues, "bad_value", path, "a marker is a number of seconds or {\"time\", \"sound\"}: dropped");
            return false;
        }
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "time"){
                if (!codecReadFloat(*it, marker.time))
                    codecWarn(issues, "bad_value", at, "time is a number of seconds: 0");
            }else if (key == "sound"){
                if (it->is_string())
                    marker.sound = it->get<std::string>();
                else
                    codecWarn(issues, "bad_value", at, "sound is the path of a .soundevent");
            }else{
                marker.unknown[key] = *it;
                codecUnknown(issues, at, key, "marker", {"time", "sound"});
            }
        }
        return true;
    }

    Json codecMarker(const Marker& marker){
        if (marker.sound.empty() && marker.unknown.empty())
            return codecFloat(marker.time);
        Json j = Json::object();
        j["time"] = codecFloat(marker.time);
        if (!marker.sound.empty())
            j["sound"] = marker.sound;
        for (auto it = marker.unknown.begin(); it != marker.unknown.end(); ++it)
            j[it.key()] = *it;
        return j;
    }

    bool codecReadExposed(const Json& j, Exposed& e, std::vector<Issue>& issues, const std::string& path){
        e = Exposed();
        if (!j.is_object()){
            codecWarn(issues, "bad_value", path, "an exposed parameter is an object {type, default, ...}: dropped");
            return false;
        }
        const Json* type = j.contains("type") ? &j["type"] : nullptr;
        if (!type || !type->is_string()){
            codecWarn(issues, "bad_value", path + ".type", "an exposed parameter needs its type: float, color or gradient; dropped");
            return false;
        }
        if (!exposedTypeFromKey(type->get<std::string>(), e.type)){
            e.unknownType = type->get<std::string>();
            for (auto it = j.begin(); it != j.end(); ++it){
                if (it.key() != "type") e.unknown[it.key()] = *it;
            }
            codecWarn(issues, "unknown_type", path + ".type",
                      "the exposed type \"" + e.unknownType + "\" is not known to this build: kept as it is");
            return true;
        }
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "type"){
                continue;
            }else if (key == "default"){
                if (e.type == ExposedType::Float){
                    if (!codecReadFloat(*it, e.defaultFloat)) codecWarn(issues, "bad_value", at, "a float's default is a number: 0");
                }else if (e.type == ExposedType::Color){
                    if (!codecReadColor(*it, e.defaultColor)) codecWarn(issues, "bad_value", at, "a color's default is [r, g, b(, a)]: white");
                }else{
                    std::vector<curvejson::Issue> ci;
                    Gradient g;
                    if (curvejson::gradientFromJson(*it, g, ci)){
                        e.defaultGradient = g;
                        e.hasDefaultGradient = true;
                    }
                    codecTakeIssues(ci, at, issues, "");
                }
            }else if (key == "min"){
                if (!codecReadFloat(*it, e.min)) codecWarn(issues, "bad_value", at, "min is a number: 0");
            }else if (key == "max"){
                if (!codecReadFloat(*it, e.max)) codecWarn(issues, "bad_value", at, "max is a number: 1");
            }else if (key == "role"){
                if (it->is_string()) e.role = it->get<std::string>();
                else codecWarn(issues, "bad_value", at, "role is the name of a gradient role");
            }else if (key == "targets"){
                if (!it->is_array()){
                    codecWarn(issues, "bad_value", at, "targets is an array of {layer, field, mode}");
                    continue;
                }
                for (size_t i = 0; i < it->size(); i++){
                    const Json& t = (*it)[i];
                    const std::string tat = codecIndexed(at, i);
                    if (!t.is_object() || !t.contains("layer") || !t["layer"].is_string() || !t.contains("field") || !t["field"].is_string()){
                        codecWarn(issues, "bad_value", tat, "a target is {\"layer\": \"<id>\", \"field\": \"<key>\", \"mode\": \"set\"|\"scale\"}: dropped");
                        continue;
                    }
                    ExposedTarget target;
                    target.layer = t["layer"].get<std::string>();
                    target.field = t["field"].get<std::string>();
                    for (auto m = t.begin(); m != t.end(); ++m){
                        if (m.key() == "layer" || m.key() == "field") continue;
                        if (m.key() == "mode"){
                            const std::string mode = m->is_string() ? m->get<std::string>() : std::string();
                            if (mode == "scale") target.mode = TargetMode::Scale;
                            else if (mode != "set") codecWarn(issues, "bad_value", tat + ".mode", "mode is set or scale: set");
                            continue;
                        }
                        codecUnknown(issues, tat + "." + m.key(), m.key(), "target", {"layer", "field", "mode"});
                    }
                    e.targets.push_back(std::move(target));
                }
            }else{
                e.unknown[key] = *it;
                codecUnknown(issues, at, key, "exposed parameter", {"type", "default", "min", "max", "role", "targets"});
            }
        }
        return true;
    }

    Json codecExposed(const Exposed& e){
        Json j = Json::object();
        if (!e.unknownType.empty()){
            j["type"] = e.unknownType;
            for (auto it = e.unknown.begin(); it != e.unknown.end(); ++it)
                j[it.key()] = *it;
            return j;
        }
        j["type"] = exposedTypeKey(e.type);
        if (!e.role.empty())
            j["role"] = e.role;
        if (e.type == ExposedType::Float){
            j["default"] = codecFloat(e.defaultFloat);
            j["min"] = codecFloat(e.min);
            j["max"] = codecFloat(e.max);
        }else if (e.type == ExposedType::Color){
            j["default"] = codecColor(e.defaultColor);
        }else if (e.hasDefaultGradient){
            j["default"] = curvejson::gradientToJson(e.defaultGradient);
        }
        if (!e.targets.empty()){
            Json targets = Json::array();
            for (const ExposedTarget& t : e.targets){
                Json tj = Json::object();
                tj["layer"] = t.layer;
                tj["field"] = t.field;
                if (t.mode == TargetMode::Scale)
                    tj["mode"] = "scale";
                targets.push_back(std::move(tj));
            }
            j["targets"] = std::move(targets);
        }
        for (auto it = e.unknown.begin(); it != e.unknown.end(); ++it)
            j[it.key()] = *it;
        return j;
    }

    void codecReadPreview(const Json& j, Preview& p, std::vector<Issue>& issues, const std::string& path){
        p = Preview();
        if (!j.is_object()){
            codecWarn(issues, "bad_value", path, "preview is an object: defaults");
            return;
        }
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "camera"){
                if (!it->is_object()){
                    codecWarn(issues, "bad_value", at, "camera is {target, yaw, pitch, distance}: the default");
                    continue;
                }
                for (auto c = it->begin(); c != it->end(); ++c){
                    const std::string cat = at + "." + c.key();
                    bool ok = true;
                    if (c.key() == "target") ok = codecReadVector3(*c, p.camera.target);
                    else if (c.key() == "yaw") ok = codecReadFloat(*c, p.camera.yaw);
                    else if (c.key() == "pitch") ok = codecReadFloat(*c, p.camera.pitch);
                    else if (c.key() == "distance") ok = codecReadFloat(*c, p.camera.distance) && p.camera.distance > 0.0f;
                    else codecUnknown(issues, cat, c.key(), "camera", {"target", "yaw", "pitch", "distance"});
                    if (!ok){
                        p.camera = PreviewCamera();
                        codecWarn(issues, "bad_value", cat, "not a valid camera value: the default camera");
                        break;
                    }
                }
            }else if (key == "background"){
                const std::vector<std::string>& known = previewBackgrounds();
                const std::string value = it->is_string() ? it->get<std::string>() : std::string();
                if (std::find(known.begin(), known.end(), value) != known.end())
                    p.background = value;
                else
                    codecWarn(issues, "bad_value", at, "background is dark, light, checker, sky or plates: dark" + NearestNameSuffix(value, known));
            }else if (key == "figure"){
                if (it->is_boolean()) p.figure = it->get<bool>();
                else codecWarn(issues, "bad_value", at, "figure is true or false");
            }else if (key == "look" || key == "backdrop" || key == "foreground"){
                if (!it->is_string()){
                    codecWarn(issues, "bad_value", at, key + " is a string");
                    continue;
                }
                std::string& target = key == "look" ? p.look : (key == "backdrop" ? p.backdrop : p.foreground);
                target = it->get<std::string>();
            }else{
                p.unknown[key] = *it;
                codecUnknown(issues, at, key, "preview", {"camera", "background", "figure", "look", "backdrop", "foreground"});
            }
        }
    }

    Json codecPreview(const Preview& p){
        Json j = Json::object();
        const PreviewCamera defaults{};
        if (!(p.camera == defaults)){
            Json c = Json::object();
            if (!(p.camera.target == defaults.target)) c["target"] = codecVector3(p.camera.target);
            if (p.camera.yaw != defaults.yaw) c["yaw"] = codecFloat(p.camera.yaw);
            if (p.camera.pitch != defaults.pitch) c["pitch"] = codecFloat(p.camera.pitch);
            if (p.camera.distance != defaults.distance) c["distance"] = codecFloat(p.camera.distance);
            j["camera"] = std::move(c);
        }
        if (p.background != "dark") j["background"] = p.background;
        if (p.figure) j["figure"] = true;
        if (!p.look.empty()) j["look"] = p.look;
        if (!p.backdrop.empty()) j["backdrop"] = p.backdrop;
        if (!p.foreground.empty()) j["foreground"] = p.foreground;
        for (auto it = p.unknown.begin(); it != p.unknown.end(); ++it)
            j[it.key()] = *it;
        return j;
    }

    bool codecReadStrings(const Json& j, std::vector<std::string>& out){
        if (!j.is_array()) return false;
        out.clear();
        for (const Json& e : j){
            if (!e.is_string()) return false;
            out.push_back(e.get<std::string>());
        }
        return true;
    }

    void codecReadLibrary(const Json& j, LibraryInfo& lib, std::vector<Issue>& issues, const std::string& path){
        lib = LibraryInfo();
        if (!j.is_object()){
            codecWarn(issues, "bad_value", path, "library is {id, name, tags, synonyms, provenance}");
            return;
        }
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "id"){
                if (it->is_string()) lib.id = it->get<std::string>();
                else codecWarn(issues, "bad_value", at, "id is \"<family>/<slug>\"");
            }else if (key == "name"){
                if (!it->is_object()){
                    codecWarn(issues, "bad_value", at, "name is {\"en\": \"...\", \"ja\": \"...\"}");
                    continue;
                }
                for (auto n = it->begin(); n != it->end(); ++n){
                    if (!n->is_string()){
                        codecWarn(issues, "bad_value", at + "." + n.key(), "a name is a string");
                    }else if (n.key() == "en"){
                        lib.nameEn = n->get<std::string>();
                    }else if (n.key() == "ja"){
                        lib.nameJa = n->get<std::string>();
                    }else{
                        codecUnknown(issues, at + "." + n.key(), n.key(), "name", {"en", "ja"});
                    }
                }
            }else if (key == "tags" || key == "synonyms"){
                if (!codecReadStrings(*it, key == "tags" ? lib.tags : lib.synonyms))
                    codecWarn(issues, "bad_value", at, key + " is an array of strings");
            }else if (key == "provenance"){
                lib.provenance = *it;
            }else{
                lib.unknown[key] = *it;
                codecUnknown(issues, at, key, "library", {"id", "name", "tags", "synonyms", "provenance"});
            }
        }
    }

    Json codecLibrary(const LibraryInfo& lib){
        Json j = Json::object();
        j["id"] = lib.id;
        Json name = Json::object();
        name["en"] = lib.nameEn;
        if (!lib.nameJa.empty()) name["ja"] = lib.nameJa;
        j["name"] = std::move(name);
        if (!lib.tags.empty()) j["tags"] = lib.tags;
        if (!lib.synonyms.empty()) j["synonyms"] = lib.synonyms;
        if (!lib.provenance.is_null()) j["provenance"] = lib.provenance;
        for (auto it = lib.unknown.begin(); it != lib.unknown.end(); ++it)
            j[it.key()] = *it;
        return j;
    }

}

// ---------------------------------------------------------------- values

Json VfxCodec::valueToJson(const FieldDesc& field, const Value& value){
    if (const bool* b = std::get_if<bool>(&value)) return Json(*b);
    if (const float* f = std::get_if<float>(&value)) return codecFloat(*f);
    if (const Vector2* v2 = std::get_if<Vector2>(&value)) return codecVector2(*v2);
    if (const Vector3* v3 = std::get_if<Vector3>(&value)) return codecVector3(*v3);
    if (const Vector4* c = std::get_if<Vector4>(&value)) return codecColor(*c);
    if (const std::string* s = std::get_if<std::string>(&value)) return Json(*s);
    if (const Curve* curve = std::get_if<Curve>(&value)) return curvejson::curveToJson(*curve);
    if (const Gradient* g = std::get_if<Gradient>(&value)) return curvejson::gradientToJson(*g);
    (void)field;
    return Json();
}

bool VfxCodec::valueFromJson(const FieldDesc& field, const Json& j, Value& value, std::vector<Issue>& issues, const std::string& path){
    Value read;
    bool ok = false;
    std::string expected;
    switch (field.type){
        case FieldType::Bool:
            ok = j.is_boolean();
            if (ok) read = boolValue(j.get<bool>());
            expected = "true or false";
            break;
        case FieldType::Number:
        case FieldType::Int: {
            float f = 0.0f;
            ok = codecReadFloat(j, f);
            if (ok) read = numberValue(f);
            expected = field.type == FieldType::Int ? "a whole number" : "a number";
            break;
        }
        case FieldType::Vector2: {
            float v[2] = {0.0f, 0.0f};
            ok = codecReadFloats(j, v, 2);
            if (ok) read = vector2Value(Vector2(v[0], v[1]));
            expected = "[x, y]";
            break;
        }
        case FieldType::Vector3: {
            Vector3 v;
            ok = codecReadVector3(j, v);
            if (ok) read = vector3Value(v);
            expected = "[x, y, z]";
            break;
        }
        case FieldType::Color: {
            Vector4 c;
            ok = codecReadColor(j, c);
            if (ok) read = colorValue(c);
            expected = "a colour [r, g, b] or [r, g, b, a] (sRGB, 0 to 1)";
            break;
        }
        case FieldType::Enum: {
            const std::string token = j.is_string() ? j.get<std::string>() : std::string();
            ok = field.findOption(token) != nullptr;
            if (ok) read = tokenValue(token);
            std::string list;
            for (const EnumOption& o : field.options)
                list += (list.empty() ? "" : ", ") + std::string(o.token);
            expected = "one of " + list + NearestNameSuffix(token, field.optionTokens());
            break;
        }
        case FieldType::Text:
        case FieldType::Asset:
        case FieldType::PathRef:
        case FieldType::RoleRef:
            ok = j.is_string();
            if (ok) read = tokenValue(j.get<std::string>());
            expected = field.type == FieldType::PathRef ? "a path id" : (field.type == FieldType::RoleRef ? "a gradient role name" : "a string");
            break;
        case FieldType::Curve: {
            std::vector<curvejson::Issue> ci;
            Curve curve;
            ok = curvejson::curveFromJson(j, curve, ci);
            codecTakeIssues(ci, path, issues, "");
            if (ok) read = curveValue(std::move(curve));
            expected = "a curve [[time, value, inTangent, outTangent], ...]";
            break;
        }
        case FieldType::Gradient: {
            if (j.is_string()){
                ok = true;
                read = tokenValue(j.get<std::string>());
                break;
            }
            std::vector<curvejson::Issue> ci;
            Gradient g;
            ok = curvejson::gradientFromJson(j, g, ci);
            codecTakeIssues(ci, path, issues, "");
            if (ok) read = gradientValue(std::move(g));
            expected = "a gradient role name or {colorKeys, alphaKeys}";
            break;
        }
    }
    if (!ok){
        codecWarn(issues, "bad_value", path, std::string(field.label) + " is " + expected + ": the default is used");
        return false;
    }
    bool clamped = false;
    value = clampValue(field, read, &clamped);
    if (clamped){
        codecWarn(issues, "out_of_range", path,
                  std::string(field.label) + " is outside " + codecNumber(field.minValue) + " to " + codecNumber(field.maxValue) +
                  (field.type == FieldType::Int ? " (or not whole)" : "") + ": clamped");
    }
    return true;
}

// ---------------------------------------------------------------- placement

Json VfxCodec::placementToJson(const Placement& p){
    Json j = Json::object();
    const Vector3 zero(0.0f, 0.0f, 0.0f);
    if (!(p.position == zero)) j["position"] = codecVector3(p.position);
    if (!(p.rotation == zero)) j["rotation"] = codecVector3(p.rotation);
    if (!p.path.empty()) j["path"] = p.path;
    if (p.pinned) j["at"] = codecFloat(p.at);
    if (p.from != 0.0f) j["from"] = codecFloat(p.from);
    if (p.to != 1.0f) j["to"] = codecFloat(p.to);
    if (p.ease != "linear") j["ease"] = p.ease;
    if (p.align != Align::None) j["align"] = alignKey(p.align);
    for (auto it = p.unknown.begin(); it != p.unknown.end(); ++it)
        j[it.key()] = *it;
    return j;
}

bool VfxCodec::placementFromJson(const Json& j, Placement& p, std::vector<Issue>& issues, const std::string& path){
    p = Placement();
    if (!j.is_object()){
        codecWarn(issues, "bad_value", path, "placement is {position, rotation, path, at, from, to, ease, align}: fixed at the origin");
        return false;
    }
    for (auto it = j.begin(); it != j.end(); ++it){
        const std::string& key = it.key();
        const std::string at = path + "." + key;
        if (key == "path"){
            if (it->is_string()) p.path = it->get<std::string>();
            else codecWarn(issues, "bad_value", at, "path is the id of one of the document's paths");
            continue;
        }
        const FieldDesc* field = findPlacementField(key);
        if (!field){
            p.unknown[key] = *it;
            codecUnknown(issues, at, key, "placement", {"position", "rotation", "path", "at", "from", "to", "ease", "align"});
            continue;
        }
        Value v;
        if (valueFromJson(*field, *it, v, issues, at))
            setPlacementValue(p, key, v);
    }
    return true;
}

// ---------------------------------------------------------------- paths

Json VfxCodec::pathToJson(const Path& path){
    Json j = Json::object();
    if (path.isTemplate()){
        j["template"] = path.templateKey;
        if (const PathTemplateDesc* t = findPathTemplate(path.templateKey)){
            for (const PathParamDesc& param : t->params){
                const auto it = path.params.find(param.key);
                if (it != path.params.end())
                    j[param.key] = codecFloat(it->second);
            }
        }
    }else{
        const Json knots = spline::splineToJson(path.spline);
        for (auto it = knots.begin(); it != knots.end(); ++it)
            j[it.key()] = *it;
    }
    for (auto it = path.unknown.begin(); it != path.unknown.end(); ++it)
        j[it.key()] = *it;
    return j;
}

bool VfxCodec::pathFromJson(const Json& j, Path& out, std::vector<Issue>& issues, const std::string& path){
    out = Path();
    if (!j.is_object()){
        codecWarn(issues, "bad_value", path, "a path is {\"template\": \"<name>\", <parameters>} or {\"knots\": [...], \"type\", \"closed\"}: dropped");
        return false;
    }
    if (j.contains("template")){
        const Json& name = j["template"];
        if (!name.is_string() || name.get<std::string>().empty()){
            codecWarn(issues, "bad_value", path + ".template", "template is one of line, arc, circle, rise, wave, spiral, helix: dropped");
            return false;
        }
        out.templateKey = name.get<std::string>();
        const PathTemplateDesc* t = findPathTemplate(out.templateKey);
        if (!t){
            codecWarn(issues, "unknown_template", path + ".template",
                      "the path template \"" + out.templateKey + "\" is not known to this build: kept as it is" +
                      NearestNameSuffix(out.templateKey, pathTemplateKeys()));
        }
        std::vector<std::string> paramKeys;
        if (t){
            for (const PathParamDesc& param : t->params)
                paramKeys.push_back(param.key);
        }
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "template")
                continue;
            const PathParamDesc* param = t ? t->findParam(key) : nullptr;
            if (!param){
                out.unknown[key] = *it;
                if (t) codecUnknown(issues, at, key, (std::string(t->label) + " path").c_str(), paramKeys);
                continue;
            }
            float value = 0.0f;
            if (!codecReadFloat(*it, value)){
                codecWarn(issues, "bad_value", at, std::string(param->label) + " is a number: the default is used");
                continue;
            }
            if (value < param->minValue || value > param->maxValue || (param->whole && value != std::round(value)))
                codecWarn(issues, "out_of_range", at, std::string(param->label) + " is outside " + codecNumber(param->minValue) + " to " +
                                                          codecNumber(param->maxValue) + ": clamped");
            setPathParam(out, key, value);
        }
        return true;
    }
    Json splineMembers = Json::object();
    const std::vector<std::string>& known = spline::splineJsonMembers();
    for (auto it = j.begin(); it != j.end(); ++it){
        if (std::find(known.begin(), known.end(), it.key()) != known.end()){
            splineMembers[it.key()] = *it;
        }else{
            out.unknown[it.key()] = *it;
            std::vector<std::string> suggestions = known;
            suggestions.push_back("template");
            codecUnknown(issues, path + "." + it.key(), it.key(), "path", suggestions);
        }
    }
    std::vector<curvejson::Issue> ci;
    spline::splineFromJson(splineMembers, out.spline, ci);
    codecTakeIssues(ci, path, issues, "");
    return true;
}

// ---------------------------------------------------------------- layers

Json VfxCodec::layerToJson(const Layer& layer){
    Json j = Json::object();
    j["name"] = layer.name;
    if (!layer.known()){
        j["type"] = layer.unknownType;
        j["order"] = layer.order;
        for (auto it = layer.unknown.begin(); it != layer.unknown.end(); ++it)
            j[it.key()] = *it;
        return j;
    }
    j["type"] = layerTypeKey(layer.type);
    if (!layer.enabled) j["enabled"] = false;
    j["order"] = layer.order;
    j["start"] = codecStart(layer.start);
    if (layer.hasDuration) j["duration"] = codecFloat(layer.duration);
    if (layer.hasPlacement) j["placement"] = placementToJson(layer.placement);
    if (layer.type == LayerType::Particles){
        if (!layer.effect.empty()) j["effect"] = layer.effect;
        if (!layer.inlineEmitter.is_null()) j["inline"] = layer.inlineEmitter;
        if (!layer.overrides.is_null()) j["overrides"] = layer.overrides;
    }
    for (const FieldDesc& field : fieldsOf(layer.type)){
        const auto it = layer.values.find(field.key);
        if (it != layer.values.end())
            j[field.key] = valueToJson(field, it->second);
    }
    for (auto it = layer.unknown.begin(); it != layer.unknown.end(); ++it)
        j[it.key()] = *it;
    return j;
}

bool VfxCodec::layerFromJson(const Json& j, const std::string& id, Layer& layer, std::vector<Issue>& issues, const std::string& path){
    layer = Layer();
    layer.id = id;
    if (!j.is_object()){
        codecIssue(issues, true, "bad_value", path, "a layer is an object {name, type, order, start, duration, ...}: dropped", id);
        return false;
    }
    if (!j.contains("type") || !j["type"].is_string()){
        codecIssue(issues, true, "bad_value", codecMember(path, "type"),
                   "a layer needs its type: particles, ribbon, mesh, screen, lettering, overlay, occluder or media; dropped", id);
        return false;
    }
    const std::string typeKey = j["type"].get<std::string>();
    LayerType type = LayerType::Ribbon;
    const bool knownType = layerTypeFromKey(typeKey, type);
    if (!knownType){
        layer.unknownType = typeKey;
        std::vector<std::string> keys;
        for (size_t i = 0; i < (size_t)LayerType::Count; i++)
            keys.push_back(layerTypeKey((LayerType)i));
        codecWarn(issues, "unknown_type", codecMember(path, "type"),
                  "the layer type \"" + typeKey + "\" is not known to this build: the layer is kept as it is and not drawn" +
                  NearestNameSuffix(typeKey, keys), id);
    }
    layer.type = type;
    layer.hasDuration = knownType && type != LayerType::Particles;
    layer.duration = layerDefaultDuration(type);
    layer.name = id;
    const std::vector<std::string> members = knownType ? codecLayerMembers(type) : std::vector<std::string>();

    for (auto it = j.begin(); it != j.end(); ++it){
        const std::string& key = it.key();
        const std::string at = codecMember(path, key);
        if (key == "type"){
            continue;
        }else if (key == "name"){
            if (it->is_string()) layer.name = it->get<std::string>();
            else codecWarn(issues, "bad_value", at, "name is a string", id);
            continue;
        }else if (key == "order"){
            long long order = 0;
            if (codecReadWhole(*it, order) && order >= std::numeric_limits<int>::min() && order <= std::numeric_limits<int>::max())
                layer.order = (int)order;
            else
                codecWarn(issues, "bad_value", at, "order is a whole number: 0", id);
            continue;
        }
        if (!knownType){
            layer.unknown[key] = *it;
            continue;
        }
        if (key == "enabled"){
            if (it->is_boolean()) layer.enabled = it->get<bool>();
            else codecWarn(issues, "bad_value", at, "enabled is true or false", id);
        }else if (key == "start"){
            codecReadStart(*it, layer.start, issues, at, id);
        }else if (key == "duration"){
            float duration = 0.0f;
            if (codecReadFloat(*it, duration) && duration > 0.0f){
                layer.hasDuration = true;
                layer.duration = duration;
            }else{
                codecWarn(issues, "bad_value", at, "duration is a number of seconds above 0: the default is used", id);
            }
        }else if (key == "placement"){
            layer.hasPlacement = placementFromJson(*it, layer.placement, issues, at);
        }else if (type == LayerType::Particles && key == "effect"){
            if (it->is_string()) layer.effect = it->get<std::string>();
            else codecWarn(issues, "bad_value", at, "effect is the path of a .particles file", id);
        }else if (type == LayerType::Particles && key == "inline"){
            if (it->is_object()) layer.inlineEmitter = *it;
            else codecWarn(issues, "bad_value", at, "inline is one emitter in the .particles form (an object)", id);
        }else if (type == LayerType::Particles && key == "overrides"){
            if (it->is_object()) layer.overrides = *it;
            else codecWarn(issues, "bad_value", at, "overrides is a merge patch (an object)", id);
        }else if (const FieldDesc* field = findField(type, key)){
            Value value;
            if (valueFromJson(*field, *it, value, issues, at) && !(value == field->defaultValue))
                layer.values[key] = std::move(value);
        }else{
            layer.unknown[key] = *it;
            codecUnknown(issues, at, key, (std::string(layerTypeLabel(type)) + " layer").c_str(), members, id);
        }
    }
    return true;
}

// ---------------------------------------------------------------- document

int VfxCodec::currentVersion(){
    return vfxMigrations().latestVersion();
}

bool VfxCodec::read(std::string_view text, VfxDocument& doc, std::vector<Issue>& issues){
    Json root;
    try {
        root = Json::parse(text.begin(), text.end());
    } catch (const Json::parse_error& e) {
        doc = VfxDocument();
        codecIssue(issues, true, "not_json", "", std::string("not valid JSON: ") + e.what());
        return false;
    }
    return fromJson(std::move(root), doc, issues);
}

bool VfxCodec::fromJson(Json root, VfxDocument& doc, std::vector<Issue>& issues){
    doc = VfxDocument();
    if (!root.is_object()){
        codecIssue(issues, true, "not_object", "", "a Visual Effect is a JSON object");
        return false;
    }
    if (!root.contains("format") || !root["format"].is_string() || root["format"].get<std::string>() != kVfxFormat){
        codecIssue(issues, true, "bad_format", "format", std::string("not a Visual Effect: \"format\" is not \"") + kVfxFormat + "\"");
        return false;
    }
    int version = 1;
    if (!root.contains("version")){
        codecWarn(issues, "bad_version", "version", "no version: read as version 1");
    }else{
        long long v = 0;
        if (!codecReadWhole(root["version"], v) || v < 1 || v > std::numeric_limits<int>::max()){
            codecIssue(issues, true, "bad_version", "version", "version is a whole number, 1 or more");
            return false;
        }
        version = (int)v;
    }
    const int latest = currentVersion();
    doc.fileVersion = version;
    if (version > latest){
        doc.newerVersion = true;
        codecWarn(issues, "version_newer", "version",
                  "written by a newer version of the format (" + std::to_string(version) + "; this build reads up to " +
                  std::to_string(latest) + "): it opens read-only and is never saved over");
    }else if (version < latest){
        VfxMigrationLog log;
        std::string error;
        if (!vfxMigrations().run(root, version, latest, log, &error)){
            codecIssue(issues, true, "migration_failed", "version", error);
            return false;
        }
        doc.migrationsApplied = log.applied;
        for (const std::string& note : log.notes)
            codecWarn(issues, "migrated", "", note);
    }

    for (auto it = root.begin(); it != root.end(); ++it){
        const std::string& key = it.key();
        const Json& value = *it;
        if (key == "format" || key == "version"){
            continue;
        }else if (key == "guid"){
            if (value.is_string()) doc.guid = value.get<std::string>();
            else codecWarn(issues, "bad_value", key, "guid is a string");
        }else if (key == "duration"){
            float duration = 0.0f;
            if (codecReadFloat(value, duration) && duration > 0.0f) doc.duration = duration;
            else codecWarn(issues, "bad_value", key, "duration is a number of seconds above 0: 1");
        }else if (key == "loop"){
            if (value.is_boolean()) doc.loop = value.get<bool>();
            else codecWarn(issues, "bad_value", key, "loop is true or false");
        }else if (key == "seed"){
            long long seed = 0;
            if (codecReadWhole(value, seed) && seed >= 0 && seed <= (long long)std::numeric_limits<uint32_t>::max())
                doc.seed = (uint32_t)seed;
            else
                codecWarn(issues, "bad_value", key, "seed is a whole number from 0 to 4294967295: 1");
        }else if (key == "fromStarter"){
            if (value.is_string()) doc.fromStarter = value.get<std::string>();
            else codecWarn(issues, "bad_value", key, "fromStarter is a starter id");
        }else if (key == "markers" || key == "paths" || key == "gradients" || key == "exposed" || key == "layers"){
            if (!value.is_object()){
                codecWarn(issues, "bad_value", key, key + " is an object keyed by id: empty");
                continue;
            }
            int index = 0;
            for (auto e = value.begin(); e != value.end(); ++e, ++index){
                const std::string& id = e.key();
                const std::string at = key + "." + id;
                if (key == "markers"){
                    Marker marker;
                    if (codecReadMarker(*e, marker, issues, at)) doc.markers.set(id, std::move(marker));
                }else if (key == "paths"){
                    Path path;
                    if (pathFromJson(*e, path, issues, at)) doc.paths.set(id, path);
                }else if (key == "gradients"){
                    std::vector<curvejson::Issue> ci;
                    Gradient g;
                    const bool ok = curvejson::gradientFromJson(*e, g, ci);
                    codecTakeIssues(ci, at, issues, "");
                    if (ok) doc.gradients.set(id, std::move(g));
                    else codecWarn(issues, "bad_value", at, "the gradient role \"" + id + "\" does not read: dropped");
                }else if (key == "exposed"){
                    Exposed exposed;
                    if (codecReadExposed(*e, exposed, issues, at)) doc.exposed.set(id, std::move(exposed));
                }else{
                    Layer layer;
                    if (!layerFromJson(*e, id, layer, issues, at))
                        continue;
                    if (!e->contains("order")){
                        layer.order = index;
                        codecWarn(issues, "bad_value", at + ".order", "a layer carries its order: " + std::to_string(index) + " (its place in the file)", id);
                    }
                    doc.layers.set(id, std::move(layer));
                }
            }
        }else if (key == "preview"){
            codecReadPreview(value, doc.preview, issues, key);
        }else if (key == "library"){
            codecReadLibrary(value, doc.library, issues, key);
            doc.hasLibrary = true;
        }else{
            doc.unknown[key] = value;
            codecUnknown(issues, key, key, "document", codecDocumentMembers());
        }
    }
    return true;
}

Json VfxCodec::toJson(const VfxDocument& doc){
    Json j = Json::object();
    j["format"] = kVfxFormat;
    j["version"] = currentVersion();
    if (!doc.guid.empty()) j["guid"] = doc.guid;
    j["duration"] = codecFloat(doc.duration);
    if (doc.loop) j["loop"] = true;
    j["seed"] = doc.seed;
    if (!doc.fromStarter.empty()) j["fromStarter"] = doc.fromStarter;
    if (!doc.markers.empty()){
        Json markers = Json::object();
        for (const auto& e : doc.markers)
            markers[e.id] = codecMarker(e.value);
        j["markers"] = std::move(markers);
    }
    if (!doc.paths.empty()){
        Json paths = Json::object();
        for (const auto& e : doc.paths)
            paths[e.id] = pathToJson(e.value);
        j["paths"] = std::move(paths);
    }
    if (!doc.gradients.empty()){
        Json gradients = Json::object();
        for (const auto& e : doc.gradients)
            gradients[e.id] = curvejson::gradientToJson(e.value);
        j["gradients"] = std::move(gradients);
    }
    if (!doc.exposed.empty()){
        Json exposed = Json::object();
        for (const auto& e : doc.exposed)
            exposed[e.id] = codecExposed(e.value);
        j["exposed"] = std::move(exposed);
    }
    Json layers = Json::object();
    for (const auto& e : doc.layers)
        layers[e.id] = layerToJson(e.value);
    j["layers"] = std::move(layers);
    if (!doc.preview.isDefault()) j["preview"] = codecPreview(doc.preview);
    if (doc.hasLibrary) j["library"] = codecLibrary(doc.library);
    for (auto it = doc.unknown.begin(); it != doc.unknown.end(); ++it)
        j[it.key()] = *it;
    return j;
}

std::string VfxCodec::write(const VfxDocument& doc){
    return canonicalText(toJson(doc)) + "\n";
}

std::string VfxCodec::canonicalText(const Json& value){
    std::string out;
    codecPrint(value, 0, out);
    return out;
}

bool VfxCodec::canSave(const VfxDocument& doc, std::string* reason){
    if (!doc.newerVersion)
        return true;
    if (reason){
        *reason = "this Visual Effect was written by a newer version of the format (" + std::to_string(doc.fileVersion) +
                  "; this build writes " + std::to_string(currentVersion()) +
                  "): saving would lose what this build does not understand, so it is kept read-only. Open it in a newer editor.";
    }
    return false;
}

std::string VfxCodec::readGuid(std::string_view text){
    const Json root = Json::parse(text.begin(), text.end(), nullptr, false);
    if (!root.is_object() || !root.contains("guid") || !root["guid"].is_string())
        return std::string();
    return root["guid"].get<std::string>();
}

}  // namespace jasperengine::vfx
