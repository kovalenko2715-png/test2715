// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Preserve Hierarchy (spec S94 F44, R4/R52): a model whose file holds one static mesh node loads
// it into its own GameObject (the root's Mesh stays empty) when ModelComponent::preserveHierarchy
// is on, as one with clips or several skins already does; off, the loader bakes the lone mesh
// into the root as before.
// Collapse Single Root (spec S94 F51, #992): the scene root a file marks is the Model itself, so a
// Model placed at T draws at T in every layout (not at T times the node's own transform), its
// skin poses as without the marker, and its clip paths (a Unity port's too) start below it.

#include <gtest/gtest.h>

#include "Scene.h"
#include "animation/ClipBinding.h"
#include "animation/ModelSubClips.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "math/AABB.h"
#include "object/Model.h"
#include "subsystem/MeshSystem.h"
#include "unity/UnityAnimImport.h"
#include "util/FbxImporter.h"

#include "support/ModelFixtures.h"
#include "support/TextureCorpus.h"

#include "tiny_gltf.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

namespace ModelHierarchyTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::test;
namespace fs = std::filesystem;
using GJson = nlohmann::ordered_json;

namespace {

    // Root > Body: one triangle mesh, the body a metre up
    fs::path writeSingleMeshModel(const std::string& name) {
        GltfBuild build;
        const std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        GJson primitive = {{"attributes", {{"POSITION", build.addFloats(positions, 3, 34962, true)}}},
                           {"indices", build.addIndices({0, 1, 2}, 5123)}};
        build.json["meshes"].push_back({{"name", "Body"}, {"primitives", {primitive}}});
        build.json["nodes"] = GJson::array({{{"name", "Root"}, {"children", {1}}},
                                            {{"name", "Body"}, {"mesh", 0}, {"translation", {0, 1, 0}}}});
        build.json["scenes"] = GJson::array({{{"nodes", {0}}}});
        build.json["scene"] = 0;
        const fs::path dir = fs::temp_directory_path() / "jasperengine-editor-tests-hierarchy";
        fs::create_directories(dir);
        const fs::path file = dir / (name + ".glb");
        const std::vector<uint8_t> bytes = build.glb();
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return file;
    }

    void writeBytes(const fs::path& file, const std::vector<uint8_t>& bytes) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    void writeText(const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    }

    // Toilet (0.9 m up, a quarter turn about y, a triangle) > Lid (0.5 m up, a triangle): the
    // Dou furniture's shape, its top node marked as the model's own GameObject when `marked`
    fs::path writeToiletModel(const fs::path& dir, const std::string& name, bool marked, bool lid) {
        GltfBuild build;
        GJson primitive = {{"attributes", {{"POSITION", build.addFloats({0, 0, 0, 1, 0, 0, 0, 1, 0}, 3, 34962, true)}}},
                           {"indices", build.addIndices({0, 1, 2}, 5123)}};
        build.json["meshes"].push_back({{"name", "Tri"}, {"primitives", {primitive}}});
        const double turn = std::sqrt(0.5);
        GJson toilet = {{"name", "Toilet"}, {"mesh", 0}, {"translation", {0.0, 0.9, 0.0}}, {"rotation", {0.0, turn, 0.0, turn}}};
        if (lid) toilet["children"] = {1};
        build.json["nodes"] = GJson::array({toilet});
        if (lid) build.json["nodes"].push_back({{"name", "Lid"}, {"mesh", 0}, {"translation", {0.0, 0.5, 0.0}}});
        GJson root = {{"nodes", {0}}};
        if (marked) root["extras"] = {{"jasperengineModelRoot", true}};
        build.json["scenes"] = GJson::array({root});
        build.json["scene"] = 0;
        const fs::path file = dir / (name + ".glb");
        writeBytes(file, build.glb());
        return file;
    }

    Matrix4 localOf(Scene& scene, Entity entity) {
        const Transform& t = scene.getComponent<Transform>(entity);
        return Matrix4::composeTRS(t.position, t.rotation, t.scale);
    }

    // the world matrix the Transform chain makes (no system update needed)
    Matrix4 worldOf(Scene& scene, Entity entity) {
        Matrix4 world = localOf(scene, entity);
        for (Entity parent = scene.getComponent<Transform>(entity).parent; parent != NULL_ENTITY;
             parent = scene.getComponent<Transform>(parent).parent) {
            world = localOf(scene, parent) * world;
        }
        return world;
    }

    ::testing::AssertionResult sameMatrix(const Matrix4& a, const Matrix4& b, float tolerance = 1e-4f) {
        for (int c = 0; c < 4; c++) {
            for (int r = 0; r < 4; r++) {
                if (std::fabs(a[c][r] - b[c][r]) > tolerance) {
                    return ::testing::AssertionFailure() << "element [" << c << "][" << r << "]: " << a[c][r] << " vs " << b[c][r];
                }
            }
        }
        return ::testing::AssertionSuccess();
    }

    Entity childNamed(Scene& scene, Entity parent, const std::string& name) {
        for (Entity child : anim::getChildren(&scene, parent)) {
            if (scene.getEntityName(child) == name) return child;
        }
        return NULL_ENTITY;
    }

    Entity findNamed(Scene& scene, Entity root, const std::string& name) {
        for (Entity child : anim::getChildren(&scene, root)) {
            if (scene.getEntityName(child) == name) return child;
            const Entity below = findNamed(scene, child, name);
            if (below != NULL_ENTITY) return below;
        }
        return NULL_ENTITY;
    }

    // names, local values and submesh counts under (and of) the model: what a layout builds
    std::string hierarchyDump(Scene& scene, Entity entity, int depth = 0) {
        const Transform& t = scene.getComponent<Transform>(entity);
        const MeshComponent* mesh = scene.findComponent<MeshComponent>(entity);
        char line[256];
        std::snprintf(line, sizeof(line), "%*s%s p(%.3f %.3f %.3f) r(%.3f %.3f %.3f %.3f) s(%.3f %.3f %.3f) m%u\n", depth * 2, "",
                      scene.getEntityName(entity).c_str(), t.position.x, t.position.y, t.position.z, t.rotation.w, t.rotation.x,
                      t.rotation.y, t.rotation.z, t.scale.x, t.scale.y, t.scale.z, mesh ? mesh->numSubmeshes : 0u);
        std::string out = line;
        for (Entity child : anim::getChildren(&scene, entity)) out += hierarchyDump(scene, child, depth + 1);
        return out;
    }

    // A handwritten ASCII FBX 7.4 (metres, y up): null nodes and nodes drawing a 2 m cube, each
    // under the one named as its parent (empty: the file's root)
    struct FbxNodeSpec {
        std::string name;
        std::string parent;
        Vector3 translation;
        Vector3 rotation;   // degrees, x y z
        bool mesh = false;
        Vector3 scale = Vector3(1.0f, 1.0f, 1.0f);
    };

    std::string fbxText(const std::vector<FbxNodeSpec>& nodes) {
        std::string text =
            "; FBX 7.4.0 project file\n"
            "FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
            "GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
            "\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",100\n\t}\n}\n"
            "Documents:  {\n\tCount: 1\n\tDocument: 1000, \"\", \"Scene\" {\n\t\tRootNode: 0\n\t}\n}\n"
            "Objects:  {\n"
            "\tGeometry: 100, \"Geometry::Cube\", \"Mesh\" {\n"
            "\t\tVertices: *24 {\n\t\t\ta: -1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1\n\t\t}\n"
            "\t\tPolygonVertexIndex: *24 {\n\t\t\ta: 0,3,2,-2,4,5,6,-8,0,1,5,-5,3,7,6,-3,0,4,7,-4,1,2,6,-6\n\t\t}\n"
            "\t\tGeometryVersion: 124\n\t}\n";
        auto idOf = [&](const std::string& name) {
            for (size_t i = 0; i < nodes.size(); i++) {
                if (nodes[i].name == name) return std::to_string(200 + i);
            }
            return std::string("0");
        };
        std::string connections;
        for (size_t i = 0; i < nodes.size(); i++) {
            const FbxNodeSpec& node = nodes[i];
            char values[384];
            std::snprintf(values, sizeof(values),
                          "\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",%g,%g,%g\n"
                          "\t\tP: \"Lcl Rotation\", \"Lcl Rotation\", \"\", \"A\",%g,%g,%g\n"
                          "\t\tP: \"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",%g,%g,%g\n",
                          node.translation.x, node.translation.y, node.translation.z, node.rotation.x, node.rotation.y, node.rotation.z,
                          node.scale.x, node.scale.y, node.scale.z);
            const std::string id = std::to_string(200 + i);
            text += "\tModel: " + id + ", \"Model::" + node.name + "\", \"" + (node.mesh ? "Mesh" : "Null") + "\" {\n\t\tVersion: 232\n"
                    "\t\tProperties70:  {\n" + values + "\t\t}\n\t}\n";
            connections += "\tC: \"OO\"," + id + "," + idOf(node.parent) + "\n";
            if (node.mesh) connections += "\tC: \"OO\",100," + id + "\n";
        }
        return text + "}\nConnections:  {\n" + connections + "}\n";
    }

    // converts `fbxText` with Collapse Single Root on or off (its sidecar), into dir/<name>.glb
    fs::path importFbx(const fs::path& dir, const std::string& name, const std::string& text, bool collapse) {
        const fs::path fbx = dir / "assets" / (name + ".fbx");
        writeText(fbx, text);
        writeText(fs::path(fbx.string() + ".meta"), std::string("import:\n  modelImporter:\n    version: 1\n    collapseSingleRoot: ") +
                                                    (collapse ? "true" : "false") + "\n");
        const fs::path glb = dir / (name + ".glb");
        const editor::FbxImporter::Result result = editor::FbxImporter::import(fbx, glb, dir / "assets", true);
        EXPECT_TRUE(result.success) << result.error;
        return glb;
    }

    // rigged_cube.fbx (a two-bone skin, a blend shape, "Take 001") under one null, Character
    // (0.9 m up; turned `rotation`, scaled `scale`)
    std::string riggedUnderOneNode(const std::string& rotation = "0,90,0", const std::string& scale = "1,1,1") {
        std::ifstream in(fs::path(JASPER_TEST_FIXTURES_DIR) / "rigged_cube.fbx", std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto swap = [&](const std::string& from, const std::string& to) {
            const size_t at = text.find(from);
            EXPECT_NE(at, std::string::npos) << from;
            if (at != std::string::npos) text.replace(at, from.size(), to);
        };
        swap("\tC: \"OO\",200,0\n", "\tC: \"OO\",900,0\n\tC: \"OO\",200,900\n");
        swap("\tC: \"OO\",400,0\n", "\tC: \"OO\",400,900\n");
        swap("\tModel: 200, ", "\tModel: 900, \"Model::Character\", \"Null\" {\n\t\tVersion: 232\n\t\tProperties70:  {\n"
             "\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",0,0.9,0\n"
             "\t\t\tP: \"Lcl Rotation\", \"Lcl Rotation\", \"\", \"A\"," + rotation + "\n"
             "\t\t\tP: \"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\"," + scale + "\n\t\t}\n\t}\n\tModel: 200, ");
        return text;
    }

    // the Transform create_entity gives a Model after its first load: every value explicit
    void place(Scene& scene, Entity entity, const Vector3& position) {
        Transform& transform = scene.getComponent<Transform>(entity);
        transform.position = position;
        transform.rotation = Quaternion::IDENTITY;
        transform.scale = Vector3::UNIT_SCALE;
        transform.needUpdate = true;
    }

}

TEST(ModelHierarchyTest, PreserveHierarchySingleMesh) {
    const fs::path file = writeSingleMeshModel("single");
    {
        // the loader's own rule: the lone static mesh is baked into the root
        Scene scene;
        Model model(&scene);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
        EXPECT_EQ(scene.getComponent<MeshComponent>(model.getEntity()).numSubmeshes, 1u);
        EXPECT_TRUE(scene.getComponent<ModelComponent>(model.getEntity()).meshNodesMapping.empty());
    }
    Scene scene;
    Model model(&scene);
    model.setPreserveHierarchy(true);
    ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
    const ModelComponent& component = scene.getComponent<ModelComponent>(model.getEntity());
    EXPECT_EQ(scene.getComponent<MeshComponent>(model.getEntity()).numSubmeshes, 0u) << "the root draws nothing";
    EXPECT_EQ(component.nodesIdMapping.size(), 2u) << "every glTF node has an entity";
    const auto body = component.meshNodesMapping.find(1);
    ASSERT_NE(body, component.meshNodesMapping.end());
    const MeshComponent* mesh = scene.findComponent<MeshComponent>(body->second);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->numSubmeshes, 1u) << "the Body node's own GameObject draws it";
    EXPECT_EQ(scene.getEntityName(body->second), "Body");
    EXPECT_NEAR(scene.getComponent<Transform>(body->second).position.y, 1.0f, 1e-5f) << "the node keeps its transform";
}

TEST(ModelHierarchyTest, CollapsedRootDrawsAtTheModelTransformInEveryLayout) {
    editor::test::ScratchDir scratch("model-collapsed-root");
    const Vector3 at(5.0f, 0.0f, 2.0f);
    const Matrix4 placed = Matrix4::translateMatrix(at);
    const Matrix4 lidLocal = Matrix4::translateMatrix(Vector3(0.0f, 0.5f, 0.0f));
    struct Layout { const char* name; bool lid; bool preserve; };
    for (const Layout& layout : {Layout{"lone mesh", false, false}, Layout{"flat parts", true, false}, Layout{"node hierarchy", true, true}}) {
        SCOPED_TRACE(layout.name);
        const fs::path file = writeToiletModel(scratch.path, std::string("marked_") + (layout.lid ? "lid" : "plain"), true, layout.lid);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(layout.preserve);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
        const Entity entity = model.getEntity();
        // a first load gives the Model the node's own values, as Unity's prefab root has them
        const Transform& own = scene.getComponent<Transform>(entity);
        EXPECT_NEAR(own.position.y, 0.9f, 1e-5f) << "the node's own position is the Model's default";
        EXPECT_NEAR(std::fabs(own.rotation.y), std::sqrt(0.5f), 1e-4f) << "and its rotation";
        EXPECT_EQ(childNamed(scene, entity, "RootNode"), NULL_ENTITY);

        place(scene, entity, at);
        // the Toilet's triangle: on the Model's own Mesh, or a GameObject of its name at identity
        const Entity toilet = childNamed(scene, entity, "Toilet");
        const Entity drawsToilet = toilet != NULL_ENTITY ? toilet : entity;
        EXPECT_GT(scene.getComponent<MeshComponent>(drawsToilet).numSubmeshes, 0u);
        EXPECT_TRUE(sameMatrix(worldOf(scene, drawsToilet), placed)) << "the Toilet draws at the Model's Transform, not 0.9 m above it\n"
                                                                     << hierarchyDump(scene, entity);
        if (layout.lid) {
            const Entity lid = childNamed(scene, entity, "Lid");
            ASSERT_NE(lid, NULL_ENTITY) << "the Toilet's child hangs from the Model\n" << hierarchyDump(scene, entity);
            EXPECT_TRUE(sameMatrix(worldOf(scene, lid), placed * lidLocal)) << hierarchyDump(scene, entity);
        }
    }
}

TEST(ModelHierarchyTest, UnmarkedModelKeepsTodaysHierarchyInEveryLayout) {
    // the file without the marker builds what it always built (the dumps are the same on main)
    editor::test::ScratchDir scratch("model-unmarked-root");
    const double turn = std::sqrt(0.5);
    const Matrix4 toiletLocal = Matrix4::composeTRS(Vector3(0.0f, 0.9f, 0.0f), Quaternion((float)turn, 0.0f, (float)turn, 0.0f), Vector3::UNIT_SCALE);
    const Matrix4 lidLocal = Matrix4::translateMatrix(Vector3(0.0f, 0.5f, 0.0f));
    struct Layout { const char* name; bool lid; bool preserve; };
    for (const Layout& layout : {Layout{"lone mesh", false, false}, Layout{"flat parts", true, false}, Layout{"node hierarchy", true, true}}) {
        SCOPED_TRACE(layout.name);
        const fs::path file = writeToiletModel(scratch.path, std::string("unmarked_") + (layout.lid ? "lid" : "plain"), false, layout.lid);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(layout.preserve);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
        const Entity entity = model.getEntity();
        const std::string dump = hierarchyDump(scene, entity);
        std::printf("[hierarchy %s]\n%s", layout.name, dump.c_str());
        const Entity toilet = childNamed(scene, entity, "Toilet");
        if (!layout.lid) {
            // the lone mesh is baked into the Model, which takes the scene root's values
            EXPECT_EQ(toilet, NULL_ENTITY) << dump;
            EXPECT_TRUE(sameMatrix(localOf(scene, entity), toiletLocal)) << dump;
            continue;
        }
        ASSERT_NE(toilet, NULL_ENTITY) << dump;
        EXPECT_TRUE(sameMatrix(localOf(scene, entity), Matrix4())) << "the Model keeps its own Transform\n" << dump;
        EXPECT_TRUE(sameMatrix(localOf(scene, toilet), toiletLocal)) << "the Toilet keeps its own transform\n" << dump;
        const Entity lid = layout.preserve ? childNamed(scene, toilet, "Lid") : childNamed(scene, entity, "Lid");
        ASSERT_NE(lid, NULL_ENTITY) << dump;
        EXPECT_TRUE(sameMatrix(worldOf(scene, lid), toiletLocal * lidLocal)) << dump;
    }
}

TEST(ModelHierarchyTest, CollapsedFbxRootPlacesAtItsTransform) {
    // the Dou toilet: one FBX node 0.9 m up and turned, drawing a cube; Unity's instance Transform T
    editor::test::ScratchDir scratch("model-collapsed-fbx");
    const std::string text = fbxText({{"Toilet", "", Vector3(0.0f, 0.9f, 0.0f), Vector3(0.0f, 90.0f, 0.0f), true}});
    const Vector3 at(-3.0f, 0.0f, 4.0f);
    for (bool preserve : {false, true}) {
        SCOPED_TRACE(preserve ? "node hierarchy" : "lone mesh");
        const fs::path glb = importFbx(scratch.path, "toilet", text, true);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(preserve);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), glb.string()));
        const Entity entity = model.getEntity();
        EXPECT_EQ(findNamed(scene, entity, "RootNode"), NULL_ENTITY) << hierarchyDump(scene, entity);
        place(scene, entity, at);
        const Entity toilet = childNamed(scene, entity, "Toilet");
        const Entity draws = toilet != NULL_ENTITY ? toilet : entity;
        EXPECT_GT(scene.getComponent<MeshComponent>(draws).numSubmeshes, 0u) << hierarchyDump(scene, entity);
        EXPECT_TRUE(sameMatrix(worldOf(scene, draws), Matrix4::translateMatrix(at))) << hierarchyDump(scene, entity);
        // and no offset is left in the cube's vertices (a lone mesh bakes the nodes above it)
        const AABB& box = scene.getComponent<MeshComponent>(draws).verticesAABB;
        ASSERT_FALSE(box.isNull());
        EXPECT_NEAR(box.getCenter().y, 0.0f, 1e-3f) << "the node's 0.9 m stays out of the vertices";
        EXPECT_NEAR(box.getMaximum().y, 1.0f, 1e-3f);
    }
}

TEST(ModelHierarchyTest, CollapsedRigPosesAsTheFullHierarchy) {
    // a skin under one null, Character (0.9 m up, a quarter turn): collapsed, the Model stands for
    // Character, so every joint's world matrix and skinning product is the full hierarchy's
    editor::test::ScratchDir scratch("model-collapsed-rig");
    // a quarter turn about y, and the AK-47's unit conversion on its one node (#992's last comment:
    // -90 degrees about x and 100 times)
    for (const auto& [rotation, scale] : {std::pair<std::string, std::string>{"0,90,0", "1,1,1"},
                                          std::pair<std::string, std::string>{"-90,0,0", "100,100,100"}}) {
    SCOPED_TRACE(rotation + " scaled " + scale);
    const float tolerance = scale == "1,1,1" ? 1e-4f : 1e-2f;
    const std::string text = riggedUnderOneNode(rotation, scale);
    const fs::path full = importFbx(scratch.path, "full" + scale, text, false);
    const fs::path collapsed = importFbx(scratch.path, "collapsed" + scale, text, true);
    Scene fullScene, collapsedScene;
    Model fullModel(&fullScene), collapsedModel(&collapsedScene);
    fullModel.setPreserveHierarchy(true);
    collapsedModel.setPreserveHierarchy(true);
    ASSERT_TRUE(fullScene.getSystem<MeshSystem>()->loadGLTF(fullModel.getEntity(), full.string()));
    ASSERT_TRUE(collapsedScene.getSystem<MeshSystem>()->loadGLTF(collapsedModel.getEntity(), collapsed.string()));
    const Entity fullRoot = fullModel.getEntity();
    const Entity collapsedRoot = collapsedModel.getEntity();
    EXPECT_NE(findNamed(fullScene, fullRoot, "Character"), NULL_ENTITY);
    EXPECT_EQ(findNamed(collapsedScene, collapsedRoot, "Character"), NULL_ENTITY) << hierarchyDump(collapsedScene, collapsedRoot);
    ASSERT_NE(childNamed(collapsedScene, collapsedRoot, "Root"), NULL_ENTITY) << hierarchyDump(collapsedScene, collapsedRoot);

    auto skinProducts = [](Scene& scene, Entity root) {
        std::map<std::string, Matrix4> out;
        const ModelComponent& model = scene.getComponent<ModelComponent>(root);
        for (const ModelSkinBinding& binding : model.skinBindings) {
            for (size_t j = 0; j < binding.joints.size(); j++) {
                if (binding.joints[j] == NULL_ENTITY) continue;
                out[scene.getEntityName(binding.joints[j])] = worldOf(scene, binding.joints[j]) * binding.inverseBindMatrices[j];
            }
        }
        return out;
    };
    for (int pose = 0; pose < 2; pose++) {
        SCOPED_TRACE(pose ? "Bone turned" : "rest");
        if (pose) {
            // the take's pose at its end: Bone a quarter turn about z
            for (auto [scene, root] : {std::pair<Scene*, Entity>{&fullScene, fullRoot}, std::pair<Scene*, Entity>{&collapsedScene, collapsedRoot}}) {
                const Entity bone = findNamed(*scene, root, "Bone");
                ASSERT_NE(bone, NULL_ENTITY);
                scene->getComponent<Transform>(bone).rotation = Quaternion(90.0f, Vector3(0.0f, 0.0f, 1.0f));
            }
        }
        for (const char* name : {"Root", "Bone"}) {
            const Entity a = findNamed(fullScene, fullRoot, name);
            const Entity b = findNamed(collapsedScene, collapsedRoot, name);
            ASSERT_NE(a, NULL_ENTITY);
            ASSERT_NE(b, NULL_ENTITY);
            EXPECT_TRUE(sameMatrix(worldOf(fullScene, a), worldOf(collapsedScene, b), tolerance)) << name;
        }
        const auto fullProducts = skinProducts(fullScene, fullRoot);
        const auto collapsedProducts = skinProducts(collapsedScene, collapsedRoot);
        ASSERT_TRUE(collapsedProducts.count("Root") && collapsedProducts.count("Bone"));
        for (const char* name : {"Root", "Bone"}) {
            ASSERT_TRUE(fullProducts.count(name));
            EXPECT_TRUE(sameMatrix(fullProducts.at(name), collapsedProducts.at(name), tolerance)) << "what " << name << " draws";
        }
    }

    // the take's tracks start below the Model, and every one binds
    const ModelComponent& component = collapsedScene.getComponent<ModelComponent>(collapsedRoot);
    ASSERT_TRUE(component.gltfModel);
    ASSERT_FALSE(component.gltfModel->animations.empty());
    ClipData clip;
    std::vector<ClipWarning> warnings;
    std::string error;
    ASSERT_TRUE(anim::buildSubClip(*component.gltfModel, 0, clip, warnings, &error)) << error;
    ASSERT_FALSE(clip.tracks.empty());
    for (const ClipTrackData& track : clip.tracks) {
        EXPECT_EQ(track.path.find("RootNode"), std::string::npos) << track.path;
        EXPECT_EQ(track.path.find("Character"), std::string::npos) << track.path;
        EXPECT_NE(anim::resolvePath(&collapsedScene, collapsedRoot, track.path), NULL_ENTITY) << track.path;
    }
    }
}

TEST(ModelHierarchyTest, CollapsedRootKeepsItsTurnAndScale) {
    // #992's AK-47: its one node turns -90 degrees about x and scales 100 times (the unit
    // conversion). Collapsed, a new Model takes those values on its own Transform, so every vertex
    // stands where the full hierarchy puts it; dropping them would leave the rifle 1/100 its size.
    editor::test::ScratchDir scratch("model-collapsed-ak");
    const std::string text = fbxText({{"AK47", "", Vector3(0.0f, 0.2f, 0.0f), Vector3(-90.0f, 0.0f, 0.0f), true, Vector3(100.0f, 100.0f, 100.0f)}});
    // the world box of what a model draws: each drawing GameObject's vertex box through its world matrix
    auto worldBox = [](Scene& scene, Entity root) {
        AABB box;
        box.setNull();
        std::function<void(Entity)> visit = [&](Entity entity) {
            const MeshComponent* mesh = scene.findComponent<MeshComponent>(entity);
            if (mesh && mesh->numSubmeshes > 0 && !mesh->verticesAABB.isNull()) {
                box.merge(worldOf(scene, entity) * mesh->verticesAABB);
            }
            for (Entity child : anim::getChildren(&scene, entity)) visit(child);
        };
        visit(root);
        return box;
    };
    for (bool preserve : {false, true}) {
        SCOPED_TRACE(preserve ? "node hierarchy" : "lone mesh");
        const fs::path full = importFbx(scratch.path, "ak_full", text, false);
        const fs::path collapsed = importFbx(scratch.path, "ak_collapsed", text, true);
        Scene fullScene, collapsedScene;
        Model fullModel(&fullScene), collapsedModel(&collapsedScene);
        fullModel.setPreserveHierarchy(preserve);
        collapsedModel.setPreserveHierarchy(preserve);
        ASSERT_TRUE(fullScene.getSystem<MeshSystem>()->loadGLTF(fullModel.getEntity(), full.string()));
        ASSERT_TRUE(collapsedScene.getSystem<MeshSystem>()->loadGLTF(collapsedModel.getEntity(), collapsed.string()));
        // the Model's Transform shows the node's own values: Unity's prefab root has them
        const Transform& own = collapsedScene.getComponent<Transform>(collapsedModel.getEntity());
        EXPECT_NEAR(own.scale.x, 100.0f, 1e-3f) << hierarchyDump(collapsedScene, collapsedModel.getEntity());
        EXPECT_NEAR(own.scale.y, 100.0f, 1e-3f);
        EXPECT_NEAR(own.position.y, 0.2f, 1e-5f);
        EXPECT_NEAR(std::fabs(own.rotation.x), std::sqrt(0.5f), 1e-4f) << "a quarter turn about x";
        const AABB a = worldBox(fullScene, fullModel.getEntity());
        const AABB b = worldBox(collapsedScene, collapsedModel.getEntity());
        ASSERT_FALSE(a.isNull());
        ASSERT_FALSE(b.isNull());
        for (int c = 0; c < 3; c++) {
            EXPECT_NEAR(a.getMinimum()[(unsigned)c], b.getMinimum()[(unsigned)c], 1e-2f) << "min " << c;
            EXPECT_NEAR(a.getMaximum()[(unsigned)c], b.getMaximum()[(unsigned)c], 1e-2f) << "max " << c;
        }
        EXPECT_NEAR(b.getMaximum().x - b.getMinimum().x, 200.0f, 1e-2f) << "the 2 m cube 100 times: 200 m, not 0.02";
    }
}

TEST(ModelHierarchyTest, UnityClipPathsBindToACollapsedModel) {
    // fixtures/unity/Idle.anim addresses Hips, Hips/Leg/Foot, Hips/Spine/Head... from the Animator,
    // which in Unity is the FBX's one top node: collapsed, the Model is that node
    const editor::unity::AnimImportResult idle = editor::unity::importAnimFile(fs::path(JASPER_TEST_FIXTURES_DIR) / "unity" / "Idle.anim");
    ASSERT_TRUE(idle.ok) << idle.error;
    editor::test::ScratchDir scratch("model-collapsed-unity");
    const std::string text = fbxText({{"Character", "", Vector3(0.0f, 0.0f, 0.0f), Vector3(-90.0f, 0.0f, 0.0f), false},
                                      {"Hips", "Character", Vector3(0.0f, 1.0f, 0.0f), Vector3(), false},
                                      {"Leg", "Hips", Vector3(0.2f, -0.5f, 0.0f), Vector3(), false},
                                      {"Foot", "Leg", Vector3(0.0f, -0.4f, 0.0f), Vector3(), false},
                                      {"Spine", "Hips", Vector3(0.0f, 0.3f, 0.0f), Vector3(), false},
                                      {"Head", "Spine", Vector3(0.0f, 0.4f, 0.0f), Vector3(), true}});
    for (bool collapse : {false, true}) {
        SCOPED_TRACE(collapse ? "collapsed" : "full");
        const fs::path glb = importFbx(scratch.path, collapse ? "collapsed" : "full", text, collapse);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(true);
        ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), glb.string()));
        int bound = 0;
        for (const ClipTrackData& track : idle.clip.tracks) {
            bound += anim::resolvePath(&scene, model.getEntity(), track.path) != NULL_ENTITY ? 1 : 0;
        }
        if (collapse) {
            EXPECT_EQ(bound, (int)idle.clip.tracks.size()) << hierarchyDump(scene, model.getEntity());
        } else {
            EXPECT_LT(bound, (int)idle.clip.tracks.size()) << "under RootNode/Character the Unity paths miss";
        }
    }
}

TEST(ModelHierarchyTest, RootValuesRuleTakesTheDefaultsAndGivesThemBack) {
    // spec S94 F51's one rule, for a new Model and a placed one (ModelLoadCmd's relayout): a field at
    // its default takes the collapsed node's value, one the scene set keeps its own; the reverse
    // gives back only what holds the node's value, so a turn on and off is the identity
    const Quaternion turn(-90.0f, Vector3(1.0f, 0.0f, 0.0f));
    const Matrix4 ak = Matrix4::composeTRS(Vector3(0.0f, 0.2f, 0.0f), turn, Vector3(100.0f, 100.0f, 100.0f));
    struct Case { const char* name; Vector3 position; Vector3 scale; uint8_t taken; };
    for (const Case& c : {Case{"all at their defaults", Vector3(), Vector3::UNIT_SCALE,
                               (uint8_t)(MeshSystem::ROOT_POSITION | MeshSystem::ROOT_ROTATION | MeshSystem::ROOT_SCALE)},
                          Case{"a scene position", Vector3(2.0f, 0.0f, 3.0f), Vector3::UNIT_SCALE,
                               (uint8_t)(MeshSystem::ROOT_ROTATION | MeshSystem::ROOT_SCALE)},
                          Case{"a scene scale of 2", Vector3(10.0f, 0.0f, 0.0f), Vector3(2.0f, 2.0f, 2.0f), (uint8_t)MeshSystem::ROOT_ROTATION}}) {
        SCOPED_TRACE(c.name);
        Transform transform;
        transform.position = c.position;
        transform.scale = c.scale;
        const Transform before = transform;
        EXPECT_EQ(MeshSystem::takeRootTransform(transform, ak), c.taken);
        if (c.taken & MeshSystem::ROOT_SCALE) {
            EXPECT_NEAR(transform.scale.x, 100.0f, 1e-3f) << "the node's unit conversion is the Model's";
        } else {
            EXPECT_EQ(transform.scale, c.scale) << "the scene's scale stays";
        }
        EXPECT_EQ(MeshSystem::releaseRootTransform(transform, ak), c.taken);
        EXPECT_TRUE(sameMatrix(Matrix4::composeTRS(transform.position, transform.rotation, transform.scale),
                               Matrix4::composeTRS(before.position, before.rotation, before.scale)))
            << "turned off again: the Transform it had";
    }
}

}  // namespace ModelHierarchyTest_cpp
