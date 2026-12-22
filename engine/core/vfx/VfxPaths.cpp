// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The line, arc, circle (and its upright "hoop" form), rise and helix templates are ported from
// VFX.LAB js/presets.js TEMPLATES, MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual Effects"):
// at their default parameters they give its points. wave and spiral are ours.

#include "VfxPaths.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    constexpr double kPathsPi = 3.14159265358979323846;

    double pathsRadians(float degrees){
        return (double)degrees * kPathsPi / 180.0;
    }

    PathParamDesc pathsParam(const char* key, const char* label, float def, float lo, float hi){
        PathParamDesc p;
        p.key = key;
        p.label = label;
        p.defaultValue = def;
        p.minValue = lo;
        p.maxValue = hi;
        return p;
    }

    PathParamDesc pathsDegrees(const char* key, const char* label, float def, float lo, float hi){
        PathParamDesc p = pathsParam(key, label, def, lo, hi);
        p.degrees = true;
        return p;
    }

    PathParamDesc pathsCount(const char* key, const char* label, float def, float lo, float hi){
        PathParamDesc p = pathsParam(key, label, def, lo, hi);
        p.whole = true;
        return p;
    }

    PathTemplateDesc pathsTemplate(const char* key, const char* label, bool closed, std::vector<PathParamDesc> params){
        PathTemplateDesc t;
        t.key = key;
        t.label = label;
        t.closed = closed;
        t.params = std::move(params);
        return t;
    }

    std::vector<PathTemplateDesc> pathsBuildTable(){
        std::vector<PathTemplateDesc> t;
        t.push_back(pathsTemplate("line", "Line", false, {
            pathsParam("length", "Length", 5.0f, 0.01f, 100.0f),
            pathsParam("height", "Height", 1.0f, -100.0f, 100.0f)}));
        t.push_back(pathsTemplate("arc", "Arc", false, {
            pathsParam("radius", "Radius", 1.9f, 0.01f, 100.0f),
            pathsDegrees("angle", "Angle", 210.0f, 1.0f, 359.0f),
            pathsDegrees("tilt", "Tilt", 0.0f, -80.0f, 80.0f),
            pathsParam("height", "Height", 1.2f, -100.0f, 100.0f),
            pathsParam("depth", "Depth", -0.4f, -100.0f, 100.0f)}));
        t.push_back(pathsTemplate("circle", "Circle", true, {
            pathsParam("radius", "Radius", 1.4f, 0.01f, 100.0f),
            pathsParam("height", "Height", 0.05f, -100.0f, 100.0f),
            pathsDegrees("tilt", "Tilt", 0.0f, -90.0f, 90.0f),
            pathsCount("knots", "Knots", 6.0f, 3.0f, 32.0f)}));
        t.push_back(pathsTemplate("rise", "Rise", false, {
            pathsParam("height", "Height", 3.0f, 0.01f, 100.0f),
            pathsParam("base", "Base", 0.0f, -100.0f, 100.0f)}));
        t.push_back(pathsTemplate("wave", "Wave", false, {
            pathsParam("length", "Length", 6.4f, 0.01f, 100.0f),
            pathsParam("amplitude", "Amplitude", 0.65f, 0.0f, 20.0f),
            pathsParam("sway", "Sway", 0.6f, 0.0f, 20.0f),
            pathsParam("waves", "Waves", 1.0f, 0.25f, 16.0f),
            pathsParam("height", "Height", 1.25f, -100.0f, 100.0f)}));
        t.push_back(pathsTemplate("spiral", "Spiral", false, {
            pathsParam("turns", "Turns", 2.0f, 0.25f, 16.0f),
            pathsParam("radius", "Radius", 1.5f, 0.01f, 100.0f),
            pathsParam("innerRadius", "Inner Radius", 0.2f, 0.0f, 100.0f),
            pathsParam("height", "Height", 0.05f, -100.0f, 100.0f)}));
        t.push_back(pathsTemplate("helix", "Helix", false, {
            pathsParam("radius", "Radius", 1.1f, 0.01f, 100.0f),
            pathsParam("turns", "Turns", 2.0f, 0.25f, 16.0f),
            pathsParam("height", "Height", 2.88f, 0.01f, 100.0f),
            pathsParam("base", "Base", 0.0f, -100.0f, 100.0f)}));
        return t;
    }

    const std::vector<PathTemplateDesc>& pathsTable(){
        static const std::vector<PathTemplateDesc> table = pathsBuildTable();
        return table;
    }

    // a knot count from a span: one knot per `step` of it, plus one, within [lo, hi]
    size_t pathsKnotCount(double span, double step, size_t lo, size_t hi){
        const double n = std::round(std::fabs(span) / step) + 1.0;
        return std::min(std::max((size_t)std::max(n, 0.0), lo), hi);
    }

    void pathsPush(std::vector<spline::SplineKnot>& knots, double x, double y, double z){
        spline::SplineKnot k;
        k.position = Vector3((float)x, (float)y, (float)z);
        knots.push_back(k);
    }

    std::vector<spline::SplineKnot> pathsExpand(const std::string& key, const Path& path){
        std::vector<spline::SplineKnot> knots;
        const auto p = [&path](const char* name) -> double { return (double)pathParam(path, name); };
        if (key == "line"){
            const double half = p("length") * 0.5;
            pathsPush(knots, -half, p("height"), 0.0);
            pathsPush(knots, half, p("height"), 0.0);
        }else if (key == "arc"){
            // VFX.LAB Arc: 7 points from -105 to 105 degrees around the Y axis, x = sin, z = cos
            const double angle = p("angle");
            const size_t n = pathsKnotCount(angle, 35.0, 3, 13);
            const double rise = std::tan(pathsRadians((float)p("tilt")));
            for (size_t i = 0; i < n; i++){
                const double a = (-angle * 0.5 + angle * (double)i / (double)(n - 1)) * kPathsPi / 180.0;
                const double x = std::sin(a) * p("radius");
                pathsPush(knots, x, p("height") + x * rise, std::cos(a) * p("radius") + p("depth"));
            }
        }else if (key == "circle"){
            // VFX.LAB Circle (tilt 0) and Hoop (tilt 90, height 1.6): 6 points 60 degrees apart
            const size_t n = (size_t)std::max(3.0, p("knots"));
            const double tilt = pathsRadians((float)p("tilt"));
            for (size_t i = 0; i < n; i++){
                const double a = 2.0 * kPathsPi * (double)i / (double)n;
                const double s = std::sin(a) * p("radius");
                pathsPush(knots, std::cos(a) * p("radius"), p("height") + s * std::sin(tilt), s * std::cos(tilt));
            }
        }else if (key == "rise"){
            pathsPush(knots, 0.0, p("base"), 0.0);
            pathsPush(knots, 0.0, p("base") + p("height"), 0.0);
        }else if (key == "wave"){
            // a knot every quarter wave: the crests, the troughs and the crossings between them
            const double waves = p("waves");
            const size_t n = pathsKnotCount(waves, 0.25, 3, 65);
            for (size_t i = 0; i < n; i++){
                const double s = (double)i / (double)(n - 1);
                const double phase = 2.0 * kPathsPi * waves * s;
                pathsPush(knots, -p("length") * 0.5 + p("length") * s, p("height") + p("amplitude") * std::sin(phase),
                          p("sway") * std::cos(phase));
            }
        }else if (key == "spiral"){
            const double turns = p("turns");
            const size_t n = pathsKnotCount(turns, 0.125, 3, 129);
            for (size_t i = 0; i < n; i++){
                const double s = (double)i / (double)(n - 1);
                const double a = 2.0 * kPathsPi * turns * s;
                const double r = p("innerRadius") + (p("radius") - p("innerRadius")) * s;
                pathsPush(knots, std::cos(a) * r, p("height"), std::sin(a) * r);
            }
        }else if (key == "helix"){
            // VFX.LAB Helix: 13 points 60 degrees apart, climbing 0.24 each
            const double turns = p("turns");
            const size_t n = pathsKnotCount(turns, 1.0 / 6.0, 3, 97);
            for (size_t i = 0; i < n; i++){
                const double s = (double)i / (double)(n - 1);
                const double a = 2.0 * kPathsPi * turns * s;
                pathsPush(knots, std::cos(a) * p("radius"), p("base") + p("height") * s, std::sin(a) * p("radius"));
            }
        }
        return knots;
    }

}

const PathParamDesc* PathTemplateDesc::findParam(std::string_view name) const{
    for (const PathParamDesc& param : params){
        if (name == param.key) return &param;
    }
    return nullptr;
}

const std::vector<PathTemplateDesc>& pathTemplates(){
    return pathsTable();
}

const PathTemplateDesc* findPathTemplate(std::string_view key){
    for (const PathTemplateDesc& t : pathsTable()){
        if (key == t.key) return &t;
    }
    return nullptr;
}

const std::vector<std::string>& pathTemplateKeys(){
    static const std::vector<std::string> keys = []{
        std::vector<std::string> k;
        for (const PathTemplateDesc& t : pathsTable())
            k.push_back(t.key);
        return k;
    }();
    return keys;
}

float pathParam(const Path& path, std::string_view key){
    const PathTemplateDesc* t = findPathTemplate(path.templateKey);
    const PathParamDesc* param = t ? t->findParam(key) : nullptr;
    if (!param)
        return 0.0f;
    const auto it = path.params.find(key);
    return it != path.params.end() ? it->second : param->defaultValue;
}

bool setPathParam(Path& path, std::string_view key, float value){
    const PathTemplateDesc* t = findPathTemplate(path.templateKey);
    const PathParamDesc* param = t ? t->findParam(key) : nullptr;
    if (!param || !std::isfinite(value))
        return false;
    float v = std::min(std::max(value, param->minValue), param->maxValue);
    if (param->whole)
        v = std::round(v);
    if (v == param->defaultValue){
        const auto it = path.params.find(key);
        if (it != path.params.end())
            path.params.erase(it);
    }else{
        path.params[std::string(key)] = v;
    }
    return true;
}

Path makeTemplatePath(std::string_view templateKey){
    Path path;
    if (findPathTemplate(templateKey))
        path.templateKey = std::string(templateKey);
    return path;
}

spline::SplineData buildSpline(const Path& path){
    if (!path.isTemplate())
        return path.spline;
    spline::SplineData out;
    const PathTemplateDesc* t = findPathTemplate(path.templateKey);
    if (!t)
        return out;
    out.setType(spline::SplineType::CatmullRom);
    out.setClosed(t->closed);
    out.setKnots(pathsExpand(path.templateKey, path));
    return out;
}

bool bakeTemplate(Path& path){
    if (!path.isTemplate() || !findPathTemplate(path.templateKey))
        return false;
    path.spline = buildSpline(path);
    path.templateKey.clear();
    path.params.clear();
    return true;
}

}  // namespace jasperengine::vfx
