// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SplineJson.h"

#include "util/NearestName.h"

#include <cmath>

using namespace jasperengine;

namespace jasperengine::spline {

namespace {

    struct SplineJsonTypeName {
        SplineType type;
        const char* name;
    };

    constexpr SplineJsonTypeName kSplineJsonTypes[] = {
        {SplineType::Linear, "linear"},
        {SplineType::CatmullRom, "catmullRom"},
        {SplineType::CubicBezier, "cubicBezier"},
    };

    struct SplineJsonModeName {
        TangentMode mode;
        const char* name;
    };

    constexpr SplineJsonModeName kSplineJsonModes[] = {
        {TangentMode::Mirrored, "mirrored"},
        {TangentMode::Aligned, "aligned"},
        {TangentMode::Broken, "broken"},
    };

    const std::vector<std::string>& splineJsonKnotMembers(){
        static const std::vector<std::string> members = {"position", "tangentIn", "tangentOut", "radius", "roll", "mode"};
        return members;
    }

    Json splineJsonFloat(float value){
        return Json(curvejson::jsonFloat(value));
    }

    Json splineJsonVector(const Vector3& v){
        return Json::array({splineJsonFloat(v.x), splineJsonFloat(v.y), splineJsonFloat(v.z)});
    }

    bool splineJsonReadFloat(const Json& j, float& out){
        if (!j.is_number())
            return false;
        out = j.get<float>();
        return std::isfinite(out);
    }

    bool splineJsonReadVector(const Json& j, Vector3& out){
        float v[3] = {0.0f, 0.0f, 0.0f};
        if (!j.is_array() || j.size() != 3)
            return false;
        for (size_t i = 0; i < 3; i++){
            if (!splineJsonReadFloat(j[i], v[i]))
                return false;
        }
        out = Vector3(v[0], v[1], v[2]);
        return true;
    }

    std::string splineJsonIndexed(const std::string& path, size_t index){
        return path + "[" + std::to_string(index) + "]";
    }

    void splineJsonFail(std::vector<curvejson::Issue>& issues, const std::string& path, const std::string& message){
        curvejson::Issue issue;
        issue.error = true;
        issue.path = path;
        issue.message = message;
        issues.push_back(issue);
    }

    void splineJsonUnknown(std::vector<curvejson::Issue>& issues, const std::string& path, const std::string& key, const char* what,
                           const std::vector<std::string>& known){
        curvejson::Issue issue;
        issue.error = false;
        issue.path = path;
        issue.message = std::string("unknown ") + what + " member, read past" + NearestNameSuffix(key, known);
        issue.unknownKey = true;
        issues.push_back(issue);
    }

    // the short form [x, y, z] stands for a knot whose other members are all defaults
    bool splineJsonIsPlainKnot(const SplineKnot& k){
        const SplineKnot defaults{};
        return k.tangentIn == defaults.tangentIn && k.tangentOut == defaults.tangentOut && k.radius == defaults.radius &&
               k.rollDeg == defaults.rollDeg && k.mode == defaults.mode;
    }

    Json splineJsonKnot(const SplineKnot& k){
        if (splineJsonIsPlainKnot(k))
            return splineJsonVector(k.position);
        const SplineKnot defaults{};
        Json j = Json::object();
        j["position"] = splineJsonVector(k.position);
        if (!(k.tangentIn == defaults.tangentIn))
            j["tangentIn"] = splineJsonVector(k.tangentIn);
        if (!(k.tangentOut == defaults.tangentOut))
            j["tangentOut"] = splineJsonVector(k.tangentOut);
        if (k.radius != defaults.radius)
            j["radius"] = splineJsonFloat(k.radius);
        if (k.rollDeg != defaults.rollDeg)
            j["roll"] = splineJsonFloat(k.rollDeg);
        if (k.mode != defaults.mode)
            j["mode"] = knotModeName(k.mode);
        return j;
    }

    bool splineJsonReadKnot(const Json& j, const std::string& path, SplineKnot& knot, std::vector<curvejson::Issue>& issues){
        knot = SplineKnot();
        if (j.is_array()){
            if (!splineJsonReadVector(j, knot.position)){
                splineJsonFail(issues, path, "a knot is [x, y, z] (finite numbers) or {position, tangentIn, tangentOut, radius, roll, mode}");
                return false;
            }
            return true;
        }
        if (!j.is_object()){
            splineJsonFail(issues, path, "a knot is [x, y, z] or {position, tangentIn, tangentOut, radius, roll, mode}");
            return false;
        }
        bool ok = true;
        bool havePosition = false;
        for (auto it = j.begin(); it != j.end(); ++it){
            const std::string& key = it.key();
            const std::string at = path + "." + key;
            if (key == "position"){
                havePosition = true;
                if (!splineJsonReadVector(*it, knot.position)){ splineJsonFail(issues, at, "position is [x, y, z]"); ok = false; }
            }else if (key == "tangentIn"){
                if (!splineJsonReadVector(*it, knot.tangentIn)){ splineJsonFail(issues, at, "tangentIn is [x, y, z]"); ok = false; }
            }else if (key == "tangentOut"){
                if (!splineJsonReadVector(*it, knot.tangentOut)){ splineJsonFail(issues, at, "tangentOut is [x, y, z]"); ok = false; }
            }else if (key == "radius"){
                if (!splineJsonReadFloat(*it, knot.radius) || knot.radius < 0.0f){ splineJsonFail(issues, at, "radius is a number, 0 or more"); ok = false; }
            }else if (key == "roll"){
                if (!splineJsonReadFloat(*it, knot.rollDeg)){ splineJsonFail(issues, at, "roll is a number of degrees"); ok = false; }
            }else if (key == "mode"){
                if (!it->is_string() || !knotModeFromName(it->get<std::string>(), knot.mode)){
                    splineJsonFail(issues, at, "mode is mirrored, aligned or broken");
                    ok = false;
                }
            }else{
                splineJsonUnknown(issues, at, key, "knot", splineJsonKnotMembers());
            }
        }
        if (!havePosition){
            splineJsonFail(issues, path + ".position", "a knot object needs its position");
            return false;
        }
        return ok;
    }

}

const std::vector<std::string>& splineJsonMembers(){
    static const std::vector<std::string> members = {"knots", "type", "closed", "upAxis"};
    return members;
}

const char* splineTypeName(SplineType type){
    for (const SplineJsonTypeName& t : kSplineJsonTypes){
        if (t.type == type) return t.name;
    }
    return "catmullRom";
}

bool splineTypeFromName(const std::string& name, SplineType& type){
    for (const SplineJsonTypeName& t : kSplineJsonTypes){
        if (name == t.name){
            type = t.type;
            return true;
        }
    }
    return false;
}

const char* knotModeName(TangentMode mode){
    for (const SplineJsonModeName& m : kSplineJsonModes){
        if (m.mode == mode) return m.name;
    }
    return "mirrored";
}

bool knotModeFromName(const std::string& name, TangentMode& mode){
    for (const SplineJsonModeName& m : kSplineJsonModes){
        if (name == m.name){
            mode = m.mode;
            return true;
        }
    }
    return false;
}

Json splineToJson(const SplineData& spline){
    Json j = Json::object();
    Json knots = Json::array();
    for (const SplineKnot& k : spline.knots())
        knots.push_back(splineJsonKnot(k));
    j["knots"] = std::move(knots);
    j["type"] = splineTypeName(spline.type());
    if (spline.closed())
        j["closed"] = true;
    if (!(spline.upAxis() == Vector3(0.0f, 1.0f, 0.0f)))
        j["upAxis"] = splineJsonVector(spline.upAxis());
    return j;
}

bool splineFromJson(const Json& j, SplineData& spline, std::vector<curvejson::Issue>& issues){
    spline = SplineData();
    if (!j.is_object()){
        splineJsonFail(issues, "", "a spline is {knots, type, closed, upAxis}");
        return false;
    }
    bool ok = true;
    for (auto it = j.begin(); it != j.end(); ++it){
        const std::string& key = it.key();
        const std::string at = "." + key;
        if (key == "knots"){
            if (!it->is_array()){
                splineJsonFail(issues, at, "knots is an array of [x, y, z] or knot objects");
                ok = false;
                continue;
            }
            std::vector<SplineKnot> knots;
            knots.reserve(it->size());
            for (size_t i = 0; i < it->size(); i++){
                SplineKnot knot;
                if (!splineJsonReadKnot((*it)[i], splineJsonIndexed(at, i), knot, issues)){
                    ok = false;
                    continue;
                }
                knots.push_back(knot);
            }
            spline.setKnots(std::move(knots));
        }else if (key == "type"){
            SplineType type = SplineType::CatmullRom;
            if (!it->is_string() || !splineTypeFromName(it->get<std::string>(), type)){
                splineJsonFail(issues, at, "type is linear, catmullRom or cubicBezier");
                ok = false;
                continue;
            }
            spline.setType(type);
        }else if (key == "closed"){
            if (!it->is_boolean()){
                splineJsonFail(issues, at, "closed is true or false");
                ok = false;
                continue;
            }
            spline.setClosed(it->get<bool>());
        }else if (key == "upAxis"){
            Vector3 axis;
            if (!splineJsonReadVector(*it, axis) || (axis.x == 0.0f && axis.y == 0.0f && axis.z == 0.0f)){
                splineJsonFail(issues, at, "upAxis is a non-zero [x, y, z]");
                ok = false;
                continue;
            }
            spline.setUpAxis(axis);
        }else{
            splineJsonUnknown(issues, at, key, "spline", splineJsonMembers());
        }
    }
    return ok;
}

}  // namespace jasperengine::spline
