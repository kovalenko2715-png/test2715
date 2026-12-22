// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R85, D19, AC31: a Color Scheme turns every hue so the dominant one lands on the target and
// brings the weighted mean saturation to the target; lightness never changes; applying it twice
// is byte-identical to once; a nearly grey effect takes the target hue; ink only on request.

#include "vfx/VfxColorScheme.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxLayerFields.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace VfxColorSchemeTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxSchemeDoc = R"({
        "format": "jasperengine.vfx", "version": 1, "duration": 1,
        "gradients": {
            "main": {"colorKeys": [[0, 0.08, 0.13, 0.72], [0.4, 0.18, 0.49, 1], [0.78, 0.56, 0.95, 1], [1, 1, 1, 1]], "alphaKeys": []},
            "accent": {"colorKeys": [[0, 1, 0.31, 0.85], [1, 1, 0.95, 0.98]], "alphaKeys": []}
        },
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "duration": 1, "gradient": "main"},
            "ring": {"name": "Ring", "type": "mesh", "order": 1, "duration": 0.7},
            "hit": {"name": "Hit", "type": "screen", "order": 2, "duration": 0.25, "flashColor": [0.6, 0.85, 1]},
            "lines": {"name": "Lines", "type": "overlay", "order": 3, "duration": 0.5, "color": [0.9, 0.2, 0.2]}
        }
    })";

    vfx::VfxDocument vfxSchemeDoc(const char* text = kVfxSchemeDoc){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(text, doc, issues));
        return doc;
    }

    // every colour applyColorScheme may touch (ink included), as HSL
    std::vector<Vector3> vfxSchemeHsl(const vfx::VfxDocument& doc){
        std::vector<Vector3> out;
        for (const auto& role : doc.gradients){
            for (const GradientColorKey& k : role.value.colorKeys) out.push_back(ev::vfxRgbToHsl(k.color));
        }
        for (const auto& e : doc.layers){
            for (const vfx::FieldDesc& f : vfx::fieldsOf(e.value.type)){
                const vfx::Value* v = vfx::valueOf(e.value, f.key);
                if (const Gradient* g = v ? std::get_if<Gradient>(v) : nullptr){
                    for (const GradientColorKey& k : g->colorKeys) out.push_back(ev::vfxRgbToHsl(k.color));
                }else if (const Vector4* c = v ? std::get_if<Vector4>(v) : nullptr){
                    out.push_back(ev::vfxRgbToHsl(Vector3(c->x, c->y, c->z)));
                }
            }
        }
        return out;
    }

    void vfxSchemeExpectSameLightness(const std::vector<Vector3>& before, const std::vector<Vector3>& after){
        ASSERT_EQ(before.size(), after.size());
        for (size_t i = 0; i < before.size(); i++) EXPECT_NEAR(before[i].z, after[i].z, 1e-4f) << i;
    }

    float vfxSchemeHueDistance(float a, float b){
        const float d = std::fabs(std::fmod(a - b + 540.0f, 360.0f) - 180.0f);
        return d;
    }

}

TEST(VfxColorScheme, HslRoundTrips){
    const Vector3 colors[] = {Vector3(1.0f, 0.0f, 0.0f), Vector3(0.2f, 0.6f, 0.9f), Vector3(0.5f, 0.5f, 0.5f), Vector3(0.95f, 0.9f, 0.1f)};
    for (const Vector3& c : colors){
        const Vector3 back = ev::vfxHslToRgb(ev::vfxRgbToHsl(c));
        EXPECT_NEAR(back.x, c.x, 1e-5f);
        EXPECT_NEAR(back.y, c.y, 1e-5f);
        EXPECT_NEAR(back.z, c.z, 1e-5f);
    }
    EXPECT_NEAR(ev::vfxRgbToHsl(Vector3(0.0f, 1.0f, 0.0f)).x, 120.0f, 1e-4f);
}

TEST(VfxColorScheme, IsIdempotent){
    vfx::VfxDocument doc = vfxSchemeDoc();
    const std::vector<Vector3> before = vfxSchemeHsl(doc);
    ev::VfxColorScheme blood;
    blood.hue = 355.0f;
    blood.saturation = 0.85f;

    const ev::VfxRecolorReport first = ev::applyColorScheme(doc, blood);
    EXPECT_TRUE(first.changed);
    EXPECT_FALSE(first.grey);
    const std::string once = vfx::VfxCodec::write(doc);
    vfxSchemeExpectSameLightness(before, vfxSchemeHsl(doc));

    float hue = 0.0f, saturation = 0.0f;
    ASSERT_TRUE(ev::vfxMeasureColors(doc, false, hue, saturation));
    EXPECT_LT(vfxSchemeHueDistance(hue, 355.0f), 0.1f);
    EXPECT_NEAR(saturation, 0.85f, 1e-3f);

    const ev::VfxRecolorReport second = ev::applyColorScheme(doc, blood);
    EXPECT_FALSE(second.changed);
    EXPECT_EQ(vfx::VfxCodec::write(doc), once);

    // the Ring's default gradient was recoloured and is now inline
    EXPECT_TRUE(vfxSchemeDoc().layers.find("ring")->values.empty());
    EXPECT_FALSE(doc.layers.find("ring")->values.empty());
}

TEST(VfxColorScheme, NearlyGreyTakesTheTargetHue){
    vfx::VfxDocument doc = vfxSchemeDoc(R"({
        "format": "jasperengine.vfx", "version": 1, "duration": 1,
        "gradients": {"main": {"colorKeys": [[0, 0.2, 0.2, 0.2], [0.5, 0.52, 0.5, 0.5], [1, 0.9, 0.9, 0.9]], "alphaKeys": []}},
        "layers": {}
    })");
    const std::vector<Vector3> before = vfxSchemeHsl(doc);
    ev::VfxColorScheme jade;
    jade.hue = 150.0f;
    jade.saturation = 0.8f;
    const ev::VfxRecolorReport r = ev::applyColorScheme(doc, jade);
    EXPECT_TRUE(r.grey);
    const std::vector<Vector3> after = vfxSchemeHsl(doc);
    vfxSchemeExpectSameLightness(before, after);
    for (const Vector3& hsl : after) EXPECT_LT(vfxSchemeHueDistance(hsl.x, 150.0f), 0.5f);

    const std::string once = vfx::VfxCodec::write(doc);
    EXPECT_FALSE(ev::applyColorScheme(doc, jade).changed);
    EXPECT_EQ(vfx::VfxCodec::write(doc), once);
}

TEST(VfxColorScheme, InkOnlyWhenAskedAndACustomHueKeepsSaturation){
    vfx::VfxDocument doc = vfxSchemeDoc();
    ev::VfxColorScheme azure;
    azure.hue = 220.0f;
    azure.saturation = 0.7f;
    ev::applyColorScheme(doc, azure);
    EXPECT_EQ(vfx::colorOf(*doc.layers.find("lines"), "color"), Vector4(0.9f, 0.2f, 0.2f, 1.0f));
    ev::applyColorScheme(doc, azure, true);
    EXPECT_NE(vfx::colorOf(*doc.layers.find("lines"), "color"), Vector4(0.9f, 0.2f, 0.2f, 1.0f));

    vfx::VfxDocument custom = vfxSchemeDoc();
    float hue = 0.0f, before = 0.0f, after = 0.0f;
    ASSERT_TRUE(ev::vfxMeasureColors(custom, false, hue, before));
    ev::VfxColorScheme turn;
    turn.hue = 40.0f;
    turn.keepSaturation = true;
    ev::applyColorScheme(custom, turn);
    ASSERT_TRUE(ev::vfxMeasureColors(custom, false, hue, after));
    EXPECT_NEAR(after, before, 1e-3f);
    EXPECT_LT(vfxSchemeHueDistance(hue, 40.0f), 0.1f);
}

}  // namespace VfxColorSchemeTest_cpp
