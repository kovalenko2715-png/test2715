// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The dominant-hue weighting, the rigid hue rotation and the nearly-grey rule are ported from
// VFX.LAB js/editor.js recolor(), MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual Effects"). The
// saturation step is ours: a solved factor that lands the weighted mean on the target, so a
// second application changes nothing (VFX.LAB multiplies, which compounds).

#include "VfxColorScheme.h"

#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr float VFX_SCHEME_PI = 3.14159265358979323846f;
    // below this weighted mean saturation an effect is nearly grey (VFX.LAB's 0.2)
    constexpr float VFX_SCHEME_GREY_MEAN = 0.2f;
    // ... and the grey rule only runs toward a vivid target (VFX.LAB's 0.5)
    constexpr float VFX_SCHEME_GREY_TARGET = 0.5f;
    // a mean this close to the target is on it (the float error of an sRGB -> HSL round trip is
    // about 1e-6)
    constexpr float VFX_SCHEME_MEAN_TOLERANCE = 1e-4f;
    // a turn smaller than this (degrees) is none
    constexpr float VFX_SCHEME_HUE_TOLERANCE = 0.01f;

    enum class VfxSchemeSlotKind : uint8_t {
        Role,
        LayerGradient,
        LayerColor,
        ExposedColor,
        ExposedGradient
    };

    // one gradient or colour in scope, copied out of the document and written back when it changed
    struct VfxSchemeSlot {
        VfxSchemeSlotKind kind = VfxSchemeSlotKind::Role;
        std::string id;             // the role, layer or exposed parameter
        std::string key;            // the layer field
        Gradient gradient;
        Vector3 rgb;
        float alpha = 1.0f;
        bool dirty = false;
    };

    float vfxSchemeWrap(float degrees){
        float h = std::fmod(degrees, 360.0f);
        if (h < 0.0f) h += 360.0f;
        return h >= 360.0f ? 0.0f : h;
    }

    // a difference of hues in (-180, 180]
    float vfxSchemeSigned(float degrees){
        float d = vfxSchemeWrap(degrees);
        return d > 180.0f ? d - 360.0f : d;
    }

    // how much colour a lightness can hold: 1 at L = 0.5, 0 at black and white
    float vfxSchemeRoom(float lightness){
        return std::max(0.0f, 1.0f - std::fabs(2.0f * lightness - 1.0f));
    }

    // whether a layer's colour field is recoloured: ink (Overlay, Lettering) only with includeInk,
    // a Media key colour never
    bool vfxSchemeColorInScope(vfx::LayerType type, std::string_view key, bool includeInk){
        if (type == vfx::LayerType::Overlay || type == vfx::LayerType::Lettering)
            return includeInk;
        return key != "keyColor";
    }

    std::vector<VfxSchemeSlot> vfxSchemeGather(const vfx::VfxDocument& doc, bool includeInk){
        std::vector<VfxSchemeSlot> slots;
        for (const auto& role : doc.gradients){
            VfxSchemeSlot s;
            s.kind = VfxSchemeSlotKind::Role;
            s.id = role.id;
            s.gradient = role.value;
            slots.push_back(std::move(s));
        }
        for (const auto& entry : doc.layers){
            const vfx::Layer& layer = entry.value;
            if (!layer.known())
                continue;
            for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
                const vfx::Value* value = vfx::valueOf(layer, field.key);
                if (!value)
                    continue;
                if (field.type == vfx::FieldType::Gradient){
                    // a role name is recoloured as the role
                    if (const Gradient* g = std::get_if<Gradient>(value)){
                        VfxSchemeSlot s;
                        s.kind = VfxSchemeSlotKind::LayerGradient;
                        s.id = entry.id;
                        s.key = field.key;
                        s.gradient = *g;
                        slots.push_back(std::move(s));
                    }
                }else if (field.type == vfx::FieldType::Color && vfxSchemeColorInScope(layer.type, field.key, includeInk)){
                    if (const Vector4* c = std::get_if<Vector4>(value)){
                        VfxSchemeSlot s;
                        s.kind = VfxSchemeSlotKind::LayerColor;
                        s.id = entry.id;
                        s.key = field.key;
                        s.rgb = Vector3(c->x, c->y, c->z);
                        s.alpha = c->w;
                        slots.push_back(std::move(s));
                    }
                }
            }
        }
        for (const auto& entry : doc.exposed){
            const vfx::Exposed& e = entry.value;
            if (!e.unknownType.empty())
                continue;
            if (e.type == vfx::ExposedType::Gradient && e.hasDefaultGradient){
                VfxSchemeSlot s;
                s.kind = VfxSchemeSlotKind::ExposedGradient;
                s.id = entry.id;
                s.gradient = e.defaultGradient;
                slots.push_back(std::move(s));
            }else if (e.type == vfx::ExposedType::Color){
                bool inScope = false;
                for (const vfx::ExposedTarget& t : e.targets){
                    const vfx::Layer* layer = doc.layers.find(t.layer);
                    if (layer && layer->known() && vfxSchemeColorInScope(layer->type, t.field, includeInk))
                        inScope = true;
                }
                if (inScope){
                    VfxSchemeSlot s;
                    s.kind = VfxSchemeSlotKind::ExposedColor;
                    s.id = entry.id;
                    s.rgb = Vector3(e.defaultColor.x, e.defaultColor.y, e.defaultColor.z);
                    s.alpha = e.defaultColor.w;
                    slots.push_back(std::move(s));
                }
            }
        }
        return slots;
    }

    // the colours of the slots, each with the slot it belongs to
    struct VfxSchemeColor {
        Vector3* rgb = nullptr;
        size_t slot = 0;
        Vector3 hsl;
    };

    std::vector<VfxSchemeColor> vfxSchemeColors(std::vector<VfxSchemeSlot>& slots){
        std::vector<VfxSchemeColor> colors;
        for (size_t i = 0; i < slots.size(); i++){
            VfxSchemeSlot& s = slots[i];
            if (s.kind == VfxSchemeSlotKind::LayerColor || s.kind == VfxSchemeSlotKind::ExposedColor){
                colors.push_back({&s.rgb, i, vfxRgbToHsl(s.rgb)});
            }else{
                for (GradientColorKey& key : s.gradient.colorKeys)
                    colors.push_back({&key.color, i, vfxRgbToHsl(key.color)});
            }
        }
        return colors;
    }

    // the clamped weighted mean saturation after scaling by k
    float vfxSchemeScaledMean(const std::vector<float>& saturation, const std::vector<float>& room, float roomSum, float k){
        double sum = 0.0;
        for (size_t i = 0; i < saturation.size(); i++)
            sum += (double)room[i] * (double)std::min(1.0f, k * saturation[i]);
        return (float)(sum / (double)roomSum);
    }

    // the k that brings the clamped weighted mean to `target`: the largest useful one when the
    // target is out of reach (every coloured value then at 1)
    float vfxSchemeSolveScale(const std::vector<float>& saturation, const std::vector<float>& room, float roomSum, float target){
        float minPositive = 0.0f;
        for (const float s : saturation){
            if (s > 0.0f && (minPositive == 0.0f || s < minPositive))
                minPositive = s;
        }
        if (minPositive == 0.0f)
            return 1.0f;
        const float hi = 1.0f / minPositive;
        if (target >= vfxSchemeScaledMean(saturation, room, roomSum, hi))
            return hi;
        float lo = 0.0f, up = hi;
        for (int i = 0; i < 60; i++){
            const float mid = 0.5f * (lo + up);
            if (vfxSchemeScaledMean(saturation, room, roomSum, mid) < target) lo = mid;
            else up = mid;
        }
        return 0.5f * (lo + up);
    }

    // the chroma-weighted circular mean hue; false when nothing has colour
    bool vfxSchemeDominant(const std::vector<float>& hue, const std::vector<float>& saturation, const std::vector<float>& room, float& out){
        double x = 0.0, y = 0.0;
        for (size_t i = 0; i < hue.size(); i++){
            const double w = (double)saturation[i] * (double)room[i];
            const double a = (double)hue[i] * (double)VFX_SCHEME_PI / 180.0;
            x += w * std::cos(a);
            y += w * std::sin(a);
        }
        if (std::sqrt(x * x + y * y) < 1e-6)
            return false;
        out = vfxSchemeWrap((float)(std::atan2(y, x) * 180.0 / (double)VFX_SCHEME_PI));
        return true;
    }

    void vfxSchemeWriteBack(vfx::VfxDocument& doc, const VfxSchemeSlot& s){
        switch (s.kind){
            case VfxSchemeSlotKind::Role:
                doc.gradients.set(s.id, s.gradient);
                break;
            case VfxSchemeSlotKind::LayerGradient:
                if (vfx::Layer* layer = doc.layers.find(s.id))
                    vfx::setValue(*layer, s.key, vfx::gradientValue(s.gradient));
                break;
            case VfxSchemeSlotKind::LayerColor:
                if (vfx::Layer* layer = doc.layers.find(s.id))
                    vfx::setValue(*layer, s.key, vfx::colorValue(Vector4(s.rgb, s.alpha)));
                break;
            case VfxSchemeSlotKind::ExposedColor:
                if (vfx::Exposed* e = doc.exposed.find(s.id))
                    e->defaultColor = Vector4(s.rgb, s.alpha);
                break;
            case VfxSchemeSlotKind::ExposedGradient:
                if (vfx::Exposed* e = doc.exposed.find(s.id))
                    e->defaultGradient = s.gradient;
                break;
        }
    }

}

Vector3 vfxRgbToHsl(const Vector3& rgb){
    const float r = std::clamp(rgb.x, 0.0f, 1.0f);
    const float g = std::clamp(rgb.y, 0.0f, 1.0f);
    const float b = std::clamp(rgb.z, 0.0f, 1.0f);
    const float maxC = std::max(r, std::max(g, b));
    const float minC = std::min(r, std::min(g, b));
    const float l = 0.5f * (maxC + minC);
    const float d = maxC - minC;
    if (d <= 0.0f)
        return Vector3(0.0f, 0.0f, l);
    const float room = vfxSchemeRoom(l);
    const float s = room > 0.0f ? std::min(1.0f, d / room) : 0.0f;
    float h = 0.0f;
    if (maxC == r) h = std::fmod((g - b) / d, 6.0f);
    else if (maxC == g) h = (b - r) / d + 2.0f;
    else h = (r - g) / d + 4.0f;
    return Vector3(vfxSchemeWrap(h * 60.0f), s, l);
}

Vector3 vfxHslToRgb(const Vector3& hsl){
    const float h = vfxSchemeWrap(hsl.x);
    const float s = std::clamp(hsl.y, 0.0f, 1.0f);
    const float l = std::clamp(hsl.z, 0.0f, 1.0f);
    const float c = vfxSchemeRoom(l) * s;
    const float hp = h / 60.0f;
    const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (hp < 1.0f){ r = c; g = x; }
    else if (hp < 2.0f){ r = x; g = c; }
    else if (hp < 3.0f){ g = c; b = x; }
    else if (hp < 4.0f){ g = x; b = c; }
    else if (hp < 5.0f){ r = x; b = c; }
    else { r = c; b = x; }
    const float m = l - 0.5f * c;
    return Vector3(std::clamp(r + m, 0.0f, 1.0f), std::clamp(g + m, 0.0f, 1.0f), std::clamp(b + m, 0.0f, 1.0f));
}

bool vfxMeasureColors(const vfx::VfxDocument& doc, bool includeInk, float& dominantHue, float& meanSaturation){
    std::vector<VfxSchemeSlot> slots = vfxSchemeGather(doc, includeInk);
    const std::vector<VfxSchemeColor> colors = vfxSchemeColors(slots);
    std::vector<float> hue, saturation, room;
    float roomSum = 0.0f;
    for (const VfxSchemeColor& c : colors){
        hue.push_back(c.hsl.x);
        saturation.push_back(c.hsl.y);
        room.push_back(vfxSchemeRoom(c.hsl.z));
        roomSum += room.back();
    }
    if (roomSum < 1e-6f)
        return false;
    meanSaturation = vfxSchemeScaledMean(saturation, room, roomSum, 1.0f);
    dominantHue = 0.0f;
    return vfxSchemeDominant(hue, saturation, room, dominantHue);
}

VfxRecolorReport applyColorScheme(vfx::VfxDocument& doc, const VfxColorScheme& scheme, bool includeInk){
    VfxRecolorReport report;
    std::vector<VfxSchemeSlot> slots = vfxSchemeGather(doc, includeInk);
    std::vector<VfxSchemeColor> colors = vfxSchemeColors(slots);
    report.colors = colors.size();

    std::vector<float> hue, saturation, room;
    float roomSum = 0.0f;
    for (const VfxSchemeColor& c : colors){
        hue.push_back(c.hsl.x);
        saturation.push_back(c.hsl.y);
        room.push_back(vfxSchemeRoom(c.hsl.z));
        roomSum += room.back();
    }
    // only black and white (or nothing): no colour to turn or saturate
    if (roomSum < 1e-6f)
        return report;
    report.meanSaturation = vfxSchemeScaledMean(saturation, room, roomSum, 1.0f);
    vfxSchemeDominant(hue, saturation, room, report.dominantHue);

    const float targetHue = vfxSchemeWrap(scheme.hue);
    const float targetSat = scheme.keepSaturation ? report.meanSaturation : std::clamp(scheme.saturation, 0.0f, 1.0f);
    report.grey = !scheme.keepSaturation && report.meanSaturation < VFX_SCHEME_GREY_MEAN && targetSat > VFX_SCHEME_GREY_TARGET;
    if (report.grey){
        for (size_t i = 0; i < colors.size(); i++){
            hue[i] = targetHue;
            const float edge = std::fabs(2.0f * colors[i].hsl.z - 1.0f);
            saturation[i] = 0.9f * (1.0f - edge * edge * edge);
        }
    }

    float k = 1.0f;
    const float currentMean = vfxSchemeScaledMean(saturation, room, roomSum, 1.0f);
    if (std::fabs(currentMean - targetSat) > VFX_SCHEME_MEAN_TOLERANCE)
        k = vfxSchemeSolveScale(saturation, room, roomSum, targetSat);
    if (k != 1.0f){
        for (float& s : saturation)
            s = std::min(1.0f, k * s);
    }

    bool turn = false;
    float dominant = 0.0f;
    if (vfxSchemeDominant(hue, saturation, room, dominant)){
        const float delta = vfxSchemeSigned(targetHue - dominant);
        if (std::fabs(delta) > VFX_SCHEME_HUE_TOLERANCE){
            turn = true;
            for (float& h : hue)
                h = vfxSchemeWrap(h + delta);
        }
    }
    if (!report.grey && k == 1.0f && !turn)
        return report;

    for (size_t i = 0; i < colors.size(); i++){
        const Vector3 rgb = vfxHslToRgb(Vector3(hue[i], saturation[i], colors[i].hsl.z));
        if (rgb != *colors[i].rgb){
            *colors[i].rgb = rgb;
            slots[colors[i].slot].dirty = true;
        }
    }
    for (const VfxSchemeSlot& s : slots){
        if (s.dirty){
            vfxSchemeWriteBack(doc, s);
            report.changed = true;
        }
    }
    return report;
}

}  // namespace jasperengine::editor::vfxedit
