// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A DYNAMIC mesh with spare capacity uploads only the bytes its draws read
// (RenderSystem::updateMeshBuffers, RenderSystem::dynamicUploadBytes): each submesh's index range
// and up to the largest vertex those indices reach, from the start of each buffer; it used to send
// the whole capacity at every update. A draw that reaches past the last upload (a count raised
// without needUpdateBuffer, as a reveal does) uploads again first, so it draws what it drew when
// the whole buffer was there. The bytes are sokol's own count of the frame's buffer updates
// (SystemRender::getBackendFrameCounters). The rule's fallbacks upload the whole. glcore and Vulkan.

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/Mesh.h"
#include "pool/MeshLodPool.h"
#include "render/RenderStats.h"
#include "render/SystemRender.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace MeshDynamicUploadTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    constexpr unsigned int kVertexCapacity = 64;
    constexpr unsigned int kIndexCapacity = 96;

    void setQuad(MeshComponent& mesh, unsigned int first, float half, float y){
        const std::array<Vector3, 4> corners = {Vector3(-half, y, -half), Vector3(-half, y, half), Vector3(half, y, half), Vector3(half, y, -half)};
        Attribute* position = mesh.buffer.getAttribute(AttributeType::POSITION);
        for (unsigned int c = 0; c < 4; c++)
            mesh.buffer.setVector3(first + c, position, corners[c]);
    }

    // positions only, in a DYNAMIC buffer of kVertexCapacity vertices and kIndexCapacity 16-bit
    // indices: vertices 0-3 a small quad A at the centre, 4-7 a larger quad B behind it, the rest
    // triangles over the whole view (drawn only when a draw reads what it should not); indices 0-5
    // draw A, 6-11 B, the rest the large triangles
    void fillCapacityMesh(MeshComponent& mesh){
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.setUsage(BufferUsage::DYNAMIC);
        Attribute* position = mesh.buffer.getAttribute(AttributeType::POSITION);
        for (unsigned int v = 0; v < kVertexCapacity; v++){
            const float side = (v % 3 == 0) ? -50.0f : 50.0f;
            mesh.buffer.setVector3(v, position, Vector3(side, 0.5f, (v % 2 == 0) ? -50.0f : 50.0f));
        }
        setQuad(mesh, 0, 0.2f, 0.0f);
        setQuad(mesh, 4, 0.8f, -0.01f);
        std::vector<uint16_t> indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        for (unsigned int i = (unsigned int)indices.size(); i < kIndexCapacity; i++)
            indices.push_back((uint16_t)(8 + (i % (kVertexCapacity - 8))));
        mesh.indices.clear();
        mesh.indices.setUsage(BufferUsage::DYNAMIC);
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), (unsigned int)indices.size(), (char*)indices.data(), sizeof(uint16_t));
        mesh.vertexCount = kVertexCapacity;
    }

    struct CapacityScene {
        Scene scene;
        Camera camera{&scene};
        Mesh mesh{&scene};

        explicit CapacityScene(bool lod = false){
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 3.0f, 0.01f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
            fillCapacityMesh(component());
            // (no simplified levels but where asked: they are cut from the whole capacity at the load)
            component().lodEnabled = lod;
            Material material;
            material.lighting = MaterialLighting::NONE;
            material.baseColorFactor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
            mesh.setMaterial(material);
            mesh.setFaceCulling(false);
            scene.getSystem<MeshSystem>()->calculateMeshAABB(component());
        }

        ~CapacityScene(){
            Engine::removeScene(&scene);
        }

        MeshComponent& component(){
            return scene.getComponent<MeshComponent>(mesh.getEntity());
        }

        bool settle(){
            Scene* current = &scene;
            const bool loaded = GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
            GpuEnvironment::drawFrames(3);
            return loaded;
        }

        // the buffer bytes one frame uploads past an idle frame's
        long long frameUploadBytes(){
            GpuEnvironment::drawFrames(1);
            const BackendFrameCounters drawn = SystemRender::getBackendFrameCounters();
            GpuEnvironment::drawFrames(1);
            const BackendFrameCounters idle = SystemRender::getBackendFrameCounters();
            EXPECT_TRUE(drawn.valid && idle.valid) << "sokol's frame stats are off";
            return (long long)drawn.bufferUploadBytes - (long long)idle.bufferUploadBytes;
        }
    };

    // white or not, at a fraction of the target from its centre (+x right)
    bool litAt(float dx){
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        const int w = (int)target.getWidth(), h = (int)target.getHeight();
        if (!readTexture(target.getRender().getColorTexture(), w, h, rgba) || rgba.size() < (size_t)(w * h * 4))
            return false;
        const int x = (int)((0.5f + dx) * (float)w);
        const size_t i = ((size_t)(h / 2) * (size_t)w + (size_t)x) * 4;
        return rgba[i] + rgba[i + 1] + rgba[i + 2] > 300;
    }

    constexpr float kCentre = 0.0f;
    constexpr float kRing = 0.12f;   // inside B, outside A

}

// ---- the uploads (GPU)

TEST(MeshDynamicUploadGpu, AnUpdateSendsTheBytesTheDrawsReadAndAReachPastThemUploadsAgain){
    JASPER_REQUIRE_GPU();
    {
        CapacityScene s;
        ASSERT_TRUE(s.settle()) << "the scene never finished loading";
        MeshComponent& mesh = s.component();
        const long long stride = (long long)mesh.buffer.getStride();
        ASSERT_EQ(mesh.buffer.getSize(), (size_t)(kVertexCapacity * stride));
        ASSERT_EQ(mesh.indices.getSize(), (size_t)kIndexCapacity * sizeof(uint16_t));

        // (i) A only: 4 vertices and 6 indices, not the 64 and 96 of the capacity
        mesh.submeshes[0].vertexCount = 6;
        mesh.vertexCount = 4;
        mesh.needUpdateBuffer = true;
        EXPECT_EQ(s.frameUploadBytes(), 4 * stride + 6 * 2) << "the update's bytes";
        EXPECT_TRUE(litAt(kCentre)) << "A";
        EXPECT_FALSE(litAt(kRing)) << "B is not drawn";

        // (ii) B too, without needUpdateBuffer (the whole buffer used to be on the GPU): one
        // upload of the larger range, and B draws as it did
        mesh.submeshes[0].vertexCount = 12;
        EXPECT_EQ(s.frameUploadBytes(), 8 * stride + 12 * 2) << "the reach past the last upload";
        EXPECT_TRUE(litAt(kCentre)) << "A";
        EXPECT_TRUE(litAt(kRing)) << "B, revealed";
        EXPECT_EQ(s.frameUploadBytes(), 0) << "uploaded once, not every frame";

        // (iii) shrunk with an update, then grown again without one
        mesh.submeshes[0].vertexCount = 6;
        mesh.needUpdateBuffer = true;
        EXPECT_EQ(s.frameUploadBytes(), 4 * stride + 6 * 2);
        EXPECT_FALSE(litAt(kRing)) << "B, hidden again";
        mesh.submeshes[0].vertexCount = 12;
        EXPECT_EQ(s.frameUploadBytes(), 8 * stride + 12 * 2);
        EXPECT_TRUE(litAt(kRing)) << "B, shown again";

        // (iv) an edit in place: A grows over the ring, B hidden
        mesh.submeshes[0].vertexCount = 6;
        setQuad(mesh, 0, 0.6f, 0.0f);
        mesh.needUpdateBuffer = true;
        EXPECT_EQ(s.frameUploadBytes(), 4 * stride + 6 * 2);
        EXPECT_TRUE(litAt(kCentre)) << "the edited A";
        EXPECT_TRUE(litAt(kRing)) << "the edited A reaches the ring";
        setQuad(mesh, 0, 0.2f, 0.0f);
        mesh.needUpdateBuffer = true;
        GpuEnvironment::drawFrames(2);
        EXPECT_TRUE(litAt(kCentre));
        EXPECT_FALSE(litAt(kRing)) << "A back as it was";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// ---- what needs this branch's API (the red run, on main's engine, builds the file without it)

// ---- the rule (CPU)

TEST(MeshDynamicUpload, DrawnBytesAreTheIndexRangeAndTheVerticesItReaches){
    MeshComponent mesh;
    fillCapacityMesh(mesh);
    const size_t stride = mesh.buffer.getStride();
    mesh.submeshes[0].vertexCount = 6;
    size_t vertexBytes = 0, indexBytes = 0;
    ASSERT_TRUE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    EXPECT_EQ(vertexBytes, 4 * stride);
    EXPECT_EQ(indexBytes, 6 * sizeof(uint16_t));
    // without the scan only what needs no index read: the index range
    ASSERT_TRUE(RenderSystem::dynamicUploadBytes(mesh, false, vertexBytes, indexBytes));
    EXPECT_EQ(vertexBytes, 0u);
    EXPECT_EQ(indexBytes, 6 * sizeof(uint16_t));
    mesh.submeshes[0].vertexCount = 12;
    ASSERT_TRUE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    EXPECT_EQ(vertexBytes, 8 * stride);
    EXPECT_EQ(indexBytes, 12 * sizeof(uint16_t));
}

// Increasing the first count from 6 to 12 exposes the large quad without changing the last
// index byte of either upload. Its vertices must already be there in the first upload.
TEST(MeshDynamicUpload, TheIndexPrefixCoversGapsBetweenSubmeshes){
    MeshComponent mesh;
    fillCapacityMesh(mesh);
    mesh.numSubmeshes = 2;
    mesh.submeshes[0].vertexCount = 6;
    mesh.submeshes[1].vertexCount = 6;
    mesh.submeshes[1].attributes[AttributeType::INDEX] = Attribute(AttributeDataType::UNSIGNED_SHORT, "indices", 1, 12 * sizeof(uint16_t), 6, false, false);
    Attribute* index = mesh.indices.getAttribute(AttributeType::INDEX);
    for (unsigned int i = 0; i < 6; i++)
        mesh.indices.setUInt16(12 + i, index, mesh.indices.getUInt16(index, i));

    size_t vertexBytes = 0, indexBytes = 0;
    ASSERT_TRUE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    EXPECT_EQ(vertexBytes, 8 * mesh.buffer.getStride());
    EXPECT_EQ(indexBytes, 18 * sizeof(uint16_t));
    mesh.submeshes[0].vertexCount = 12;
    size_t revealedVertices = 0, revealedIndices = 0;
    ASSERT_TRUE(RenderSystem::dynamicUploadBytes(mesh, true, revealedVertices, revealedIndices));
    EXPECT_EQ(revealedVertices, vertexBytes);
    EXPECT_EQ(revealedIndices, indexBytes);
}

TEST(MeshDynamicUploadGpu, AnImmutableIndexBufferCanRevealMoreDynamicVertices){
    JASPER_REQUIRE_GPU();
    {
        CapacityScene s;
        MeshComponent& mesh = s.component();
        mesh.indices.setUsage(BufferUsage::IMMUTABLE);
        ASSERT_TRUE(s.settle());
        const long long stride = (long long)mesh.buffer.getStride();
        mesh.submeshes[0].vertexCount = 6;
        mesh.needUpdateBuffer = true;
        EXPECT_EQ(s.frameUploadBytes(), 4 * stride);
        EXPECT_FALSE(litAt(kRing));
        mesh.submeshes[0].vertexCount = 12;
        EXPECT_EQ(s.frameUploadBytes(), 8 * stride);
        EXPECT_TRUE(litAt(kRing));
        EXPECT_EQ(s.frameUploadBytes(), 0);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(MeshDynamicUpload, LayoutsOutsideTheRuleUploadTheWhole){
    size_t vertexBytes = 0, indexBytes = 0;
    {
        // an attribute read per instance from the vertex buffer
        MeshComponent mesh;
        fillCapacityMesh(mesh);
        mesh.submeshes[0].vertexCount = 6;
        mesh.buffer.Buffer::addAttribute(AttributeType::COLOR, Attribute(AttributeDataType::UNSIGNED_BYTE, "", 4, 0, kVertexCapacity, true, true));
        EXPECT_FALSE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    }
    {
        // an index format the draws do not take
        MeshComponent mesh;
        fillCapacityMesh(mesh);
        mesh.submeshes[0].vertexCount = 6;
        mesh.submeshes[0].attributes[AttributeType::INDEX] = Attribute(AttributeDataType::UNSIGNED_BYTE, "indices", 1, 0, 6, false, false);
        EXPECT_FALSE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    }
    {
        // indices in another buffer than the mesh's
        MeshComponent mesh;
        fillCapacityMesh(mesh);
        mesh.submeshes[0].vertexCount = 6;
        mesh.submeshes[0].attributes[AttributeType::INDEX] = Attribute(AttributeDataType::UNSIGNED_SHORT, "other", 1, 0, 6, false, false);
        EXPECT_FALSE(RenderSystem::dynamicUploadBytes(mesh, true, vertexBytes, indexBytes));
    }
}

// a Mesh with a reserve (Mesh::setGeometry): a smaller geometry is written in place, its filled
// bytes sent
TEST(MeshDynamicUploadGpu, AReservedMeshSendsItsFilledBytes){
    JASPER_REQUIRE_GPU();
    {
        CapacityScene s;
        const std::vector<Vector3> quad = {Vector3(-0.2f, 0, -0.2f), Vector3(-0.2f, 0, 0.2f), Vector3(0.2f, 0, 0.2f), Vector3(0.2f, 0, -0.2f)};
        const std::vector<uint32_t> quadIndices = {0, 1, 2, 0, 2, 3};
        std::string error;
        ASSERT_TRUE(s.mesh.setGeometry(quad, {}, {}, {}, quadIndices, true, error, 64, 96)) << error;
        ASSERT_TRUE(s.settle()) << "the scene never finished loading";
        MeshComponent& mesh = s.component();
        const long long stride = (long long)mesh.buffer.getStride();
        EXPECT_TRUE(litAt(kCentre));

        const std::vector<Vector3> triangle = {Vector3(-0.2f, 0, -0.2f), Vector3(-0.2f, 0, 0.2f), Vector3(0.2f, 0, 0.2f)};
        ASSERT_TRUE(s.mesh.setGeometry(triangle, {}, {}, {}, {}, true, error, 64, 96)) << error;
        ASSERT_FALSE(mesh.needReload) << "it fits: in place";
        EXPECT_EQ(s.frameUploadBytes(), 3 * stride + 3 * 2) << "3 of 64 vertices, 3 of 96 indices";
        EXPECT_FALSE(mesh.needReload);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// a capacity mesh with simplified levels: they are cut at the load from every index it holds, and
// draw over its vertices, so its vertex upload reaches as far as the levels do (only the index
// upload is the drawn range)
TEST(MeshDynamicUploadGpu, ACapacityMeshWithLevelsUploadsTheVerticesTheyReach){
    JASPER_REQUIRE_GPU();
    {
        CapacityScene s(true);
        ASSERT_TRUE(s.settle()) << "the scene never finished loading";
        MeshComponent& mesh = s.component();
        Scene* scene = &s.scene;
        Entity entity = s.mesh.getEntity();
        ASSERT_TRUE(GpuEnvironment::runFrames([scene, entity](){
            const Submesh& submesh = scene->getComponent<MeshComponent>(entity).submeshes[0];
            return submesh.lodData && submesh.lodData->numLevels > 1;
        })) << "the mesh never got its levels";
        const long long stride = (long long)mesh.buffer.getStride();
        const long long reached = (long long)mesh.submeshes[0].lodData->vertexEnd;
        ASSERT_GT(reached, 4) << "the levels reach past the drawn quad";

        mesh.submeshes[0].vertexCount = 6;
        mesh.vertexCount = 4;
        mesh.needUpdateBuffer = true;
        EXPECT_EQ(s.frameUploadBytes(), reached * stride + 6 * 2) << "the levels' vertices, the drawn indices";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace MeshDynamicUploadTest_cpp
