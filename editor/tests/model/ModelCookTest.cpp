// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The model cook (spec S53): the node invariant for every setting combination (AC5), the
// lossless levels decoding bit for bit and Optimize only reordering (AC6), the lossy levels
// within their documented error (AC7), Index Format, Normals, the blended triangle order, the
// baked levels of contract C1 (built by MeshLodPool::buildLevels, C2), the KHR_meshopt_compression
// layout read back with meshoptimizer's own decoders, the cache key and the files the cook keeps
// as they are. Decoding goes through meshoptimizer here: the engine's loader learns the format
// in its own stream.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/ModelFixtures.h"
#include "support/TextureCorpus.h"

#include "Scene.h"
#include "animation/ClipBinding.h"
#include "component/Transform.h"
#include "model/GltfDocument.h"
#include "model/ModelCooker.h"
#include "model/ModelSourceDecode.h"
#include "util/FbxImporter.h"
#include "object/Model.h"
#include "pool/MeshLodPool.h"
#include "subsystem/GltfNormalize.h"
#include "subsystem/MeshSystem.h"
#include "tiny_gltf.h"

#include "meshoptimizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>

namespace ModelCookTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;
namespace fs = std::filesystem;
using GJson = GltfDocument::Json;

namespace {

    struct Cooked {
        std::vector<uint8_t> glb;
        ModelCookRecord record;
        GltfDocument doc;
    };

    fs::path writeSource(const ScratchDir& scratch, const std::vector<uint8_t>& bytes, const std::string& name = "model.glb"){
        const fs::path file = scratch.path / name;
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
        return file;
    }

    ResolvedModelSettings modelCookSettingsOf(OptimizeMesh optimize, MeshCompression compression, GenerateLods lods = GenerateLods::Off){
        ResolvedModelSettings settings;
        settings.optimizeMesh = optimize;
        settings.meshCompression = compression;
        settings.generateLods = lods;
        return settings;
    }

    ::testing::AssertionResult cookModel(const fs::path& source, const ResolvedModelSettings& settings, Cooked& out,
                                    ModelFamily modelCookFamily = ModelFamily::Desktop){
        ModelCookRequest request;
        request.source = source;
        request.assetPath = source.filename().generic_string();
        request.settings = settings;
        request.family = modelCookFamily;
        std::string error;
        if (!ModelCooker::cookToMemory(request, out.glb, out.record, error))
            return ::testing::AssertionFailure() << "cook: " << error;
        if (!out.doc.loadMemory(out.glb, source.parent_path(), "cooked.glb", error))
            return ::testing::AssertionFailure() << "the cooked file does not read back: " << error;
        return ::testing::AssertionSuccess();
    }

    // what the order invariant compares, as text: node names and their mesh, skin and children,
    // each mesh's name and its primitives' materials, materials, skins, animations
    // each triangle turned to start at its smallest index, its winding kept
    std::vector<uint32_t> cornersTurned(std::vector<uint32_t> list){
        for (size_t t = 0; t + 2 < list.size(); t += 3){
            const uint32_t* c = list.data() + t;
            const size_t first = (size_t)(std::min_element(c, c + 3) - c);
            const uint32_t turned[3] = {c[first], c[(first + 1) % 3], c[(first + 2) % 3]};
            std::copy(turned, turned + 3, list.begin() + (std::ptrdiff_t)t);
        }
        return list;
    }

    std::string structure(const GJson& root){
        std::string out;
        for (const GJson& node : root.value("nodes", GJson::array()))
            out += node.value("name", "") + ":" + node.value("mesh", GJson(-1)).dump() + ":" + node.value("skin", GJson(-1)).dump() + ":" +
                   node.value("children", GJson::array()).dump() + "|";
        for (const GJson& mesh : root.value("meshes", GJson::array())){
            out += mesh.value("name", "") + "[";
            for (const GJson& primitive : mesh["primitives"])
                out += primitive.value("material", GJson(-1)).dump() + ";" + std::to_string(primitive.value("targets", GJson::array()).size()) + ",";
            out += "]";
        }
        for (const GJson& material : root.value("materials", GJson::array()))
            out += material.value("name", "") + "/" + material.value("alphaMode", "OPAQUE") + "|";
        for (const GJson& animation : root.value("animations", GJson::array()))
            out += animation.value("name", "") + ":" + std::to_string(animation["channels"].size()) + "|";
        out += std::to_string(root.value("skins", GJson::array()).size()) + " skins";
        return out;
    }

    // the accessor of a primitive's attribute
    size_t attribute(const GltfDocument& doc, size_t mesh, size_t primitive, const char* semantic){
        return doc.json()["meshes"][mesh]["primitives"][primitive]["attributes"][semantic].get<size_t>();
    }

    std::vector<uint32_t> modelCookIndicesOf(const GltfDocument& doc, size_t mesh, size_t primitive){
        std::vector<uint32_t> out;
        std::string error;
        const GJson& json = doc.json()["meshes"][mesh]["primitives"][primitive];
        EXPECT_TRUE(doc.readIndices(json["indices"].get<size_t>(), out, error)) << error;
        return out;
    }

    // a primitive's triangles as the bytes of their corners over every attribute (the corner
    // order rotated to start at the smallest), in draw order: two vertex orders of one mesh compare equal
    std::vector<std::string> triangles(const GltfDocument& doc, size_t mesh, size_t primitive){
        const GJson& json = doc.json()["meshes"][mesh]["primitives"][primitive];
        std::vector<std::vector<uint8_t>> streams;
        std::vector<size_t> sizes;
        for (auto it = json["attributes"].begin(); it != json["attributes"].end(); ++it){
            std::vector<uint8_t> data;
            GltfAccessorLayout layout;
            std::string error;
            EXPECT_TRUE(doc.readAccessorRaw(it->get<size_t>(), data, layout, error)) << error;
            streams.push_back(std::move(data));
            sizes.push_back(layout.elementSize);
        }
        auto corner = [&](uint32_t v){
            std::string bytes;
            for (size_t s = 0; s < streams.size(); s++)
                bytes.append(reinterpret_cast<const char*>(streams[s].data() + v * sizes[s]), sizes[s]);
            return bytes;
        };
        const std::vector<uint32_t> list = modelCookIndicesOf(doc, mesh, primitive);
        std::vector<std::string> out;
        for (size_t t = 0; t + 2 < list.size(); t += 3){
            std::string c[3] = {corner(list[t]), corner(list[t + 1]), corner(list[t + 2])};
            const int first = (int)(std::min_element(c, c + 3) - c);
            out.push_back(c[first] + c[(first + 1) % 3] + c[(first + 2) % 3]);
        }
        return out;
    }

    std::multiset<std::string> asSet(const std::vector<std::string>& list){ return {list.begin(), list.end()}; }

    std::vector<float> floats(const GltfDocument& doc, size_t accessor, int& components){
        std::vector<float> out;
        std::string error;
        EXPECT_TRUE(doc.readAccessorFloats(accessor, out, components, error)) << error;
        return out;
    }

}

TEST(ModelCook, KeepsNodesMeshesPrimitivesMaterialsAndAnimationsForEverySetting){
    ScratchDir scratch("model-cook-structure");
    const fs::path source = writeSource(scratch, makeTestModel(12, false));
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    const std::string expected = structure(original.json());
    int combinations = 0;
    for (OptimizeMesh optimize : {OptimizeMesh::Everything, OptimizeMesh::PolygonOrder, OptimizeMesh::VertexOrder, OptimizeMesh::Nothing})
    for (MeshCompression compression : {MeshCompression::Off, MeshCompression::Lossless, MeshCompression::Low, MeshCompression::Medium, MeshCompression::High})
    for (bool weld : {true, false})
    for (IndexFormat index : {IndexFormat::Auto, IndexFormat::Bits32})
    for (ModelNormals normals : {ModelNormals::Import, ModelNormals::Calculate})
    for (GenerateLods lods : {GenerateLods::Automatic, GenerateLods::On, GenerateLods::Off}){
        ResolvedModelSettings settings = modelCookSettingsOf(optimize, compression, lods);
        settings.weldVertices = weld;
        settings.indexFormat = index;
        settings.normals = normals;
        settings.lodReduction = LodReduction::Smallest;
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, settings, cooked)) << settings.canonical();
        const std::string why = settings.canonical();
        EXPECT_EQ(structure(cooked.doc.json()), expected) << why;
        // the same triangles in every primitive (LOD 0 is never reduced), the extras kept
        for (size_t m = 0; m < 2; m++){
            for (size_t p = 0; p < original.json()["meshes"][m]["primitives"].size(); p++)
                EXPECT_EQ(modelCookIndicesOf(cooked.doc, m, p).size(), modelCookIndicesOf(original, m, p).size()) << why;
        }
        EXPECT_EQ(cooked.doc.json()["extras"]["kept"], "by the cook") << why;
        EXPECT_EQ(cooked.doc.json()["accessors"].size() >= original.json()["accessors"].size(), true) << "accessors keep their indices";
        combinations++;
    }
    EXPECT_EQ(combinations, 4 * 5 * 2 * 2 * 2 * 3);
}

TEST(ModelCook, LosslessWithoutOptimizeDecodesToTheSourceBytes){
    ScratchDir scratch("model-cook-lossless");
    const fs::path source = writeSource(scratch, makeTestModel(10, false));
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Lossless), cooked));
    // every accessor of the source: the same element bytes
    for (size_t a = 0; a < original.json()["accessors"].size(); a++){
        std::vector<uint8_t> before, after;
        GltfAccessorLayout layoutBefore, layoutAfter;
        ASSERT_TRUE(original.readAccessorRaw(a, before, layoutBefore, error)) << error;
        ASSERT_TRUE(cooked.doc.readAccessorRaw(a, after, layoutAfter, error)) << error;
        EXPECT_EQ(layoutBefore.componentType, layoutAfter.componentType) << "accessor " << a;
        if (layoutBefore.componentType == gltf::UNSIGNED_INT && layoutAfter.componentType == gltf::UNSIGNED_SHORT)
            continue;
        EXPECT_EQ(before, after) << "accessor " << a;
    }
    // and it is smaller: the codec stored the same values in less space
    EXPECT_LT(cooked.record.diskBytes, cooked.record.sourceBytes);
    EXPECT_EQ(cooked.record.visualChange(), "None");
}

TEST(ModelCook, OptimizeOnlyReordersAndNeverWorsensTheVertexCache){
    ScratchDir scratch("model-cook-optimize");
    const fs::path source = writeSource(scratch, makeTestModel(16, false));
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    for (OptimizeMesh optimize : {OptimizeMesh::Everything, OptimizeMesh::PolygonOrder, OptimizeMesh::VertexOrder}){
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, modelCookSettingsOf(optimize, MeshCompression::Lossless), cooked));
        for (size_t m = 0; m < 2; m++){
            for (size_t p = 0; p < original.json()["meshes"][m]["primitives"].size(); p++){
                // the same triangles of the same vertex values, bit for bit
                EXPECT_EQ(asSet(triangles(cooked.doc, m, p)), asSet(triangles(original, m, p))) << optimizeMeshName(optimize) << " " << m << "/" << p;
            }
        }
        EXPECT_LE(cooked.record.after.acmr, cooked.record.before.acmr + 1e-6) << optimizeMeshName(optimize);
        if (optimize == OptimizeMesh::Everything){
            // the unwelded grid: every vertex but the welded set was an exact duplicate
            EXPECT_LT(cooked.record.after.vertices, cooked.record.before.vertices);
            EXPECT_GT(cooked.record.duplicatePercent, 50.0);
            EXPECT_LT(cooked.record.after.acmr, cooked.record.before.acmr);
        }
    }
}

TEST(ModelCook, BlendedPrimitivesKeepTheirTriangleOrder){
    ScratchDir scratch("model-cook-blended");
    const fs::path source = writeSource(scratch, makeTestModel(10, false));
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless), cooked));
    // Body/1 is BLEND: welded and fetch-ordered, drawn in the source's order
    EXPECT_EQ(triangles(cooked.doc, 0, 1), triangles(original, 0, 1));
    EXPECT_NE(triangles(cooked.doc, 0, 0), triangles(original, 0, 0)) << "the opaque one was reordered";
    ASSERT_EQ(cooked.record.keptOrder.size(), 1u);
    EXPECT_EQ(cooked.record.keptOrder[0], "Body/1 (blended)");

    // a scene's blend override names a submesh of every mesh
    ModelCookRequest request;
    request.source = source;
    request.assetPath = "model.glb";
    request.settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    request.blended = {{-1, 0}};
    std::vector<uint8_t> glb;
    ModelCookRecord record;
    ASSERT_TRUE(ModelCooker::cookToMemory(request, glb, record, error)) << error;
    GltfDocument overridden;
    ASSERT_TRUE(overridden.loadMemory(glb, scratch.path, "cooked.glb", error)) << error;
    EXPECT_EQ(triangles(overridden, 0, 0), triangles(original, 0, 0));
    EXPECT_EQ(triangles(overridden, 1, 0), triangles(original, 1, 0));
}

TEST(ModelCook, LossyLevelsStayWithinTheirDocumentedError){
    ScratchDir scratch("model-cook-lossy");
    const fs::path source = writeSource(scratch, makeTestModel(16, true));
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    struct Level { MeshCompression compression; double normalDegrees; };
    // the documented bounds (docs/meshes.md): positions within max|component| * 2^(1 - bits)
    // per component, normals within these angles, uv within half a step of their bits
    for (const Level& level : {Level{MeshCompression::Low, 0.3}, Level{MeshCompression::Medium, 1.0}, Level{MeshCompression::High, 1.0}}){
        const ModelCooker::QuantizationBits bits = ModelCooker::quantizationBits(level.compression);
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Nothing, level.compression), cooked));
        const char* name = meshCompressionName(level.compression);
        int c0 = 0, c1 = 0;
        const std::vector<float> p0 = floats(original, attribute(original, 0, 0, "POSITION"), c0);
        const std::vector<float> p1 = floats(cooked.doc, attribute(cooked.doc, 0, 0, "POSITION"), c1);
        ASSERT_EQ(p0.size(), p1.size());
        for (int c = 0; c < 3; c++){
            float largest = 0.0f;
            for (size_t v = (size_t)c; v < p0.size(); v += 3) largest = std::max(largest, std::fabs(p0[v]));
            const double bound = largest * std::ldexp(1.0, 1 - bits.position);
            for (size_t v = (size_t)c; v < p0.size(); v += 3)
                ASSERT_LE(std::fabs(p0[v] - p1[v]), bound) << name << " component " << c;
        }
        // positions stay floats: CPU readers see FLOAT VEC3
        EXPECT_EQ(cooked.doc.json()["accessors"][attribute(cooked.doc, 0, 0, "POSITION")]["componentType"], gltf::FLOAT);
        const std::vector<float> n0 = floats(original, attribute(original, 0, 0, "NORMAL"), c0);
        const std::vector<float> n1 = floats(cooked.doc, attribute(cooked.doc, 0, 0, "NORMAL"), c1);
        double worstAngle = 0.0;
        for (size_t v = 0; v + 2 < n0.size(); v += 3){
            const double length = std::sqrt((double)n1[v] * n1[v] + (double)n1[v + 1] * n1[v + 1] + (double)n1[v + 2] * n1[v + 2]);
            const double cosine = (n0[v] * n1[v] + n0[v + 1] * n1[v + 1] + n0[v + 2] * n1[v + 2]) / length;
            worstAngle = std::max(worstAngle, std::acos(std::min(1.0, cosine)) * 180.0 / 3.14159265358979);
        }
        EXPECT_LE(worstAngle, level.normalDegrees) << name;
        const std::vector<float> t0 = floats(original, attribute(original, 0, 0, "TEXCOORD_0"), c0);
        const std::vector<float> t1 = floats(cooked.doc, attribute(cooked.doc, 0, 0, "TEXCOORD_0"), c1);
        const double uvBound = 0.5 / ((1 << bits.uv) - 1) + 1.0 / 65535.0;
        for (size_t i = 0; i < t0.size(); i++)
            ASSERT_LE(std::fabs(t0[i] - t1[i]), uvBound) << name;
        EXPECT_GT(cooked.record.positionError, 0.0);
        EXPECT_NE(cooked.record.visualChange(), "None");
        // normals in normalized integers need KHR_mesh_quantization
        const std::vector<std::string> required = cooked.doc.requiredExtensions();
        EXPECT_NE(std::find(required.begin(), required.end(), "KHR_mesh_quantization"), required.end()) << name;
        EXPECT_LT(cooked.record.diskBytes, cooked.record.sourceBytes) << name;
    }
}

TEST(ModelCook, WritesKhrMeshoptCompressionAsTheExtensionDefinesIt){
    ScratchDir scratch("model-cook-layout");
    const fs::path source = writeSource(scratch, makeTestModel(8, true));
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::High), cooked));
    const GJson& root = cooked.doc.json();
    // a fallback buffer without data, the extension required
    ASSERT_EQ(root["buffers"].size(), 2u);
    EXPECT_FALSE(root["buffers"][1].contains("uri"));
    EXPECT_TRUE(root["buffers"][1]["extensions"]["KHR_meshopt_compression"]["fallback"].get<bool>());
    const std::vector<std::string> required = cooked.doc.requiredExtensions();
    EXPECT_NE(std::find(required.begin(), required.end(), "KHR_meshopt_compression"), required.end());
    // every compressed view decodes with meshoptimizer's own decoders to what the document reads
    const std::vector<uint8_t> bin = cooked.doc.getBuffers()[0];
    int compressed = 0;
    for (size_t v = 0; v < root["bufferViews"].size(); v++){
        const GJson& view = root["bufferViews"][v];
        if (!view.contains("extensions"))
            continue;
        const GJson& ext = view["extensions"]["KHR_meshopt_compression"];
        EXPECT_EQ(view["buffer"], 1);
        const size_t count = ext["count"], stride = ext["byteStride"], offset = ext.value("byteOffset", 0), length = ext["byteLength"];
        ASSERT_LE(offset + length, bin.size());
        std::vector<uint8_t> out(count * stride);
        const std::string mode = ext["mode"];
        int result = 0;
        if (mode == "ATTRIBUTES") result = meshopt_decodeVertexBuffer(out.data(), count, stride, bin.data() + offset, length);
        else if (mode == "TRIANGLES") result = meshopt_decodeIndexBuffer(out.data(), count, stride, bin.data() + offset, length);
        else result = meshopt_decodeIndexSequence(out.data(), count, stride, bin.data() + offset, length);
        ASSERT_EQ(result, 0) << "view " << v;
        const std::string filter = ext.value("filter", "NONE");
        if (filter == "OCTAHEDRAL") meshopt_decodeFilterOct(out.data(), count, stride);
        if (filter == "EXPONENTIAL") meshopt_decodeFilterExp(out.data(), count, stride);
        const uint8_t* data = nullptr;
        size_t size = 0, viewStride = 0;
        std::string error;
        ASSERT_TRUE(cooked.doc.viewData(v, data, size, viewStride, error)) << error;
        ASSERT_EQ(size, out.size());
        EXPECT_EQ(std::memcmp(data, out.data(), size), 0) << "view " << v;
        EXPECT_EQ(view["byteLength"].get<size_t>(), count * stride);
        if (view.contains("byteStride")){
            EXPECT_EQ(view["byteStride"].get<size_t>(), stride);
        }
        compressed++;
    }
    EXPECT_GT(compressed, 4);

    // Off: no codec, nothing required of it
    Cooked plain;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Off), plain));
    for (const GJson& view : plain.doc.json()["bufferViews"])
        EXPECT_FALSE(view.contains("extensions"));
    EXPECT_EQ(plain.doc.json()["buffers"].size(), 1u);
    EXPECT_FALSE(plain.doc.json().contains("extensionsRequired"));
}

TEST(ModelCook, BakedLevelsAreTheRuntimesLevelsOverTheCookedData){
    ScratchDir scratch("model-cook-lods");
    const fs::path source = writeSource(scratch, makeTestModel(24, true));
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless, GenerateLods::Automatic), cooked));
    const GJson& root = cooked.doc.json();
    const GJson& primitive = root["meshes"][0]["primitives"][0];
    ASSERT_TRUE(primitive.contains("extensions"));
    const GJson& lods = primitive["extensions"]["JE_mesh_lods"];
    EXPECT_EQ(lods["recipe"].get<int>(), kMeshLodRecipe);
    ASSERT_GE(lods["levels"].size(), 1u);
    // what the runtime would build from the cooked data (RenderSystem::readLodSource)
    MeshLodSource lodSource;
    int components = 0;
    lodSource.positions = floats(cooked.doc, attribute(cooked.doc, 0, 0, "POSITION"), components);
    lodSource.normals = floats(cooked.doc, attribute(cooked.doc, 0, 0, "NORMAL"), components);
    lodSource.uvs = floats(cooked.doc, attribute(cooked.doc, 0, 0, "TEXCOORD_0"), components);
    lodSource.indices = modelCookIndicesOf(cooked.doc, 0, 0);
    lodSource.indexType = root["accessors"][primitive["indices"].get<size_t>()]["componentType"] == gltf::UNSIGNED_INT
                              ? AttributeDataType::UNSIGNED_INT : AttributeDataType::UNSIGNED_SHORT;
    const std::shared_ptr<MeshLodData> runtime = MeshLodPool::buildLevels(lodSource, MeshLodRecipe::runtime());
    ASSERT_EQ((size_t)runtime->numLevels, lods["levels"].size() + 1);
    size_t previous = lodSource.indices.size();
    const size_t vertices = lodSource.positions.size() / 3;
    const size_t indexSize = lodSource.indexType == AttributeDataType::UNSIGNED_INT ? 4 : 2;
    for (size_t l = 0; l < lods["levels"].size(); l++){
        std::vector<uint32_t> baked;
        std::string error;
        ASSERT_TRUE(cooked.doc.readIndices(lods["levels"][l]["indices"].get<size_t>(), baked, error)) << error;
        const MeshLodLevel& level = runtime->levels[l + 1];
        ASSERT_EQ(baked.size(), (size_t)level.indexCount);
        std::vector<uint32_t> built(baked.size());
        for (size_t i = 0; i < baked.size(); i++){
            std::memcpy(&built[i], runtime->indices.data() + ((size_t)level.indexBase + i) * indexSize, indexSize);
            ASSERT_LT(baked[i], vertices);
        }
        // the same triangles in the same order; the index codec may turn a triangle's corners
        ASSERT_EQ(cornersTurned(baked), cornersTurned(built)) << "level " << l + 1;
        EXPECT_FLOAT_EQ(lods["levels"][l]["error"].get<float>(), level.error);
        // coarser after LOD 0, each level
        EXPECT_LT(baked.size(), previous);
        previous = baked.size();
    }
    ASSERT_EQ(cooked.record.lods.size(), lods["levels"].size());
    for (const ModelLodLevelStats& level : cooked.record.lods){
        EXPECT_GT(level.deviation, 0.0);
        EXPECT_LT(level.deviation, 0.5);
        EXPECT_LT(level.share, 1.0);
    }
    const std::vector<std::string> used = cooked.doc.usedExtensions();
    EXPECT_NE(std::find(used.begin(), used.end(), "JE_mesh_lods"), used.end());
    const std::vector<std::string> required = cooked.doc.requiredExtensions();
    EXPECT_EQ(std::find(required.begin(), required.end(), "JE_mesh_lods"), required.end()) << "a reader without it draws LOD 0";

    // On with Smallest: fewer triangles per level; Off: no levels
    ResolvedModelSettings smallest = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless, GenerateLods::On);
    smallest.lodReduction = LodReduction::Smallest;
    smallest.lodCount = 2;
    Cooked small;
    ASSERT_TRUE(cookModel(source, smallest, small));
    ASSERT_EQ(small.record.lods.size(), 2u);
    EXPECT_LT(small.record.lods[0].triangles, cooked.record.lods[0].triangles);
    Cooked none;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless, GenerateLods::Off), none));
    EXPECT_FALSE(none.doc.json()["meshes"][0]["primitives"][0].contains("extensions"));
    EXPECT_TRUE(none.record.lods.empty());
}

TEST(ModelCook, IndexFormatAutoPicks16BitsAndRefuses16PastItsRange){
    ScratchDir scratch("model-cook-index");
    // 182 quads a side: 33,489 welded vertices; unwelded, 198,744
    GltfBuild build;
    GridOptions grid;
    grid.quads = 182;
    grid.welded = false;
    grid.shuffled = false;
    // the primitive first: adding its accessors may move the JSON that holds "meshes"
    const GJson primitive = addGridPrimitive(build, grid);
    build.json["meshes"].push_back({{"name", "Big"}, {"primitives", GJson::array({primitive})}});
    build.json["nodes"] = GJson::array({{{"mesh", 0}}});
    const fs::path source = writeSource(scratch, build.glb());
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Off);
    settings.indexFormat = IndexFormat::Bits16;
    Cooked cooked;
    const ::testing::AssertionResult refused = cookModel(source, settings, cooked);
    ASSERT_FALSE(refused);
    EXPECT_NE(std::string(refused.message()).find("16-bit"), std::string::npos) << refused.message();
    // welded, the mesh fits 16 bits: Auto takes them
    settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Off);
    ASSERT_TRUE(cookModel(source, settings, cooked));
    const GJson& root = cooked.doc.json();
    EXPECT_EQ(root["accessors"][root["meshes"][0]["primitives"][0]["indices"].get<size_t>()]["componentType"], gltf::UNSIGNED_SHORT);
    settings.indexFormat = IndexFormat::Bits32;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    const GJson& wide = cooked.doc.json();
    EXPECT_EQ(wide["accessors"][wide["meshes"][0]["primitives"][0]["indices"].get<size_t>()]["componentType"], gltf::UNSIGNED_INT);
}

TEST(ModelCook, CalculatedNormalsCreaseAtTheSmoothingAngle){
    ScratchDir scratch("model-cook-normals");
    // a cube of 8 shared corners without normals
    GltfBuild build;
    const std::vector<float> corners = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1};
    const std::vector<uint32_t> faces = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4, 3, 6, 2, 3, 7, 6, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5};
    GJson primitive = {{"attributes", {{"POSITION", build.addFloats(corners, 3, gltf::ARRAY_BUFFER, true)}}}, {"indices", build.addIndices(faces, gltf::UNSIGNED_SHORT)}};
    build.json["meshes"].push_back({{"name", "Cube"}, {"primitives", {primitive}}});
    build.json["nodes"] = GJson::array({{{"mesh", 0}}});
    const fs::path source = writeSource(scratch, build.glb());
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.normals = ModelNormals::Calculate;
    settings.smoothingAngle = 60.0f;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    int components = 0;
    const std::vector<float> normals = floats(cooked.doc, attribute(cooked.doc, 0, 0, "NORMAL"), components);
    ASSERT_EQ(components, 3);
    // hard edges: four corners per face, every normal along an axis
    EXPECT_EQ(normals.size() / 3, 24u);
    for (size_t v = 0; v < normals.size(); v += 3){
        const float largest = std::max({std::fabs(normals[v]), std::fabs(normals[v + 1]), std::fabs(normals[v + 2])});
        EXPECT_NEAR(largest, 1.0f, 1e-4f);
    }
    // past the cube's 90 degrees, one smooth normal per corner
    settings.smoothingAngle = 180.0f;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    EXPECT_EQ(floats(cooked.doc, attribute(cooked.doc, 0, 0, "NORMAL"), components).size() / 3, 8u);
}

// ---------------------------------------------------------------- spec S94 F43 (normals and tangents)

namespace {

    // a cube of 24 corners (each face its own normal), with tangents
    fs::path writeLitCube(const ScratchDir& scratch){
        GltfBuild build;
        std::vector<float> positions, normals, tangents;
        std::vector<uint32_t> indices;
        const float axes[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int f = 0; f < 6; f++){
            const float* n = axes[f];
            // two directions across the face
            const float u[3] = {n[1] != 0.0f ? 1.0f : 0.0f, n[1] == 0.0f ? 1.0f : 0.0f, 0.0f};
            const float v[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
            const uint32_t base = (uint32_t)(positions.size() / 3);
            for (int k = 0; k < 4; k++){
                const float a = (k == 1 || k == 2) ? 1.0f : -1.0f, b = (k >= 2) ? 1.0f : -1.0f;
                for (int c = 0; c < 3; c++) positions.push_back(n[c] + a * u[c] + b * v[c]);
                normals.insert(normals.end(), {n[0], n[1], n[2]});
                tangents.insert(tangents.end(), {u[0], u[1], u[2], 1.0f});
            }
            indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        GJson primitive = {{"attributes", {{"POSITION", build.addFloats(positions, 3, gltf::ARRAY_BUFFER, true)},
                                           {"NORMAL", build.addFloats(normals, 3, gltf::ARRAY_BUFFER)},
                                           {"TANGENT", build.addFloats(tangents, 4, gltf::ARRAY_BUFFER)}}},
                           {"indices", build.addIndices(indices, gltf::UNSIGNED_SHORT)}};
        build.json["meshes"].push_back({{"name", "Cube"}, {"primitives", {primitive}}});
        build.json["nodes"] = GJson::array({{{"mesh", 0}}});
        return writeSource(scratch, build.glb(), "lit_cube.glb");
    }

    bool hasAttribute(const GltfDocument& doc, const char* semantic){
        return doc.json()["meshes"][0]["primitives"][0]["attributes"].contains(semantic);
    }

    // the cooked normal at the vertex nearest `at`
    std::array<float, 3> normalAt(const GltfDocument& doc, const std::array<float, 3>& at){
        int components = 0;
        const std::vector<float> positions = floats(doc, attribute(doc, 0, 0, "POSITION"), components);
        const std::vector<float> normals = floats(doc, attribute(doc, 0, 0, "NORMAL"), components);
        size_t best = 0;
        float bestDistance = 1e30f;
        for (size_t v = 0; v + 2 < positions.size(); v += 3){
            const float d = std::fabs(positions[v] - at[0]) + std::fabs(positions[v + 1] - at[1]) + std::fabs(positions[v + 2] - at[2]);
            if (d < bestDistance){
                bestDistance = d;
                best = v;
            }
        }
        return {normals[best], normals[best + 1], normals[best + 2]};
    }

}

TEST(ModelCook, NormalsNone){
    ScratchDir scratch("model-cook-normals-none");
    const fs::path source = writeLitCube(scratch);
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.normals = ModelNormals::None;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    EXPECT_FALSE(hasAttribute(cooked.doc, "NORMAL")) << "None writes no normals";
    EXPECT_FALSE(hasAttribute(cooked.doc, "TANGENT")) << "tangents need normals";
    EXPECT_TRUE(hasAttribute(cooked.doc, "POSITION"));
    // the dropped accessors keep their indices, without bytes
    ASSERT_EQ(cooked.doc.json()["accessors"].size(), original.json()["accessors"].size());
    const size_t normal = original.json()["meshes"][0]["primitives"][0]["attributes"]["NORMAL"].get<size_t>();
    EXPECT_FALSE(cooked.doc.json()["accessors"][normal].contains("bufferView"));
    EXPECT_EQ(structure(cooked.doc.json()), structure(original.json()));

    // Tangents None keeps the normals
    settings.normals = ModelNormals::Import;
    settings.tangents = ModelTangents::None;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    EXPECT_TRUE(hasAttribute(cooked.doc, "NORMAL"));
    EXPECT_FALSE(hasAttribute(cooked.doc, "TANGENT"));
}

TEST(ModelCook, AreaAndAngleWeighting){
    // a vertex shared by a large and a small face (one edge in common, 45 degrees apart)
    ScratchDir scratch("model-cook-weighting");
    GltfBuild build;
    const std::vector<float> corners = {0, 0, 0, 1, 0, 0, 3, 1, 0, 0, -1, -1};
    const std::vector<uint32_t> faces = {0, 1, 2, 1, 0, 3};
    GJson primitive = {{"attributes", {{"POSITION", build.addFloats(corners, 3, gltf::ARRAY_BUFFER, true)}}},
                       {"indices", build.addIndices(faces, gltf::UNSIGNED_SHORT)}};
    build.json["meshes"].push_back({{"name", "Fold"}, {"primitives", {primitive}}});
    build.json["nodes"] = GJson::array({{{"mesh", 0}}});
    const fs::path source = writeSource(scratch, build.glb());

    // the reference: each face's unit normal times its area (and its angle at the vertex)
    auto reference = [](bool withAngle){
        const double n1[3] = {0, 0, 1}, n2[3] = {0, -0.70710678, 0.70710678};
        const double area1 = 0.5, area2 = 0.70710678;
        const double angle1 = std::acos(3.0 / std::sqrt(10.0)), angle2 = 3.14159265358979 / 2.0;
        const double w1 = area1 * (withAngle ? angle1 : 1.0), w2 = area2 * (withAngle ? angle2 : 1.0);
        double n[3];
        for (int c = 0; c < 3; c++) n[c] = n1[c] * w1 + n2[c] * w2;
        const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        return std::array<float, 3>{(float)(n[0] / length), (float)(n[1] / length), (float)(n[2] / length)};
    };
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.normals = ModelNormals::Calculate;
    settings.smoothingAngle = 180.0f;
    for (NormalsWeighting weighting : {NormalsWeighting::AreaAndAngle, NormalsWeighting::Area}){
        settings.normalsWeighting = weighting;
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, settings, cooked));
        const std::array<float, 3> expected = reference(weighting == NormalsWeighting::AreaAndAngle);
        const std::array<float, 3> normal = normalAt(cooked.doc, {0, 0, 0});
        for (int c = 0; c < 3; c++)
            EXPECT_NEAR(normal[c], expected[c], 1e-4f) << normalsWeightingName(weighting) << " component " << c;
    }
    // a section without the key keeps the earlier calculation, which is neither
    settings.normalsWeighting.reset();
    Cooked legacy;
    ASSERT_TRUE(cookModel(source, settings, legacy));
    const std::array<float, 3> before = normalAt(legacy.doc, {0, 0, 0});
    EXPECT_GT(std::fabs(before[1] - reference(true)[1]), 1e-3f);
}

TEST(ModelCook, SmoothingGroupsFromFbx){
    // the FBX cube with one smoothing group on every face: smooth, whatever the angle says
    ScratchDir scratch("model-cook-smoothing-groups");
    std::ifstream in(fs::path(JASPER_TEST_FIXTURES_DIR) / "rigged_cube.fbx", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string layer = "\t\tLayer: 0 {";
    ASSERT_NE(text.find(layer), std::string::npos);
    auto withMasks = [&](const std::string& masks){
        std::string out = text;
        out.insert(out.find(layer), "\t\tLayerElementSmoothing: 0 {\n\t\t\tVersion: 102\n\t\t\tName: \"\"\n"
                                    "\t\t\tMappingInformationType: \"ByPolygon\"\n\t\t\tReferenceInformationType: \"Direct\"\n"
                                    "\t\t\tSmoothing: *6 {\n\t\t\t\ta: " + masks + "\n\t\t\t}\n\t\t}\n");
        return out;
    };
    const fs::path assets = scratch.path / "assets";
    const fs::path fbx = assets / "cube.fbx";
    const fs::path glb = scratch.path / "imported" / "cube.fbx.glb";
    fs::create_directories(assets);
    std::ofstream(fs::path(fbx.string() + ".meta")) << "import:\n  modelImporter:\n    version: 1\n    smoothnessSource: from_smoothing_groups\n";
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.normals = ModelNormals::Calculate;
    settings.smoothingAngle = 0.0f;
    settings.smoothnessSource = SmoothnessSource::FromSmoothingGroups;
    auto cookedNormals = [&](const std::string& masks){
        std::ofstream(fbx, std::ios::binary | std::ios::trunc) << withMasks(masks);
        const FbxImporter::Result result = FbxImporter::import(fbx, glb, assets, true);
        EXPECT_TRUE(result.success) << result.error;
        Cooked cooked;
        EXPECT_TRUE(cookModel(glb, settings, cooked));
        EXPECT_FALSE(hasAttribute(cooked.doc, "_SMOOTHING_GROUP")) << "the groups are the cook's input, never shipped";
        int components = 0;
        std::set<std::array<long, 3>> directions;
        const std::vector<float> normals = floats(cooked.doc, attribute(cooked.doc, 0, 0, "NORMAL"), components);
        for (size_t v = 0; v + 2 < normals.size(); v += 3)
            directions.insert({std::lround(normals[v] * 100), std::lround(normals[v + 1] * 100), std::lround(normals[v + 2] * 100)});
        return directions;
    };
    // one group: a normal per corner (the cube's eight diagonals)
    const std::set<std::array<long, 3>> smooth = cookedNormals("1,1,1,1,1,1");
    EXPECT_EQ(smooth.size(), 8u);
    for (const auto& d : smooth) EXPECT_EQ(std::abs(d[0]), 58) << "a diagonal";
    // no smooth face: flat, the six axes
    EXPECT_EQ(cookedNormals("0,0,0,0,0,0").size(), 6u);

    // a glTF has no smoothing groups: the angle decides, and the record says so
    settings.smoothnessSource = SmoothnessSource::PreferSmoothingGroups;
    Cooked gltfCooked;
    ASSERT_TRUE(cookModel(writeLitCube(scratch), settings, gltfCooked));
    EXPECT_NE(std::find_if(gltfCooked.record.warnings.begin(), gltfCooked.record.warnings.end(),
        [](const std::string& w){ return w.find("no smoothing groups") != std::string::npos; }), gltfCooked.record.warnings.end());
}

// ---------------------------------------------------------------- Model Audit surface checks (#585, #376)

namespace {

    // a 16-sided tube's side (no caps): its two rims are open; `flat` gives each side face its own
    // normal (faceted), else every corner the radial one (smooth)
    fs::path writeTube(const ScratchDir& scratch, bool flat, const std::string& name){
        GltfBuild build;
        std::vector<float> positions, normals;
        std::vector<uint32_t> indices;
        constexpr int sides = 16;
        for (int i = 0; i < sides; i++){
            // (the last side ends on the first side's corners, bit for bit)
            const float a0 = 6.2831853f * (float)i / sides, a1 = 6.2831853f * (float)((i + 1) % sides) / sides;
            const float mid = 6.2831853f * ((float)i + 0.5f) / sides;
            const uint32_t base = (uint32_t)(positions.size() / 3);
            const std::pair<float, float> corners[4] = {{a0, 0.0f}, {a1, 0.0f}, {a1, 1.0f}, {a0, 1.0f}};
            for (const auto& [angle, y] : corners){
                positions.insert(positions.end(), {std::cos(angle), y, std::sin(angle)});
                const float n = flat ? mid : angle;
                normals.insert(normals.end(), {std::cos(n), 0.0f, std::sin(n)});
            }
            indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        }
        GJson primitive = {{"attributes", {{"POSITION", build.addFloats(positions, 3, gltf::ARRAY_BUFFER, true)},
                                           {"NORMAL", build.addFloats(normals, 3, gltf::ARRAY_BUFFER)}}},
                           {"indices", build.addIndices(indices, gltf::UNSIGNED_SHORT)}};
        build.json["meshes"].push_back({{"name", "Tube"}, {"primitives", {primitive}}});
        build.json["nodes"] = GJson::array({{{"mesh", 0}}});
        return writeSource(scratch, build.glb(), name);
    }

}

TEST(ModelCook, RecordsOpenEdgesAndFacetedNormals){
    ScratchDir scratch("model-cook-surface");
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.smoothingAngle = 60.0f;
    Cooked cooked;

    // a closed cube of 24 corners (hard 90 degree edges: none soft): nothing to report
    ASSERT_TRUE(cookModel(writeLitCube(scratch), settings, cooked));
    EXPECT_TRUE(cooked.record.openMeshes.empty());
    EXPECT_TRUE(cooked.record.facetedMeshes.empty());

    // a flat shaded tube: two open rims of 16 edges, its 16 soft edges all drawn hard
    const fs::path flat = writeTube(scratch, true, "flat_tube.glb");
    ASSERT_TRUE(cookModel(flat, settings, cooked));
    // its rims span about its whole side (a short pipe): open by design, no hole
    ASSERT_EQ(cooked.record.openMeshes.size(), 1u);
    const auto& tube = cooked.record.openMeshes.front();
    // Equal-length loops can be reported in either order.
    EXPECT_TRUE(tube == "Tube: 32 open edges in 2 loops, at its bottom (y 0); at its top (y 1)" ||
                tube == "Tube: 32 open edges in 2 loops, at its top (y 1); at its bottom (y 0)") << tube;
    EXPECT_TRUE(cooked.record.holedMeshes.empty());
    EXPECT_EQ(cooked.record.facetedMeshes, std::vector<std::string>{"Tube: 16 of 16 soft edges drawn hard"});
    // the record keeps them
    ModelCookRecord read;
    cooked.record.key = "k";
    ASSERT_TRUE(ModelCookRecord::fromJson(cooked.record.toJson(), read));
    EXPECT_EQ(read.openMeshes, cooked.record.openMeshes);
    EXPECT_EQ(read.facetedMeshes, cooked.record.facetedMeshes);
    EXPECT_EQ(read.holedMeshes, cooked.record.holedMeshes);

    // Normals Calculate makes its own: nothing faceted to tell
    ResolvedModelSettings calculate = settings;
    calculate.normals = ModelNormals::Calculate;
    ASSERT_TRUE(cookModel(flat, calculate, cooked));
    EXPECT_TRUE(cooked.record.facetedMeshes.empty());
    EXPECT_EQ(cooked.record.openMeshes.size(), 1u);

    // the smooth tube's soft edges share their normals
    ASSERT_TRUE(cookModel(writeTube(scratch, false, "smooth_tube.glb"), settings, cooked));
    EXPECT_TRUE(cooked.record.facetedMeshes.empty());

    // three lone triangles whose primitives share their index accessor: measured too, as the file has them
    GltfBuild apart;
    const size_t shared = apart.addIndices({0, 1, 2}, gltf::UNSIGNED_SHORT);
    GJson primitives = GJson::array();
    for (int p = 0; p < 3; p++){
        const float x = 10.0f * (float)p;
        primitives.push_back({{"attributes", {{"POSITION", apart.addFloats({x, 0, 0, x + 1, 0, 0, x, 1, 0}, 3, gltf::ARRAY_BUFFER, true)}}},
                              {"indices", shared}});
    }
    apart.json["meshes"].push_back({{"name", "Apart"}, {"primitives", primitives}});
    apart.json["nodes"] = GJson::array({{{"mesh", 0}}});
    ASSERT_TRUE(cookModel(writeSource(scratch, apart.glb(), "apart.glb"), settings, cooked));
    ASSERT_EQ(cooked.record.openMeshes.size(), 1u);
    EXPECT_EQ(cooked.record.openMeshes[0].rfind("Apart: 9 open edges in 3 loops, around x 0..1, y 0..1, z 0..0;", 0), 0u) << cooked.record.openMeshes[0];

    // a kit pillar without its top cap (#585): the hole is recorded as one
    GltfBuild pillar;
    std::vector<float> positions;
    std::vector<uint32_t> indices;
    for (int i = 0; i < 16; i++){
        const float a0 = 6.2831853f * (float)i / 16, a1 = 6.2831853f * (float)((i + 1) % 16) / 16;
        const uint32_t base = (uint32_t)(positions.size() / 3);
        positions.insert(positions.end(), {0.5f * std::cos(a0), 0.0f, 0.5f * std::sin(a0), 0.5f * std::cos(a1), 0.0f, 0.5f * std::sin(a1),
                                           0.5f * std::cos(a1), 4.0f, 0.5f * std::sin(a1), 0.5f * std::cos(a0), 4.0f, 0.5f * std::sin(a0)});
        indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        // the bottom cap's slice
        positions.insert(positions.end(), {0.0f, 0.0f, 0.0f});
        indices.insert(indices.end(), {base + 4, base, base + 1});
    }
    GJson pillarPrimitive = {{"attributes", {{"POSITION", pillar.addFloats(positions, 3, gltf::ARRAY_BUFFER, true)}}},
                             {"indices", pillar.addIndices(indices, gltf::UNSIGNED_SHORT)}};
    pillar.json["meshes"].push_back({{"name", "Pillar"}, {"primitives", {pillarPrimitive}}});
    pillar.json["nodes"] = GJson::array({{{"mesh", 0}}});
    ASSERT_TRUE(cookModel(writeSource(scratch, pillar.glb(), "pillar.glb"), settings, cooked));
    EXPECT_EQ(cooked.record.openMeshes, std::vector<std::string>{"Pillar: 16 open edges in 1 loop, at its top (y 4)"});
    EXPECT_EQ(cooked.record.holedMeshes, cooked.record.openMeshes);
}

namespace {

    // triangle soups (three floats a corner) for the open-surface rule; a corner is computed from
    // its integer coordinates alone, so shared corners are the same bits
    using Soup = std::vector<float>;
    using Point = std::array<float, 3>;

    void triangle(Soup& soup, const Point& a, const Point& b, const Point& c){
        for (const Point* p : {&a, &b, &c})
            soup.insert(soup.end(), p->begin(), p->end());
    }

    void quad(Soup& soup, const Point& a, const Point& b, const Point& c, const Point& d){
        triangle(soup, a, b, c);
        triangle(soup, a, c, d);
    }

    // a grid of n x n quads over [0, size]^2 in x and z, y from `height`
    Soup grid(int n, float size, const std::function<float(float, float)>& height){
        Soup soup;
        auto at = [&](int i, int j) -> Point {
            const float x = size * (float)i / (float)n, z = size * (float)j / (float)n;
            return {x, height(x, z), z};
        };
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++)
                quad(soup, at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i + 1, j));
        return soup;
    }

    // a 16-sided pillar of radius 0.5 from y 0 to 4, with the caps asked for
    Soup pillar(bool top, bool bottom){
        Soup soup;
        auto rim = [](int i, float y) -> Point {
            const float angle = 6.2831853f * (float)(i % 16) / 16.0f;
            return {0.5f * std::cos(angle), y, 0.5f * std::sin(angle)};
        };
        for (int i = 0; i < 16; i++){
            quad(soup, rim(i, 0.0f), rim(i, 4.0f), rim(i + 1, 4.0f), rim(i + 1, 0.0f));
            if (top) triangle(soup, {0.0f, 4.0f, 0.0f}, rim(i + 1, 4.0f), rim(i, 4.0f));
            if (bottom) triangle(soup, {0.0f, 0.0f, 0.0f}, rim(i, 0.0f), rim(i + 1, 0.0f));
        }
        return soup;
    }

    // a unit cube's faces; without `lid` its +Y face is missing (a crate without its lid)
    Soup box(bool lid){
        Soup soup;
        const Point p[8] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
        quad(soup, p[0], p[3], p[2], p[1]);
        quad(soup, p[4], p[5], p[6], p[7]);
        quad(soup, p[0], p[1], p[5], p[4]);
        quad(soup, p[1], p[2], p[6], p[5]);
        quad(soup, p[0], p[4], p[7], p[3]);
        if (lid) quad(soup, p[3], p[7], p[6], p[2]);
        return soup;
    }

    // a UV sphere of radius 1 (12 rings, 16 segments, fans at the poles) less its first triangle
    Soup sphereLessATriangle(){
        Soup soup;
        constexpr int rings = 12, segments = 16;
        auto at = [](int ring, int segment) -> Point {
            if (ring == 0) return {0.0f, 1.0f, 0.0f};
            if (ring == rings) return {0.0f, -1.0f, 0.0f};
            const float polar = 3.14159265f * (float)ring / rings, azimuth = 6.2831853f * (float)(segment % segments) / segments;
            return {std::sin(polar) * std::cos(azimuth), std::cos(polar), std::sin(polar) * std::sin(azimuth)};
        };
        for (int r = 0; r < rings; r++)
            for (int s = 0; s < segments; s++){
                if (r > 0) triangle(soup, at(r, s), at(r, s + 1), at(r + 1, s + 1));
                if (r < rings - 1) triangle(soup, at(r, s), at(r + 1, s + 1), at(r + 1, s));
            }
        soup.erase(soup.begin(), soup.begin() + 9);
        return soup;
    }

}

// The Model Audit's open-surface rule (#585), one for cooked models and OBJ files: a hole in a
// closed shape is a warning, a sheet open by design is information. Each shape with what it
// should read as, and where the line says the loops are.
TEST(ModelCook, OpenSurfacesTellHolesFromSheets){
    struct Shape { const char* name; Soup soup; size_t openEdges; size_t loops; bool holed; const char* where; };
    const std::vector<Shape> shapes = {
        // flat: its one loop spans all of it
        {"plane", grid(4, 2.0f, [](float, float){ return 0.0f; }), 16, 1, false, nullptr},
        // a wall quad drawn from one side
        {"wall", [](){ Soup s; quad(s, {0, 0, 0}, {4, 0, 0}, {4, 3, 0}, {0, 3, 0}); return s; }(), 4, 1, false, nullptr},
        // two crossed quads that share no corner: a loop each, each spanning its quad
        {"card", [](){ Soup s; quad(s, {-1, 0, 0}, {1, 0, 0}, {1, 2, 0}, {-1, 2, 0}); quad(s, {0, 0, -1}, {0, 0, 1}, {0, 2, 1}, {0, 2, -1}); return s; }(),
         8, 2, false, nullptr},
        // a bent sheet: its loop spans its projection, most of its area
        {"leaf", grid(6, 1.0f, [](float x, float){ return 0.3f * (x - 0.5f) * (x - 0.5f); }), 24, 1, false, nullptr},
        // a heightfield patch with a hill: its rim spans the ground under it
        {"terrain", grid(8, 10.0f, [](float x, float z){ return 2.0f * std::exp(-((x - 5.0f) * (x - 5.0f) + (z - 5.0f) * (z - 5.0f)) / 8.0f); }),
         32, 1, false, nullptr},
        // a crate without its lid: a missing face of a closed shape, a fifth of it; open by design
        // only when its inside is modelled, which then closes it, so a warning
        {"crate without its lid", box(false), 4, 1, true, "at its top (y 1)"},
        {"closed pillar", pillar(true, true), 0, 0, false, nullptr},
        {"pillar without its top cap", pillar(false, true), 16, 1, true, "at its top (y 4)"},
        // open bases are the norm in kit meshes (the face on the floor is never seen; a hole a
        // player sees is on a side or on top): information, its line saying it is the bottom
        {"pillar without its bottom cap", pillar(true, false), 16, 1, false, "at its bottom (y 0)"},
        // both caps missing: the top is a hole whatever the bottom is
        {"pillar without its caps", pillar(false, false), 32, 2, true, "at its top (y 4)"},
        // a slab without its bottom and its two ends: one rim from the floor up its ends, no base
        {"wall without its bottom and ends", [](){
             Soup s;
             quad(s, {0, 0, 0}, {0, 3, 0}, {4, 3, 0}, {4, 0, 0});
             quad(s, {0, 0, 0.2f}, {4, 0, 0.2f}, {4, 3, 0.2f}, {0, 3, 0.2f});
             quad(s, {0, 3, 0}, {0, 3, 0.2f}, {4, 3, 0.2f}, {4, 3, 0});
             return s; }(), 8, 1, true, "around x 0..4, y 0..3, z 0..0.2"},
        {"sphere less a triangle", sphereLessATriangle(), 3, 1, true, nullptr},
    };
    for (const Shape& shape : shapes){
        const MeshSurfaceStats stats = ModelCooker::measureSurface(shape.soup, {}, 60.0f);
        EXPECT_EQ(stats.openEdges, shape.openEdges) << shape.name;
        EXPECT_EQ(stats.loops.size(), shape.loops) << shape.name;
        EXPECT_EQ(stats.holed(), shape.holed) << shape.name;
        if (shape.openEdges == 0)
            continue;
        const std::string line = ModelCooker::openSurfaceLine("Mesh", stats);
        EXPECT_EQ(line.rfind("Mesh: " + std::to_string(shape.openEdges) + " open edges in " + std::to_string(shape.loops) + " loop", 0), 0u) << line;
        if (shape.where){
            EXPECT_NE(line.find(shape.where), std::string::npos) << shape.name << ": " << line;
        }
    }
}

// ---------------------------------------------------------------- Scale Factor (#95)

TEST(ModelCook, ScaleFactorScalesPositionsTranslationsBindsAndKeys){
    ScratchDir scratch("model-cook-scale");
    GltfBuild build;
    const std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    GJson primitive = {{"attributes", {{"POSITION", build.addFloats(positions, 3, gltf::ARRAY_BUFFER, true)}}},
                       {"indices", build.addIndices({0, 1, 2}, gltf::UNSIGNED_SHORT)}};
    primitive["targets"] = GJson::array({{{"POSITION", build.addFloats({0, 0.5f, 0, 0, 0.5f, 0, 0, 0.5f, 0}, 3, gltf::ARRAY_BUFFER, true)}}});
    const std::vector<uint16_t> joints(12, 0);
    const size_t jointView = build.addView(joints.data(), joints.size() * 2, gltf::ARRAY_BUFFER);
    primitive["attributes"]["JOINTS_0"] = build.addAccessor(jointView, gltf::UNSIGNED_SHORT, 3, "VEC4");
    primitive["attributes"]["WEIGHTS_0"] = build.addFloats({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, 4, gltf::ARRAY_BUFFER);
    build.json["meshes"].push_back({{"name", "Tri"}, {"primitives", {primitive}}, {"weights", {0.0}}});
    // the bone's inverse bind: a quarter turn about z, then down 2
    const size_t bind = build.addFloats({0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -2, 0, 1}, 16, 0);
    build.json["accessors"][bind]["type"] = "MAT4";
    build.json["accessors"][bind]["count"] = 1;
    const float turn = 0.70710678f;
    build.json["nodes"] = GJson::array({
        {{"name", "Root"}, {"matrix", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 3, 0, 0, 1}}, {"children", {1, 2}}},
        {{"name", "Tri"}, {"mesh", 0}, {"skin", 0}, {"translation", {0.0, 1.0, 0.0}}},
        {{"name", "Bone"}, {"translation", {0.0, 2.0, 0.0}}, {"rotation", {0.0, 0.0, turn, turn}}, {"scale", {2.0, 2.0, 2.0}}}});
    build.json["skins"] = GJson::array({{{"joints", {2}}, {"inverseBindMatrices", bind}}});
    const size_t times = build.addFloats({0.0f, 1.0f}, 1, 0, true);
    const size_t moves = build.addFloats({0, 2, 0, 0, 4, 0}, 3, 0);
    const size_t turns = build.addFloats({0, 0, 0, 1, 0, 0, turn, turn}, 4, 0);
    build.json["animations"] = GJson::array({{{"name", "Lift"},
        {"samplers", {{{"input", times}, {"output", moves}, {"interpolation", "LINEAR"}}, {{"input", times}, {"output", turns}, {"interpolation", "LINEAR"}}}},
        {"channels", {{{"sampler", 0}, {"target", {{"node", 2}, {"path", "translation"}}}}, {{"sampler", 1}, {"target", {{"node", 2}, {"path", "rotation"}}}}}}}});
    build.json["scenes"] = GJson::array({{{"nodes", {0}}}});
    build.json["scene"] = 0;
    const fs::path source = writeSource(scratch, build.glb(), "scaled.glb");

    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Off);
    settings.scaleFactor = 2.0f;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    const GJson& root = cooked.doc.json();
    int components = 0;
    auto expectFloats = [&](size_t accessor, const std::vector<float>& expected, const char* what){
        const std::vector<float> values = floats(cooked.doc, accessor, components);
        ASSERT_EQ(values.size(), expected.size()) << what;
        for (size_t i = 0; i < values.size(); i++)
            EXPECT_NEAR(values[i], expected[i], 1e-6f) << what << " " << i;
    };
    expectFloats(attribute(cooked.doc, 0, 0, "POSITION"), {0, 0, 0, 2, 0, 0, 0, 2, 0}, "positions");
    expectFloats(root["meshes"][0]["primitives"][0]["targets"][0]["POSITION"].get<size_t>(), {0, 1, 0, 0, 1, 0, 0, 1, 0}, "morph deltas");
    EXPECT_EQ(root["accessors"][attribute(cooked.doc, 0, 0, "POSITION")]["max"], GJson({2.0, 2.0, 0.0}));
    // node translations; rotations and the nodes' own scales stay
    EXPECT_DOUBLE_EQ(root["nodes"][0]["matrix"][12].get<double>(), 6.0);
    EXPECT_DOUBLE_EQ(root["nodes"][0]["matrix"][0].get<double>(), 1.0);
    EXPECT_EQ(root["nodes"][1]["translation"], GJson({0.0, 2.0, 0.0}));
    EXPECT_EQ(root["nodes"][2]["translation"], GJson({0.0, 4.0, 0.0}));
    EXPECT_EQ(root["nodes"][2]["scale"], GJson({2.0, 2.0, 2.0}));
    EXPECT_NEAR(root["nodes"][2]["rotation"][3].get<double>(), turn, 1e-6);
    // the inverse bind's translation, not its turn; translation keys, not rotation keys
    expectFloats(bind, {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, -4, 0, 1}, "inverse bind");
    expectFloats(moves, {0, 4, 0, 0, 8, 0}, "translation keys");
    expectFloats(turns, {0, 0, 0, 1, 0, 0, turn, turn}, "rotation keys");
    EXPECT_EQ(structure(root), structure(GltfDocument::Json::parse(std::string(build.json.dump()))));

    // 1 is the file's size and the key it always had; another factor is another cook
    ResolvedModelSettings plain = settings;
    plain.scaleFactor = 1.0f;
    EXPECT_EQ(plain.canonical().find("scaleFactor"), std::string::npos);
    EXPECT_NE(plain.canonical(), settings.canonical());
    Cooked unscaled;
    ASSERT_TRUE(cookModel(source, plain, unscaled));
    EXPECT_EQ(unscaled.doc.json()["nodes"][2]["translation"], GJson({0.0, 2.0, 0.0}));
}

TEST(ModelCook, CookKeepsCollapsedRootMarker){
    // Collapse Single Root (spec S94 F51): the scene extra that makes the FBX's one top node the
    // Model's own GameObject ships in every cook, so a game places the model as the editor does
    ScratchDir scratch("model-cook-collapsed-root");
    GltfBuild build;
    GJson primitive = {{"attributes", {{"POSITION", build.addFloats({0, 0, 0, 1, 0, 0, 0, 1, 0}, 3, gltf::ARRAY_BUFFER, true)}}},
                       {"indices", build.addIndices({0, 1, 2}, gltf::UNSIGNED_SHORT)}};
    build.json["meshes"].push_back({{"name", "Tri"}, {"primitives", {primitive}}});
    build.json["nodes"] = GJson::array({{{"name", "Toilet"}, {"mesh", 0}, {"translation", {0.0, 0.9, 0.0}}, {"children", {1}}},
                                        {{"name", "Lid"}, {"mesh", 0}, {"translation", {0.0, 0.5, 0.0}}}});
    build.json["scenes"] = GJson::array({{{"nodes", {0}}, {"extras", {{"jasperengineModelRoot", true}}}}});
    build.json["scene"] = 0;
    const fs::path source = writeSource(scratch, build.glb(), "collapsed.glb");

    struct Case { const char* name; ResolvedModelSettings settings; };
    std::vector<Case> cases = {{"lossless", modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless)},
                               {"medium", modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Medium, GenerateLods::Automatic)},
                               {"off", modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Off)}};
    cases.push_back({"scaled", modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Off)});
    cases.back().settings.scaleFactor = 0.5f;
    for (const Case& c : cases){
        SCOPED_TRACE(c.name);
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, c.settings, cooked));
        const GJson& scenes = cooked.doc.json()["scenes"];
        ASSERT_EQ(scenes.size(), 1u);
        ASSERT_TRUE(scenes[0].contains("extras")) << scenes.dump();
        EXPECT_EQ(scenes[0]["extras"].value("jasperengineModelRoot", false), true) << scenes.dump();

        // the cooked file loads as the editor loads the import: the Model is the Toilet
        const fs::path file = writeSource(scratch, cooked.glb, std::string("cooked_") + std::to_string(&c - cases.data()) + ".glb");
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(true);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
        const float height = 0.9f * c.settings.scaleFactor;
        EXPECT_NEAR(scene.getComponent<Transform>(model.getEntity()).position.y, height, 1e-4f) << "the Toilet's own position is the Model's";
        bool lidUnderModel = false;
        for (Entity child : anim::getChildren(&scene, model.getEntity()))
            lidUnderModel = lidUnderModel || scene.getEntityName(child) == "Lid";
        EXPECT_TRUE(lidUnderModel) << "the Toilet's child hangs from the Model";
    }
}

TEST(ModelCook, TangentsCalculateMikkt){
    // a quad facing +Z, u along +X and the glTF v (down the image) along -Y
    ScratchDir scratch("model-cook-tangents");
    GltfBuild build;
    const std::vector<float> positions = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
    const std::vector<float> normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> uvs = {0, 1, 1, 1, 1, 0, 0, 0};
    GJson primitive = {{"attributes", {{"POSITION", build.addFloats(positions, 3, gltf::ARRAY_BUFFER, true)},
                                       {"NORMAL", build.addFloats(normals, 3, gltf::ARRAY_BUFFER)},
                                       {"TEXCOORD_0", build.addFloats(uvs, 2, gltf::ARRAY_BUFFER)}}},
                       {"indices", build.addIndices({0, 1, 2, 0, 2, 3}, gltf::UNSIGNED_SHORT)}};
    build.json["meshes"].push_back({{"name", "Quad"}, {"primitives", {primitive}}});
    build.json["nodes"] = GJson::array({{{"mesh", 0}}});
    const fs::path source = writeSource(scratch, build.glb());
    ResolvedModelSettings settings = modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Lossless);
    settings.tangents = ModelTangents::Calculate;
    Cooked cooked;
    ASSERT_TRUE(cookModel(source, settings, cooked));
    ASSERT_TRUE(hasAttribute(cooked.doc, "TANGENT"));
    int components = 0;
    const std::vector<float> tangents = floats(cooked.doc, attribute(cooked.doc, 0, 0, "TANGENT"), components);
    ASSERT_EQ(components, 4);
    ASSERT_EQ(tangents.size(), 16u);
    for (size_t v = 0; v < tangents.size(); v += 4){
        EXPECT_NEAR(tangents[v], 1.0f, 1e-4f);
        EXPECT_NEAR(tangents[v + 1], 0.0f, 1e-4f);
        EXPECT_NEAR(tangents[v + 2], 0.0f, 1e-4f);
        // the bitangent (cross(normal, tangent) * w) runs along v: -Y
        EXPECT_EQ(tangents[v + 3], -1.0f);
    }
}

TEST(ModelCook, CooksAreDeterministicAndCachedByContent){
    ScratchDir scratch("model-cook-cache");
    const fs::path source = writeSource(scratch, makeTestModel(10, false));
    Cooked a, b;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Medium, GenerateLods::Automatic), a));
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Medium, GenerateLods::Automatic), b));
    EXPECT_EQ(a.glb, b.glb);

    ModelCookCache cache;
    cache.open(scratch.path / "cache", 1ull << 30);
    ModelCookRequest request;
    request.source = source;
    request.assetPath = "model.glb";
    const ModelCookResult first = ModelCooker::cook(cache, request, nullptr);
    ASSERT_TRUE(first.ok) << first.error;
    EXPECT_FALSE(first.cacheHit);
    const ModelCookResult second = ModelCooker::cook(cache, request, nullptr);
    ASSERT_TRUE(second.ok) << second.error;
    EXPECT_TRUE(second.cacheHit);
    EXPECT_EQ(first.key, second.key);
    EXPECT_EQ(second.record.diskBytes, first.record.diskBytes);
    // a renamed copy: the same artifact
    const fs::path copy = scratch.path / "renamed.glb";
    fs::copy_file(source, copy);
    ModelCookRequest renamed = request;
    renamed.source = copy;
    std::string key, error;
    ASSERT_TRUE(ModelCooker::planKey(cache, renamed, key, error)) << error;
    EXPECT_EQ(key, first.key);
    // another family, other settings, other blended submeshes: other keys
    ModelCookRequest mobile = request;
    mobile.family = ModelFamily::Mobile;
    ASSERT_TRUE(ModelCooker::planKey(cache, mobile, key, error));
    EXPECT_NE(key, first.key);
    ModelCookRequest high = request;
    high.settings.meshCompression = MeshCompression::High;
    ASSERT_TRUE(ModelCooker::planKey(cache, high, key, error));
    EXPECT_NE(key, first.key);
    ModelCookRequest blended = request;
    blended.blended = {{0, 0}};
    ASSERT_TRUE(ModelCooker::planKey(cache, blended, key, error));
    EXPECT_NE(key, first.key);
    cache.close();
}

TEST(ModelCook, AFileItCannotRewriteShipsAsItIsAndAnUnreadExtensionFails){
    ScratchDir scratch("model-cook-foreign");
    std::vector<uint8_t> bytes = makeTestModel(6, true);
    GltfDocument doc;
    std::string error;
    ASSERT_TRUE(doc.loadMemory(bytes, scratch.path, "model.glb", error)) << error;
    GJson root = doc.json();
    root["meshes"][0]["primitives"][0]["extensions"] = {{"VENDOR_blob", {{"bufferView", 0}}}};
    const fs::path foreign = writeSource(scratch, GltfDocument::writeGlb(root, doc.getBuffers()[0]), "foreign.glb");
    Cooked cooked;
    ASSERT_TRUE(cookModel(foreign, ResolvedModelSettings(), cooked));
    EXPECT_TRUE(cooked.record.passThrough);
    std::ifstream in(foreign, std::ios::binary);
    const std::vector<uint8_t> original((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(cooked.glb, original);
    ASSERT_FALSE(cooked.record.warnings.empty());
    EXPECT_NE(cooked.record.warnings[0].find("VENDOR_blob"), std::string::npos) << cooked.record.warnings[0];

    // a required extension the engine does not read: the cook fails with the loader's Error,
    // and its record keeps the finding (R5)
    root = doc.json();
    root["extensionsRequired"] = GJson::array({"VENDOR_required_test"});
    root["extensionsUsed"] = GJson::array({"VENDOR_required_test"});
    const fs::path unread = writeSource(scratch, GltfDocument::writeGlb(root, doc.getBuffers()[0]), "unread.glb");
    const ::testing::AssertionResult refused = cookModel(unread, ResolvedModelSettings(), cooked);
    ASSERT_FALSE(refused);
    EXPECT_NE(std::string(refused.message()).find("VENDOR_required_test"), std::string::npos) << refused.message();
    const std::string blocking = ModelSourceDecode::blockingError(cooked.record.diagnostics);
    EXPECT_NE(blocking.find("VENDOR_required_test"), std::string::npos) << blocking;

    // Draco listed but used by no primitive: dropped, a player has nothing to decode
    root = doc.json();
    root["extensionsRequired"] = GJson::array({"KHR_draco_mesh_compression"});
    root["extensionsUsed"] = GJson::array({"KHR_draco_mesh_compression"});
    const fs::path listed = writeSource(scratch, GltfDocument::writeGlb(root, doc.getBuffers()[0]), "listed.glb");
    ASSERT_TRUE(cookModel(listed, ResolvedModelSettings(), cooked));
    const std::vector<std::string> left = cooked.doc.requiredExtensions();
    EXPECT_EQ(std::find(left.begin(), left.end(), "KHR_draco_mesh_compression"), left.end());
    EXPECT_TRUE(ModelSourceDecode::blockingError(cooked.record.diagnostics).empty());
}

TEST(ModelCook, ReadsMeshoptCompressedSourcesAndRejectsCorruptStreams){
    ScratchDir scratch("model-cook-meshopt-source");
    const fs::path source = writeSource(scratch, makeTestModel(8, true));
    Cooked first;
    ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, MeshCompression::Medium), first));
    // the cook of a cook (gltfpack's files take the same path): the same triangles again
    const fs::path cookedFile = writeSource(scratch, first.glb, "cooked.glb");
    Cooked second;
    ASSERT_TRUE(cookModel(cookedFile, modelCookSettingsOf(OptimizeMesh::Nothing, MeshCompression::Lossless), second));
    EXPECT_EQ(asSet(triangles(second.doc, 0, 0)), asSet(triangles(first.doc, 0, 0)));
    // a truncated stream: an error naming the bufferView, never the decoder's assert
    GJson root = first.doc.json();
    for (GJson& view : root["bufferViews"]){
        if (!view.contains("extensions")) continue;
        GJson& ext = view["extensions"]["KHR_meshopt_compression"];
        ext["byteLength"] = std::max<size_t>(1, ext["byteLength"].get<size_t>() / 3);
        break;
    }
    const fs::path broken = writeSource(scratch, GltfDocument::writeGlb(root, first.doc.getBuffers()[0]), "broken.glb");
    GltfDocument doc;
    std::string error;
    EXPECT_FALSE(doc.load(broken, error));
    EXPECT_NE(error.find("bufferView"), std::string::npos) << error;
    root = first.doc.json();
    for (GJson& view : root["bufferViews"]){
        if (!view.contains("extensions")) continue;
        view["extensions"]["KHR_meshopt_compression"]["byteStride"] = 300;
        break;
    }
    const fs::path stride = writeSource(scratch, GltfDocument::writeGlb(root, first.doc.getBuffers()[0]), "stride.glb");
    EXPECT_FALSE(doc.load(stride, error));
    EXPECT_NE(error.find("byteStride 300"), std::string::npos) << error;
}

TEST(ModelCookBench, HundredThousandTrianglesUnderTwoSeconds){
    // S53 R28: a 100k-triangle model cooks in under 2 s on one build-server core, then loads
    // and normalizes as fast as its source. The benchmark run enforces both budgets.
    ScratchDir scratch("model-cook-bench");
    GltfBuild build;
    GridOptions grid;
    grid.quads = 224;      // 100,352 triangles
    grid.welded = false;
    // the primitive first: adding its accessors may move the JSON that holds "meshes"
    const GJson primitive = addGridPrimitive(build, grid);
    build.json["meshes"].push_back({{"name", "Terrain"}, {"primitives", GJson::array({primitive})}});
    build.json["nodes"] = GJson::array({{{"mesh", 0}}});
    const fs::path source = writeSource(scratch, build.glb());
    auto loadSeconds = [](const fs::path& file){
        double best = 1e9;
        for (int take = 0; take < 5; take++){
            const auto start = std::chrono::steady_clock::now();
            std::ifstream in(file, std::ios::binary);
            const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            tinygltf::Model model;
            tinygltf::TinyGLTF loader;
            std::string err, warn;
            const bool parsed = loader.LoadBinaryFromMemory(&model, &err, &warn, bytes.data(), (unsigned int)bytes.size(), "");
            GltfNormalizeResult result;
            const bool normalized = parsed && GltfNormalize::normalize(model, "bench", result);
            EXPECT_TRUE(normalized) << err << result.firstError();
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        return best;
    };
    const double sourceSeconds = loadSeconds(source);
    for (MeshCompression compression : {MeshCompression::Lossless, MeshCompression::Medium}){
        const auto start = std::chrono::steady_clock::now();
        Cooked cooked;
        ASSERT_TRUE(cookModel(source, modelCookSettingsOf(OptimizeMesh::Everything, compression, GenerateLods::Automatic), cooked));
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        EXPECT_EQ(cooked.record.after.triangles, 100352);
        std::printf("[bench] cook of 100,352 triangles (%s, LODs) %.3f s (cook %.0f ms; budget 2 s); %.2f MB -> %.2f MB\n",
                    meshCompressionName(compression), seconds, cooked.record.cookMs, cooked.record.sourceBytes / 1048576.0,
                    cooked.record.diskBytes / 1048576.0);
        if (perfSlack() > 0.0){
            EXPECT_LE(cooked.record.cookMs / 1000.0, 2.0 * perfSlack());
        }
        const fs::path file = writeSource(scratch, cooked.glb, std::string("cooked_") + meshCompressionName(compression) + ".glb");
        const double loadTime = loadSeconds(file);
        std::printf("[bench] load of 100,352 triangles: source %.1f ms, %s cook %.1f ms\n", sourceSeconds * 1000.0, meshCompressionName(compression), loadTime * 1000.0);
        if (perfSlack() > 0.0){
            EXPECT_LE(loadTime, sourceSeconds * perfSlack());
        }
    }
}

}  // namespace ModelCookTest_cpp
