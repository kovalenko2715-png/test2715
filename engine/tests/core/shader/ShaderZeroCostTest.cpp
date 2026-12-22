// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The materials and lighting features (docs/specs/S11-materials-lighting.md) cost nothing when
// unused: every built-in Lit variant compiled without their defines preprocesses to exactly the
// program it was before them. The list of hashes was generated on the commit the work started
// from (JASPER_ZERO_COST_UPDATE=1 rewrites it; only do so when a change of the built-in shader
// is meant to change existing variants, and say so in its commit). The same holds for the
// built-in depth programs without S100's Cavity normals ('Cvn'), whose list was generated on
// the commit S100 started from (869e2f760), and for the built-in UI variants without S107's
// Text Mesh bits ('Wld', 'Pcl'): every combination of the six bits before them, its list
// generated on the commit S107 step 2b started from (ac6c3a9d0a) with
//   JASPER_ZERO_COST_UPDATE=1 UNIT_SUITE=core UNIT_TEST_ARGS=--gtest_filter=ShaderZeroCost.UIVariantsUnchanged tools/build.sh unit-tests

#include "component/TextMeshComponent.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ShaderZeroCostTest_cpp {

using namespace jasperengine;

namespace {

    const char* hashListPath(){
        return JASPER_TEST_SOURCE_DIR "/fixtures/shader/zero_cost_mesh_variants.txt";
    }

    const char* depthHashListPath(){
        return JASPER_TEST_SOURCE_DIR "/fixtures/shader/zero_cost_depth_variants.txt";
    }

    const char* uiHashListPath(){
        return JASPER_TEST_SOURCE_DIR "/fixtures/shader/zero_cost_ui_variants.txt";
    }

    // the UI bits a canvas element can have: Tex, Ftx, Vc3, Vc4, Sdf, Pxs (bits 0-5)
    constexpr int UI_CANVAS_BITS = 6;

    // a UI variant bit by its name ("Wld", "Pcl"); 0 on a tree without it
    uint64_t uiBit(const char* name){
        ShaderKey key;
        return ShaderPool::parseShaderStr(std::string("ui_") + name, key) ? ShaderPool::getPropertiesFromKey(key) : uint64_t(0);
    }

    struct ShaderZeroCostCase{
        std::function<void(SubmeshShaderInputs&, MeshShaderEnvironment&)> apply;
    };

    // what a submesh can be, one thing at a time (each applied over every lighting setup below)
    const std::vector<ShaderZeroCostCase>& meshCases(){
        static const std::vector<ShaderZeroCostCase> cases = {
            {[](SubmeshShaderInputs&, MeshShaderEnvironment&){}},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.baseColorTexture = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.baseColorTexture = true; i.normalTexture = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.baseColorTexture = true; i.normalTexture = true; i.tangent = false; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.baseColorTexture = true; i.texCoord2 = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.skinning = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.morphTarget = true; i.morphNormal = true; i.morphTangent = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.instanced = true; i.instanceFade = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.vertexColor4 = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.vertexColor3 = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.textureRect = true; i.baseColorTexture = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.normal = false; i.tangent = false; i.texCoord1 = false; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.alphaMode = MaterialAlphaMode::MASK; i.baseColorTexture = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.alphaMode = MaterialAlphaMode::ALPHA_OPAQUE; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.mirror = true; i.baseColorTexture = true; }},
            {[](SubmeshShaderInputs&, MeshShaderEnvironment& e){ e.fog = true; }},
            {[](SubmeshShaderInputs&, MeshShaderEnvironment& e){ e.ssao = true; }},
            // a scene with Water Excluders and Wakes: only shaders requiring them change (the water's;
            // the built-in Lit requires neither, so its variants stay as they were)
            {[](SubmeshShaderInputs&, MeshShaderEnvironment& e){ e.waterExclusion = true; e.waterWake = true; }},
            {[](SubmeshShaderInputs&, MeshShaderEnvironment& e){ e.postColor = true; }},
            // S100's Cavity changes the depth programs alone ('Cvn'), never a colour variant
            {[](SubmeshShaderInputs&, MeshShaderEnvironment& e){ e.cavityNormals = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment& e){ e.postColor = true; e.fog = true; i.baseColorTexture = true; i.normalTexture = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment& e){ i.textureRect = true; i.baseColorTexture = true; e.lights2D = true; e.shadows2D = true; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.terrain = true; i.texCoord1 = false; i.tangent = false; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){ i.terrain = true; i.terrainBlendMaps = true; i.texCoord1 = false; i.tangent = false; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment&){
                i.terrain = true; i.terrainBlendMaps = true; i.terrainSurface = true; i.texCoord1 = false; i.tangent = false; }},
            {[](SubmeshShaderInputs& i, MeshShaderEnvironment& e){
                i.terrain = true; i.terrainBlendMaps = true; i.terrainSurface = true; i.texCoord1 = false; i.tangent = false; e.postColor = true; e.fog = true; }},
        };
        return cases;
    }

    // the scene and material lighting each case is drawn under: unlit (no lights), the three lit
    // modes at each light capacity tier, with and without shadows, IBL and SSAO
    std::vector<std::pair<SubmeshShaderInputs, MeshShaderEnvironment>> lightingSetups(){
        std::vector<std::pair<SubmeshShaderInputs, MeshShaderEnvironment>> setups;
        SubmeshShaderInputs base;
        base.texCoord1 = true;
        base.normal = true;
        base.tangent = true;
        setups.push_back({base, MeshShaderEnvironment()});
        for (MaterialLighting lighting : {MaterialLighting::PIXEL, MaterialLighting::VERTEX, MaterialLighting::MIXED}){
            for (int capacity : {8, 4, 16}){
                for (int shadows = 0; shadows < 2; shadows++){
                    for (int ibl = 0; ibl < 2; ibl++){
                        SubmeshShaderInputs inputs = base;
                        inputs.lighting = lighting;
                        MeshShaderEnvironment environment;
                        environment.lights = true;
                        environment.lightCapacity = capacity;
                        environment.shadows = shadows != 0;
                        environment.ibl = ibl != 0;
                        setups.push_back({inputs, environment});
                    }
                }
            }
        }
        // IBL alone (an environment, no lights)
        MeshShaderEnvironment iblOnly;
        iblOnly.ibl = true;
        setups.push_back({base, iblOnly});
        return setups;
    }

    // every built-in Lit (customId 0) mesh variant the cases reach, by property bits (all 64: a bit
    // past 31 leaking into a variant is one the hash list does not have)
    std::set<uint64_t> enumerateVariants(){
        std::set<uint64_t> variants;
        for (const auto& setup : lightingSetups()){
            for (const ShaderZeroCostCase& meshCase : meshCases()){
                SubmeshShaderInputs inputs = setup.first;
                MeshShaderEnvironment environment = setup.second;
                meshCase.apply(inputs, environment);
                variants.insert(RenderSystem::getSubmeshShaderVariant(environment, inputs).properties);
            }
        }
        return variants;
    }

    // every built-in depth program (customId 0) the cases reach, in a scene with the depth pre-pass
    // (every opaque mesh has one), with or without Cavity's normals
    std::set<uint64_t> enumerateDepthVariants(bool cavity){
        std::set<uint64_t> variants;
        for (const auto& setup : lightingSetups()){
            for (const ShaderZeroCostCase& meshCase : meshCases()){
                SubmeshShaderInputs inputs = setup.first;
                MeshShaderEnvironment environment = setup.second;
                meshCase.apply(inputs, environment);
                environment.depthPrepass = true;
                environment.cavityNormals = cavity;
                const SubmeshShaderVariant variant = RenderSystem::getSubmeshShaderVariant(environment, inputs);
                if (variant.depth)
                    variants.insert(variant.depthProperties);
            }
        }
        return variants;
    }

    std::map<std::string, std::string> readHashList(const char* path = hashListPath()){
        std::map<std::string, std::string> list;
        std::ifstream file(path);
        std::string line;
        while (std::getline(file, line)){
            if (line.empty() || line[0] == '#')
                continue;
            const size_t space = line.find(' ');
            if (space != std::string::npos)
                list[line.substr(0, space)] = line.substr(space + 1);
        }
        return list;
    }

}

TEST(ShaderZeroCost, DefaultVariantsUnchanged){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no embedded shader library";

    const std::set<uint64_t> variants = enumerateVariants();
    ASSERT_GT(variants.size(), 100u);

    std::map<std::string, std::string> current;
    for (uint64_t properties : variants){
        const ShaderKey key = ShaderPool::getShaderKey(ShaderType::MESH, properties, 0);
        std::string vertex, fragment, error;
        ASSERT_TRUE(ShaderVariantCompiler::preprocess(key, ShaderBackend::GLCore, nullptr, vertex, fragment, &error))
            << ShaderPool::getShaderStr(ShaderType::MESH, properties) << ": " << error;
        current[ShaderPool::getShaderStr(ShaderType::MESH, properties)] =
            ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(vertex))) + " " +
            ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(fragment)));
    }

    const char* update = std::getenv("JASPER_ZERO_COST_UPDATE");
    if (update && std::string(update) == "1"){
        std::filesystem::create_directories(std::filesystem::path(hashListPath()).parent_path());
        std::ofstream file(hashListPath(), std::ios::trunc);
        ASSERT_TRUE(file.good()) << "cannot write " << hashListPath();
        file << "# built-in Lit mesh variants: <variant> <mesh.vert hash> <mesh.frag hash> (normalized preprocessed GLSL,\n";
        file << "# FNV-1a 64). Generated by ShaderZeroCostTest with JASPER_ZERO_COST_UPDATE=1.\n";
        for (const auto& [name, hashes] : current)
            file << name << " " << hashes << "\n";
        return;
    }

    const std::map<std::string, std::string> expected = readHashList();
    ASSERT_FALSE(expected.empty()) << "no hash list at " << hashListPath();
    for (const auto& [name, hashes] : current){
        auto found = expected.find(name);
        ASSERT_NE(found, expected.end()) << name << " is not in the hash list: the matrix reaches a variant it did not";
        EXPECT_EQ(found->second, hashes) << name << " preprocesses to another program than before";
    }
    EXPECT_EQ(expected.size(), current.size()) << "the hash list has variants the matrix no longer reaches";
}

TEST(ShaderZeroCost, DepthVariantsUnchangedWithoutCavity){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no embedded shader library";

    const std::set<uint64_t> variants = enumerateDepthVariants(false);
    ASSERT_GT(variants.size(), 5u);

    std::map<std::string, std::string> current;
    for (uint64_t properties : variants){
        const ShaderKey key = ShaderPool::getShaderKey(ShaderType::DEPTH, properties, 0);
        std::string vertex, fragment, error;
        ASSERT_TRUE(ShaderVariantCompiler::preprocess(key, ShaderBackend::GLCore, nullptr, vertex, fragment, &error))
            << ShaderPool::getShaderStr(ShaderType::DEPTH, properties) << ": " << error;
        current[ShaderPool::getShaderStr(ShaderType::DEPTH, properties)] =
            ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(vertex))) + " " +
            ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(fragment)));
    }

    const char* update = std::getenv("JASPER_ZERO_COST_UPDATE");
    if (update && std::string(update) == "1"){
        std::filesystem::create_directories(std::filesystem::path(depthHashListPath()).parent_path());
        std::ofstream file(depthHashListPath(), std::ios::trunc);
        ASSERT_TRUE(file.good()) << "cannot write " << depthHashListPath();
        file << "# built-in depth variants: <variant> <depth.vert hash> <depth.frag hash> (normalized preprocessed GLSL,\n";
        file << "# FNV-1a 64). Generated by ShaderZeroCostTest with JASPER_ZERO_COST_UPDATE=1.\n";
        for (const auto& [name, hashes] : current)
            file << name << " " << hashes << "\n";
        return;
    }

    const std::map<std::string, std::string> expected = readHashList(depthHashListPath());
    ASSERT_FALSE(expected.empty()) << "no hash list at " << depthHashListPath();
    for (const auto& [name, hashes] : current){
        auto found = expected.find(name);
        ASSERT_NE(found, expected.end()) << name << " is not in the hash list: the matrix reaches a variant it did not";
        EXPECT_EQ(found->second, hashes) << name << " preprocesses to another program than before";
    }
    EXPECT_EQ(expected.size(), current.size()) << "the hash list has variants the matrix no longer reaches";
}

// S107 R14, AC10: the built-in UI variants every canvas element draws with (any combination of
// the bits before the Text Mesh's) preprocess to the programs they were before the Text Mesh's
// fog and post colour, with GL's and GLES3's defines
TEST(ShaderZeroCost, UIVariantsUnchanged){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no embedded shader library";

    std::map<std::string, std::string> current;
    for (uint64_t properties = 0; properties < (uint64_t(1) << UI_CANVAS_BITS); properties++){
        const ShaderKey key = ShaderPool::getShaderKey(ShaderType::UI, properties, 0);
        for (ShaderBackend backend : {ShaderBackend::GLCore, ShaderBackend::GLES3}){
            std::string vertex, fragment, error;
            ASSERT_TRUE(ShaderVariantCompiler::preprocess(key, backend, nullptr, vertex, fragment, &error))
                << ShaderPool::getShaderStr(ShaderType::UI, properties) << ": " << error;
            current[ShaderPool::getShaderStr(ShaderType::UI, properties) + "@" + ShaderPool::getShaderLangStr(backend)] =
                ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(vertex))) + " " +
                ShaderVariantCompiler::toHex(ShaderVariantCompiler::hash(ShaderVariantCompiler::normalizePreprocessed(fragment)));
        }
    }

    const char* update = std::getenv("JASPER_ZERO_COST_UPDATE");
    if (update && std::string(update) == "1"){
        std::filesystem::create_directories(std::filesystem::path(uiHashListPath()).parent_path());
        std::ofstream file(uiHashListPath(), std::ios::trunc);
        ASSERT_TRUE(file.good()) << "cannot write " << uiHashListPath();
        file << "# built-in UI variants: <variant>@<language> <ui.vert hash> <ui.frag hash> (normalized preprocessed GLSL,\n";
        file << "# FNV-1a 64). Generated by ShaderZeroCostTest with JASPER_ZERO_COST_UPDATE=1.\n";
        for (const auto& [name, hashes] : current)
            file << name << " " << hashes << "\n";
        return;
    }

    const std::map<std::string, std::string> expected = readHashList(uiHashListPath());
    ASSERT_FALSE(expected.empty()) << "no hash list at " << uiHashListPath();
    for (const auto& [name, hashes] : current){
        auto found = expected.find(name);
        ASSERT_NE(found, expected.end()) << name << " is not in the hash list";
        EXPECT_EQ(found->second, hashes) << name << " preprocesses to another program than before";
    }
    EXPECT_EQ(expected.size(), current.size()) << "the hash list has variants the matrix no longer reaches";
}

// S107 R14, AC10: 'Wld' and 'Pcl' come only with a Text Mesh: never for another UI element in any
// fog and post colour state; for a Text Mesh, 'Wld' exactly when it receives a fog the scene has
// and 'Pcl' exactly while the post-processing colour is in the shaders
TEST(ShaderZeroCost, TextMeshBitsOnlyWithTextMesh){
    const uint64_t fogBit = ShaderPool::getUIWorldFogProperty();
    const uint64_t postBit = ShaderPool::getPostColorProperty(ShaderType::UI);
    EXPECT_EQ(ShaderPool::getShaderStr(ShaderType::UI, fogBit | postBit), "ui_WldPcl");
    EXPECT_EQ(fogBit | postBit, (uint64_t(1) << UI_CANVAS_BITS) | (uint64_t(1) << (UI_CANVAS_BITS + 1))) << "after the canvas bits";
    TextMeshComponent receives;
    TextMeshComponent unfogged;
    unfogged.receiveFog = false;
    for (const bool fog : {false, true}){
        for (const bool postColor : {false, true}){
            EXPECT_EQ(RenderSystem::getTextMeshShaderProperties(nullptr, fog, postColor), 0u) << "fog " << fog << ", post colour " << postColor;
            EXPECT_EQ(RenderSystem::getTextMeshShaderProperties(&receives, fog, postColor), (fog ? fogBit : 0) | (postColor ? postBit : 0));
            EXPECT_EQ(RenderSystem::getTextMeshShaderProperties(&unfogged, fog, postColor), postColor ? postBit : 0);
        }
    }
}

// S107 R14, R15: a Text Mesh's variants (its distance field with and without a Text Effect's colours,
// a bitmap font's texture, before its atlas exists) fogged and graded build for every backend's
// language, from the built-in shader and from library:ui_fx; on GLES3 they fit the guaranteed
// units and compute the distance field at highp (no value of the fragment stage is mediump). (The
// bits are named, so the test builds on a tree without them and fails there.)
TEST(ShaderZeroCost, TextMeshVariantsCompileForEveryBackend){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const uint64_t fogBit = uiBit("Wld");
    const uint64_t postBit = uiBit("Pcl");
    ASSERT_NE(fogBit, 0u) << "no UI 'Wld' bit";
    ASSERT_NE(postBit, 0u) << "no UI 'Pcl' bit";
    const uint64_t world = fogBit | postBit;
    const std::vector<uint64_t> variants = {
        ShaderPool::getUIProperties(false, true, false, false, true) | world,
        ShaderPool::getUIProperties(false, true, false, true, true) | world,
        ShaderPool::getUIProperties(false, true, false, false, true) | fogBit,
        ShaderPool::getUIProperties(false, true, false, false, true) | postBit,
        ShaderPool::getUIProperties(true, false, false, false) | world,
        ShaderPool::getUIProperties(false, false, false, true) | world,
    };
    const std::string library = RenderSystem::getComponentShaderReference("library:ui_fx", {}, MaterialBlendMode::AUTO);
    int languages = 0;
    for (ShaderBackend backend : {ShaderBackend::GLCore, ShaderBackend::GLES3, ShaderBackend::D3D11, ShaderBackend::MetalMacOS,
                                  ShaderBackend::MetalIOS, ShaderBackend::Vulkan}){
        // (a platform's compiler builds only some languages: a language the build has none for is
        // said and left out, as main's plain variant does not build either)
        ShaderData plain;
        std::string error, log;
        if (!ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::UI, 0, 0), backend, nullptr, plain, &error, &log)){
            std::printf("[text-mesh] %s: no compiler in this build (%s)\n", ShaderPool::getShaderLangStr(backend).c_str(), error.c_str());
            continue;
        }
        languages++;
        for (const std::string& reference : {std::string(), library}){
            uint16_t customId = 0;
            CustomShaderSources sources;
            if (!reference.empty()){
                customId = ShaderPool::registerCustomShader(reference);
                sources = ShaderVariantCompiler::resolveCustomShaderSources(reference, ShaderVariantCompiler::FileReader(), ShaderType::UI);
                ASSERT_TRUE(sources.valid) << sources.error;
            }
            for (uint64_t properties : variants){
                const std::string name = ShaderPool::getShaderStr(ShaderType::UI, properties) + (reference.empty() ? "" : " (" + reference + ")") +
                                         " on " + ShaderPool::getShaderLangStr(backend);
                ShaderData data;
                ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::UI, properties, customId), backend,
                                                           reference.empty() ? nullptr : &sources, data, &error, &log))
                    << name << ": " << error << log;
                if (properties & fogBit){
                    EXPECT_NE(data.getUniformBlockIndexByName("u_fs_fog"), -1) << name << ": the fog has no block";
                    EXPECT_NE(data.getUniformBlockIndexByName("u_fs_heightFog"), -1) << name << ": no height fog";
                }
                if (properties & postBit){
                    EXPECT_NE(data.getUniformBlockIndexByName("u_fs_postColor"), -1) << name << ": the post colour has no block";
                }
                EXPECT_EQ(data.getUniformBlockIndexByName("u_fs_frame"), -1) << name << ": the frame block is not needed";
                if (backend != ShaderBackend::GLES3)
                    continue;
                EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(data), "") << name;
                for (const ShaderStage& stage : data.stages){
                    if (stage.type != ShaderStageType::FRAGMENT)
                        continue;
                    // SPIRV-Cross's default for the stage is mediump, every value it does not relax is
                    // written highp: a mediump outside the precision statements would be a relaxed value
                    std::istringstream lines(stage.source);
                    std::string line;
                    while (std::getline(lines, line)){
                        if (line.find("mediump") != std::string::npos && line.find("precision ") == std::string::npos){
                            ADD_FAILURE() << name << ": a mediump value: " << line;
                        }
                    }
                }
            }
        }
    }
    EXPECT_GE(languages, 3) << "at least GL, GLES3 and Vulkan";
}

TEST(ShaderZeroCost, CavityNormalsOnlyWithCavity){
    const uint64_t normals = ShaderPool::getDepthNormalsProperty();
    for (uint64_t properties : enumerateDepthVariants(false))
        EXPECT_EQ(properties & normals, 0u) << ShaderPool::getShaderStr(ShaderType::DEPTH, properties) << " has 'Cvn' with Cavity off";
    for (uint64_t properties : enumerateDepthVariants(true))
        EXPECT_NE(properties & normals, 0u) << ShaderPool::getShaderStr(ShaderType::DEPTH, properties) << " has no 'Cvn' with Cavity on";
}

}  // namespace ShaderZeroCostTest_cpp
