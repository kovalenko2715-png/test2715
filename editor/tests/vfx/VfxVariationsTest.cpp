// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R87, AC32: a Variation is a function of its seed; it moves only the fields the tables give a
// variation, within it, keeps zeros at zero, re-seeds seeds, varies an inline emitter through its
// overrides, and never changes a colour, a time, a placement, a path, a curve or a locked field.

#include "vfx/VfxVariations.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxLayerFields.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace VfxVariationsTest_cpp {

using namespace jasperengine;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxVarDoc = R"({
        "format": "jasperengine.vfx", "version": 1, "duration": 2, "seed": 4,
        "markers": {"impact": 0.2},
        "paths": {"swing": {"template": "arc"}},
        "layers": {
            "blade": {"name": "Blade", "type": "ribbon", "order": 0, "start": {"at": "impact"}, "duration": 0.8,
                      "placement": {"path": "swing"}, "width": 1.1, "tiling": [2, 1],
                      "widthCurve": [[0, 0, 0, 0], [1, 1, 0, 0]]},
            "spikes": {"name": "Spikes", "type": "mesh", "order": 1, "start": 0.1, "duration": 0.7, "shape": "spikes",
                       "spin": 90, "placement": {"position": [0, 1, 0]}},
            "sparks": {"name": "Sparks", "type": "particles", "order": 2, "start": 0.2,
                       "inline": {"version": 1, "duration": 1, "seed": 12, "modules": [
                           {"type": "main", "startLifetime": 0.5, "startSpeed": {"mode": "twoConstants", "constant": 2, "constantMax": 4}, "startSize": 0.2},
                           {"type": "emission", "rateOverTime": 0, "bursts": [{"time": 0, "count": 10}]},
                           {"type": "shape", "shape": "sphere", "radius": 0.5}]}}
        }
    })";

    vfx::VfxDocument vfxVarDoc(){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(kVfxVarDoc, doc, issues));
        return doc;
    }

    const vfx::Layer& vfxVarLayer(const vfx::VfxDocument& doc, const char* id){
        return *doc.layers.find(id);
    }

    void vfxVarExpectWithin(float value, float base, float variation){
        EXPECT_GE(value, base * (1.0f - variation) - 1e-5f);
        EXPECT_LE(value, base * (1.0f + variation) + 1e-5f);
    }

}

TEST(VfxVariations, AreSeededAndBounded){
    const vfx::VfxDocument doc = vfxVarDoc();
    const vfx::VfxDocument a = ev::randomize(doc, 7, 1.0f, {});
    EXPECT_EQ(vfx::VfxCodec::write(a), vfx::VfxCodec::write(ev::randomize(doc, 7, 1.0f, {})));
    EXPECT_NE(vfx::VfxCodec::write(a), vfx::VfxCodec::write(ev::randomize(doc, 8, 1.0f, {})));
    EXPECT_NE(vfx::VfxCodec::write(a), vfx::VfxCodec::write(doc));

    // within each field's range; a zero stays zero; vectors keep their proportions
    const vfx::Layer& blade = vfxVarLayer(a, "blade");
    vfxVarExpectWithin(vfx::numberOf(blade, "width"), 1.1f, 0.2f);
    EXPECT_EQ(vfx::numberOf(blade, "helixRadius"), 0.0f);
    EXPECT_EQ(vfx::numberOf(blade, "jitterAmplitude"), 0.0f);
    const Vector2 tiling = vfx::vector2Of(blade, "tiling");
    vfxVarExpectWithin(tiling.x, 2.0f, 0.22f);
    EXPECT_NEAR(tiling.x, 2.0f * tiling.y, 1e-5f);
    vfxVarExpectWithin(vfx::numberOf(vfxVarLayer(a, "spikes"), "spin"), 90.0f, 0.3f);
    const float seed = vfx::numberOf(vfxVarLayer(a, "spikes"), "seed");
    EXPECT_GE(seed, 1.0f);
    EXPECT_LE(seed, 98.0f);

    // never colours, timing, placement, paths or curves
    for (const auto& e : doc.layers){
        const vfx::Layer& before = e.value;
        const vfx::Layer& after = vfxVarLayer(a, e.id.c_str());
        EXPECT_TRUE(before.start == after.start) << e.id;
        EXPECT_EQ(before.duration, after.duration) << e.id;
        EXPECT_EQ(vfx::VfxCodec::placementToJson(before.placement).dump(), vfx::VfxCodec::placementToJson(after.placement).dump()) << e.id;
        for (const vfx::FieldDesc& f : vfx::fieldsOf(before.type)){
            if (f.type == vfx::FieldType::Color || f.type == vfx::FieldType::Gradient || f.type == vfx::FieldType::Curve ||
                f.type == vfx::FieldType::PathRef || f.type == vfx::FieldType::Enum) {
                EXPECT_TRUE(*vfx::valueOf(before, f.key) == *vfx::valueOf(after, f.key)) << e.id << "." << f.key;
            }
        }
    }
    EXPECT_EQ(vfx::VfxCodec::pathToJson(*a.paths.find("swing")).dump(), vfx::VfxCodec::pathToJson(*doc.paths.find("swing")).dump());
    EXPECT_EQ(a.markers.find("impact")->time, doc.markers.find("impact")->time);

    // the inline emitter through its overrides
    const vfx::Layer& sparks = vfxVarLayer(a, "sparks");
    EXPECT_EQ(sparks.inlineEmitter.dump(), vfxVarLayer(doc, "sparks").inlineEmitter.dump());
    ASSERT_TRUE(sparks.overrides.is_object());
    const vfx::Json& modules = sparks.overrides["modules"];
    vfxVarExpectWithin(modules["main"]["startLifetime"].get<float>(), 0.5f, 0.12f);
    vfxVarExpectWithin(modules["main"]["startSpeed"]["constant"].get<float>(), 2.0f, 0.2f);
    vfxVarExpectWithin(modules["main"]["startSpeed"]["constantMax"].get<float>(), 4.0f, 0.2f);
    EXPECT_FALSE(modules["main"]["startSpeed"].contains("mode"));
    EXPECT_FALSE(modules["emission"].contains("rateOverTime"));
    const float count = modules["emission"]["bursts"][0]["count"].get<float>();
    EXPECT_EQ(count, std::round(count));
    vfxVarExpectWithin(count, 10.0f, 0.15f);
    vfxVarExpectWithin(modules["shape"]["radius"].get<float>(), 0.5f, 0.2f);
    EXPECT_TRUE(sparks.overrides.contains("seed"));
}

TEST(VfxVariations, LocksAndFiltersAreHonoured){
    const vfx::VfxDocument doc = vfxVarDoc();
    const vfx::VfxDocument locked = ev::randomize(doc, 7, 1.0f, {"width", "spikes.spin", "sparks"});
    EXPECT_EQ(vfx::numberOf(vfxVarLayer(locked, "blade"), "width"), 1.1f);
    EXPECT_EQ(vfx::numberOf(vfxVarLayer(locked, "spikes"), "spin"), 90.0f);
    EXPECT_TRUE(vfxVarLayer(locked, "sparks").overrides.is_null());
    EXPECT_NE(vfx::vector2Of(vfxVarLayer(locked, "blade"), "tiling"), Vector2(2.0f, 1.0f));

    ev::VfxVariationOptions only;
    only.seed = 7;
    only.fields = {"spin"};
    const vfx::VfxDocument filtered = ev::randomize(doc, only);
    EXPECT_EQ(vfx::numberOf(vfxVarLayer(filtered, "blade"), "width"), 1.1f);
    EXPECT_NE(vfx::numberOf(vfxVarLayer(filtered, "spikes"), "spin"), 90.0f);

    // amount 0 changes no value (seeds are still re-seeded)
    const vfx::VfxDocument still = ev::randomize(doc, 7, 0.0f, {"seed"});
    EXPECT_EQ(vfx::numberOf(vfxVarLayer(still, "blade"), "width"), 1.1f);
    EXPECT_EQ(vfx::numberOf(vfxVarLayer(still, "spikes"), "spin"), 90.0f);
}

TEST(VfxVariations, GridSeedsAreDistinctAndRepeatable){
    const vfx::VfxDocument doc = vfxVarDoc();
    const std::vector<uint32_t> seeds = ev::variationGrid(doc, 1);
    ASSERT_EQ(seeds.size(), 9u);
    EXPECT_EQ(seeds, ev::variationGrid(doc, 1));
    EXPECT_NE(seeds, ev::variationGrid(doc, 2));
    std::vector<uint32_t> sorted = seeds;
    std::sort(sorted.begin(), sorted.end());
    EXPECT_EQ(std::unique(sorted.begin(), sorted.end()), sorted.end());
    EXPECT_EQ(std::count(seeds.begin(), seeds.end(), 0u), 0);
}

}  // namespace VfxVariationsTest_cpp
