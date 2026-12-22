// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/V1-vertex-colors.md R7, R9, R61, R62, R72, R73, R92, R100, D11, Table 2: what leaves the
// editor's vertex colors: the model cook's painted order in every family, the exported file without
// its editor section and the export's refusal of a stale target, Export as Model's COLOR_0 with
// split hard edges and its Replace in Scene step, Bake to Texture's pixels, the material warnings
// and channel uses, and the Inspector's rows.

#include "VertexColorTestScene.h"

#include "Catalog.h"
#include "asset/AssetFileWrite.h"
#include "asset/AssetTypes.h"
#include "command/type/ModelLoadCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/InstancedMeshComponent.h"
#include "component/ModelComponent.h"
#include "io/AtomicFile.h"
#include "model/GltfDocument.h"
#include "model/ModelCookCache.h"
#include "model/ModelCooker.h"
#include "model/ModelUsage.h"
#include "object/Model.h"
#include "stb_image.h"
#include "subsystem/MeshSystem.h"
#include "support/ModelFixtures.h"
#include "support/TextureCorpus.h"
#include "component/LatticeModifierComponent.h"
#include "texture/MaterialPbr.h"
#include "texture/TextureImportSettings.h"
#include "vertexcolor/TextureAOOutput.h"
#include "vertexcolor/VertexColorEditorInternal.h"
#include "vertexcolor/VertexColorFile.h"
#include "vertexcolor/VertexColorInspector.h"

#include <array>
#include <cmath>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string_view>

namespace VertexColorOutputTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

// (a named namespace, tests included: a unity build merges the test sources)
namespace vertex_color_output_test {
    using namespace jasperengine::editor::vertexcolortest;

    // two static mesh nodes, A (grid primitives of 2 and 3 quads a side) and B (4 quads, moved):
    // what Merge Static Meshes merges, each primitive with its own vertex count
    std::vector<uint8_t> staticTwoNodeModel() {
        editor::test::GltfBuild build;
        editor::test::GridOptions grid;
        grid.welded = false;
        grid.quads = 2;
        const auto first = editor::test::addGridPrimitive(build, grid);
        grid.quads = 3;
        grid.seed = 5;
        const auto second = editor::test::addGridPrimitive(build, grid);
        grid.quads = 4;
        grid.seed = 9;
        const auto third = editor::test::addGridPrimitive(build, grid);
        build.json["meshes"].push_back({{"name", "A"}, {"primitives", {first, second}}});
        build.json["meshes"].push_back({{"name", "B"}, {"primitives", {third}}});
        build.json["nodes"] = nlohmann::ordered_json::array({{{"name", "A"}, {"mesh", 0}}, {{"name", "B"}, {"mesh", 1}, {"translation", {3.0, 0.0, 0.0}}}});
        build.json["scenes"] = nlohmann::ordered_json::array({{{"nodes", {0, 1}}}});
        build.json["scene"] = 0;
        return build.glb();
    }

    // 4 x 4 flat quads, each with vertices of its own and its UVs inside its own cell of a 4 x 4
    // atlas, so the corners the quads share are UV seams; the triangles shuffled and the first one
    // twice (a duplicate triangle). `height` moves every vertex up.
    std::vector<uint8_t> atlasQuadModel(float height = 0.0f) {
        editor::test::GltfBuild build;
        std::vector<float> positions, normals, uvs;
        std::vector<std::array<uint32_t, 3>> triangles;
        for (int j = 0; j < 4; j++) {
            for (int i = 0; i < 4; i++) {
                const int cell = 15 - (i + j * 4);
                const uint32_t base = (uint32_t)(positions.size() / 3);
                for (int dj = 0; dj < 2; dj++) {
                    for (int di = 0; di < 2; di++) {
                        positions.insert(positions.end(), {(float)(i + di) / 4.0f, height, (float)(j + dj) / 4.0f});
                        normals.insert(normals.end(), {0.0f, 1.0f, 0.0f});
                        uvs.insert(uvs.end(), {((float)(cell % 4) + 0.25f + 0.5f * (float)di) / 4.0f, ((float)(cell / 4) + 0.25f + 0.5f * (float)dj) / 4.0f});
                    }
                }
                triangles.push_back({base, base + 2, base + 1});
                triangles.push_back({base + 1, base + 2, base + 3});
            }
        }
        std::mt19937 random(5u);
        std::shuffle(triangles.begin(), triangles.end(), random);
        triangles.push_back(triangles.front());
        std::vector<uint32_t> indices;
        for (const auto& t : triangles) indices.insert(indices.end(), t.begin(), t.end());
        nlohmann::ordered_json primitive = {{"attributes", nlohmann::ordered_json::object()}};
        primitive["attributes"]["POSITION"] = build.addFloats(positions, 3, gltf::ARRAY_BUFFER, true);
        primitive["attributes"]["NORMAL"] = build.addFloats(normals, 3, gltf::ARRAY_BUFFER);
        primitive["attributes"]["TEXCOORD_0"] = build.addFloats(uvs, 2, gltf::ARRAY_BUFFER);
        primitive["indices"] = build.addIndices(indices, gltf::UNSIGNED_SHORT);
        build.json["meshes"].push_back({{"name", "Tiles"}, {"primitives", nlohmann::ordered_json::array({primitive})}});
        build.json["nodes"] = nlohmann::ordered_json::array({{{"name", "Tiles"}, {"mesh", 0}}});
        build.json["scenes"] = nlohmann::ordered_json::array({{{"nodes", {0}}}});
        build.json["scene"] = 0;
        return build.glb();
    }

    // the atlas: a 16-pixel square of its own color per cell
    Vector4 atlasCellColor(int cell) {
        return Vector4((float)(cell % 4) / 3.0f, (float)(cell / 4) / 3.0f, cell % 2 ? 1.0f : 0.25f, 1.0f);
    }

    Vector4 atlasColorAt(float u, float v) {
        return atlasCellColor((int)std::floor(v * 4.0f) * 4 + (int)std::floor(u * 4.0f));
    }

    vc::Op atlasOp() {
        auto image = std::make_shared<vc::Image>();
        image->width = image->height = 64;
        image->wrap = false;
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) image->pixels.push_back(atlasCellColor((y / 16) * 4 + x / 16));
        vc::Op op;
        op.type = vc::OpType::FromTexture;
        op.image = image;
        return op;
    }

    // a vertex by where it is and its UV (the file's and the painted mesh's share these values)
    using VcCornerKey = std::array<long, 5>;
    VcCornerKey cornerKey(const Vector3& p, const Vector2& uv) {
        auto q = [](float x) { return std::lround((double)x * 1e4); };
        return {q(p.x), q(p.y), q(p.z), q(uv.x), q(uv.y)};
    }

    // the file primitive's POSITION and TEXCOORD_0 as keys, per vertex
    std::vector<VcCornerKey> fileKeys(const GltfDocument& doc, const GltfDocument::Json& primitive) {
        std::vector<float> positions, uvs;
        int components = 0;
        std::string error;
        EXPECT_TRUE(doc.readAccessorFloats(primitive["attributes"]["POSITION"].get<size_t>(), positions, components, error)) << error;
        EXPECT_TRUE(doc.readAccessorFloats(primitive["attributes"]["TEXCOORD_0"].get<size_t>(), uvs, components, error)) << error;
        std::vector<VcCornerKey> keys;
        for (size_t v = 0; v < positions.size() / 3; v++)
            keys.push_back(cornerKey(Vector3(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]), Vector2(uvs[v * 2], uvs[v * 2 + 1])));
        return keys;
    }

    class VertexColorOutput : public VertexColorSceneTest {
    protected:
        // a model in the assets (the cook tests' by default), on a Model of the scene
        Entity addModel(const std::string& file, const std::vector<uint8_t>& bytes = editor::test::makeTestModel(8, false), bool merged = false) {
            const fs::path path = project->getAssetsPath() / file;
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            project->onAssetFilesChanged(project->getAssetDatabase().importAssets(path));
            const Entity entity = track(std::make_unique<Model>(scene()), "Statue");
            ModelComponent& model = scene()->getComponent<ModelComponent>(entity);
            model.filename.set(file, project->getAssetDatabase().getAssetGuid(path));
            model.mergeStaticMeshes = merged;
            EXPECT_TRUE(scene()->getSystem<MeshSystem>()->loadGLTF(entity, path.string()));
            return entity;
        }

        // a model in the assets whose GameObject draws it as the default import made it (Optimize
        // Mesh Everything, Weld Vertices, Lossless): what the editor shows until a painted model's
        // cook in the file's order loads. The Model still names the source.
        Entity addCookedModel(const std::string& file, const std::vector<uint8_t>& bytes) {
            const fs::path path = project->getAssetsPath() / file;
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            project->onAssetFilesChanged(project->getAssetDatabase().importAssets(path));
            ModelCookRequest request;
            request.source = path;
            request.assetPath = file;
            request.settings.optimizeMesh = OptimizeMesh::Everything;
            request.settings.meshCompression = MeshCompression::Lossless;
            std::vector<uint8_t> glb;
            ModelCookRecord record;
            std::string error;
            EXPECT_TRUE(ModelCooker::cookToMemory(request, glb, record, error)) << error;
            const fs::path cooked = dir.path() / ("cooked " + file);
            std::ofstream(cooked, std::ios::binary).write(reinterpret_cast<const char*>(glb.data()), (std::streamsize)glb.size());
            const Entity entity = track(std::make_unique<Model>(scene()), "Tiles");
            EXPECT_TRUE(scene()->getSystem<MeshSystem>()->loadGLTF(entity, cooked.string()));
            scene()->getComponent<ModelComponent>(entity).filename.set(file, project->getAssetDatabase().getAssetGuid(path));
            return entity;
        }

        // the COLOR_0 of a primitive of an exported file, and its triangle list
        static void colorsIn(const GltfDocument& doc, const GltfDocument::Json& primitive, std::vector<float>& colors, std::vector<uint32_t>& indices) {
            std::string error;
            int components = 0;
            ASSERT_TRUE(primitive["attributes"].contains("COLOR_0"));
            ASSERT_TRUE(doc.readAccessorFloats(primitive["attributes"]["COLOR_0"].get<size_t>(), colors, components, error)) << error;
            EXPECT_EQ(components, 4);
            ASSERT_TRUE(doc.readIndices(primitive["indices"].get<size_t>(), indices, error)) << error;
        }
    };

    class VertexColorCook : public ::testing::Test {};

    const Vector4 kRed(1.0f, 0.0f, 0.0f, 1.0f);
    const Vector4 kGreen(0.0f, 1.0f, 0.0f, 1.0f);

    std::vector<uint32_t> indicesOf(const GltfDocument& doc, size_t mesh, size_t primitive) {
        std::vector<uint32_t> out;
        std::string error;
        const GltfDocument::Json& json = doc.json()["meshes"][mesh]["primitives"][primitive];
        EXPECT_TRUE(doc.readIndices(json["indices"].get<size_t>(), out, error)) << error;
        return out;
    }

    std::vector<float> positionsOf(const GltfDocument& doc, size_t mesh, size_t primitive) {
        std::vector<float> out;
        int components = 0;
        std::string error;
        const size_t accessor = doc.json()["meshes"][mesh]["primitives"][primitive]["attributes"]["POSITION"].get<size_t>();
        EXPECT_TRUE(doc.readAccessorFloats(accessor, out, components, error)) << error;
        return out;
    }

    ResolvedModelSettings everything(MeshCompression compression) {
        ResolvedModelSettings settings;
        settings.optimizeMesh = OptimizeMesh::Everything;
        settings.meshCompression = compression;
        return settings;
    }

// ---- the cook (R9, D11)

TEST_F(VertexColorCook, PaintedPrimitivesKeepTheSourceOrderInEveryFamily) {
    editor::test::ScratchDir scratch("vertex-colors-cook");
    const fs::path source = scratch.path / "model.glb";
    const std::vector<uint8_t> bytes = editor::test::makeTestModel(16, false);
    std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
    GltfDocument original;
    std::string error;
    ASSERT_TRUE(original.load(source, error)) << error;

    for (const MeshCompression compression : {MeshCompression::Lossless, MeshCompression::Medium}) {
        for (const ModelFamily family : {ModelFamily::Desktop, ModelFamily::Mobile, ModelFamily::Web}) {
            ModelCookRequest request;
            request.source = source;
            request.assetPath = "model.glb";
            request.settings = everything(compression);
            request.family = family;
            request.painted = {{-1, -1}};
            std::vector<uint8_t> glb;
            ModelCookRecord record;
            ASSERT_TRUE(ModelCooker::cookToMemory(request, glb, record, error)) << error;
            GltfDocument cooked;
            ASSERT_TRUE(cooked.loadMemory(glb, scratch.path, "cooked.glb", error)) << error;
            // vertex count, triangle order and every corner where the source had it: the paint's keys
            EXPECT_EQ(indicesOf(cooked, 0, 0), indicesOf(original, 0, 0)) << meshCompressionName(compression);
            EXPECT_EQ(positionsOf(cooked, 0, 0).size(), positionsOf(original, 0, 0).size()) << meshCompressionName(compression);
            EXPECT_EQ(indicesOf(cooked, 1, 0), indicesOf(original, 1, 0)) << meshCompressionName(compression);
        }
    }

    // red control: the same cook unpainted welds and reorders
    ModelCookRequest unpainted;
    unpainted.source = source;
    unpainted.assetPath = "model.glb";
    unpainted.settings = everything(MeshCompression::Lossless);
    std::vector<uint8_t> glb;
    ModelCookRecord record;
    ASSERT_TRUE(ModelCooker::cookToMemory(unpainted, glb, record, error)) << error;
    GltfDocument cooked;
    ASSERT_TRUE(cooked.loadMemory(glb, scratch.path, "cooked.glb", error)) << error;
    EXPECT_NE(indicesOf(cooked, 0, 0), indicesOf(original, 0, 0));
}

TEST_F(VertexColorCook, PaintedSetIsInTheCacheKeyOnlyWhenThere) {
    const ResolvedModelSettings settings = everything(MeshCompression::Lossless);
    const std::string plain = ModelCookCache::key("abc", settings, ModelFamily::Desktop, {});
    EXPECT_EQ(ModelCookCache::key("abc", settings, ModelFamily::Desktop, {}, {}), plain) << "an unpainted model's cooks stay valid";
    EXPECT_NE(ModelCookCache::key("abc", settings, ModelFamily::Desktop, {}, {{-1, -1}}), plain);

    ModelUsage usage;
    EXPECT_TRUE(usage.painted().empty());
    ModelDocumentUse use;
    use.painted = true;
    usage.documents.push_back(use);
    EXPECT_EQ(usage.painted(), (std::set<std::pair<int, int>>{{-1, -1}}));
}

// ---- the export (R92)

TEST_F(VertexColorOutput, ExportShipsNoSnapshotAndRefusesStaleTargets) {
    const Entity box = addBox();
    ASSERT_TRUE(edit(box, {fillAll(kRed)}).ok);
    ASSERT_TRUE(project->saveSceneNow(sceneId));
    const fs::path file = project->getAssetsPath() / colorsOf(box)->data.path;
    EXPECT_TRUE(vertexColorExportProblems(*project).empty());

    const fs::path shipped = dir.path() / "shipped.vcolors";
    std::string error;
    ASSERT_TRUE(cookVertexColorsFile(file, shipped, error)) << error;
    vc::Data data;
    ASSERT_TRUE(vc::readFile(shipped, data, error)) << error;
    ASSERT_EQ(data.targets.size(), 1u);
    EXPECT_TRUE(data.targets[0].snapshotPositions.empty()) << "the editor section stays home";
    EXPECT_FALSE(data.targets[0].base.empty());

    // the file on disk painted on another mesh: the export stops, naming the GameObject and the fix
    vc::Data stale;
    ASSERT_TRUE(vc::readFile(file, stale, error)) << error;
    stale.targets[0].fingerprint.topologyHash ^= 0x5a5a;
    ASSERT_TRUE(vc::writeFile(file, stale, true, error)) << error;
    const std::vector<std::string> problems = vertexColorExportProblems(*project);
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("'Box'"), std::string::npos) << problems[0];
    EXPECT_NE(problems[0].find("save it"), std::string::npos) << problems[0];
    // and Export Anyway still stops at a stale target (R92): only an unreadable file is a missing asset
    std::vector<std::string> unreadable;
    EXPECT_EQ(vertexColorExportProblems(*project, &unreadable).size(), 1u);
    EXPECT_TRUE(unreadable.empty());
}

TEST_F(VertexColorOutput, ExportAnywayListsAnUnreadableFileAsMissing) {
    // (tools/fixtures/reflection-parity names a .vcolors it does not hold: the release's prebuilt check
    // builds it with --allow-missing-assets, which let a missing texture through but not this file)
    const Entity box = addBox();
    ASSERT_TRUE(edit(box, {fillAll(kRed)}).ok);
    ASSERT_TRUE(project->saveSceneNow(sceneId));
    const fs::path file = project->getAssetsPath() / colorsOf(box)->data.path;
    std::error_code ec;
    ASSERT_TRUE(fs::remove(file, ec)) << file;
    // without Export Anyway the export stops, naming the GameObject and the fix
    const std::vector<std::string> problems = vertexColorExportProblems(*project);
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("'Box'"), std::string::npos) << problems[0];
    EXPECT_NE(problems[0].find("clear the component's Data"), std::string::npos) << problems[0];
    // with it, the same line is a missing asset the export warns of and goes on past
    std::vector<std::string> unreadable;
    EXPECT_TRUE(vertexColorExportProblems(*project, &unreadable).empty());
    EXPECT_EQ(unreadable, problems);
}

// ---- Export as Model (R61)

TEST_F(VertexColorOutput, ExportAsModelWritesSplitColorsAndReplacesInOneStep) {
    const Entity statue = addModel("statue.glb");
    const std::vector<vce::TargetInfo> targets = vce::listTargets(project.get(), sceneId, statue);
    ASSERT_FALSE(targets.empty());
    const vc::TargetKey key = targets.front().key;
    // faces 0 and 1 green, the rest red: hard edges, so split vertices
    vc::Op base = fillAll(kRed);
    vc::Op faces;
    faces.type = vc::OpType::Set;
    faces.target.kind = vc::TargetKind::Faces;
    faces.target.ids = {0, 1};
    faces.value = kGreen;
    vce::EditRequest request;
    request.targets = {{statue, key}};
    request.ops = {base, faces};
    const vce::EditResult painted = vce::applyEdit(project.get(), sceneId, request);
    ASSERT_TRUE(painted.ok) << painted.error;
    ASSERT_GT(painted.targets[0].splitVertices, 0u);

    vce::ExportModelOptions options;
    options.path = "statue painted.glb";
    options.replaceInScene = true;
    const size_t before = steps();
    std::string error;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, statue, options, &error)) << error;
    GltfDocument doc;
    ASSERT_TRUE(doc.load(project->getAssetsPath() / options.path, error)) << error;
    const GltfDocument::Json& node = doc.json()["nodes"][(size_t)key.node];
    const GltfDocument::Json& primitive = doc.json()["meshes"][node["mesh"].get<size_t>()]["primitives"][(size_t)key.primitive];
    ASSERT_TRUE(primitive["attributes"].contains("COLOR_0"));
    std::vector<float> colors;
    int components = 0;
    ASSERT_TRUE(doc.readAccessorFloats(primitive["attributes"]["COLOR_0"].get<size_t>(), colors, components, error)) << error;
    EXPECT_EQ(components, 4);
    EXPECT_EQ(colors.size() / 4, (size_t)targets.front().vertexCount + painted.targets[0].splitVertices) << "hard edges split in the file";
    std::vector<uint32_t> indices;
    ASSERT_TRUE(doc.readIndices(primitive["indices"].get<size_t>(), indices, error)) << error;
    // face 0's corners are green, face 2's red
    for (int k = 0; k < 3; k++) {
        EXPECT_NEAR(colors[indices[(size_t)k] * 4 + 1], 1.0f, 1e-3f);
        EXPECT_NEAR(colors[indices[6 + (size_t)k] * 4], 1.0f, 1e-3f);
    }

    // Replace in Scene: the Model's file and the component, one step
    EXPECT_EQ(scene()->getComponent<ModelComponent>(statue).filename.path, options.path);
    EXPECT_EQ(colorsOf(statue), nullptr);
    EXPECT_EQ(steps(), before + 1);
    EXPECT_EQ(history->top()->name(), "Export as Model (Statue)");
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(scene()->getComponent<ModelComponent>(statue).filename.path, "statue.glb");
    EXPECT_NE(colorsOf(statue), nullptr);
    EXPECT_TRUE(fs::exists(project->getAssetsPath() / options.path)) << "the file stays for a redo";

    // a second export to the same name is refused
    options.replaceInScene = false;
    EXPECT_FALSE(vce::exportAsModel(project.get(), sceneId, statue, options, &error));
    EXPECT_NE(error.find("exists"), std::string::npos) << error;
}

// R61: a plain mesh (a built-in primitive) is written from its geometry, and Replace in Scene makes the
// GameObject a Model of the new file in one step that an undo takes back to the mesh
TEST_F(VertexColorOutput, ExportAsModelWritesAPlainMeshAndMakesItAModel) {
    const Entity tile = addGrid("Tile", 2);
    const vc::TargetKey key = firstKey(tile);
    const uint32_t vertices = vce::listTargets(project.get(), sceneId, tile)[0].vertexCount;
    vc::Op face;
    face.type = vc::OpType::Set;
    face.target.kind = vc::TargetKind::Faces;
    face.target.ids = {0};
    face.value = kGreen;
    vce::EditRequest request;
    request.targets = {{tile, key}};
    request.ops = {fillAll(kRed), face};
    const vce::EditResult painted = vce::applyEdit(project.get(), sceneId, request);
    ASSERT_TRUE(painted.ok) << painted.error;
    ASSERT_GT(painted.targets[0].splitVertices, 0u);

    const uint64_t paintedHash = hashOf(tile);
    vce::ExportModelOptions options;
    options.path = "tile painted.glb";
    options.replaceInScene = true;
    const size_t before = steps();
    std::string error;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, tile, options, &error)) << error;
    GltfDocument doc;
    ASSERT_TRUE(doc.load(project->getAssetsPath() / options.path, error)) << error;
    ASSERT_EQ(doc.json()["meshes"].size(), 1u);
    ASSERT_EQ(doc.json()["meshes"][0]["primitives"].size(), 1u);
    const GltfDocument::Json& primitive = doc.json()["meshes"][0]["primitives"][0];
    std::vector<float> colors;
    std::vector<uint32_t> indices;
    colorsIn(doc, primitive, colors, indices);
    EXPECT_EQ(colors.size() / 4, (size_t)vertices + painted.targets[0].splitVertices) << "hard edges split in the file";
    EXPECT_EQ(positionsOf(doc, 0, 0).size() / 3, colors.size() / 4);
    ASSERT_GE(indices.size(), 6u);
    for (int k = 0; k < 3; k++) {
        EXPECT_NEAR(colors[indices[(size_t)k] * 4 + 1], 1.0f, 1e-3f) << "face 0 green";
        EXPECT_NEAR(colors[indices[3 + (size_t)k] * 4], 1.0f, 1e-3f) << "face 1 red";
    }
    EXPECT_TRUE(primitive.contains("material"));

    // Replace in Scene: a Model of the file, its mesh the file's, no component, one step (the
    // editor loads models on a worker: the load is finished here)
    ModelLoadCmd::completePendingLoad(sceneId, tile);
    const ModelComponent* model = scene()->findComponent<ModelComponent>(tile);
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->filename.path, options.path);
    EXPECT_EQ(colorsOf(tile), nullptr);
    EXPECT_EQ(vce::listTargets(project.get(), sceneId, tile).at(0).vertexCount, colors.size() / 4);
    EXPECT_EQ(steps(), before + 1);
    EXPECT_EQ(history->top()->name(), "Export as Model (Tile)");
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(scene()->findComponent<ModelComponent>(tile), nullptr);
    ASSERT_NE(colorsOf(tile), nullptr);
    EXPECT_EQ(vce::listTargets(project.get(), sceneId, tile).at(0).vertexCount, vertices) << "the mesh's own geometry back";
    EXPECT_EQ(hashOf(tile), paintedHash) << "and its paint";
    ASSERT_TRUE(history->redo());
    ModelLoadCmd::completePendingLoad(sceneId, tile);
    EXPECT_NE(scene()->findComponent<ModelComponent>(tile), nullptr);
    EXPECT_EQ(vce::listTargets(project.get(), sceneId, tile).at(0).vertexCount, colors.size() / 4);
    EXPECT_EQ(colorsOf(tile), nullptr);
}

// R2, R61: with Merge Static Meshes each merged submesh is written back into the file primitive it
// came from, and the Model, still merged, reads the same submeshes from the new file
TEST_F(VertexColorOutput, ExportAsModelWritesEachMergedSubmeshIntoItsPrimitive) {
    const Entity statue = addModel("pair.glb", staticTwoNodeModel(), true);
    const std::vector<vce::TargetInfo> targets = vce::listTargets(project.get(), sceneId, statue);
    ASSERT_EQ(targets.size(), 3u);
    const Vector4 shades[3] = {kRed, kGreen, Vector4(0.0f, 0.0f, 1.0f, 1.0f)};
    std::map<uint32_t, Vector4> byVertices;   // each primitive has its own vertex count
    vce::EditRequest request;
    for (size_t i = 0; i < targets.size(); i++) {
        ASSERT_GE(targets[i].key.submesh, 0) << "merged targets are submeshes";
        request.targets.push_back({statue, targets[i].key});
        request.perTargetOps.push_back({fillAll(shades[i])});
        byVertices[targets[i].vertexCount] = shades[i];
    }
    ASSERT_EQ(byVertices.size(), 3u);
    ASSERT_TRUE(vce::applyEdit(project.get(), sceneId, request).ok);

    vce::ExportModelOptions options;
    options.path = "pair painted.glb";
    options.replaceInScene = true;
    std::string error;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, statue, options, &error)) << error;
    GltfDocument doc;
    ASSERT_TRUE(doc.load(project->getAssetsPath() / options.path, error)) << error;
    size_t checked = 0;
    for (size_t m = 0; m < doc.json()["meshes"].size(); m++) {
        for (size_t p = 0; p < doc.json()["meshes"][m]["primitives"].size(); p++) {
            std::vector<float> colors;
            std::vector<uint32_t> indices;
            colorsIn(doc, doc.json()["meshes"][m]["primitives"][p], colors, indices);
            const uint32_t count = (uint32_t)(colors.size() / 4);
            ASSERT_TRUE(byVertices.count(count)) << "mesh " << m << " primitive " << p << ": " << count << " colors";
            const Vector4 expected = byVertices[count];
            EXPECT_EQ(positionsOf(doc, m, p).size() / 3, count);
            for (uint32_t v = 0; v < count; v++) {
                EXPECT_NEAR(colors[v * 4], expected.x, 1e-3f);
                EXPECT_NEAR(colors[v * 4 + 1], expected.y, 1e-3f);
                EXPECT_NEAR(colors[v * 4 + 2], expected.z, 1e-3f);
            }
            checked++;
        }
    }
    EXPECT_EQ(checked, 3u);
    EXPECT_EQ(scene()->getComponent<ModelComponent>(statue).filename.path, options.path);
    EXPECT_TRUE(scene()->getComponent<ModelComponent>(statue).mergeStaticMeshes);
    EXPECT_EQ(colorsOf(statue), nullptr);
    const std::vector<vce::TargetInfo> reloaded = vce::listTargets(project.get(), sceneId, statue);
    ASSERT_EQ(reloaded.size(), 3u);
    for (size_t i = 0; i < 3; i++) EXPECT_EQ(reloaded[i].vertexCount, targets[i].vertexCount) << "the same merged submeshes";
}

// R9, R61: a model painted as its import made it (Optimize Mesh reorders its triangles and
// vertices; a painted model is cooked again in the file's order, and a bake can come before that
// cook loads) is written in the file's own order, each vertex and corner with the value painted
// at its place, across UV seams and a duplicate triangle
TEST_F(VertexColorOutput, ExportAsModelMapsAReorderedImportBackToTheFile) {
    const Entity tiles = addCookedModel("tiles.glb", atlasQuadModel());
    const vc::TargetKey key = firstKey(tiles);
    const std::shared_ptr<const vc::MeshView> view = vc::sceneMeshView(scene(), tiles, key);
    ASSERT_NE(view, nullptr);
    std::string error;
    GltfDocument source;
    ASSERT_TRUE(source.load(project->getAssetsPath() / "tiles.glb", error)) << error;
    const std::vector<uint32_t> fileOrder = indicesOf(source, 0, 0);
    ASSERT_NE(view->indices, fileOrder) << "the import reordered the triangles (else this tests nothing)";
    ASSERT_EQ(view->vertexCount(), positionsOf(source, 0, 0).size() / 3) << "and welded nothing";
    ASSERT_TRUE(edit(tiles, {atlasOp()}).ok);

    // without the split: one value per file vertex, its atlas cell's
    vce::ExportModelOptions options;
    options.path = "tiles plain.glb";
    options.splitHardEdges = false;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, tiles, options, &error)) << error;
    GltfDocument plain;
    ASSERT_TRUE(plain.load(project->getAssetsPath() / options.path, error)) << error;
    {
        const GltfDocument::Json& primitive = plain.json()["meshes"][0]["primitives"][0];
        std::vector<float> colors, uvs;
        std::vector<uint32_t> indices;
        colorsIn(plain, primitive, colors, indices);
        EXPECT_EQ(indices, fileOrder) << "the file's own order";
        int components = 0;
        ASSERT_TRUE(plain.readAccessorFloats(primitive["attributes"]["TEXCOORD_0"].get<size_t>(), uvs, components, error)) << error;
        ASSERT_EQ(colors.size() / 4, uvs.size() / 2);
        for (size_t v = 0; v < uvs.size() / 2; v++) {
            const Vector4 expected = atlasColorAt(uvs[v * 2], uvs[v * 2 + 1]);
            EXPECT_NEAR(colors[v * 4], expected.x, 3e-3f) << "vertex " << v;
            EXPECT_NEAR(colors[v * 4 + 1], expected.y, 3e-3f) << "vertex " << v;
            EXPECT_NEAR(colors[v * 4 + 2], expected.z, 3e-3f) << "vertex " << v;
        }
    }

    // with hard edges split: each corner of the file holds the corner painted at its place (one face
    // green, not one of the duplicate pair)
    std::map<std::array<uint32_t, 3>, std::vector<uint32_t>> copies;
    for (uint32_t t = 0; t < view->triangleCount(); t++) {
        std::array<uint32_t, 3> corners = {view->indices[t * 3], view->indices[t * 3 + 1], view->indices[t * 3 + 2]};
        std::sort(corners.begin(), corners.end());
        copies[corners].push_back(t);
    }
    std::vector<uint32_t> twins;
    uint32_t single = 0;
    for (const auto& [corners, list] : copies) {
        if (list.size() == 2) twins = list;
        if (list.size() == 1) single = list[0];
    }
    ASSERT_EQ(twins.size(), 2u) << "the duplicate triangle is in the import";
    vc::Op faces;
    faces.type = vc::OpType::Set;
    faces.target.kind = vc::TargetKind::Faces;
    faces.target.ids = {single};
    faces.value = kGreen;
    const vce::EditResult hard = edit(tiles, {faces});
    ASSERT_TRUE(hard.ok) << hard.error;
    ASSERT_GT(hard.targets[0].splitVertices, 0u);
    const vc::TargetData* data = vce::targetData(project.get(), sceneId, tiles, key);
    ASSERT_NE(data, nullptr);
    std::map<std::array<VcCornerKey, 3>, std::map<VcCornerKey, Vector4>> painted;
    for (uint32_t t = 0; t < view->triangleCount(); t++) {
        std::array<VcCornerKey, 3> keys;
        for (uint32_t k = 0; k < 3; k++) keys[k] = cornerKey(view->positions[view->indices[t * 3 + k]], view->uv0[view->indices[t * 3 + k]]);
        std::map<VcCornerKey, Vector4> values;
        for (uint32_t k = 0; k < 3; k++) values[keys[k]] = data->cornerValue(t * 3 + k, view->indices);
        std::sort(keys.begin(), keys.end());
        painted[keys] = values;
    }
    options.path = "tiles split.glb";
    options.splitHardEdges = true;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, tiles, options, &error)) << error;
    GltfDocument split;
    ASSERT_TRUE(split.load(project->getAssetsPath() / options.path, error)) << error;
    const GltfDocument::Json& primitive = split.json()["meshes"][0]["primitives"][0];
    std::vector<float> colors;
    std::vector<uint32_t> indices;
    colorsIn(split, primitive, colors, indices);
    const std::vector<VcCornerKey> keys = fileKeys(split, primitive);
    ASSERT_EQ(keys.size(), colors.size() / 4);
    EXPECT_GT(keys.size(), positionsOf(source, 0, 0).size() / 3) << "hard edges split in the file";
    ASSERT_EQ(indices.size(), fileOrder.size());
    size_t green = 0;
    for (size_t t = 0; t < indices.size() / 3; t++) {
        std::array<VcCornerKey, 3> triangle = {keys[indices[t * 3]], keys[indices[t * 3 + 1]], keys[indices[t * 3 + 2]]};
        std::sort(triangle.begin(), triangle.end());
        const auto found = painted.find(triangle);
        ASSERT_NE(found, painted.end()) << "triangle " << t << " is a painted triangle";
        for (uint32_t k = 0; k < 3; k++) {
            const uint32_t v = indices[t * 3 + k];
            const Vector4 expected = found->second.at(keys[v]);
            EXPECT_NEAR(colors[v * 4], expected.x, 3e-3f) << "triangle " << t << " corner " << k;
            EXPECT_NEAR(colors[v * 4 + 1], expected.y, 3e-3f) << "triangle " << t << " corner " << k;
            EXPECT_NEAR(colors[v * 4 + 2], expected.z, 3e-3f) << "triangle " << t << " corner " << k;
            if (expected == kGreen) green++;
        }
    }
    EXPECT_EQ(green, 3u) << "the green face's three corners";

    // the two copies of the duplicate triangle painted apart: which file copy is which cannot be
    // told, so the bake stops rather than guess
    faces.target.ids = {twins[0]};
    ASSERT_TRUE(edit(tiles, {faces}).ok);
    options.path = "tiles twins.glb";
    EXPECT_FALSE(vce::exportAsModel(project.get(), sceneId, tiles, options, &error));
    EXPECT_NE(error.find("match several painted triangles of different colors"), std::string::npos) << error;
}

// R61: the import welds equal vertices of the file (Weld Vertices): each file vertex takes the value
// of the vertex it was merged into
TEST_F(VertexColorOutput, ExportAsModelGivesWeldedVerticesTheirMergedValue) {
    editor::test::GltfBuild build;
    editor::test::GridOptions grid;
    grid.quads = 6;
    grid.welded = false;
    // (the primitive first: adding its accessors moves build.json's members)
    const nlohmann::ordered_json gridPrimitive = editor::test::addGridPrimitive(build, grid);
    build.json["meshes"].push_back({{"name", "Grid"}, {"primitives", nlohmann::ordered_json::array({gridPrimitive})}});
    build.json["nodes"] = nlohmann::ordered_json::array({{{"name", "Grid"}, {"mesh", 0}}});
    build.json["scenes"] = nlohmann::ordered_json::array({{{"nodes", {0}}}});
    build.json["scene"] = 0;
    const Entity tiles = addCookedModel("grid.glb", build.glb());
    const vc::TargetKey key = firstKey(tiles);
    const std::shared_ptr<const vc::MeshView> view = vc::sceneMeshView(scene(), tiles, key);
    ASSERT_NE(view, nullptr);
    std::string error;
    GltfDocument source;
    ASSERT_TRUE(source.load(project->getAssetsPath() / "grid.glb", error)) << error;
    ASSERT_LT(view->vertexCount(), positionsOf(source, 0, 0).size() / 3) << "the import welded the file's vertices";
    ASSERT_TRUE(edit(tiles, {atlasOp()}).ok);
    const vc::TargetData* data = vce::targetData(project.get(), sceneId, tiles, key);
    ASSERT_NE(data, nullptr);
    std::map<VcCornerKey, Vector4> painted;
    for (uint32_t v = 0; v < view->vertexCount(); v++) painted[cornerKey(view->positions[v], view->uv0[v])] = data->base[v];

    vce::ExportModelOptions options;
    options.path = "grid painted.glb";
    options.splitHardEdges = false;
    ASSERT_TRUE(vce::exportAsModel(project.get(), sceneId, tiles, options, &error)) << error;
    GltfDocument doc;
    ASSERT_TRUE(doc.load(project->getAssetsPath() / options.path, error)) << error;
    const GltfDocument::Json& primitive = doc.json()["meshes"][0]["primitives"][0];
    std::vector<float> colors;
    std::vector<uint32_t> indices;
    colorsIn(doc, primitive, colors, indices);
    const std::vector<VcCornerKey> keys = fileKeys(doc, primitive);
    ASSERT_EQ(keys.size(), positionsOf(source, 0, 0).size() / 3) << "the file's vertices, not the welded ones";
    ASSERT_EQ(colors.size() / 4, keys.size());
    for (size_t v = 0; v < keys.size(); v++) {
        const auto found = painted.find(keys[v]);
        ASSERT_NE(found, painted.end()) << "vertex " << v;
        EXPECT_NEAR(colors[v * 4], found->second.x, 3e-3f) << "vertex " << v;
        EXPECT_NEAR(colors[v * 4 + 1], found->second.y, 3e-3f) << "vertex " << v;
        EXPECT_NEAR(colors[v * 4 + 2], found->second.z, 3e-3f) << "vertex " << v;
    }
}

// R61: a file whose triangles are not the painted ones in another order stops the bake, saying what
// differs and what to do (never two equal counts as a mismatch)
TEST_F(VertexColorOutput, ExportAsModelRefusesAFileThatNoLongerMatchesItsPaint) {
    const Entity tiles = addCookedModel("moved.glb", atlasQuadModel());
    ASSERT_TRUE(edit(tiles, {atlasOp()}).ok);
    const std::vector<uint8_t> moved = atlasQuadModel(0.5f);
    std::ofstream(project->getAssetsPath() / "moved.glb", std::ios::binary).write(reinterpret_cast<const char*>(moved.data()), (std::streamsize)moved.size());
    vce::ExportModelOptions options;
    options.path = "moved painted.glb";
    std::string error;
    EXPECT_FALSE(vce::exportAsModel(project.get(), sceneId, tiles, options, &error));
    EXPECT_NE(error.find("does not map back to the file's node 0 primitive 0"), std::string::npos) << error;
    EXPECT_NE(error.find("match no painted triangle"), std::string::npos) << error;
    EXPECT_NE(error.find("read_console shows vertex_colors_remapped"), std::string::npos) << error;
    EXPECT_EQ(error.find("vertices and"), std::string::npos) << "no count pairs: " << error;
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / options.path));
}

// ---- Bake to Texture (R62)

TEST_F(VertexColorOutput, BakeToTextureRasterizesInUvSpace) {
    const Entity grid = addGrid("Floor", 4);
    const vc::TargetKey key = firstKey(grid);
    // the half x < 0 red, the other green; linear grey 0.5 through the middle row
    vc::Op left = fillAll(kRed);
    left.target.kind = vc::TargetKind::Box;
    left.target.center = Vector3(-1.0f, 0.0f, 0.0f);
    left.target.halfExtents = Vector3(0.9f, 1.0f, 2.0f);
    vc::Op right = left;
    right.value = kGreen;
    right.target.center = Vector3(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(edit(grid, {left, right}).ok);

    vce::BakeTextureOptions options;
    options.key = key;
    options.path = "Floor Colors.png";
    options.size = 64;
    options.padding = 2;
    std::string error;
    ASSERT_TRUE(vce::bakeToTexture(project.get(), sceneId, grid, options, &error)) << error;
    const fs::path file = project->getAssetsPath() / options.path;
    int width = 0, height = 0, channels = 0;
    unsigned char* pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 4);
    ASSERT_NE(pixels, nullptr);
    EXPECT_EQ(width, 64);
    EXPECT_EQ(height, 64);
    const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, grid, key);
    ASSERT_NE(mesh, nullptr);
    // where a red vertex is in UV, the texel is red; where a green one is, green
    int checked = 0;
    for (uint32_t v = 0; v < mesh->vertexCount(); v++) {
        if (std::fabs(mesh->positions[v].x) < 0.6f) continue;
        const int x = std::min(63, (int)(mesh->uv0[v].x * 64.0f));
        const int y = std::min(63, (int)(mesh->uv0[v].y * 64.0f));
        const unsigned char* texel = pixels + ((size_t)y * 64 + (size_t)x) * 4;
        if (mesh->positions[v].x < 0.0f) EXPECT_GT(texel[0], 250) << v;
        else EXPECT_GT(texel[1], 250) << v;
        checked++;
    }
    EXPECT_GT(checked, 0);
    stbi_image_free(pixels);
    EXPECT_FALSE(project->getAssetDatabase().getAssetGuid(file).isNull()) << "imported";

    // sRGB off writes the linear values: grey 0.5 is 128, on it 188
    ASSERT_TRUE(edit(grid, {fillAll(Vector4(0.5f, 0.5f, 0.5f, 1.0f))}).ok);
    for (const bool srgb : {false, true}) {
        options.srgb = srgb;
        ASSERT_TRUE(vce::bakeToTexture(project.get(), sceneId, grid, options, &error)) << error;
        unsigned char* grey = stbi_load(file.string().c_str(), &width, &height, &channels, 4);
        ASSERT_NE(grey, nullptr);
        // (the engine's sRGB curve is its deterministic series, not libm's: within a few levels of 188)
        EXPECT_NEAR((int)grey[(32 * 64 + 32) * 4], srgb ? 188 : 128, 3);
        stbi_image_free(grey);
    }
}

TEST_F(VertexColorOutput, TextureAOImportsLinearRedAndUndoesOnlyTheBinding) {
    auto grid = std::make_unique<Primitive>(scene());
    scene()->getComponent<MeshComponent>(grid->getEntity()).contributeBakedLighting = true;
    grid->createGrid(2.0f, 2.0f, 1);
    const Entity floor = track(std::move(grid), "Floor");
    Material& material = scene()->getComponent<MeshComponent>(floor).submeshes[0].material;
    material.uvTransform.edit().scale = Vector2(2, 2);  // UV1 is independent of the primary tiling
    material.roughnessFactor = 0.25f;
    const Material before = material;
    const size_t count = steps();
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "textures/Floor AO.png";
    request.uvSet = 1;
    request.size = 32;
    request.rays = 1;
    const fs::path file = project->getAssetsPath() / request.path;
    sceneProject->needUpdateRender = false;
    const auto result = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_TRUE(result.assigned);
    EXPECT_TRUE(sceneProject->needUpdateRender);
    EXPECT_EQ(steps(), count + 1);
    EXPECT_EQ(material.occlusionTexCoord, 1);
    EXPECT_EQ(material.occlusionTexture.getPath(), request.path);
    EXPECT_EQ(material.occlusionTexture.getWrapU(), TextureWrap::CLAMP_TO_EDGE);
    EXPECT_EQ(material.occlusionTexture.getWrapV(), TextureWrap::CLAMP_TO_EDGE);
    EXPECT_EQ(material.uvTransform.get(), before.uvTransform.get());
    EXPECT_EQ(material.roughnessFactor, before.roughnessFactor);
    const Guid guid = project->getAssetDatabase().getAssetGuid(file);
    EXPECT_FALSE(guid.isNull());
    EXPECT_EQ(material.occlusionTexture.getPathGuid(), guid);
    TextureImportSettings settings;
    ASSERT_TRUE(TextureImportSettings::load(file.string(), settings));
    const auto resolved = settings.resolve(TextureFamily::Desktop, TextureProjectSettings());
    EXPECT_EQ(resolved.type, TextureImportType::SingleChannel);
    EXPECT_EQ(resolved.channel, TextureChannel::R);
    EXPECT_FALSE(resolved.srgb);
    EXPECT_EQ(resolved.quality, TextureCookQuality::None);
    ASSERT_NE(result.pixels, nullptr);
    int width = 0, height = 0, channels = 0;
    unsigned char* pixels = stbi_load(file.string().c_str(), &width, &height, &channels, 1);
    ASSERT_NE(pixels, nullptr);
    EXPECT_EQ(channels, 1);
    EXPECT_EQ(width, request.size);
    EXPECT_EQ(height, request.size);
    EXPECT_EQ(std::vector<uint8_t>(pixels, pixels + width * height), *result.pixels);
    stbi_image_free(pixels);

    sceneProject->needUpdateRender = false;
    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(sceneProject->needUpdateRender);
    EXPECT_EQ(material, before);
    EXPECT_TRUE(fs::exists(file));
    EXPECT_TRUE(fs::exists(AssetTypes::metaPathFor(file)));
    sceneProject->needUpdateRender = false;
    ASSERT_TRUE(history->redo());
    EXPECT_TRUE(sceneProject->needUpdateRender);
    EXPECT_EQ(material.occlusionTexCoord, 1);
    EXPECT_EQ(material.occlusionTexture.getPathGuid(), guid);
}

TEST_F(VertexColorOutput, TextureAOUv1KeepsOnlyTheOcclusionOverrideAcrossModelReloadAndUndo) {
    editor::test::GltfBuild build;
    editor::test::GridOptions grid;
    grid.quads = 1;
    auto primitive = editor::test::addGridPrimitive(build, grid);
    primitive["attributes"]["TEXCOORD_1"] = primitive["attributes"]["TEXCOORD_0"].get<size_t>();
    primitive["material"] = 0;
    build.json["materials"][0]["pbrMetallicRoughness"]["roughnessFactor"] = 0.25f;
    build.json["meshes"].push_back({{"primitives", {primitive}}});
    build.json["nodes"].push_back({{"mesh", 0}});
    build.json["scenes"].push_back({{"nodes", {0}}});
    build.json["scene"] = 0;
    const Entity floor = addModel("Floor.glb", build.glb());
    auto part = [&]() -> Submesh& { return scene()->getComponent<MeshComponent>(floor).submeshes[0]; };
    ASSERT_EQ(part().material.roughnessFactor, 0.25f);
    part().material.metallicFactor = 0.375f;
    part().overrideFields = SubmeshOverride_MetallicFactor;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "FloorAO.png";
    request.uvSet = 1;
    request.size = 16;
    request.rays = 1;
    const auto result = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    ASSERT_TRUE(result.assigned) << result.error;
    const uint64_t expected = SubmeshOverride_MetallicFactor | SubmeshOverride_OcclusionTexture;
    EXPECT_EQ(part().overrideFields, expected);

    // A reimport updates unedited fields even when the new map changed the UV set.
    build.json["materials"][0]["pbrMetallicRoughness"]["roughnessFactor"] = 0.75f;
    const auto bytes = build.glb();
    const fs::path file = project->getAssetsPath() / "Floor.glb";
    ASSERT_TRUE(io::writeFileAtomic(file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())).ok());
    MeshSystem::adoptModelReload(MeshSystem::parseModelForReload(file.string()));
    const auto meshes = scene()->getSystem<MeshSystem>();
    ASSERT_TRUE(meshes->reloadModelFile(file.string()));
    ASSERT_TRUE(meshes->createOrUpdateModel(floor, scene()->getComponent<ModelComponent>(floor),
                                          scene()->getComponent<MeshComponent>(floor)));
    EXPECT_EQ(part().material.roughnessFactor, 0.75f);
    EXPECT_EQ(part().material.metallicFactor, 0.375f);
    EXPECT_EQ(part().material.occlusionTexture.getPath(), request.path);
    EXPECT_EQ(part().material.occlusionTexCoord, 1);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(part().overrideFields, (uint64_t)SubmeshOverride_MetallicFactor);
    EXPECT_TRUE(part().material.occlusionTexture.empty());
    EXPECT_EQ(part().material.occlusionTexCoord, 0);
    EXPECT_EQ(part().material.roughnessFactor, 0.75f);
    ASSERT_TRUE(history->redo());
    EXPECT_EQ(part().overrideFields, expected);
    EXPECT_EQ(part().material.occlusionTexture.getPath(), request.path);
    EXPECT_EQ(part().material.occlusionTexCoord, 1);
    EXPECT_EQ(part().material.roughnessFactor, 0.75f);
}

TEST_F(VertexColorOutput, TextureAOProtectsLinkedPackedAndTransformedMaterialsButAllowsExport) {
    const Entity floor = addGrid("Floor", 1);
    auto& part = scene()->getComponent<MeshComponent>(floor).submeshes[0];
    Material& material = part.material;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "textures/Export.png";
    request.size = 16;
    request.rays = 1;
    const fs::path file = project->getAssetsPath() / request.path;
    const size_t count = steps();
    auto refused = [&]() {
        std::string error;
        EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error));
        EXPECT_FALSE(error.empty());
        EXPECT_FALSE(fs::exists(file));
        EXPECT_FALSE(fs::exists(AssetTypes::metaPathFor(file)));
    };
    project->linkMaterialFile(sceneId, floor, 0, "assets/Floor.material");
    refused();
    project->unlinkMaterialFile(sceneId, floor, 0);
    material.name = "assets/Floor.material";
    refused();
    material.name.clear();
    material.lighting = MaterialLighting::NONE;
    refused();
    material.lighting = MaterialLighting::AUTO;
    material.stochasticTiling = true;
    refused();
    material.stochasticTiling = false;
    material.pbr.edit().hex.enabled = true;
    refused();
    material.pbr.edit().hex.enabled = false;
    part.textureRect = Rect(0, 0, 0.5f, 1);
    refused();
    part.textureRect = Rect(0, 0, 1, 1);
    material.occlusionTexture = material.metallicRoughnessTexture = Texture("packed.png");
    refused();
    const Material before = material;
    request.assign = false;
    const auto result = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(result.assigned);
    EXPECT_EQ(material, before);
    EXPECT_EQ(steps(), count);
    EXPECT_TRUE(fs::exists(file));
    EXPECT_FALSE(project->getAssetDatabase().getAssetGuid(file).isNull());
}

TEST_F(VertexColorOutput, TextureAORequiresReceiveLightsAtAssignmentButStillExports) {
    const Entity floor = addGrid("Floor", 1);
    auto& mesh = scene()->getComponent<MeshComponent>(floor);
    const size_t count = steps();
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "FloorAO.png";
    request.size = 16;
    request.rays = 1;
    const fs::path file = project->getAssetsPath() / request.path;
    std::string error;
    const auto pending = vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error);
    ASSERT_TRUE(pending) << error;

    // The mesh flag can change during tracing without changing the material.
    mesh.receiveLights = false;
    ASSERT_FALSE(vce::commitTextureAOOutput(project.get(), sceneId, floor, request, *pending, "ao", error));
    EXPECT_NE(error.find("Receive Lights"), std::string::npos) << error;
    const auto refused = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    EXPECT_FALSE(refused.ok);
    EXPECT_NE(refused.error.find("Receive Lights"), std::string::npos) << refused.error;
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(AssetTypes::metaPathFor(file)));

    request.dryRun = true;
    const auto preview = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    ASSERT_TRUE(preview.ok) << preview.error;
    request.dryRun = false;
    request.assign = false;
    request.expectedHash = preview.hash;
    const auto exported = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    ASSERT_TRUE(exported.ok) << exported.error;
    EXPECT_FALSE(exported.assigned);
    EXPECT_TRUE(fs::exists(file));
    const auto& after = scene()->getComponent<MeshComponent>(floor);
    EXPECT_TRUE(after.submeshes[0].material.occlusionTexture.empty());
    EXPECT_FALSE(after.receiveLights);
    EXPECT_EQ(steps(), count);
}

TEST_F(VertexColorOutput, TextureAORejectsInstanceFramesOnBothUvSets) {
    auto grid = std::make_unique<Primitive>(scene());
    scene()->getComponent<MeshComponent>(grid->getEntity()).contributeBakedLighting = true;
    grid->createGrid(2.0f, 2.0f, 1);
    const Entity floor = track(std::move(grid), "Floor");
    InstancedMeshComponent instances;
    instances.instances.resize(2);
    scene()->addComponent<InstancedMeshComponent>(floor, instances);
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "FloorAO.png";
    std::string error;
    ASSERT_TRUE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error)) << error;
    scene()->getComponent<InstancedMeshComponent>(floor).instances[1].textureRect = Rect(0, 0, 0.5f, 1);
    for (int uvSet : {0, 1}) {
        request.uvSet = uvSet;
        EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error));
        EXPECT_NE(error.find("instance"), std::string::npos) << error;
    }
    request.assign = false;
    EXPECT_TRUE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error)) << error;
}

TEST_F(VertexColorOutput, TextureAORechecksMaterialAndRejectsUnsafeOrOccupiedPaths) {
    const Entity floor = addGrid("Floor", 1);
    Material& material = scene()->getComponent<MeshComponent>(floor).submeshes[0].material;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    std::string error;
    for (const char* path : {"../escape.png", "/escape.png", ".hidden/ao.png", "a/../ao.png", "ao.bin", "C:/ao.png",
                             "build/ao.png", "models/node_modules/ao.png", "Island.terrainworld/textures/ao.png"}) {
        request.path = path;
        EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error)) << path;
    }
#ifndef _WIN32
    fs::create_directory(dir.path() / "sibling");
    fs::create_directory_symlink(dir.path() / "sibling", project->getAssetsPath() / "outside");
    request.path = "outside/ao.png";
    EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error));
#endif
    request.path = "textures/Floor.png";
    const fs::path file = project->getAssetsPath() / request.path;
    const fs::path meta = AssetTypes::metaPathFor(file);
    const auto output = vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error);
    ASSERT_NE(output, nullptr) << error;
    EXPECT_FALSE(fs::exists(file));
    material.roughnessFactor = 0.375f;
    EXPECT_FALSE(vce::commitTextureAOOutput(project.get(), sceneId, floor, request, *output, "ao", error));
    EXPECT_FALSE(fs::exists(file));
    EXPECT_FALSE(fs::exists(meta));
    ASSERT_TRUE(io::writeFileAtomic(meta, "reserved").ok());
    EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error));
    EXPECT_TRUE(fs::remove(meta));
    ASSERT_TRUE(io::writeFileAtomic(file, "existing").ok());
    EXPECT_FALSE(vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error));
    std::string actual;
    ASSERT_TRUE(assetio::readFile(file, actual));
    EXPECT_EQ(actual, "existing");
    EXPECT_TRUE(material.occlusionTexture.empty());
}

TEST_F(VertexColorOutput, TextureAORefusesAnOutputFolderThatBecameANestedProject) {
    const Entity floor = addGrid("Floor", 1);
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "sample/textures/Floor.png";
    std::string error;
    const auto output = vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error);
    ASSERT_NE(output, nullptr) << error;
    const fs::path sample = project->getAssetsPath() / "sample";
    ASSERT_TRUE(io::writeFileAtomic(sample / "project.yaml", "name: Sample\n").ok());
    EXPECT_FALSE(vce::commitTextureAOOutput(project.get(), sceneId, floor, request, *output, "ao", error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(fs::exists(sample / "textures"));
    EXPECT_TRUE(scene()->getComponent<MeshComponent>(floor).submeshes[0].material.occlusionTexture.empty());
    EXPECT_EQ(steps(), 0u);
}

TEST_F(VertexColorOutput, TextureAOCancellationAndCompetingCreatorLeaveNoPartialOutput) {
    const Entity floor = addGrid("Floor", 1);
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.path = "new-folder/Floor.png";
    const fs::path file = project->getAssetsPath() / request.path;
    const fs::path meta = AssetTypes::metaPathFor(file);
    const size_t count = steps();
    std::string error;
    const auto output = vce::prepareTextureAOOutput(project.get(), sceneId, floor, request, error);
    ASSERT_NE(output, nullptr) << error;
    EXPECT_FALSE(fs::exists(file.parent_path()));
    request.cancelled = [] { return true; };
    EXPECT_FALSE(vce::commitTextureAOOutput(project.get(), sceneId, floor, request, *output, "ao", error));
    EXPECT_FALSE(fs::exists(file.parent_path()));

    // Introduce another creator after validation but before the atomic publish.
    bool created = false;
    request.cancelled = [&] {
        if (!created) created = io::writeFileAtomic(file, "someone else").ok();
        return false;
    };
    EXPECT_FALSE(vce::commitTextureAOOutput(project.get(), sceneId, floor, request, *output, "ao", error));
    ASSERT_TRUE(created);
    EXPECT_FALSE(fs::exists(meta));
    std::string actual;
    ASSERT_TRUE(assetio::readFile(file, actual));
    EXPECT_EQ(actual, "someone else");
    EXPECT_EQ(steps(), count);
    EXPECT_TRUE(scene()->getComponent<MeshComponent>(floor).submeshes[0].material.occlusionTexture.empty());
}

// ---- materials (R72, R73, Table 2)

TEST_F(VertexColorOutput, LightingSetupProtectsExistingColorsAndMaterialBindings) {
    const Entity clean = addBox("Clean");
    const Entity painted = addBox("Painted");
    ASSERT_TRUE(edit(painted, {fillAll(Vector4(1, 0, 0, 0.3f))}).ok);
    const uint64_t before = hashOf(painted);
    const size_t count = steps();
    auto info = [&](Entity entity) {
        const auto targets = vce::listTargets(project.get(), sceneId, entity);
        EXPECT_EQ(targets.size(), 1u);
        return targets.empty() ? vce::TargetInfo() : targets.front();
    };
    EXPECT_TRUE(info(clean).canUseAlphaForOcclusion(scene()));
    EXPECT_FALSE(info(painted).canUseAlphaForOcclusion(scene()));
    auto& buffer = scene()->getComponent<MeshComponent>(clean).buffer;
    auto* color = buffer.getAttribute(AttributeType::COLOR);
    ASSERT_NE(color, nullptr);
    ASSERT_GT(buffer.getCount(), 0u);
    buffer.setVector4(buffer.getCount() - 1, color, Vector4(1, 1, 1, 0.4f));
    EXPECT_FALSE(info(clean).canUseAlphaForOcclusion(scene()));
    EXPECT_FALSE(vce::useAlphaForOcclusion(project.get(), sceneId, {clean}));
    buffer.setVector4(buffer.getCount() - 1, color, Vector4(1, 1, 1, 1));
    EXPECT_FALSE(vce::useAlphaForOcclusion(project.get(), sceneId, {clean, painted}));
    EXPECT_EQ(steps(), count);
    EXPECT_EQ(hashOf(painted), before);
    EXPECT_EQ(info(clean).occlusionChannels, 0);

    Material& material = scene()->getComponent<MeshComponent>(painted).submeshes[0].material;
    auto& channels = material.pbr.edit().vertexColor;
    channels.use = VertexColorUse::MASKS;
    channels.r = VertexColorTarget::ROUGHNESS_MULTIPLY;
    channels.b = VertexColorTarget::OCCLUSION;
    EXPECT_EQ(info(painted).occlusionChannels, vc::CHANNEL_B);
    ASSERT_TRUE(vce::useAlphaForOcclusion(project.get(), sceneId, {clean, painted}));
    EXPECT_EQ(steps(), count + 1);
    EXPECT_EQ(info(clean).occlusionChannels, vc::CHANNEL_A);
    EXPECT_EQ(info(painted).occlusionChannels, vc::CHANNEL_B);
    EXPECT_EQ(channels.r, VertexColorTarget::ROUGHNESS_MULTIPLY);
    EXPECT_EQ(hashOf(painted), before);
    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(info(clean).canUseAlphaForOcclusion(scene()));
    EXPECT_EQ(info(painted).occlusionChannels, vc::CHANNEL_B);

    material.lighting = MaterialLighting::NONE;
    EXPECT_EQ(info(painted).occlusionChannels, 0);
    material.lighting = MaterialLighting::AUTO;
    material.shader = "library:vertex_blend";
    EXPECT_EQ(info(painted).occlusionChannels, 0);
    auto& cleanMesh = scene()->getComponent<MeshComponent>(clean);
    cleanMesh.customShader = "library:vertex_blend";
    EXPECT_FALSE(info(clean).canUseAlphaForOcclusion(scene()));
    cleanMesh.customShader = "";
    scene()->setDefaultCustomShader(ShaderType::MESH, "library:vertex_blend");
    EXPECT_FALSE(info(clean).canUseAlphaForOcclusion(scene()));
    scene()->setDefaultCustomShader(ShaderType::MESH, "");
    LatticeModifierComponent lattice;
    lattice.bindings.emplace_back().mask = LatticeMaskChannel::INVERTED_ALPHA;
    scene()->addComponent<LatticeModifierComponent>(clean, lattice);
    EXPECT_FALSE(info(clean).canUseAlphaForOcclusion(scene()));
    scene()->removeComponent<LatticeModifierComponent>(clean);
    EXPECT_TRUE(info(clean).canUseAlphaForOcclusion(scene()));
    project->linkMaterialFile(sceneId, clean, 0, "materials/shared.material");
    EXPECT_FALSE(info(clean).canUseAlphaForOcclusion(scene()));
    EXPECT_FALSE(vce::useAlphaForOcclusion(project.get(), sceneId, {clean}));
}

TEST_F(VertexColorOutput, MaterialWarningsNameTheIgnoredChannelsAndTheFix) {
    const Entity box = addBox();
    Material& material = scene()->getComponent<MeshComponent>(box).submeshes[0].material;
    auto codes = [&](vc::ChannelMask painted) {
        std::string out;
        for (const vc::Warning& warning : vce::materialWarnings(project.get(), sceneId, box, painted)) out += warning.code + ": " + warning.message + "\n";
        return out;
    };
    // Lit Tint reads RGB and A
    EXPECT_EQ(codes(vc::CHANNELS_RGBA), "");
    // Tint without Alpha multiplies opacity ignores A
    MaterialPbrExtensions pbr = material.pbr;
    pbr.vertexColor.alphaOpacity = false;
    material.pbr = pbr;
    EXPECT_NE(codes(vc::CHANNEL_A).find("material_ignores_channels"), std::string::npos);
    EXPECT_NE(codes(vc::CHANNEL_A).find("channel A"), std::string::npos) << codes(vc::CHANNEL_A);
    EXPECT_EQ(codes(vc::CHANNELS_RGB), "");
    // Off ignores everything, and says how to turn it on
    pbr.vertexColor.use = VertexColorUse::OFF;
    material.pbr = pbr;
    EXPECT_NE(codes(vc::CHANNEL_R).find("Vertex Color Use"), std::string::npos) << codes(vc::CHANNEL_R);
    // Masks: R to roughness reads R; G unmapped is ignored
    pbr.vertexColor.use = VertexColorUse::MASKS;
    pbr.vertexColor.r = VertexColorTarget::ROUGHNESS_MULTIPLY;
    material.pbr = pbr;
    EXPECT_EQ(codes(vc::CHANNEL_R), "");
    EXPECT_NE(codes(vc::CHANNEL_G).find("channel G"), std::string::npos) << codes(vc::CHANNEL_G);

    // R73's fix: Off back to Tint with Alpha multiplies opacity, one step, undoable
    pbr.vertexColor.use = VertexColorUse::OFF;
    material.pbr = pbr;
    const size_t before = steps();
    std::string fixError;
    std::vector<vc::Warning> warnings = vce::materialWarnings(project.get(), sceneId, box, vc::CHANNELS_RGBA);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(vce::fixMaterialWarning(project.get(), sceneId, box, warnings[0], &fixError)) << fixError;
    EXPECT_EQ(codes(vc::CHANNELS_RGBA), "");
    EXPECT_EQ(steps(), before + 1);
    ASSERT_TRUE(history->undo());
    EXPECT_NE(codes(vc::CHANNEL_R), "");
    // Masks with A unmapped: the fix maps A to opacity
    pbr.vertexColor.use = VertexColorUse::MASKS;
    material.pbr = pbr;
    warnings = vce::materialWarnings(project.get(), sceneId, box, vc::CHANNEL_A);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(vce::fixMaterialWarning(project.get(), sceneId, box, warnings[0], &fixError)) << fixError;
    EXPECT_EQ(((const MaterialPbrExtensions&)material.pbr).vertexColor.a, VertexColorTarget::OPACITY);
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(vce::fixMaterialWarning(project.get(), sceneId, box, {"low_density", "x"}, &fixError));

    // R7, R72: what each channel feeds, after its name
    std::string error;
    ASSERT_TRUE(vce::ensureComponent(project.get(), sceneId, box, &error)) << error;
    history->addCommandNoMerge(new PropertyCmd<std::string>(project.get(), sceneId, box, ComponentType::VertexColorsComponent, "channelNames[0]", std::string("Moss")));
    std::array<std::string, 4> uses = vce::channelUses(project.get(), sceneId, box);
    EXPECT_EQ(uses[0], "Moss (Lit: " + std::string(MaterialPbr::getVertexColorTargetLabel(VertexColorTarget::ROUGHNESS_MULTIPLY)) + ")");
    EXPECT_EQ(uses[1], "") << "R is mapped: G and B feed nothing (RGB tints only when R, G and B are all unmapped)";

    // vertex_blend with two layers reads R only
    material.shader = "library:vertex_blend";
    EXPECT_EQ(codes(vc::CHANNEL_R), "");
    EXPECT_NE(codes(vc::CHANNEL_B).find("Layers"), std::string::npos) << codes(vc::CHANNEL_B);
    uses = vce::channelUses(project.get(), sceneId, box);
    EXPECT_EQ(uses[0], "Moss (vertex_blend: Layer R)");
    EXPECT_EQ(uses[2], "");
}

// ---- the Inspector (R100)

TEST_F(VertexColorOutput, InspectorRowsAreUnityLabelsOnRealFields) {
    const Entity box = addBox();
    std::string error;
    ASSERT_TRUE(vce::ensureComponent(project.get(), sceneId, box, &error)) << error;
    std::set<std::string> labels;
    for (const VertexColorInspectorRow& row : vertexColorInspectorRows()) {
        labels.insert(row.label);
        EXPECT_NE(Catalog::findProperty(scene(), box, ComponentType::VertexColorsComponent, row.property).ref, nullptr) << row.property;
        EXPECT_STRNE(row.help, "") << row.property;
        EXPECT_EQ(std::string(row.label).find("Element"), std::string::npos) << "the channel names are R, G, B and A rows";
    }
    for (const char* wanted : {"Data", "Format", "Initial Value", "R Channel", "G Channel", "B Channel", "A Channel"}) {
        EXPECT_TRUE(labels.count(wanted)) << wanted;
    }

    std::vector<VertexColorTargetRow> rows = vertexColorTargetRows(project.get(), sceneId, box);
    ASSERT_EQ(rows.size(), 1u);
    const uint32_t vertices = vce::listTargets(project.get(), sceneId, box)[0].vertexCount;
    EXPECT_EQ(rows[0].detail, vertexColorCount(vertices) + " vertices, not painted");

    // a face of its own color: the vertices its hard edges add
    vc::Op face;
    face.type = vc::OpType::Set;
    face.target.kind = vc::TargetKind::Faces;
    face.target.ids = {0};
    face.value = kRed;
    ASSERT_TRUE(edit(box, {face}).ok);
    rows = vertexColorTargetRows(project.get(), sceneId, box);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_TRUE(rows[0].painted);
    EXPECT_NE(rows[0].detail.find("vertices for hard edges"), std::string::npos) << rows[0].detail;
    EXPECT_EQ(vertexColorCount(1204), "1,204");

    // Format goes through the file: one step, values converted, undone together
    const size_t before = steps();
    ASSERT_TRUE(vce::setFormat(project.get(), sceneId, box, vc::Format::RGBA16F, &error)) << error;
    EXPECT_EQ(colorsOf(box)->format, vc::Format::RGBA16F);
    EXPECT_EQ(colorsOf(box)->loaded->format, vc::Format::RGBA16F);
    EXPECT_EQ(steps(), before + 1);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(colorsOf(box)->format, vc::Format::RGBA8);
    EXPECT_EQ(colorsOf(box)->loaded->format, vc::Format::RGBA8);
}

} // namespace vertex_color_output_test

}  // namespace VertexColorOutputTest_cpp
