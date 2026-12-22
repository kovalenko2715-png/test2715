// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The field defaults, ranges and variation amounts are ported from VFX.LAB js/presets.js (DEFAULTS,
// CURVES), js/editor.js (the field ranges and shuffleVariation's amounts), MIT, (c) 2026 Spellbound
// Labs (NOTICE.md, "Visual Effects").

#include "VfxLayerFields.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <utility>

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    // ---------------------------------------------------------------- value builders

    // "#rrggbb" as sRGB-encoded floats (the colours VFX.LAB's tables are written in)
    Vector3 lfHex(const char* hex){
        const char* digits = hex[0] == '#' ? hex + 1 : hex;
        const unsigned long packed = std::strtoul(digits, nullptr, 16);
        return Vector3((float)((packed >> 16) & 0xffu) / 255.0f, (float)((packed >> 8) & 0xffu) / 255.0f, (float)(packed & 0xffu) / 255.0f);
    }

    Vector4 lfHexColor(const char* hex){
        return Vector4(lfHex(hex), 1.0f);
    }

    // VFX.LAB's gr('#a', '#b', ...): colours evenly spaced over [0, 1], opaque
    Gradient lfGradient(std::initializer_list<const char*> hexes){
        Gradient g;
        const size_t n = hexes.size();
        size_t i = 0;
        for (const char* hex : hexes){
            const float t = n > 1 ? (float)i / (float)(n - 1) : 0.0f;
            g.colorKeys.push_back({t, lfHex(hex)});
            i++;
        }
        return g;
    }

    // VFX.LAB's cv(t0, v0, t1, v1, ...)
    Curve lfCurve(std::initializer_list<float> timesAndValues){
        std::vector<std::pair<float, float>> points;
        const std::vector<float> tv(timesAndValues);
        for (size_t i = 0; i + 1 < tv.size(); i += 2)
            points.emplace_back(tv[i], tv[i + 1]);
        return curveThroughPoints(points);
    }

    // VFX.LAB's CURVES.flat and .down
    Curve lfFlat(){ return lfCurve({0.0f, 1.0f, 1.0f, 1.0f}); }
    Curve lfDown(){ return lfCurve({0.0f, 1.0f, 1.0f, 0.0f}); }

    // ---------------------------------------------------------------- field builders

    FieldDesc lfField(const char* key, const char* label, FieldType type, Value defaultValue){
        FieldDesc d;
        d.key = key;
        d.label = label;
        d.type = type;
        d.defaultValue = std::move(defaultValue);
        return d;
    }

    FieldDesc lfNumber(const char* key, const char* label, float def, float lo, float hi, float softLo, float softHi,
                       float variation = 0.0f, uint32_t flags = FieldFlag_None){
        FieldDesc d = lfField(key, label, FieldType::Number, numberValue(def));
        d.minValue = lo;
        d.maxValue = hi;
        d.softMin = softLo;
        d.softMax = softHi;
        d.variation = variation;
        d.flags = flags;
        return d;
    }

    // a number in [0, 1]
    FieldDesc lfUnit(const char* key, const char* label, float def, float variation = 0.0f, uint32_t flags = FieldFlag_None){
        return lfNumber(key, label, def, 0.0f, 1.0f, 0.0f, 1.0f, variation, flags);
    }

    FieldDesc lfInt(const char* key, const char* label, float def, float lo, float hi, float softLo, float softHi, uint32_t flags = FieldFlag_None){
        FieldDesc d = lfNumber(key, label, def, lo, hi, softLo, softHi, 0.0f, flags);
        d.type = FieldType::Int;
        return d;
    }

    FieldDesc lfBool(const char* key, const char* label, bool def){
        return lfField(key, label, FieldType::Bool, boolValue(def));
    }

    FieldDesc lfEnum(const char* key, const char* label, const char* def, std::vector<EnumOption> options, uint32_t flags = FieldFlag_None){
        FieldDesc d = lfField(key, label, FieldType::Enum, tokenValue(def));
        d.options = std::move(options);
        d.flags = flags;
        return d;
    }

    FieldDesc lfVector2(const char* key, const char* label, Vector2 def, float lo, float hi, float softLo, float softHi, float variation = 0.0f){
        FieldDesc d = lfField(key, label, FieldType::Vector2, vector2Value(def));
        d.minValue = lo;
        d.maxValue = hi;
        d.softMin = softLo;
        d.softMax = softHi;
        d.variation = variation;
        return d;
    }

    FieldDesc lfVector3(const char* key, const char* label, Vector3 def, float lo, float hi, float softLo, float softHi,
                        float variation = 0.0f, uint32_t flags = FieldFlag_None){
        FieldDesc d = lfField(key, label, FieldType::Vector3, vector3Value(def));
        d.minValue = lo;
        d.maxValue = hi;
        d.softMin = softLo;
        d.softMax = softHi;
        d.variation = variation;
        d.flags = flags;
        return d;
    }

    FieldDesc lfColor(const char* key, const char* label, const char* hex){
        FieldDesc d = lfField(key, label, FieldType::Color, colorValue(lfHexColor(hex)));
        d.flags = FieldFlag_Exposable;
        return d;
    }

    // a curve over the layer's u (FieldFlag_OverLength: over the ribbon's length)
    FieldDesc lfCurveField(const char* key, const char* label, Curve def, uint32_t flags = FieldFlag_None){
        FieldDesc d = lfField(key, label, FieldType::Curve, curveValue(std::move(def)));
        d.flags = flags;
        return d;
    }

    FieldDesc lfGradientField(const char* key, const char* label, Gradient def){
        FieldDesc d = lfField(key, label, FieldType::Gradient, gradientValue(std::move(def)));
        d.flags = FieldFlag_AcceptsRole;
        return d;
    }

    FieldDesc lfToken(const char* key, const char* label, FieldType type, AssetKind kind = AssetKind::None){
        FieldDesc d = lfField(key, label, type, tokenValue(std::string()));
        d.assetKind = kind;
        return d;
    }

    FieldDesc lfShownIf(FieldDesc d, const char* field, std::vector<std::string> anyOf){
        d.visibleWhen.field = field;
        d.visibleWhen.anyOf = std::move(anyOf);
        return d;
    }

    FieldDesc lfTip(FieldDesc d, const char* tooltip){
        d.tooltip = tooltip;
        return d;
    }

    // ---------------------------------------------------------------- enum tables

    const std::vector<EnumOption>& lfEaseOptions(){
        // VFX.LAB js/engine.js EASE names
        static const std::vector<EnumOption> options = {
            {"linear", "Linear"}, {"in", "Ease In"}, {"out", "Ease Out"}, {"inOut", "Ease In Out"},
            {"cubicIn", "Cubic In"}, {"cubicOut", "Cubic Out"}, {"expoIn", "Expo In"}, {"expoOut", "Expo Out"},
            {"backOut", "Back Out"},
        };
        return options;
    }

    const std::vector<EnumOption>& lfAlignOptions(){
        static const std::vector<EnumOption> options = {{"none", "None"}, {"path", "Path"}, {"camera", "Camera"}};
        return options;
    }

    const std::vector<EnumOption>& lfFacingNoneCamera(){
        static const std::vector<EnumOption> options = {{"none", "None"}, {"camera", "Camera"}};
        return options;
    }

    // ---------------------------------------------------------------- the surface group (R14)

    struct LfSurfaceDefaults {
        const char* pattern;
        Vector2 tiling;
        Vector2 scroll;
        float cutoff;
        float fill;
        float edgeBoost;
        float core;
        float intensity;
        Gradient gradient;
    };

    // VFX.LAB SURF (presets.js:18-22) with each kind's overrides
    void lfAddSurface(std::vector<FieldDesc>& table, const LfSurfaceDefaults& s){
        const char* group = "Surface";
        std::vector<FieldDesc> fields;
        fields.push_back(lfEnum("pattern", "Pattern", s.pattern, {
            {"none", "None"}, {"clouds", "Clouds"}, {"flames", "Flames"}, {"cells", "Cells"}, {"sigil", "Sigil"},
            {"streaks", "Streaks"}, {"waves", "Waves"}, {"dots", "Dots"}, {"texture", "Texture"}}));
        fields.push_back(lfShownIf(lfToken("patternTexture", "Pattern Texture", FieldType::Asset, AssetKind::Texture), "pattern", {"texture"}));
        fields.push_back(lfVector2("tiling", "Tiling", s.tiling, 0.0f, 256.0f, 0.0f, 16.0f, 0.22f));
        fields.push_back(lfVector2("scroll", "Scroll", s.scroll, -100.0f, 100.0f, -5.0f, 5.0f, 0.22f));
        fields.push_back(lfNumber("contrast", "Contrast", 1.4f, 0.2f, 8.0f, 0.2f, 4.0f, 0.12f));
        fields.push_back(lfNumber("skew", "Skew", 0.0f, -10.0f, 10.0f, -3.0f, 3.0f, 0.3f));
        fields.push_back(lfNumber("distortion", "Distortion", 0.0f, 0.0f, 4.0f, 0.0f, 2.0f, 0.3f, FieldFlag_Exposable));
        fields.push_back(lfVector2("distortionTiling", "Distortion Tiling", Vector2(1.0f, 1.0f), 0.0f, 256.0f, 0.0f, 16.0f));
        fields.push_back(lfVector2("distortionScroll", "Distortion Scroll", Vector2(0.4f, 0.0f), -100.0f, 100.0f, -5.0f, 5.0f));
        fields.push_back(lfUnit("cutoff", "Cutoff", s.cutoff, 0.15f, FieldFlag_Exposable));
        fields.push_back(lfUnit("fill", "Fill", s.fill, 0.0f, FieldFlag_Exposable));
        fields.push_back(lfNumber("softness", "Softness", 0.03f, 0.0f, 1.0f, 0.0f, 0.5f));
        fields.push_back(lfNumber("edgeBoost", "Edge Boost", s.edgeBoost, 0.0f, 10.0f, 0.0f, 3.0f, 0.0f, FieldFlag_Exposable));
        fields.push_back(lfNumber("edgeWidth", "Edge Width", 0.1f, 0.0f, 1.0f, 0.0f, 0.5f));
        fields.push_back(lfUnit("core", "Core", s.core, 0.0f, FieldFlag_Exposable));
        fields.push_back(lfUnit("coreThreshold", "Core Threshold", 0.7f));
        fields.push_back(lfInt("bands", "Bands", 0.0f, 0.0f, 16.0f, 0.0f, 8.0f));
        fields.push_back(lfEnum("gradientSource", "Gradient Source", "pattern", {{"life", "Life"}, {"pattern", "Pattern"}, {"v", "V"}}));
        fields.push_back(lfUnit("additive", "Additive", 1.0f, 0.0f, FieldFlag_Exposable));
        fields.push_back(lfNumber("intensity", "Intensity", s.intensity, 0.0f, 50.0f, 0.0f, 6.0f, 0.0f, FieldFlag_Exposable));
        fields.push_back(lfGradientField("gradient", "Gradient", s.gradient));
        fields.push_back(lfTip(lfNumber("softIntersection", "Soft Intersection", 0.0f, 0.0f, 10.0f, 0.0f, 2.0f),
                               "Fades the surface where it meets scene geometry, over this distance (0: off)"));
        for (FieldDesc& d : fields){
            d.group = group;
            table.push_back(std::move(d));
        }
    }

    void lfAdd(std::vector<FieldDesc>& table, const char* group, FieldDesc d){
        d.group = group;
        table.push_back(std::move(d));
    }

    // ---------------------------------------------------------------- the tables

    std::vector<FieldDesc> lfParticles(){
        std::vector<FieldDesc> t;
        // A Particles layer has two paths. This field (key `path`, label Emitter Path) is the one
        // its emitter reads: where the Path shape spawns and what Follow Path moves along. The
        // placement's `path` (Placement > Path) is where the emitter itself sits: none (fixed at
        // Position), pinned at At, or travelling. Neither replaces the other.
        lfAdd(t, "Particles", lfTip(lfToken("path", "Emitter Path", FieldType::PathRef),
                                    "The path the emitter's Path shape spawns along and its Follow Path module moves particles on "
                                    "(Placement > Path moves the emitter itself)"));
        lfAdd(t, "Particles", lfTip(lfToken("colorRole", "Color Role", FieldType::RoleRef),
                                    "A gradient role that replaces the emitter's Color over Lifetime"));
        return t;
    }

    std::vector<FieldDesc> lfRibbon(){
        // VFX.LAB DEFAULTS.ribbon (presets.js:35-41)
        std::vector<FieldDesc> t;
        const char* g = "Ribbon";
        lfAdd(t, g, lfEnum("mode", "Mode", "travel", {{"travel", "Travel"}, {"full", "Full"}}));
        lfAdd(t, g, lfNumber("width", "Width", 0.45f, 0.0f, 100.0f, 0.005f, 3.0f, 0.2f, FieldFlag_Exposable));
        lfAdd(t, g, lfCurveField("widthCurve", "Width Curve", lfCurve({0.0f, 0.9f, 0.15f, 1.0f, 1.0f, 0.0f}), FieldFlag_OverLength));
        lfAdd(t, g, lfShownIf(lfNumber("travel", "Travel", 0.6f, 0.01f, 1.0f, 0.02f, 1.0f), "mode", {"travel"}));
        lfAdd(t, g, lfShownIf(lfUnit("tailDelay", "Tail Delay", 0.3f), "mode", {"travel"}));
        lfAdd(t, g, lfUnit("tailErode", "Tail Erode", 0.5f, 0.0f, FieldFlag_Exposable));
        {
            FieldDesc ease = lfEnum("pathEase", "Path Ease", "inOut", lfEaseOptions());
            lfAdd(t, g, lfShownIf(std::move(ease), "mode", {"travel"}));
        }
        lfAdd(t, g, lfEnum("facing", "Facing", "camera", {{"camera", "Camera"}, {"flat", "Flat"}, {"upright", "Upright"}}));
        lfAdd(t, g, lfTip(lfNumber("edgePower", "Edge Power", 2.0f, 0.2f, 8.0f, 0.3f, 8.0f),
                          "The cross profile: low is pointed, high is flat with hard edges"));
        lfAdd(t, g, lfTip(lfNumber("edgeBias", "Edge Bias", 0.0f, -1.0f, 1.0f, -1.0f, 1.0f),
                          "Pushes the bright line toward one edge (a blade)"));
        lfAdd(t, g, lfCurveField("visibilityCurve", "Visibility Curve", lfFlat()));
        lfAdd(t, g, lfTip(lfInt("segments", "Segments", 160.0f, 8.0f, 512.0f, 16.0f, 256.0f, FieldFlag_Geometry),
                          "Strands x (Segments + 1) x 2 vertices, at most 8,192"));
        g = "Strands";
        lfAdd(t, g, lfInt("strands", "Strands", 1.0f, 1.0f, 24.0f, 1.0f, 24.0f, FieldFlag_Geometry));
        lfAdd(t, g, lfUnit("strandVariation", "Strand Variation", 0.0f));
        lfAdd(t, g, lfNumber("helixRadius", "Helix Radius", 0.0f, 0.0f, 10.0f, 0.0f, 2.0f, 0.2f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("helixTurns", "Helix Turns", 3.0f, -50.0f, 50.0f, -8.0f, 8.0f, 0.2f));
        lfAdd(t, g, lfTip(lfNumber("helixSpin", "Helix Spin", 0.0f, -100.0f, 100.0f, -12.0f, 12.0f, 0.0f, FieldFlag_Exposable),
                          "Radians per second"));
        g = "Jitter";
        lfAdd(t, g, lfNumber("jitterAmplitude", "Jitter Amplitude", 0.0f, 0.0f, 10.0f, 0.0f, 1.0f, 0.25f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("jitterFrequency", "Jitter Frequency", 7.0f, 0.1f, 64.0f, 1.0f, 24.0f));
        lfAdd(t, g, lfTip(lfNumber("jitterRate", "Jitter Rate", 18.0f, 0.0f, 120.0f, 0.0f, 60.0f), "Re-strikes per second (0: frozen)"));
        lfAdd(t, g, lfTip(lfUnit("jitterPin", "Pin", 0.0f), "Keeps the helix and the jitter pinned at both ends"));
        lfAddSurface(t, {"flames", Vector2(2.0f, 1.0f), Vector2(2.0f, 0.0f), 0.2f, 0.3f, 0.8f, 0.6f, 2.2f,
                         lfGradient({"#2a2bd6", "#3d8bff", "#9ff3ff", "#ffffff"})});
        return t;
    }

    std::vector<FieldDesc> lfMesh(){
        // VFX.LAB DEFAULTS.mesh (presets.js:42-47)
        std::vector<FieldDesc> t;
        const char* g = "Mesh";
        lfAdd(t, g, lfEnum("shape", "Shape", "ring", {
            {"ring", "Ring"}, {"disc", "Disc"}, {"cylinder", "Cylinder"}, {"sphere", "Sphere"}, {"dome", "Dome"},
            {"torus", "Torus"}, {"plane", "Plane"}, {"spikes", "Spikes"}, {"spikeBurst", "Spike Burst"}}, FieldFlag_Geometry));
        lfAdd(t, g, lfVector3("size", "Size", Vector3(2.4f, 1.0f, 2.4f), 0.0f, 1000.0f, 0.0f, 8.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfShownIf(lfNumber("innerRadius", "Inner Radius", 0.78f, 0.0f, 0.99f, 0.0f, 0.98f, 0.0f, FieldFlag_Geometry),
                              "shape", {"ring", "torus", "spikes", "spikeBurst"}));
        lfAdd(t, g, lfShownIf(lfNumber("taper", "Taper", 1.0f, 0.0f, 4.0f, 0.0f, 4.0f, 0.0f, FieldFlag_Geometry), "shape", {"cylinder"}));
        lfAdd(t, g, lfShownIf(lfInt("spikeCount", "Spike Count", 28.0f, 3.0f, 400.0f, 3.0f, 120.0f, FieldFlag_Geometry),
                              "shape", {"spikes", "spikeBurst"}));
        lfAdd(t, g, lfShownIf(lfInt("seed", "Seed", 1.0f, 0.0f, 16777215.0f, 1.0f, 99.0f, FieldFlag_Geometry | FieldFlag_Seed),
                              "shape", {"spikes", "spikeBurst"}));
        lfAdd(t, g, lfCurveField("sizeCurve", "Size Curve", lfCurve({0.0f, 0.1f, 0.25f, 0.75f, 1.0f, 1.0f})));
        lfAdd(t, g, lfCurveField("visibilityCurve", "Visibility Curve", lfCurve({0.0f, 1.0f, 0.3f, 1.0f, 1.0f, 0.0f})));
        g = "Motion";
        lfAdd(t, g, lfTip(lfNumber("spin", "Spin", 0.0f, -3600.0f, 3600.0f, -720.0f, 720.0f, 0.3f, FieldFlag_Degrees | FieldFlag_Exposable),
                          "Degrees per second about the shape's up axis"));
        lfAdd(t, g, lfNumber("twist", "Twist", 0.0f, -50.0f, 50.0f, -8.0f, 8.0f, 0.3f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("wobble", "Wobble", 0.0f, 0.0f, 4.0f, 0.0f, 1.0f, 0.3f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("wobbleTiling", "Wobble Tiling", 3.0f, 1.0f, 32.0f, 1.0f, 12.0f));
        lfAdd(t, g, lfNumber("wobbleSpeed", "Wobble Speed", 1.0f, -20.0f, 20.0f, 0.0f, 5.0f));
        g = "Shading";
        lfAdd(t, g, lfTip(lfNumber("fresnel", "Fresnel", 0.0f, -1.0f, 1.0f, -1.0f, 1.0f, 0.0f, FieldFlag_Exposable),
                          "Above 0 keeps the rim, below 0 the centre"));
        lfAdd(t, g, lfNumber("fresnelPower", "Fresnel Power", 2.0f, 0.3f, 6.0f, 0.3f, 6.0f));
        lfAdd(t, g, lfTip(lfUnit("fadeStart", "Fade Start", 0.12f), "Fades the surface toward v = 0 over this share"));
        lfAdd(t, g, lfTip(lfUnit("fadeEnd", "Fade End", 0.3f), "Fades the surface toward v = 1 over this share"));
        lfAddSurface(t, {"clouds", Vector2(8.0f, 1.0f), Vector2(0.0f, 0.6f), 0.2f, 0.4f, 1.0f, 0.4f, 2.4f,
                         lfGradient({"#3b2bd6", "#59b6ff", "#d9fbff"})});
        return t;
    }

    std::vector<FieldDesc> lfScreen(){
        // VFX.LAB DEFAULTS.screen (presets.js:48)
        std::vector<FieldDesc> t;
        const char* g = "Flash";
        lfAdd(t, g, lfColor("flashColor", "Flash Color", "#cfe9ff"));
        lfAdd(t, g, lfNumber("flashAmount", "Flash Amount", 0.35f, 0.0f, 2.0f, 0.0f, 1.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfEnum("flashBlend", "Flash Blend", "add", {{"add", "Add"}, {"alpha", "Alpha"}}));
        lfAdd(t, g, lfCurveField("flashCurve", "Flash Curve", lfDown()));
        g = "Shake";
        lfAdd(t, g, lfNumber("shakeAmplitude", "Shake Amplitude", 0.08f, 0.0f, 5.0f, 0.0f, 1.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("shakeFrequency", "Shake Frequency", 9.0f, 0.1f, 60.0f, 1.0f, 30.0f));
        lfAdd(t, g, lfTip(lfNumber("shakeRadius", "Shake Radius", 0.0f, 0.0f, 10000.0f, 0.0f, 50.0f),
                          "Scales the shake down with the camera's distance (0: the same everywhere)"));
        lfAdd(t, g, lfCurveField("shakeCurve", "Shake Curve", lfDown()));
        lfAdd(t, g, lfTip(lfToken("shakePreset", "Shake Preset", FieldType::Asset, AssetKind::Shake),
                          "A .shake preset that replaces Amplitude and Frequency"));
        return t;
    }

    std::vector<FieldDesc> lfLettering(){
        // VFX.LAB DEFAULTS.text (presets.js:58-60)
        std::vector<FieldDesc> t;
        const char* g = "Lettering";
        lfAdd(t, g, lfToken("title", "Title", FieldType::Asset, AssetKind::TitleArt));
        // When `title` is empty and both are set, New From Starter / add_layer creates the
        // `.titleart` from the template (R17) and fills `title`; a layer with no `title` draws
        // nothing. So a built-in Starter or Layer Preset carries its lettering as words, not as a file.
        lfAdd(t, g, lfTip(lfToken("text", "Text", FieldType::Text), "The words a new title is made from"));
        lfAdd(t, g, lfTip(lfToken("template", "Template", FieldType::Text), "The Title Library template a new title is made from (sfx/impact, ...)"));
        lfAdd(t, g, lfTip(lfToken("animation", "Animation", FieldType::Text), "One of the title's animations, by name"));
        lfAdd(t, g, lfEnum("space", "Space", "world", {{"world", "World"}, {"screen", "Screen"}}));
        lfAdd(t, g, lfEnum("facing", "Facing", "camera", lfFacingNoneCamera()));
        lfAdd(t, g, lfNumber("scale", "Scale", 0.9f, 0.0f, 100.0f, 0.1f, 5.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfCurveField("sizeCurve", "Size Curve", lfCurve({0.0f, 0.0f, 0.1f, 1.2f, 0.22f, 1.0f, 1.0f, 1.0f})));
        lfAdd(t, g, lfCurveField("visibilityCurve", "Visibility Curve", lfCurve({0.0f, 1.0f, 0.8f, 1.0f, 1.0f, 0.0f})));
        g = "Jitter";
        lfAdd(t, g, lfNumber("jitterAmount", "Jitter Amount", 0.05f, 0.0f, 2.0f, 0.0f, 0.5f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfTip(lfNumber("jitterRate", "Jitter Rate", 12.0f, 0.0f, 120.0f, 1.0f, 30.0f), "Steps per second"));
        return t;
    }

    std::vector<FieldDesc> lfOverlay(){
        // VFX.LAB DEFAULTS.manga (presets.js:55-57)
        std::vector<FieldDesc> t;
        const std::vector<std::string> lines = {"focusLines", "speedLines", "sunburst"};
        const char* g = "Overlay";
        lfAdd(t, g, lfEnum("kind", "Kind", "focusLines", {
            {"focusLines", "Focus Lines"}, {"speedLines", "Speed Lines"}, {"sunburst", "Sunburst"},
            {"screentone", "Screentone"}, {"impactFrame", "Impact Frame"}}));
        lfAdd(t, g, lfColor("color", "Color", "#ffffff"));
        lfAdd(t, g, lfShownIf(lfColor("color2", "Color 2", "#f3efe6"), "kind", {"impactFrame"}));
        lfAdd(t, g, lfUnit("opacity", "Opacity", 1.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfCurveField("visibilityCurve", "Visibility Curve", lfFlat()));
        lfAdd(t, g, lfShownIf(lfNumber("density", "Density", 150.0f, 1.0f, 1000.0f, 6.0f, 400.0f), "kind", lines));
        lfAdd(t, g, lfShownIf(lfNumber("thickness", "Thickness", 0.5f, 0.01f, 1.0f, 0.05f, 1.0f), "kind", lines));
        lfAdd(t, g, lfShownIf(lfNumber("innerRadius", "Inner Radius", 0.5f, 0.0f, 2.0f, 0.0f, 1.3f), "kind", lines));
        lfAdd(t, g, lfShownIf(lfUnit("innerVariation", "Inner Variation", 0.35f), "kind", {"focusLines"}));
        lfAdd(t, g, lfShownIf(lfNumber("skip", "Skip", 0.25f, 0.0f, 0.95f, 0.0f, 0.9f), "kind", {"focusLines", "speedLines"}));
        lfAdd(t, g, lfShownIf(lfTip(lfNumber("boilRate", "Boil Rate", 12.0f, 0.0f, 120.0f, 0.0f, 30.0f), "Re-rolls of the lines per second"),
                              "kind", {"focusLines", "speedLines"}));
        lfAdd(t, g, lfShownIf(lfNumber("scrollSpeed", "Scroll", 2.0f, -100.0f, 100.0f, -10.0f, 10.0f), "kind", {"speedLines", "sunburst"}));
        lfAdd(t, g, lfShownIf(lfNumber("angle", "Angle", 0.0f, -360.0f, 360.0f, -180.0f, 180.0f, 0.0f, FieldFlag_Degrees),
                              "kind", {"speedLines", "screentone"}));
        lfAdd(t, g, lfShownIf(lfNumber("dotSize", "Dot Size", 1.0f, 0.1f, 16.0f, 0.3f, 4.0f), "kind", {"screentone"}));
        lfAdd(t, g, lfShownIf(lfVector2("gradientRange", "Gradient Range", Vector2(0.2f, 0.9f), 0.0f, 1.0f, 0.0f, 1.0f), "kind", {"screentone"}));
        lfAdd(t, g, lfShownIf(lfUnit("threshold", "Threshold", 0.35f), "kind", {"impactFrame"}));
        lfAdd(t, g, lfShownIf(lfBool("invert", "Invert", true), "kind", {"impactFrame"}));
        lfAdd(t, g, lfShownIf(lfInt("seed", "Seed", 1.0f, 0.0f, 16777215.0f, 1.0f, 99.0f, FieldFlag_Seed), "kind", {"focusLines", "speedLines"}));
        g = "Anchor";
        lfAdd(t, g, lfTip(lfEnum("anchor", "Anchor", "screen", {{"screen", "Screen"}, {"world", "World"}}),
                          "World: centred on the layer's placement, projected through the camera"));
        return t;
    }

    std::vector<FieldDesc> lfOccluder(){
        // VFX.LAB DEFAULTS.occluder (presets.js:49-50)
        std::vector<FieldDesc> t;
        const char* g = "Occluder";
        lfAdd(t, g, lfEnum("shape", "Shape", "capsule", {
            {"box", "Box"}, {"sphere", "Sphere"}, {"capsule", "Capsule"}, {"cylinder", "Cylinder"}, {"wall", "Wall"}, {"floor", "Floor"}}));
        lfAdd(t, g, lfVector3("size", "Size", Vector3(0.8f, 1.8f, 0.8f), 0.0f, 1000.0f, 0.0f, 8.0f));
        lfAdd(t, g, lfCurveField("sizeCurve", "Size Curve", lfFlat()));
        lfAdd(t, g, lfTip(lfBool("alwaysOn", "Always On", true), "Hides the effect for the whole clip, not only during its bar"));
        return t;
    }

    std::vector<FieldDesc> lfMedia(){
        // VFX.LAB DEFAULTS.media (presets.js:51-54); its plates are preview settings here (R9)
        std::vector<FieldDesc> t;
        const char* g = "Media";
        lfAdd(t, g, lfToken("source", "Source", FieldType::Asset, AssetKind::TextureOrVideo));
        lfAdd(t, g, lfTip(lfNumber("scale", "Scale", 2.5f, 0.0f, 1000.0f, 0.1f, 10.0f, 0.0f, FieldFlag_Exposable), "The card's height in world units"));
        lfAdd(t, g, lfEnum("facing", "Facing", "none", lfFacingNoneCamera()));
        lfAdd(t, g, lfUnit("opacity", "Opacity", 1.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfNumber("brightness", "Brightness", 1.0f, 0.0f, 10.0f, 0.0f, 3.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfUnit("additive", "Additive", 0.0f, 0.0f, FieldFlag_Exposable));
        lfAdd(t, g, lfBool("hidesEffectsBehindIt", "Hides Effects Behind It", true));
        lfAdd(t, g, lfCurveField("sizeCurve", "Size Curve", lfFlat()));
        lfAdd(t, g, lfCurveField("visibilityCurve", "Visibility Curve", lfFlat()));
        g = "Key";
        const std::vector<std::string> keyed = {"luma", "chroma"};
        lfAdd(t, g, lfEnum("key", "Key", "none", {{"none", "None"}, {"luma", "Luma"}, {"chroma", "Chroma"}}));
        lfAdd(t, g, lfShownIf(lfColor("keyColor", "Key Color", "#00ff00"), "key", {"chroma"}));
        lfAdd(t, g, lfShownIf(lfUnit("keyThreshold", "Threshold", 0.4f), "key", keyed));
        lfAdd(t, g, lfShownIf(lfUnit("keySoftness", "Softness", 0.08f), "key", keyed));
        lfAdd(t, g, lfShownIf(lfBool("keyInvert", "Invert", false), "key", keyed));
        g = "Video";
        lfAdd(t, g, lfTip(lfNumber("videoOffset", "Offset", 0.0f, 0.0f, 36000.0f, 0.0f, 10.0f), "Seconds into the video at the layer's start"));
        lfAdd(t, g, lfNumber("videoRate", "Rate", 1.0f, 0.0625f, 8.0f, 0.25f, 4.0f));
        lfAdd(t, g, lfBool("videoLoop", "Loop", true));
        return t;
    }

    std::vector<FieldDesc> lfPlacement(){
        std::vector<FieldDesc> t;
        const char* g = "Placement";
        lfAdd(t, g, lfVector3("position", "Position", Vector3(0.0f, 0.0f, 0.0f), -1.0e6f, 1.0e6f, -10.0f, 10.0f));
        lfAdd(t, g, lfVector3("rotation", "Rotation", Vector3(0.0f, 0.0f, 0.0f), -3600.0f, 3600.0f, -180.0f, 180.0f, 0.0f, FieldFlag_Degrees));
        // where the layer sits or travels; a Particles layer's emitter reads its own Emitter Path
        lfAdd(t, g, lfTip(lfToken("path", "Path", FieldType::PathRef),
                          "The path the layer follows or is pinned on (a Particles layer's emitter shape reads its Emitter Path)"));
        lfAdd(t, g, lfTip(lfUnit("at", "At", 0.0f), "Pins the layer at this point of the path (0 start, 1 end)"));
        lfAdd(t, g, lfNumber("from", "From", 0.0f, 0.0f, 4.0f, 0.0f, 1.0f));
        lfAdd(t, g, lfNumber("to", "To", 1.0f, 0.0f, 4.0f, 0.0f, 1.0f));
        lfAdd(t, g, lfEnum("ease", "Ease", "linear", lfEaseOptions()));
        lfAdd(t, g, lfEnum("align", "Align", "none", lfAlignOptions()));
        return t;
    }

    constexpr size_t kLfTypeCount = (size_t)LayerType::Count;

    struct LfTables {
        std::array<std::vector<FieldDesc>, kLfTypeCount> fields;
        std::array<std::vector<std::string>, kLfTypeCount> groups;
        std::array<std::vector<std::string>, kLfTypeCount> keys;
        std::vector<FieldDesc> placement;
    };

    LfTables lfBuild(){
        LfTables t;
        t.fields[(size_t)LayerType::Particles] = lfParticles();
        t.fields[(size_t)LayerType::Ribbon] = lfRibbon();
        t.fields[(size_t)LayerType::Mesh] = lfMesh();
        t.fields[(size_t)LayerType::Screen] = lfScreen();
        t.fields[(size_t)LayerType::Lettering] = lfLettering();
        t.fields[(size_t)LayerType::Overlay] = lfOverlay();
        t.fields[(size_t)LayerType::Occluder] = lfOccluder();
        t.fields[(size_t)LayerType::Media] = lfMedia();
        for (size_t i = 0; i < kLfTypeCount; i++){
            for (const FieldDesc& d : t.fields[i]){
                t.keys[i].push_back(d.key);
                if (std::find(t.groups[i].begin(), t.groups[i].end(), d.group) == t.groups[i].end())
                    t.groups[i].push_back(d.group);
            }
        }
        t.placement = lfPlacement();
        return t;
    }

    const LfTables& lfTables(){
        static const LfTables tables = lfBuild();
        return tables;
    }

    size_t lfTypeIndex(LayerType type){
        const size_t i = (size_t)type;
        return i < kLfTypeCount ? i : 0;
    }

    const FieldDesc* lfFind(const std::vector<FieldDesc>& table, std::string_view key){
        for (const FieldDesc& d : table){
            if (key == d.key) return &d;
        }
        return nullptr;
    }

    bool lfFinite(float v){
        return std::isfinite(v);
    }

    float lfClamp(const FieldDesc& d, float v, bool& clamped){
        const float c = std::min(std::max(v, d.minValue), d.maxValue);
        if (c != v) clamped = true;
        return c;
    }

}

// ---------------------------------------------------------------- curves

Curve curveThroughPoints(const std::vector<std::pair<float, float>>& points){
    // VFX.LAB js/engine.js evalCurve: per segment, the end slopes are the mean of the neighbouring
    // secants (0 where the curve turns, the segment's own secant at the curve's ends), limited so
    // the segment never overshoots. A key takes its left segment's end slope as its in tangent and
    // its right segment's start slope as its out tangent.
    Curve c;
    const size_t n = points.size();
    for (const auto& p : points){
        CurveKey key;
        key.time = p.first;
        key.value = p.second;
        c.keys.push_back(key);
    }
    for (size_t i = 0; i + 1 < n; i++){
        const auto& p0 = points[i];
        const auto& p1 = points[i + 1];
        const float h = p1.first - p0.first;
        if (h < 1e-6f)
            continue;
        const float d = (p1.second - p0.second) / h;
        const float dPrev = i > 0 ? (p0.second - points[i - 1].second) / std::max(1e-6f, p0.first - points[i - 1].first) : d;
        const float dNext = i + 2 < n ? (points[i + 2].second - p1.second) / std::max(1e-6f, points[i + 2].first - p1.first) : d;
        float m0 = dPrev * d <= 0.0f ? 0.0f : (dPrev + d) * 0.5f;
        float m1 = dNext * d <= 0.0f ? 0.0f : (d + dNext) * 0.5f;
        if (i == 0) m0 = d;
        if (i + 2 == n) m1 = d;
        if (d == 0.0f){
            m0 = 0.0f;
            m1 = 0.0f;
        }else{
            const float a = m0 / d;
            const float b = m1 / d;
            const float s = a * a + b * b;
            if (s > 9.0f){
                const float k = 3.0f / std::sqrt(s);
                m0 = k * a * d;
                m1 = k * b * d;
            }
        }
        c.keys[i].outTangent = m0;
        c.keys[i + 1].inTangent = m1;
    }
    if (n >= 2){
        // the clamped ends continue their segment's slope inside the keys only
        c.keys.front().inTangent = c.keys.front().outTangent;
        c.keys.back().outTangent = c.keys.back().inTangent;
    }
    return c;
}

// ---------------------------------------------------------------- FieldDesc

const EnumOption* FieldDesc::findOption(std::string_view token) const{
    for (const EnumOption& o : options){
        if (token == o.token) return &o;
    }
    return nullptr;
}

std::vector<std::string> FieldDesc::optionTokens() const{
    std::vector<std::string> tokens;
    tokens.reserve(options.size());
    for (const EnumOption& o : options)
        tokens.push_back(o.token);
    return tokens;
}

// ---------------------------------------------------------------- types

ValueKind valueKindOf(FieldType type){
    switch (type){
        case FieldType::Bool: return ValueKind::Bool;
        case FieldType::Number: return ValueKind::Number;
        case FieldType::Int: return ValueKind::Number;
        case FieldType::Vector2: return ValueKind::Vector2;
        case FieldType::Vector3: return ValueKind::Vector3;
        case FieldType::Color: return ValueKind::Color;
        case FieldType::Curve: return ValueKind::Curve;
        case FieldType::Gradient: return ValueKind::Gradient;
        case FieldType::Enum:
        case FieldType::Text:
        case FieldType::Asset:
        case FieldType::PathRef:
        case FieldType::RoleRef:
            return ValueKind::Token;
    }
    return ValueKind::Token;
}

const char* fieldTypeName(FieldType type){
    switch (type){
        case FieldType::Bool: return "bool";
        case FieldType::Number: return "number";
        case FieldType::Int: return "int";
        case FieldType::Enum: return "enum";
        case FieldType::Vector2: return "vector2";
        case FieldType::Vector3: return "vector3";
        case FieldType::Color: return "color";
        case FieldType::Text: return "text";
        case FieldType::Asset: return "asset";
        case FieldType::PathRef: return "path";
        case FieldType::RoleRef: return "role";
        case FieldType::Curve: return "curve";
        case FieldType::Gradient: return "gradient";
    }
    return "number";
}

// ---------------------------------------------------------------- tables

const std::vector<FieldDesc>& fieldsOf(LayerType type){
    return lfTables().fields[lfTypeIndex(type)];
}

const FieldDesc* findField(LayerType type, std::string_view key){
    return lfFind(fieldsOf(type), key);
}

const std::vector<std::string>& groupsOf(LayerType type){
    return lfTables().groups[lfTypeIndex(type)];
}

const std::vector<std::string>& fieldKeysOf(LayerType type){
    return lfTables().keys[lfTypeIndex(type)];
}

const std::vector<FieldDesc>& placementFields(){
    return lfTables().placement;
}

const FieldDesc* findPlacementField(std::string_view key){
    return lfFind(placementFields(), key);
}

const std::vector<EnumOption>& easeOptions(){
    return lfEaseOptions();
}

const std::vector<EnumOption>& alignOptions(){
    return lfAlignOptions();
}

float layerDefaultDuration(LayerType type){
    switch (type){
        case LayerType::Mesh: return 0.7f;
        case LayerType::Screen: return 0.25f;
        case LayerType::Lettering: return 1.2f;
        default: return 1.0f;
    }
}

bool layerTakesPlacement(LayerType type){
    return type != LayerType::Screen;
}

// ---------------------------------------------------------------- placement values

bool placementValue(const Placement& p, std::string_view key, Value& out){
    if (key == "position"){ out = vector3Value(p.position); return true; }
    if (key == "rotation"){ out = vector3Value(p.rotation); return true; }
    if (key == "path"){ out = tokenValue(p.path); return true; }
    if (key == "at"){ out = numberValue(p.pinned ? p.at : 0.0f); return true; }
    if (key == "from"){ out = numberValue(p.from); return true; }
    if (key == "to"){ out = numberValue(p.to); return true; }
    if (key == "ease"){ out = tokenValue(p.ease); return true; }
    if (key == "align"){ out = tokenValue(alignKey(p.align)); return true; }
    return false;
}

bool setPlacementValue(Placement& p, std::string_view key, const Value& value){
    const FieldDesc* field = findPlacementField(key);
    if (!field || !valueFits(*field, value))
        return false;
    const Value v = clampValue(*field, value);
    if (key == "position"){
        p.position = *std::get_if<Vector3>(&v);
    }else if (key == "rotation"){
        p.rotation = *std::get_if<Vector3>(&v);
    }else if (key == "path"){
        p.path = *std::get_if<std::string>(&v);
    }else if (key == "at"){
        p.at = *std::get_if<float>(&v);
        p.pinned = true;
    }else if (key == "from"){
        p.from = *std::get_if<float>(&v);
    }else if (key == "to"){
        p.to = *std::get_if<float>(&v);
    }else if (key == "ease"){
        p.ease = *std::get_if<std::string>(&v);
    }else if (key == "align"){
        Align align = Align::None;
        alignFromKey(*std::get_if<std::string>(&v), align);
        p.align = align;
    }
    return true;
}

// ---------------------------------------------------------------- layer values

const Value* valueOf(const Layer& layer, std::string_view key){
    if (!layer.known())
        return nullptr;
    const FieldDesc* field = findField(layer.type, key);
    if (!field)
        return nullptr;
    const auto it = layer.values.find(key);
    return it != layer.values.end() ? &it->second : &field->defaultValue;
}

float numberOf(const Layer& layer, std::string_view key){
    const Value* v = valueOf(layer, key);
    const float* f = v ? std::get_if<float>(v) : nullptr;
    return f ? *f : 0.0f;
}

bool boolOf(const Layer& layer, std::string_view key){
    const Value* v = valueOf(layer, key);
    const bool* b = v ? std::get_if<bool>(v) : nullptr;
    return b ? *b : false;
}

Vector2 vector2Of(const Layer& layer, std::string_view key){
    const Value* v = valueOf(layer, key);
    const Vector2* x = v ? std::get_if<Vector2>(v) : nullptr;
    return x ? *x : Vector2(0.0f, 0.0f);
}

Vector3 vector3Of(const Layer& layer, std::string_view key){
    const Value* v = valueOf(layer, key);
    const Vector3* x = v ? std::get_if<Vector3>(v) : nullptr;
    return x ? *x : Vector3(0.0f, 0.0f, 0.0f);
}

Vector4 colorOf(const Layer& layer, std::string_view key){
    const Value* v = valueOf(layer, key);
    const Vector4* x = v ? std::get_if<Vector4>(v) : nullptr;
    return x ? *x : Vector4(0.0f, 0.0f, 0.0f, 0.0f);
}

const std::string& tokenOf(const Layer& layer, std::string_view key){
    static const std::string empty;
    const Value* v = valueOf(layer, key);
    const std::string* s = v ? std::get_if<std::string>(v) : nullptr;
    return s ? *s : empty;
}

const Curve& curveOf(const Layer& layer, std::string_view key){
    static const Curve empty;
    const Value* v = valueOf(layer, key);
    const Curve* c = v ? std::get_if<Curve>(v) : nullptr;
    return c ? *c : empty;
}

bool valueFits(const FieldDesc& field, const Value& value, std::string* error){
    const ValueKind kind = valueKind(value);
    const ValueKind expected = valueKindOf(field.type);
    const bool kindOk = kind == expected || (field.type == FieldType::Gradient && kind == ValueKind::Token);
    if (!kindOk){
        if (error)
            *error = std::string(field.key) + " takes a " + fieldTypeName(field.type) +
                     (field.type == FieldType::Gradient ? " (or a gradient role name)" : "");
        return false;
    }
    switch (kind){
        case ValueKind::Number:
            if (!lfFinite(*std::get_if<float>(&value))){
                if (error) *error = std::string(field.key) + " takes a finite number";
                return false;
            }
            break;
        case ValueKind::Vector2: {
            const Vector2& v = *std::get_if<Vector2>(&value);
            if (!lfFinite(v.x) || !lfFinite(v.y)){
                if (error) *error = std::string(field.key) + " takes finite numbers";
                return false;
            }
            break;
        }
        case ValueKind::Vector3: {
            const Vector3& v = *std::get_if<Vector3>(&value);
            if (!lfFinite(v.x) || !lfFinite(v.y) || !lfFinite(v.z)){
                if (error) *error = std::string(field.key) + " takes finite numbers";
                return false;
            }
            break;
        }
        case ValueKind::Color: {
            const Vector4& v = *std::get_if<Vector4>(&value);
            if (!lfFinite(v.x) || !lfFinite(v.y) || !lfFinite(v.z) || !lfFinite(v.w)){
                if (error) *error = std::string(field.key) + " takes finite numbers";
                return false;
            }
            break;
        }
        case ValueKind::Token:
            if (field.type == FieldType::Enum && !field.findOption(*std::get_if<std::string>(&value))){
                if (error){
                    std::string list;
                    for (const EnumOption& o : field.options)
                        list += (list.empty() ? "" : ", ") + std::string(o.token);
                    *error = "\"" + *std::get_if<std::string>(&value) + "\" is not a " + field.label + " option: " + list;
                }
                return false;
            }
            break;
        default:
            break;
    }
    return true;
}

Value clampValue(const FieldDesc& field, const Value& value, bool* clamped){
    bool c = false;
    Value out = value;
    if (float* f = std::get_if<float>(&out)){
        float v = *f;
        if (field.type == FieldType::Int){
            const float rounded = std::round(v);
            if (rounded != v) c = true;
            v = rounded;
        }
        *f = lfClamp(field, v, c);
    }else if (Vector2* v2 = std::get_if<Vector2>(&out)){
        v2->x = lfClamp(field, v2->x, c);
        v2->y = lfClamp(field, v2->y, c);
    }else if (Vector3* v3 = std::get_if<Vector3>(&out)){
        v3->x = lfClamp(field, v3->x, c);
        v3->y = lfClamp(field, v3->y, c);
        v3->z = lfClamp(field, v3->z, c);
    }else if (Vector4* v4 = std::get_if<Vector4>(&out)){
        for (size_t i = 0; i < 4; i++){
            const float x = (*v4)[i];
            const float y = std::min(std::max(x, 0.0f), 1.0f);
            if (y != x) c = true;
            (*v4)[i] = y;
        }
    }
    if (clamped) *clamped = c;
    return out;
}

FieldSetResult setValue(Layer& layer, std::string_view key, const Value& value){
    FieldSetResult result;
    if (!layer.known()){
        result.error = "the layer's type \"" + layer.unknownType + "\" is not known to this build";
        return result;
    }
    const FieldDesc* field = findField(layer.type, key);
    if (!field){
        result.error = std::string(layerTypeLabel(layer.type)) + " layers have no field \"" + std::string(key) + "\"";
        return result;
    }
    if (!valueFits(*field, value, &result.error))
        return result;
    Value v = clampValue(*field, value, &result.clamped);
    if (v == field->defaultValue){
        const auto it = layer.values.find(key);
        if (it != layer.values.end())
            layer.values.erase(it);
    }else{
        layer.values[std::string(key)] = std::move(v);
    }
    result.ok = true;
    return result;
}

void resetValue(Layer& layer, std::string_view key){
    const auto it = layer.values.find(key);
    if (it != layer.values.end())
        layer.values.erase(it);
}

bool isVisible(const Layer& layer, const FieldDesc& field){
    if (!field.visibleWhen.active())
        return true;
    const Value* v = valueOf(layer, field.visibleWhen.field);
    if (!v)
        return true;
    std::string token;
    if (const std::string* s = std::get_if<std::string>(v)){
        token = *s;
    }else if (const bool* b = std::get_if<bool>(v)){
        token = *b ? "true" : "false";
    }else{
        return true;
    }
    for (const std::string& option : field.visibleWhen.anyOf){
        if (option == token) return true;
    }
    return false;
}

}  // namespace jasperengine::vfx
