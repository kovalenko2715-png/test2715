// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace VfxLayerFieldsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

namespace {

    bool inRange(const FieldDesc& d, float v){
        return v >= d.minValue && v <= d.maxValue;
    }

    // what the table promises of one field: keys, kinds, ranges, options, visibility, flags
    void checkField(const std::vector<FieldDesc>& table, const FieldDesc& d, const std::string& where){
        SCOPED_TRACE(where + "." + d.key);
        const std::string key = d.key;
        ASSERT_FALSE(key.empty());
        EXPECT_TRUE(std::islower((unsigned char)key[0]));
        EXPECT_EQ(key.find_first_of(" _-."), std::string::npos);
        EXPECT_FALSE(std::string(d.label).empty());
        EXPECT_FALSE(std::string(d.group).empty());

        // the default holds the type's kind (a Gradient's default is a gradient, not a role)
        EXPECT_EQ(valueKind(d.defaultValue), valueKindOf(d.type));
        std::string error;
        EXPECT_TRUE(valueFits(d, d.defaultValue, &error)) << error;

        EXPECT_LE(d.minValue, d.maxValue);
        if (d.type == FieldType::Number || d.type == FieldType::Int || d.type == FieldType::Vector2 || d.type == FieldType::Vector3){
            EXPECT_LE(d.softMin, d.softMax);
            EXPECT_GE(d.softMin, d.minValue);
            EXPECT_LE(d.softMax, d.maxValue);
        }
        if (const float* f = std::get_if<float>(&d.defaultValue)){
            EXPECT_TRUE(inRange(d, *f)) << *f;
            if (d.type == FieldType::Int){
                EXPECT_EQ(*f, std::round(*f));
            }
        }
        if (const Vector2* v = std::get_if<Vector2>(&d.defaultValue)){
            EXPECT_TRUE(inRange(d, v->x) && inRange(d, v->y));
        }
        if (const Vector3* v = std::get_if<Vector3>(&d.defaultValue)){
            EXPECT_TRUE(inRange(d, v->x) && inRange(d, v->y) && inRange(d, v->z));
        }
        if (d.type == FieldType::Enum){
            ASSERT_FALSE(d.options.empty());
            std::set<std::string> tokens;
            for (const EnumOption& o : d.options){
                EXPECT_TRUE(tokens.insert(o.token).second) << "repeated option " << o.token;
                EXPECT_FALSE(std::string(o.label).empty());
            }
            EXPECT_TRUE(tokens.count(*std::get_if<std::string>(&d.defaultValue)));
        }else{
            EXPECT_TRUE(d.options.empty());
        }

        if (d.visibleWhen.active()){
            const FieldDesc* other = nullptr;
            for (const FieldDesc& o : table){
                if (std::string(o.key) == d.visibleWhen.field) other = &o;
            }
            ASSERT_NE(other, nullptr) << "visibleWhen names " << d.visibleWhen.field;
            EXPECT_NE(other, &d);
            ASSERT_FALSE(d.visibleWhen.anyOf.empty());
            for (const std::string& value : d.visibleWhen.anyOf){
                if (other->type == FieldType::Bool)
                    EXPECT_TRUE(value == "true" || value == "false") << value;
                else
                    EXPECT_NE(other->findOption(value), nullptr) << value << " is not an option of " << other->key;
            }
        }

        // R87: 0, or between 12 and 30 per cent, and only on motion and shape numbers
        if (d.variation != 0.0f){
            EXPECT_GE(d.variation, 0.12f);
            EXPECT_LE(d.variation, 0.30f);
            EXPECT_TRUE(d.type == FieldType::Number || d.type == FieldType::Vector2 || d.type == FieldType::Vector3);
            EXPECT_FALSE(d.has(FieldFlag_Seed));
        }
        if (d.has(FieldFlag_Exposable)){
            EXPECT_TRUE(d.type == FieldType::Number || d.type == FieldType::Int || d.type == FieldType::Vector2 ||
                        d.type == FieldType::Vector3 || d.type == FieldType::Color);
            EXPECT_FALSE(d.has(FieldFlag_Geometry)) << "an exposed value must rebuild nothing (R8)";
        }
        EXPECT_EQ(d.has(FieldFlag_AcceptsRole), d.type == FieldType::Gradient);
        if (d.has(FieldFlag_OverLength)){
            EXPECT_EQ(d.type, FieldType::Curve);
        }
        EXPECT_EQ(d.assetKind != AssetKind::None, d.type == FieldType::Asset);
    }

}

TEST(VfxLayerFields, TablesAreSane){
    for (size_t t = 0; t < (size_t)LayerType::Count; t++){
        const LayerType type = (LayerType)t;
        const std::vector<FieldDesc>& table = fieldsOf(type);
        ASSERT_FALSE(table.empty()) << layerTypeKey(type);
        std::set<std::string> keys;
        for (const FieldDesc& d : table){
            EXPECT_TRUE(keys.insert(d.key).second) << layerTypeKey(type) << " repeats " << d.key;
            checkField(table, d, layerTypeKey(type));
            EXPECT_EQ(findField(type, d.key), &d);
            const std::vector<std::string>& groups = groupsOf(type);
            EXPECT_NE(std::find(groups.begin(), groups.end(), d.group), groups.end());
        }
        // no field shadows a layer's structural members
        for (const char* structural : {"name", "type", "enabled", "order", "start", "duration", "placement", "effect", "inline", "overrides"})
            EXPECT_EQ(findField(type, structural), nullptr) << layerTypeKey(type) << " has a field named " << structural;
        EXPECT_EQ(fieldKeysOf(type).size(), table.size());
        EXPECT_GT(layerDefaultDuration(type), 0.0f);
    }
    std::set<std::string> placementKeys;
    for (const FieldDesc& d : placementFields()){
        EXPECT_TRUE(placementKeys.insert(d.key).second);
        checkField(placementFields(), d, "placement");
    }

    // R51: a ribbon's segments are bounded so its vertex count can be checked
    EXPECT_NE(findField(LayerType::Ribbon, "segments"), nullptr);
    EXPECT_NE(findField(LayerType::Ribbon, "strands"), nullptr);
    // a key keeps one type in every kind that has it (no overloaded keys, spec §4)
    for (size_t a = 0; a < (size_t)LayerType::Count; a++){
        for (const FieldDesc& d : fieldsOf((LayerType)a)){
            for (size_t b = a + 1; b < (size_t)LayerType::Count; b++){
                if (const FieldDesc* other = findField((LayerType)b, d.key)){
                    EXPECT_EQ(valueKindOf(other->type), valueKindOf(d.type)) << d.key << " changes kind between " << layerTypeKey((LayerType)a)
                                                                          << " and " << layerTypeKey((LayerType)b);
                }
            }
        }
    }
}

TEST(VfxLayerFields, SetValueChecksClampsAndKeepsOnlyChanges){
    Layer mesh;
    mesh.type = LayerType::Mesh;

    EXPECT_EQ(valueOf(mesh, "nothing"), nullptr);
    EXPECT_EQ(tokenOf(mesh, "shape"), "ring");
    EXPECT_FLOAT_EQ(numberOf(mesh, "innerRadius"), 0.78f);

    FieldSetResult r = setValue(mesh, "spikeCount", numberValue(12.6f));
    EXPECT_TRUE(r.ok);
    EXPECT_TRUE(r.clamped);
    EXPECT_FLOAT_EQ(numberOf(mesh, "spikeCount"), 13.0f);

    r = setValue(mesh, "innerRadius", numberValue(2.0f));
    EXPECT_TRUE(r.ok);
    EXPECT_TRUE(r.clamped);
    EXPECT_FLOAT_EQ(numberOf(mesh, "innerRadius"), 0.99f);

    r = setValue(mesh, "shape", tokenValue("cube"));
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("spikeBurst"), std::string::npos) << r.error;
    EXPECT_EQ(tokenOf(mesh, "shape"), "ring");

    r = setValue(mesh, "shape", numberValue(1.0f));
    EXPECT_FALSE(r.ok);
    r = setValue(mesh, "glow", numberValue(1.0f));
    EXPECT_FALSE(r.ok);

    // a gradient field takes a role name or an inline gradient
    EXPECT_TRUE(setValue(mesh, "gradient", tokenValue("main")).ok);
    EXPECT_EQ(tokenOf(mesh, "gradient"), "main");
    EXPECT_TRUE(setValue(mesh, "gradient", gradientValue(Gradient::constant(Vector3(1.0f, 0.0f, 0.0f)))).ok);
    EXPECT_TRUE(tokenOf(mesh, "gradient").empty());

    // a default value is not stored
    const size_t stored = mesh.values.size();
    EXPECT_TRUE(setValue(mesh, "spikeCount", numberValue(28.0f)).ok);
    EXPECT_EQ(mesh.values.size(), stored - 1);
    resetValue(mesh, "innerRadius");
    EXPECT_FLOAT_EQ(numberOf(mesh, "innerRadius"), 0.78f);

    // visibility follows the other field
    const FieldDesc* taper = findField(LayerType::Mesh, "taper");
    ASSERT_NE(taper, nullptr);
    EXPECT_FALSE(isVisible(mesh, *taper));
    ASSERT_TRUE(setValue(mesh, "shape", tokenValue("cylinder")).ok);
    EXPECT_TRUE(isVisible(mesh, *taper));

    // the placement's members are rows too
    Placement p;
    Value v;
    ASSERT_TRUE(placementValue(p, "ease", v));
    EXPECT_EQ(*std::get_if<std::string>(&v), "linear");
    EXPECT_FALSE(setPlacementValue(p, "ease", tokenValue("wobbly")));
    EXPECT_TRUE(setPlacementValue(p, "at", numberValue(1.5f)));
    EXPECT_TRUE(p.pinned);
    EXPECT_FLOAT_EQ(p.at, 1.0f);
    EXPECT_TRUE(setPlacementValue(p, "align", tokenValue("camera")));
    EXPECT_EQ(p.align, Align::Camera);
}

// the default curves keep VFX.LAB's shapes: monotone, through their points, never overshooting
TEST(VfxLayerFields, CurvesThroughPointsDoNotOvershoot){
    const Curve c = curveThroughPoints({{0.0f, 0.0f}, {0.3f, 1.0f}, {1.0f, 0.0f}});
    ASSERT_EQ(c.keys.size(), 3u);
    EXPECT_NEAR(c.keys[0].outTangent, 1.0f / 0.3f, 1e-4f);
    EXPECT_FLOAT_EQ(c.keys[1].inTangent, 0.0f);
    EXPECT_FLOAT_EQ(c.keys[1].outTangent, 0.0f);
    EXPECT_NEAR(c.keys[2].inTangent, -1.0f / 0.7f, 1e-4f);
    for (int i = 0; i <= 100; i++){
        const float v = c.evaluate((float)i / 100.0f);
        EXPECT_GE(v, -1e-5f);
        EXPECT_LE(v, 1.0f + 1e-5f);
    }
    EXPECT_FLOAT_EQ(c.evaluate(0.3f), 1.0f);
}

}
