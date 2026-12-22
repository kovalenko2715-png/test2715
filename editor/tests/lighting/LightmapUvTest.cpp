// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lightmap UV sets (docs/specs/S105-baked-dynamic-lighting.md R15-R17, AC5): the built-in
// primitives' analytic set when Contribute Baked Lighting is on (valid, 2 texels between charts
// at 64², rebuilt when the flag changes) and today's layout when it is off; Generate Lightmap UVs
// in the model cook (valid, padded, every other stream consistent, deterministic, refused for a
// material that samples the second set), identical in every family, 16 bits at every compression
// level, and untouched by the loader's KHR_texture_transform bake. LightmapUvCheck is the judge.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/ModelFixtures.h"
#include "support/TextureCorpus.h"

#include "Scene.h"
#include "component/MeshComponent.h"
#include "lighting/LightmapUvCheck.h"
#include "model/GltfDocument.h"
#include "model/LightmapUnwrap.h"
#include "model/ModelCookCache.h"
#include "model/ModelCooker.h"
#include "object/Primitive.h"
#include "subsystem/GltfNormalize.h"
#include "subsystem/MeshSystem.h"
#include "tiny_gltf.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>

namespace LightmapUvTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;
namespace fs = std::filesystem;
using LJson = GltfDocument::Json;

namespace {

    // 2 texels at a 64-texel square, less the 16-bit grid's step
    constexpr float kTwoTexels = 2.0f / 64.0f - 1.0f / 65535.0f;

    struct Shape {
        const char* name;
        std::function<void(MeshSystem&, MeshComponent&)> make;
    };

    const std::vector<Shape>& shapes(){
        static const std::vector<Shape> all = {
            {"plane", [](MeshSystem& s, MeshComponent& m){ s.createPlane(m, 10.0f, 4.0f, 2); }},
            {"grid", [](MeshSystem& s, MeshComponent& m){ s.createGrid(m, 6.0f, 6.0f, 16, 1); }},
            {"wall", [](MeshSystem& s, MeshComponent& m){ s.createWall(m, 3.0f, 2.0f, 1); }},
            {"box", [](MeshSystem& s, MeshComponent& m){ s.createBox(m, 1.0f, 2.0f, 3.0f, 1); }},
            {"sphere", [](MeshSystem& s, MeshComponent& m){ s.createSphere(m, 1.0f, 36, 18); }},
            {"cylinder", [](MeshSystem& s, MeshComponent& m){ s.createCylinder(m, 1.0f, 0.5f, 2.0f, 24, 4); }},
            {"cone", [](MeshSystem& s, MeshComponent& m){ s.createCylinder(m, 0.5f, 0.0f, 1.0f, 36, 18); }},
            {"capsule", [](MeshSystem& s, MeshComponent& m){ s.createCapsule(m, 1.0f, 1.0f, 2.0f, 36, 18); }},
            {"torus", [](MeshSystem& s, MeshComponent& m){ s.createTorus(m, 1.0f, 0.5f, 36, 16); }},
        };
        return all;
    }

    std::vector<float> floatsOf(MeshComponent& mesh, AttributeType type, unsigned int elements){
        std::vector<float> out;
        Attribute* attribute = mesh.buffer.getAttribute(type);
        if (!attribute)
            return out;
        for (unsigned int v = 0; v < mesh.buffer.getCount(); v++)
            for (unsigned int e = 0; e < elements; e++)
                out.push_back(mesh.buffer.getFloat(attribute, v, (int)e));
        return out;
    }

    std::vector<uint16_t> indicesOf(const MeshComponent& mesh){
        std::vector<uint16_t> out(mesh.indices.getSize() / sizeof(uint16_t));
        if (!out.empty())
            std::memcpy(out.data(), mesh.indices.getData(), out.size() * sizeof(uint16_t));
        return out;
    }

    uint64_t fnv(uint64_t hash, const void* data, size_t size){
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; i++){
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
        return hash;
    }

    // ---- the model cook

    fs::path writeFile(const ScratchDir& scratch, const std::vector<uint8_t>& bytes, const std::string& name){
        const fs::path file = scratch.path / name;
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
        return file;
    }

    ResolvedModelSettings lightmapSettings(MeshCompression compression = MeshCompression::Lossless){
        ResolvedModelSettings settings;
        settings.meshCompression = compression;
        settings.generateLightmapUVs = true;
        return settings;
    }

    bool cook(const fs::path& source, const ResolvedModelSettings& settings, std::vector<uint8_t>& glb, ModelCookRecord& record,
              std::string& error, ModelFamily family = ModelFamily::Desktop){
        ModelCookRequest request;
        request.source = source;
        request.assetPath = source.filename().generic_string();
        request.settings = settings;
        request.family = family;
        return ModelCooker::cookToMemory(request, glb, record, error);
    }

    ::testing::AssertionResult cookDoc(const fs::path& source, const ResolvedModelSettings& settings, GltfDocument& doc,
                                       ModelCookRecord* recordOut = nullptr, ModelFamily family = ModelFamily::Desktop,
                                       std::vector<uint8_t>* bytesOut = nullptr){
        std::vector<uint8_t> glb;
        ModelCookRecord record;
        std::string error;
        if (!cook(source, settings, glb, record, error, family))
            return ::testing::AssertionFailure() << "cook: " << error;
        if (!doc.loadMemory(glb, source.parent_path(), "cooked.glb", error))
            return ::testing::AssertionFailure() << "the cooked file does not read back: " << error;
        if (recordOut) *recordOut = record;
        if (bytesOut) *bytesOut = glb;
        return ::testing::AssertionSuccess();
    }

    size_t attributeOf(const GltfDocument& doc, size_t mesh, size_t primitive, const char* semantic){
        const LJson& attributes = doc.json()["meshes"][mesh]["primitives"][primitive]["attributes"];
        return attributes.contains(semantic) ? attributes[semantic].get<size_t>() : SIZE_MAX;
    }

    // one mesh's second UV set and triangles over all its primitives, as the bake reads them
    ::testing::AssertionResult meshLightmap(const GltfDocument& doc, size_t mesh, std::vector<float>& uvs, std::vector<uint32_t>& indices){
        uvs.clear();
        indices.clear();
        const LJson& primitives = doc.json()["meshes"][mesh]["primitives"];
        for (size_t p = 0; p < primitives.size(); p++){
            const size_t accessor = attributeOf(doc, mesh, p, "TEXCOORD_1");
            if (accessor == SIZE_MAX)
                return ::testing::AssertionFailure() << "mesh " << mesh << " primitive " << p << " has no TEXCOORD_1";
            std::vector<float> values;
            int components = 0;
            std::vector<uint32_t> list;
            std::string error;
            if (!doc.readAccessorFloats(accessor, values, components, error) || components != 2 ||
                    !doc.readIndices(primitives[p]["indices"].get<size_t>(), list, error))
                return ::testing::AssertionFailure() << error;
            const uint32_t base = (uint32_t)(uvs.size() / 2);
            uvs.insert(uvs.end(), values.begin(), values.end());
            for (uint32_t index : list) indices.push_back(base + index);
        }
        return ::testing::AssertionSuccess();
    }

    // a mesh's triangles as their corners' 16-bit lightmap UVs, each turned to start at its
    // smallest corner (its winding kept), sorted: two vertex orders of one set compare equal
    std::vector<std::array<uint16_t, 6>> lightmapTriangles(const GltfDocument& doc, size_t mesh){
        std::vector<std::array<uint16_t, 6>> out;
        const LJson& primitives = doc.json()["meshes"][mesh]["primitives"];
        for (size_t p = 0; p < primitives.size(); p++){
            std::vector<uint8_t> data;
            GltfAccessorLayout layout;
            std::vector<uint32_t> list;
            std::string error;
            EXPECT_TRUE(doc.readAccessorRaw(attributeOf(doc, mesh, p, "TEXCOORD_1"), data, layout, error)) << error;
            EXPECT_TRUE(doc.readIndices(primitives[p]["indices"].get<size_t>(), list, error)) << error;
            EXPECT_EQ(layout.componentType, gltf::UNSIGNED_SHORT);
            EXPECT_TRUE(layout.normalized);
            if (layout.componentType != gltf::UNSIGNED_SHORT)
                return {};
            for (size_t t = 0; t + 2 < list.size(); t += 3){
                std::array<std::array<uint16_t, 2>, 3> corners;
                for (int k = 0; k < 3; k++)
                    std::memcpy(corners[(size_t)k].data(), data.data() + (size_t)list[t + (size_t)k] * 4, 4);
                const size_t first = (size_t)(std::min_element(corners.begin(), corners.end()) - corners.begin());
                std::array<uint16_t, 6> turned;
                for (size_t k = 0; k < 3; k++){
                    turned[k * 2] = corners[(first + k) % 3][0];
                    turned[k * 2 + 1] = corners[(first + k) % 3][1];
                }
                out.push_back(turned);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // the image of the loader's texture transform fixture, as a bufferView image of `build`
    size_t addFixtureImage(GltfBuild& build){
        GltfDocument fixture;
        std::string error;
        EXPECT_TRUE(fixture.load(fs::path(JASPER_TEST_REPO_DIR) / "engine/tests/core/fixtures/gltf/s41/texture_transform.glb", error)) << error;
        std::vector<uint8_t> bytes;
        EXPECT_TRUE(fixture.imageBytes(0, bytes, error)) << error;
        const size_t view = build.addView(bytes.data(), bytes.size());
        build.json["images"].push_back({{"bufferView", view}, {"mimeType", "image/png"}});
        build.json["textures"].push_back({{"source", build.json["images"].size() - 1}});
        return build.json["textures"].size() - 1;
    }

    // a grid with a first UV set, drawn with `material`
    fs::path writeMaterialModel(const ScratchDir& scratch, const LJson& material, const std::string& name){
        GltfBuild build;
        const size_t texture = addFixtureImage(build);
        LJson withTexture = material;
        std::function<void(LJson&)> point = [&](LJson& node){
            if (!node.is_object()) return;
            if (node.contains("index")) node["index"] = texture;
            for (auto it = node.begin(); it != node.end(); ++it) point(*it);
        };
        point(withTexture);
        build.json["materials"] = LJson::array({withTexture});
        GridOptions grid;
        grid.quads = 6;
        LJson primitive = addGridPrimitive(build, grid);
        primitive["material"] = 0;
        build.json["meshes"].push_back({{"name", "Floor"}, {"primitives", LJson::array({primitive})}});
        build.json["nodes"] = LJson::array({{{"mesh", 0}}});
        return writeFile(scratch, build.glb(), name);
    }

    // a tinygltf accessor as floats (FLOAT, or a normalized unsigned short)
    std::vector<float> tinyFloats(const tinygltf::Model& model, int index){
        std::vector<float> out;
        const tinygltf::Accessor& accessor = model.accessors[(size_t)index];
        const tinygltf::BufferView& view = model.bufferViews[(size_t)accessor.bufferView];
        const tinygltf::Buffer& buffer = model.buffers[(size_t)view.buffer];
        const size_t components = (size_t)tinygltf::GetNumComponentsInType((uint32_t)accessor.type);
        const size_t size = (size_t)tinygltf::GetComponentSizeInBytes((uint32_t)accessor.componentType);
        const size_t stride = view.byteStride ? view.byteStride : components * size;
        for (size_t e = 0; e < accessor.count; e++){
            for (size_t c = 0; c < components; c++){
                const unsigned char* at = buffer.data.data() + view.byteOffset + accessor.byteOffset + e * stride + c * size;
                if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT){
                    float value;
                    std::memcpy(&value, at, 4);
                    out.push_back(value);
                }else{
                    uint16_t value;
                    std::memcpy(&value, at, 2);
                    out.push_back((float)value / 65535.0f);
                }
            }
        }
        return out;
    }

}

// R16: each built-in primitive with the flag on carries a valid set with 2 texels between its
// charts at 64², and the flag turned on or off afterwards builds it again
TEST(LightmapUvTest, PrimitivesAreValidAndPadded){
    Scene scene;
    MeshSystem& system = *scene.getSystem<MeshSystem>();
    for (const Shape& shape : shapes()){
        SCOPED_TRACE(shape.name);
        MeshComponent on;
        on.contributeBakedLighting = true;
        shape.make(system, on);
        std::vector<float> uvs;
        std::vector<uint32_t> indices;
        ASSERT_TRUE(readLightmapUvs(on, uvs, indices));
        const LightmapUvCheck check = checkLightmapUvs(uvs, indices);
        EXPECT_TRUE(check.valid()) << check.reason();
        EXPECT_GE(lightmapChartGap(uvs, indices, 2.0f / 64.0f), kTwoTexels);

        // the flag changed on a primitive the scene keeps as buffers: built again from its geometry
        MeshComponent toggled;
        shape.make(system, toggled);
        toggled.contributeBakedLighting = true;
        ASSERT_TRUE(system.rebuildPrimitiveLightmap(toggled));
        std::vector<float> rebuilt;
        std::vector<uint32_t> rebuiltIndices;
        ASSERT_TRUE(readLightmapUvs(toggled, rebuilt, rebuiltIndices));
        ASSERT_EQ(rebuilt.size(), uvs.size());
        EXPECT_EQ(rebuiltIndices, indices);
        for (size_t i = 0; i < uvs.size(); i++)
            ASSERT_NEAR(rebuilt[i], uvs[i], 1e-5f) << i;
        toggled.contributeBakedLighting = false;
        ASSERT_TRUE(system.rebuildPrimitiveLightmap(toggled));
        EXPECT_EQ(toggled.buffer.getAttribute(AttributeType::TEXCOORD2), nullptr);
    }

    // through the scene: the editor's update builds a primitive again when the flag turns on
    Primitive box(&scene);
    box.createBox(2.0f, 1.0f, 1.0f);
    system.update(0);
    EXPECT_EQ(box.getComponent<MeshComponent>().buffer.getAttribute(AttributeType::TEXCOORD2), nullptr);
    box.getComponent<MeshComponent>().contributeBakedLighting = true;
    system.update(0);
    EXPECT_TRUE(checkLightmapUvs(box.getComponent<MeshComponent>()).valid());

    // not a primitive: nothing changes
    MeshComponent other;
    system.createBox(other, 1.0f, 1.0f, 1.0f, 1);
    other.buffer.setVector3(0, other.buffer.getAttribute(AttributeType::POSITION), Vector3(-0.25f, -0.5f, 0.5f));
    other.contributeBakedLighting = true;
    EXPECT_FALSE(system.rebuildPrimitiveLightmap(other));
    EXPECT_EQ(other.buffer.getAttribute(AttributeType::TEXCOORD2), nullptr);
}

// R16: with the flag off a primitive is what it always was. The shapes made without sin and cos
// are pinned by their bytes; the others equal their lit build without its lightmap set
TEST(LightmapUvTest, PrimitiveLayoutUnchangedWhenOff){
    Scene scene;
    MeshSystem& system = *scene.getSystem<MeshSystem>();
    const std::map<std::string, uint64_t> pinned = {
        {"plane", 0x51f00fd9d881cd81ull}, {"grid", 0x089f9c4fc62cda4dull}, {"wall", 0x138b3f789f039701ull},
        {"box", 0xb70836cea9534533ull}};
    for (const Shape& shape : shapes()){
        SCOPED_TRACE(shape.name);
        MeshComponent off, on;
        on.contributeBakedLighting = true;
        shape.make(system, off);
        shape.make(system, on);
        const std::map<AttributeType, Attribute> attributes = off.buffer.getAttributes();
        std::set<AttributeType> types;
        for (const auto& [type, attribute] : attributes) types.insert(type);
        std::set<AttributeType> expected = {AttributeType::POSITION, AttributeType::TEXCOORD1, AttributeType::NORMAL};
        if (std::string(shape.name) != "grid")
            expected.insert(AttributeType::COLOR);
        EXPECT_EQ(types, expected);
        EXPECT_EQ(off.buffer.getStride(), (unsigned int)((expected.size() == 4 ? 12 : 8) * sizeof(float)));

        const auto hit = pinned.find(shape.name);
        if (hit != pinned.end()){
            uint64_t hash = fnv(1469598103934665603ull, off.buffer.getData(), off.buffer.getSize());
            hash = fnv(hash, off.indices.getData(), off.indices.getSize());
            EXPECT_EQ(hash, hit->second) << "bytes of " << shape.name << ": 0x" << std::hex << hash;
        }
        // the lit build adds its set and changes nothing else (the capsule also drops the
        // triangles across its rows' seams)
        for (AttributeType type : expected){
            const unsigned int elements = type == AttributeType::POSITION || type == AttributeType::NORMAL ? 3 : type == AttributeType::COLOR ? 4 : 2;
            EXPECT_EQ(floatsOf(off, type, elements), floatsOf(on, type, elements));
        }
        if (std::string(shape.name) != "capsule"){
            EXPECT_EQ(indicesOf(off), indicesOf(on));
        }
    }
}

// R15: the cook unwraps each mesh into one valid, padded square, keeps every other stream, the
// index lists, the levels, the skin and the morph target consistent, gives the same bytes again,
// keys the cache on the setting, replaces a set the file had, and refuses a material that
// samples the second set by its name
TEST(LightmapUvTest, GenerateLightmapUvsIsValid){
    ScratchDir scratch("lightmap-uv-valid");
    const fs::path source = writeFile(scratch, makeTestModel(8, false), "model.glb");
    ResolvedModelSettings settings = lightmapSettings();
    settings.generateLods = GenerateLods::On;
    settings.lodCount = 2;
    GltfDocument doc;
    ModelCookRecord record;
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(cookDoc(source, settings, doc, &record, ModelFamily::Desktop, &bytes));
    for (const std::string& warning : record.warnings)
        EXPECT_EQ(warning.find("lightmap"), std::string::npos) << warning;
    const LJson& meshes = doc.json()["meshes"];
    ASSERT_EQ(meshes.size(), 2u);
    for (size_t m = 0; m < meshes.size(); m++){
        SCOPED_TRACE("mesh " + std::to_string(m));
        std::vector<float> uvs;
        std::vector<uint32_t> indices;
        ASSERT_TRUE(meshLightmap(doc, m, uvs, indices));
        const LightmapUvCheck check = checkLightmapUvs(uvs, indices);
        EXPECT_TRUE(check.valid()) << check.reason();
        EXPECT_GE(lightmapChartGap(uvs, indices, 2.0f / 64.0f), kTwoTexels);
        for (size_t p = 0; p < meshes[m]["primitives"].size(); p++){
            const LJson& primitive = meshes[m]["primitives"][p];
            GltfAccessorLayout uv1;
            std::string error;
            ASSERT_TRUE(doc.accessorLayout(attributeOf(doc, m, p, "TEXCOORD_1"), uv1, error)) << error;
            // every stream, morph target and level over the same, split vertices
            for (auto it = primitive["attributes"].begin(); it != primitive["attributes"].end(); ++it){
                GltfAccessorLayout layout;
                ASSERT_TRUE(doc.accessorLayout(it->get<size_t>(), layout, error)) << error;
                EXPECT_EQ(layout.count, uv1.count) << it.key();
            }
            for (const LJson& target : primitive.value("targets", LJson::array())){
                for (auto it = target.begin(); it != target.end(); ++it){
                    GltfAccessorLayout layout;
                    ASSERT_TRUE(doc.accessorLayout(it->get<size_t>(), layout, error)) << error;
                    EXPECT_EQ(layout.count, uv1.count) << "target " << it.key();
                    EXPECT_NE(it.key(), "TEXCOORD_1");
                }
            }
            const LJson levels = primitive.value("extensions", LJson::object()).value("JE_mesh_lods", LJson::object()).value("levels", LJson::array());
            EXPECT_FALSE(levels.empty()) << "Generate LODs On baked levels";
            for (const LJson& level : levels){
                std::vector<uint32_t> list;
                ASSERT_TRUE(doc.readIndices(level["indices"].get<size_t>(), list, error)) << error;
                for (uint32_t index : list) ASSERT_LT(index, uv1.count);
            }
        }
    }
    // the Prop's morph offsets and skin weights still belong to their positions
    {
        GltfDocument plain;
        std::string error;
        ASSERT_TRUE(plain.load(source, error)) << error;
        auto pairs = [](const GltfDocument& d, size_t positionAccessor, size_t deltaAccessor, size_t weightsAccessor){
            std::vector<float> positions, deltas, weights;
            int components = 0;
            std::string error;
            EXPECT_TRUE(d.readAccessorFloats(positionAccessor, positions, components, error)) << error;
            EXPECT_TRUE(d.readAccessorFloats(deltaAccessor, deltas, components, error)) << error;
            EXPECT_TRUE(d.readAccessorFloats(weightsAccessor, weights, components, error)) << error;
            std::set<std::array<float, 8>> out;
            for (size_t v = 0; v * 3 < positions.size(); v++)
                out.insert({positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2], deltas[v * 3], deltas[v * 3 + 1], deltas[v * 3 + 2],
                            weights[v * 4], weights[v * 4 + 1]});
            return out;
        };
        auto propPairs = [&](const GltfDocument& d){
            const LJson& prop = d.json()["meshes"][1]["primitives"][0];
            return pairs(d, prop["attributes"]["POSITION"].get<size_t>(), prop["targets"][0]["POSITION"].get<size_t>(),
                         prop["attributes"]["WEIGHTS_0"].get<size_t>());
        };
        const std::set<std::array<float, 8>> before = propPairs(plain), after = propPairs(doc);
        for (const auto& vertex : after)
            EXPECT_TRUE(before.count(vertex)) << vertex[0] << " " << vertex[1] << " " << vertex[2];
    }
    // the same input gives the same bytes; the cache key follows the setting
    {
        GltfDocument again;
        std::vector<uint8_t> second;
        ASSERT_TRUE(cookDoc(source, settings, again, nullptr, ModelFamily::Desktop, &second));
        EXPECT_TRUE(second == bytes) << "the cook is deterministic";
        ResolvedModelSettings without = settings;
        without.generateLightmapUVs = false;
        EXPECT_NE(ModelCookCache::key("sha", settings, ModelFamily::Desktop, {}), ModelCookCache::key("sha", without, ModelFamily::Desktop, {}));
        EXPECT_EQ(without.canonical().find("generateLightmapUvs"), std::string::npos) << "keys of models without it stay";
    }
    // a file's own second set (overlapping) is replaced
    {
        GltfBuild build;
        GridOptions grid;
        grid.quads = 6;
        LJson primitive = addGridPrimitive(build, grid);
        primitive["attributes"]["TEXCOORD_1"] = primitive["attributes"]["TEXCOORD_0"];
        // a second grid beside it whose second set covers the same square
        grid.offset = 1.5f;
        LJson twice = addGridPrimitive(build, grid);
        twice["attributes"]["TEXCOORD_1"] = twice["attributes"]["TEXCOORD_0"];
        build.json["meshes"].push_back({{"name", "Twice"}, {"primitives", LJson::array({primitive, twice})}});
        build.json["nodes"] = LJson::array({{{"mesh", 0}}});
        const fs::path own = writeFile(scratch, build.glb(), "own.glb");
        GltfDocument file, replaced;
        std::string error;
        ASSERT_TRUE(file.load(own, error)) << error;
        std::vector<float> uvs;
        std::vector<uint32_t> indices;
        ASSERT_TRUE(meshLightmap(file, 0, uvs, indices));
        EXPECT_EQ(checkLightmapUvs(uvs, indices).problem, LightmapUvProblem::Overlapping);
        ASSERT_TRUE(cookDoc(own, lightmapSettings(), replaced));
        ASSERT_TRUE(meshLightmap(replaced, 0, uvs, indices));
        EXPECT_TRUE(checkLightmapUvs(uvs, indices).valid()) << checkLightmapUvs(uvs, indices).reason();
    }
    // refused for a material that samples the second set, by its name
    {
        const fs::path second = writeMaterialModel(scratch, {{"name", "Baked AO"}, {"occlusionTexture", {{"index", 0}, {"texCoord", 1}}}}, "ao.glb");
        std::vector<uint8_t> glb;
        ModelCookRecord refused;
        std::string error;
        EXPECT_FALSE(cook(second, lightmapSettings(), glb, refused, error));
        EXPECT_NE(error.find("'Baked AO'"), std::string::npos) << error;
        EXPECT_NE(error.find("occlusionTexture"), std::string::npos) << error;
        EXPECT_TRUE(cook(second, ResolvedModelSettings(), glb, refused, error)) << "off, the model cooks as before: " << error;
    }
    // the unwrap alone: an empty mesh is no error
    std::vector<std::vector<float>> corners;
    std::string error;
    EXPECT_TRUE(unwrapLightmapUvs({}, corners, error)) << error;
}

// R17: the generated set is the same in every family, whatever each family's settings
TEST(LightmapUvTest, IdenticalInEveryFamily){
    ScratchDir scratch("lightmap-uv-families");
    const fs::path source = writeFile(scratch, makeTestModel(8, false), "model.glb");
    ModelImportSettings stored;
    stored.values.generateLightmapUVs = true;
    ModelPlatformSettings& mobile = stored.platforms[(size_t)ModelFamily::Mobile];
    mobile.override = true;
    mobile.values.meshCompression = MeshCompression::High;
    mobile.values.normals = ModelNormals::Calculate;
    ModelPlatformSettings& web = stored.platforms[(size_t)ModelFamily::Web];
    web.override = true;
    web.values.meshCompression = MeshCompression::Medium;
    web.values.optimizeMesh = OptimizeMesh::Nothing;
    web.values.generateLods = GenerateLods::On;
    const ModelProjectSettings project;
    std::vector<std::vector<std::array<uint16_t, 6>>> desktop;
    for (size_t f = 0; f < kModelFamilyCount; f++){
        const ModelFamily family = (ModelFamily)f;
        SCOPED_TRACE(modelFamilyName(family));
        const ResolvedModelSettings settings = stored.resolve(family, project);
        EXPECT_TRUE(settings.generateLightmapUVs);
        GltfDocument doc;
        ASSERT_TRUE(cookDoc(source, settings, doc, nullptr, family));
        for (size_t m = 0; m < 2; m++){
            const std::vector<std::array<uint16_t, 6>> triangles = lightmapTriangles(doc, m);
            EXPECT_FALSE(triangles.empty());
            if (family == ModelFamily::Desktop){
                desktop.push_back(triangles);
            }else{
                EXPECT_TRUE(triangles == desktop[m]) << "mesh " << m << " differs from desktop's";
            }
        }
    }
    // a platform block cannot set it: one value for every family
    YAML::Node section = YAML::Load("version: 1\nplatforms:\n  mobile: {override: true, generateLightmapUvs: false}\n");
    ModelImportSettings parsed;
    std::string error;
    EXPECT_FALSE(ModelImportSettings::parse(section, parsed, &error));
    EXPECT_NE(error.find("every platform"), std::string::npos) << error;
}

// R17: 16 bits at every compression level, the same values at each; a file's own float set
// takes its family's levels, and the coarsest family's is what the editor reads
TEST(LightmapUvTest, SixteenBitsAtEveryCompressionLevel){
    ScratchDir scratch("lightmap-uv-levels");
    const fs::path source = writeFile(scratch, makeTestModel(8, false), "model.glb");
    std::vector<std::vector<std::array<uint16_t, 6>>> first;
    for (MeshCompression compression : {MeshCompression::Off, MeshCompression::Lossless, MeshCompression::Low, MeshCompression::Medium,
                                        MeshCompression::High}){
        SCOPED_TRACE(meshCompressionName(compression));
        GltfDocument doc;
        ModelCookRecord record;
        ASSERT_TRUE(cookDoc(source, lightmapSettings(compression), doc, &record));
        ASSERT_EQ(record.secondUvLevels, std::vector<uint32_t>({65535u, 65535u}));
        EXPECT_EQ(ModelCooker::secondUvLevels(record.secondUvLevels[0], compression), 65535u);
        for (size_t m = 0; m < 2; m++){
            const std::vector<std::array<uint16_t, 6>> triangles = lightmapTriangles(doc, m);
            if (compression == MeshCompression::Off){
                first.push_back(triangles);
            }else{
                EXPECT_TRUE(triangles == first[m]) << "mesh " << m;
            }
        }
    }

    // a file's own float second set: the lossy levels' bits, the coarsest family's for the editor
    GltfBuild build;
    GridOptions grid;
    grid.quads = 4;
    LJson primitive = addGridPrimitive(build, grid);
    primitive["attributes"]["TEXCOORD_1"] = primitive["attributes"]["TEXCOORD_0"];
    build.json["meshes"].push_back({{"name", "Own"}, {"primitives", LJson::array({primitive})}});
    build.json["nodes"] = LJson::array({{{"mesh", 0}}});
    const fs::path own = writeFile(scratch, build.glb(), "own.glb");
    GltfDocument doc;
    ModelCookRecord record;
    ResolvedModelSettings plain;
    ASSERT_TRUE(cookDoc(own, plain, doc, &record));
    ASSERT_EQ(record.secondUvLevels, std::vector<uint32_t>({ModelCooker::kFloatUvLevels}));
    ModelImportSettings stored;
    ModelProjectSettings project;
    EXPECT_EQ(ModelCooker::coarsestSecondUvLevels(record, 0, stored, project), ModelCooker::kFloatUvLevels);
    stored.platforms[(size_t)ModelFamily::Web].override = true;
    stored.platforms[(size_t)ModelFamily::Web].values.meshCompression = MeshCompression::High;
    EXPECT_EQ(ModelCooker::coarsestSecondUvLevels(record, 0, stored, project),
              (1u << ModelCooker::quantizationBits(MeshCompression::High).uv) - 1u);
    EXPECT_EQ(ModelCooker::coarsestSecondUvLevels(record, 1, stored, project), 0u) << "no such mesh";
}

// R17: the loader's KHR_texture_transform bake leaves the generated set alone; a material whose
// second transform the loader would draw through the second set is refused by its name
TEST(LightmapUvTest, TextureTransformDoesNotClaimIt){
    ScratchDir scratch("lightmap-uv-transform");
    const LJson scaled = {{"KHR_texture_transform", {{"scale", {2.0, 2.0}}}}};
    const fs::path one = writeMaterialModel(scratch, {{"name", "Tiled"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}, {"extensions", scaled}}}}}},
                                            "one.glb");
    GltfDocument doc;
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(cookDoc(one, lightmapSettings(MeshCompression::Off), doc, nullptr, ModelFamily::Desktop, &bytes));
    std::vector<float> cooked;
    int components = 0;
    std::string error;
    ASSERT_TRUE(doc.readAccessorFloats(attributeOf(doc, 0, 0, "TEXCOORD_1"), cooked, components, error)) << error;

    tinygltf::Model model;
    tinygltf::TinyGLTF loader;
    std::string err, warn;
    ASSERT_TRUE(loader.LoadBinaryFromMemory(&model, &err, &warn, bytes.data(), (unsigned int)bytes.size(), "")) << err;
    GltfNormalizeResult result;
    ASSERT_TRUE(GltfNormalize::normalize(model, "one.glb", result)) << result.firstError();
    const tinygltf::Primitive& primitive = model.meshes[0].primitives[0];
    ASSERT_TRUE(primitive.attributes.count("TEXCOORD_1"));
    EXPECT_EQ(tinyFloats(model, primitive.attributes.at("TEXCOORD_1")), cooked) << "the bake moved the lightmap set";
    EXPECT_EQ(model.materials[0].pbrMetallicRoughness.baseColorTexture.texCoord, 0) << "the texture still reads the first set";

    const LJson offset = {{"KHR_texture_transform", {{"offset", {0.5, 0.0}}}}};
    const fs::path two = writeMaterialModel(scratch, {{"name", "Two Transforms"},
                                                      {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}, {"extensions", scaled}}}}},
                                                      {"emissiveTexture", {{"index", 0}, {"extensions", offset}}}}, "two.glb");
    std::vector<uint8_t> glb;
    ModelCookRecord record;
    EXPECT_FALSE(cook(two, lightmapSettings(), glb, record, error));
    EXPECT_NE(error.find("'Two Transforms'"), std::string::npos) << error;

    // the transform's own texCoord decides the set it reads
    const LJson toSecond = {{"KHR_texture_transform", {{"scale", {2.0, 2.0}}, {"texCoord", 1}}}};
    const fs::path moved = writeMaterialModel(scratch, {{"name", "Moved"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}, {"extensions", toSecond}}}}}},
                                              "moved.glb");
    EXPECT_FALSE(cook(moved, lightmapSettings(), glb, record, error));
    EXPECT_NE(error.find("'Moved'"), std::string::npos) << error;
}

}  // namespace LightmapUvTest_cpp
