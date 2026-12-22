// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105's light patterns (docs/specs/S105-baked-dynamic-lighting.md R41-R44, AC15): the CPU reference
// of every pattern stays in [0,1] and moves over space and time, and only the pixel lights of a
// patterned variant read a pattern: never the vertex lights, the SH fold, the fog or the bounce light.

#include "component/LightComponent.h"
#include "lighting/LightPatterns.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace LightPatternsTest_cpp {

using namespace jasperengine;

namespace {

    // a fixed pseudo-random point in a 20 m cube around the origin
    Vector3 patternPoint(int i){
        const float x = std::sin((float)i * 12.9898f) * 10.0f;
        const float y = std::sin((float)i * 78.233f) * 10.0f;
        const float z = std::sin((float)i * 37.719f) * 10.0f;
        return Vector3(x, y, z);
    }

}

// R42: each pattern's factor is in [0,1] at every point and time, and is not constant
TEST(LightPatternsTest, EachPatternIsAFactorInZeroToOne){
    LightComponent light;
    light.type = LightType::POINT;
    light.range = 8.0f;
    light.patternFrequency = 3.0f;
    light.patternSpeed = 1.5f;
    light.rotorCenter = 0.1f;
    // (Discoball's beams with a cone narrower than half their 45 degree spacing)
    light.innerConeCos = 0.98f;
    light.outerConeCos = 0.96f;
    LightPatterns::Frame frame;
    frame.position = Vector3(0.0f, 3.0f, 0.0f);
    frame.forward = Vector3(0.0f, -1.0f, 0.0f);
    frame.up = Vector3(0.0f, 0.0f, 1.0f);
    frame.range = light.range;
    for (int pattern = 1; pattern < LIGHT_PATTERN_COUNT; pattern++){
        light.pattern = (LightPattern)pattern;
        float low = 1.0f;
        float high = 0.0f;
        for (int t = 0; t < 10; t++){
            const Vector4 params = LightPatterns::shaderParams(light, 0.37 * t);
            for (int i = 0; i < 1000; i++){
                const float value = LightPatterns::evaluate(light.pattern, params, frame, patternPoint(i + 1000 * t));
                ASSERT_TRUE(std::isfinite(value)) << pattern;
                ASSERT_GE(value, 0.0f) << pattern;
                ASSERT_LE(value, 1.0f) << pattern;
                low = std::min(low, value);
                high = std::max(high, value);
            }
        }
        EXPECT_GT(high - low, 0.05f) << "pattern " << pattern << " draws a constant";
    }
    EXPECT_EQ(LightPatterns::evaluate(LightPattern::NONE, Vector4(), frame, Vector3(1.0f, 0.0f, 0.0f)), 1.0f);
}

// R43: the CPU supplies patternPhase + time x patternSpeed; Fire Shimmer's blocks hold for 1/30 s
TEST(LightPatternsTest, PhaseFollowsTimeAndSpeed){
    LightComponent light;
    light.pattern = LightPattern::SHOCK;
    light.patternPhase = 0.25f;
    light.patternSpeed = 2.0f;
    EXPECT_FLOAT_EQ(LightPatterns::shaderParams(light, 1.5).x, 0.25f + 3.0f);
    light.patternSpeed = -1.0f;
    EXPECT_FLOAT_EQ(LightPatterns::shaderParams(light, 1.0).x, -0.75f);
    light.pattern = LightPattern::FIRE_SHIMMER;
    light.patternSpeed = 1.0f;
    light.patternPhase = 0.0f;
    LightPatterns::Frame frame;
    const Vector3 point(0.3f, 0.2f, 0.1f);
    EXPECT_EQ(LightPatterns::evaluate(light.pattern, LightPatterns::shaderParams(light, 0.101), frame, point),
              LightPatterns::evaluate(light.pattern, LightPatterns::shaderParams(light, 0.130), frame, point));
}

// R44: the vertex stage (vertex lights), the bounce light and the fog never read a pattern; the
// pixel lights do. (Lights folded into SH are summed on the CPU from their colour alone:
// RenderSystem::selectMeshLights)
TEST(LightPatternsCore, IgnoredByVertexLightsShFogAndBounce){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    SubmeshShaderInputs inputs;
    inputs.normal = true;
    inputs.texCoord1 = true;
    inputs.texCoord2 = true;
    inputs.lighting = MaterialLighting::MIXED;
    inputs.bakedLighting = (uint8_t)ShaderPool::BakedLighting::MASKS_AND_BOUNCE;
    MeshShaderEnvironment environment;
    environment.lights = true;
    environment.lightPatterns = true;
    const uint64_t properties = RenderSystem::getSubmeshShaderVariant(environment, inputs).properties;
    ASSERT_NE(properties & ShaderPool::getLightPatternsProperty(), 0u);
    ASSERT_NE(properties & shaderPropertyBit(28), 0u) << "the control: a variant with vertex lights";
    std::string vertex, fragment, error;
    ASSERT_TRUE(ShaderVariantCompiler::preprocess(ShaderPool::getShaderKey(ShaderType::MESH, properties, 0), ShaderBackend::GLCore,
                                                  nullptr, vertex, fragment, &error)) << error;
    EXPECT_EQ(vertex.find("lightPattern"), std::string::npos);
    EXPECT_NE(fragment.find("lightPattern("), std::string::npos);
    // the bounce light's body reads no pattern
    const size_t bounce = fragment.find("vec3 bakedBounceLight()");
    ASSERT_NE(bounce, std::string::npos);
    const size_t bounceEnd = fragment.find("\n}", bounce);
    EXPECT_EQ(fragment.substr(bounce, bounceEnd - bounce).find("lightPattern"), std::string::npos);
    // the volumetric fog's program
    std::string fogVertex, fogFragment;
    ASSERT_TRUE(ShaderVariantCompiler::preprocess(ShaderPool::getShaderKey(ShaderType::VOLUMETRIC_FOG, 3), ShaderBackend::GLCore,
                                                  nullptr, fogVertex, fogFragment, &error)) << error;
    EXPECT_EQ(fogFragment.find("lightPattern"), std::string::npos);
}

}  // namespace LightPatternsTest_cpp
