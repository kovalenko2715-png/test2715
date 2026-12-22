// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The value a custom-block member is written with (docs/superpowers/specs/
// 2026-11-04-code-editor-git-design.md 6.6): its global binding, the own value, a mesh's under its
// material's, the scene's default-shader value, the manifest default, zero; and the bytes
// CustomUniformBlock::writeValues packs from that chain.

#include "shader/ShaderGlobals.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderUniforms.h"
#include "System.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <cstring>

namespace ShaderUniformsChainTest_cpp {

using namespace jasperengine;

namespace {

    Vector4 written(const CustomUniformBlock& block, size_t member) {
        float values[4];
        std::memcpy(values, block.data.data() + block.members[member].offset, sizeof(values));
        return Vector4(values[0], values[1], values[2], values[3]);
    }

}

TEST(ShaderUniformsChain, Precedence) {
    ShaderUniformValues own = {{"own", Vector4(1, 0, 0, 0)}, {"bound", Vector4(5, 0, 0, 0)}};
    ShaderUniformValues fallback = {{"own", Vector4(-1, 0, 0, 0)}, {"fallback", Vector4(2, 0, 0, 0)}};
    ShaderUniformValues sceneDefault = {{"fallback", Vector4(-2, 0, 0, 0)}, {"scene", Vector4(3, 0, 0, 0)}};
    ShaderManifest manifest;
    manifest.present = true;
    ShaderManifestProperty property;
    property.member = "scene";
    property.defaultValue = Vector4(-3, 0, 0, 0);
    manifest.properties.push_back(property);
    property.member = "manifest";
    property.defaultValue = Vector4(4, 0, 0, 0);
    manifest.properties.push_back(property);
    ShaderGlobals::setVector(ShaderGlobals::propertyToID("chainTestGlobal"), Vector4(9, 9, 9, 9));
    const ShaderGlobalBindings bindings = {{"bound", "chainTestGlobal"}};

    UniformChain chain;
    chain.values = &own;
    chain.fallback = &fallback;
    chain.sceneDefault = &sceneDefault;
    chain.manifest = &manifest;
    chain.bindings = &bindings;

    struct Expect { const char* name; float x; UniformSource source; };
    const Expect expected[] = {
        {"bound", 9, UniformSource::Global},
        {"own", 1, UniformSource::Own},
        {"fallback", 2, UniformSource::Fallback},
        {"scene", 3, UniformSource::SceneDefault},
        {"manifest", 4, UniformSource::ShaderDefault},
        {"nothing", 0, UniformSource::Zero},
    };
    for (const Expect& e : expected) {
        UniformSource source = UniformSource::Zero;
        EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, e.name, &source).x, e.x) << e.name;
        EXPECT_EQ(source, e.source) << e.name;
    }
    EXPECT_STREQ(uniformSourceName(UniformSource::SceneDefault), "scene_default");
    EXPECT_STREQ(uniformSourceName(UniformSource::ShaderDefault), "shader_default");

    // no scene layer: the manifest default shows through
    chain.sceneDefault = nullptr;
    UniformSource source;
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "scene", &source).x, -3.0f);
    EXPECT_EQ(source, UniformSource::ShaderDefault);
    ShaderGlobals::resetToDefaults();
}

TEST(ShaderUniformsChain, WriteValuesPacksTheChain) {
    CustomUniformBlock block;
    block.members = {{"tint", ShaderUniformType::FLOAT4, 1, 0}, {"time", ShaderUniformType::FLOAT, 1, 16}, {"count", ShaderUniformType::INT, 1, 20}};
    block.timeMember = 1;
    block.data.assign(32, 0);

    const ShaderUniformValues own = {{"count", Vector4(7, 0, 0, 0)}};
    const ShaderUniformValues sceneDefault = {{"tint", Vector4(0.25f, 0.5f, 0.75f, 1)}, {"time", Vector4(99, 0, 0, 0)}};
    UniformChain chain;
    chain.values = &own;
    chain.sceneDefault = &sceneDefault;
    block.writeValues(chain);
    EXPECT_EQ(written(block, 0), Vector4(0.25f, 0.5f, 0.75f, 1));
    // the engine-written member is left alone
    float time = -1.0f;
    std::memcpy(&time, block.data.data() + 16, sizeof(time));
    EXPECT_FLOAT_EQ(time, 0.0f);
    int count = 0;
    std::memcpy(&count, block.data.data() + 20, sizeof(count));
    EXPECT_EQ(count, 7);

    // the old overload has no scene layer: the member reads zero
    block.writeValues(own, nullptr, nullptr);
    EXPECT_EQ(written(block, 0), Vector4(0, 0, 0, 0));
}

// S94 F7 (AC7): Property Overrides win over everything below them, a submesh's over its
// renderer's, a global binding included; an absent override leaves the chain as it was
TEST(ShaderUniformsChain, PropertyOverridesWin) {
    ShaderUniformValues submeshOverride = {{"tint", Vector4(1, 0, 0, 0)}};
    ShaderUniformValues rendererOverride = {{"tint", Vector4(2, 0, 0, 0)}, {"speed", Vector4(3, 0, 0, 0)}, {"bound", Vector4(4, 0, 0, 0)}};
    ShaderUniformValues own = {{"tint", Vector4(-1, 0, 0, 0)}, {"speed", Vector4(-1, 0, 0, 0)}, {"other", Vector4(5, 0, 0, 0)}};
    ShaderGlobals::setVector(ShaderGlobals::propertyToID("chainOverrideGlobal"), Vector4(9, 9, 9, 9));
    const ShaderGlobalBindings bindings = {{"bound", "chainOverrideGlobal"}};
    UniformChain chain;
    chain.submeshOverride = &submeshOverride;
    chain.rendererOverride = &rendererOverride;
    chain.values = &own;
    chain.bindings = &bindings;
    UniformSource source = UniformSource::Zero;
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "tint", &source).x, 1.0f);
    EXPECT_EQ(source, UniformSource::Override);
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "speed", &source).x, 3.0f);
    EXPECT_EQ(source, UniformSource::Override);
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "bound", &source).x, 4.0f);
    EXPECT_EQ(source, UniformSource::Override);
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "other", &source).x, 5.0f);
    EXPECT_EQ(source, UniformSource::Own);
    EXPECT_STREQ(uniformSourceName(UniformSource::Override), "override");
    chain.submeshOverride = nullptr;
    chain.rendererOverride = nullptr;
    EXPECT_FLOAT_EQ(ShaderUniforms::resolve(chain, "tint", &source).x, -1.0f);
    EXPECT_EQ(source, UniformSource::Own);
    ShaderGlobals::resetToDefaults();
}

// S94 F8 (AC8): a Mesh value its material's parameter of the same name hides warns once per
// GameObject and name, naming Property Overrides and the value drawn instead (#1049); a name the
// material does not set is silent
TEST(ShaderUniforms, ShadowedMeshUniformWarnsOnce) {
    test::LogCapture log;
    const ShaderUniformValues material = {{"zoneColor", Vector4(1, 0, 0, 1)}};
    static int sceneTag = 0;
    EXPECT_TRUE(ShaderUniforms::warnShadowedByMaterial(&sceneTag, 7, "Zone", "zoneColor", material));
    EXPECT_TRUE(ShaderUniforms::warnShadowedByMaterial(&sceneTag, 7, "Zone", "zoneColor", material));
    EXPECT_FALSE(ShaderUniforms::warnShadowedByMaterial(&sceneTag, 7, "Zone", "speed", material));
    EXPECT_EQ(log.count(D_LOG_WARN, "Property Override"), 1u);
    // #1049: the line says plainly that the object's value is not drawn, which value is, and the
    // per-object route a Sprite (a Mesh) has
    const std::vector<test::TestSystem::LogEntry> lines = log.entries(D_LOG_WARN, "'zoneColor'");
    ASSERT_EQ(lines.size(), 1u);
    const std::string& line = lines[0].message;
    EXPECT_NE(line.find("is not drawn"), std::string::npos) << line;
    EXPECT_NE(line.find("(1, 0, 0, 1)"), std::string::npos) << line;
    EXPECT_NE(line.find("MaterialPropertyBlock"), std::string::npos) << line;
    EXPECT_NE(line.find("setPropertyBlock on the Mesh or Sprite"), std::string::npos) << line;
    EXPECT_NE(line.find("override: true"), std::string::npos) << line;
    // what the draw takes: the material's value, the object's one falls under it
    const ShaderUniformValues object = {{"zoneColor", Vector4(0, 1, 0, 1)}};
    UniformChain chain;
    chain.values = &material;
    chain.fallback = &object;
    UniformSource source = UniformSource::Zero;
    const Vector4 drawn = ShaderUniforms::resolve(chain, "zoneColor", &source);
    EXPECT_EQ(source, UniformSource::Own);
    EXPECT_FLOAT_EQ(drawn.x, 1.0f);
    EXPECT_FLOAT_EQ(drawn.y, 0.0f);
    // another GameObject: its own warning
    EXPECT_TRUE(ShaderUniforms::warnShadowedByMaterial(&sceneTag, 8, "Zone 2", "zoneColor", material));
    EXPECT_EQ(log.count(D_LOG_WARN, "Property Override"), 2u);
}

}  // namespace ShaderUniformsChainTest_cpp
