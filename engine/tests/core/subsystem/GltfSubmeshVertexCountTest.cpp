// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A submesh's vertexCount, which a scene file saves, is right as soon as a glTF is parsed: a reload
// reverses the submeshes (MeshSystem::loadGLTF), and until RenderSystem::loadMesh recomputed the
// count (a new shader variant takes seconds on a GPU's compile threads) a save wrote the count of
// another primitive (test_pose_window.py on the RTX). CPU only: no draw runs here.

#include "Engine.h"
#include "Scene.h"
#include "object/Model.h"
#include "subsystem/MeshSystem.h"

#include "TempDir.h"

#include "json.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

namespace GltfSubmeshVertexCountTest_cpp {

using namespace jasperengine;

namespace {

    const char* const MODEL = "gltf/two_primitive_counts.gltf";

}

TEST(GltfSubmeshVertexCount, RightAfterTheParse){
    Scene scene;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(MODEL));
    const MeshComponent& mesh = scene.getComponent<MeshComponent>(model.getEntity());
    ASSERT_EQ(mesh.numSubmeshes, 2u);
    // reversed: the file's second primitive first
    EXPECT_EQ(mesh.submeshes[0].vertexCount, 6u);
    EXPECT_EQ(mesh.submeshes[1].vertexCount, 3u);
}

TEST(GltfSubmeshVertexCount, ARestoredCountDoesNotSwapOnAReload){
    Scene scene;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(MODEL));
    // what RenderSystem::loadMesh or a scene file left in the slots
    MeshComponent& mesh = scene.getComponent<MeshComponent>(model.getEntity());
    mesh.submeshes[0].vertexCount = 6;
    mesh.submeshes[1].vertexCount = 3;
    ASSERT_TRUE(model.loadModel(MODEL));
    const MeshComponent& reloaded = scene.getComponent<MeshComponent>(model.getEntity());
    ASSERT_EQ(reloaded.numSubmeshes, 2u);
    EXPECT_EQ(reloaded.submeshes[0].vertexCount, 6u);
    EXPECT_EQ(reloaded.submeshes[1].vertexCount, 3u);
}

// #290: the submesh order a model loads in, pinned, and what each submesh says it was built from:
// submesh i of n is primitive n-1-i of its node's mesh (the loader lists them last first), with
// that primitive's material and an FBX import's slot (editor/util/GlbBuilder.cpp's extras)
TEST(GltfSubmeshVertexCount, EachSubmeshNamesItsPrimitiveAndMaterial){
    std::ifstream in(JASPER_TEST_ASSET_DIR "/gltf/three_primitives_apart.gltf");
    std::stringstream text;
    text << in.rdbuf();
    nlohmann::json gltf = nlohmann::json::parse(text.str());
    gltf["materials"] = nlohmann::json::array({{{"name", "Skin"}}, {{"name", "Cloth"}}, {{"name", "Hair"}}});
    for (int p = 0; p < 3; p++){
        gltf["meshes"][0]["primitives"][p]["material"] = p;
        gltf["meshes"][0]["primitives"][p]["extras"] = {{"fbxMaterialSlot", p}, {"fbxMaterial", gltf["materials"][p]["name"]}};
    }
    test::TempDir dir;
    const std::string file = dir.write("slots.gltf", gltf.dump()).generic_string();

    Scene scene;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(file));
    const MeshComponent& mesh = scene.getComponent<MeshComponent>(model.getEntity());
    ASSERT_EQ(mesh.numSubmeshes, 3u);
    const char* const names[] = {"Skin", "Cloth", "Hair"};
    MeshSystem* meshes = scene.getSystem<MeshSystem>().get();
    for (unsigned int s = 0; s < 3; s++){
        EXPECT_EQ(mesh.submeshes[s].sourcePrimitive, 2 - (int)s) << s;
        MeshSystem::SubmeshSource source;
        ASSERT_TRUE(meshes->getSubmeshSource(model.getEntity(), s, source)) << s;
        EXPECT_EQ(source.node, 0);
        EXPECT_EQ(source.primitive, 2 - (int)s);
        EXPECT_EQ(source.material, names[2 - s]);
        EXPECT_EQ(source.fbxSlot, 2 - (int)s);
    }
    MeshSystem::SubmeshSource none;
    EXPECT_FALSE(meshes->getSubmeshSource(model.getEntity(), 3, none));
}

}  // namespace GltfSubmeshVertexCountTest_cpp
