// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The draw range diagnostic (renders/sokol/SokolDrawRangeCheck.h, JASPERENGINE_DRAW_RANGE_CHECK):
// draws and uploads fed to it through its hook entry points (made-up handles, no GPU) are counted
// when they read past their buffers and not otherwise, and a normal scene drawn on the device
// counts none. Compiled to nothing without the option.

#if JASPERENGINE_DRAW_RANGE_CHECK

#include "Engine.h"
#include "Scene.h"
#include "object/Camera.h"
#include "object/Primitive.h"
#include "render/SystemRender.h"
#include "subsystem/RenderSystem.h"
#include "sokol/SokolDrawRangeCheck.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"

#include "sokol_gfx.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace DrawRangeCheckTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // handles far from any sokol made (its ids count up from 1 per pool)
    constexpr uint32_t VERTICES = 0x7F000001u;
    constexpr uint32_t INDICES = 0x7F000002u;
    constexpr uint32_t INSTANCES = 0x7F000003u;
    constexpr uint32_t SHADER = 0x7F000004u;
    constexpr uint32_t PIPELINE = 0x7F000005u;
    constexpr uint32_t IMAGE = 0x7F000006u;

    // three float3 positions, three 16-bit indices, two 64-byte instances, and a pipeline reading
    // the positions per vertex (slot 0) and a float4 at byte 48 of each instance (slot 1)
    class DrawRangeCheck : public ::testing::Test {
    protected:
        const uint16_t indices[3] = {0, 1, 2};

        void SetUp() override{
            sg_buffer_desc vertexDesc = {};
            vertexDesc.size = 3 * 12;
            vertexDesc.usage.vertex_buffer = true;
            vertexDesc.label = "test-vertices";
            SokolDrawRangeCheck::onMakeBuffer(VERTICES, &vertexDesc);

            sg_buffer_desc indexDesc = {};
            indexDesc.usage.index_buffer = true;
            indexDesc.usage.dynamic_update = true;
            indexDesc.size = sizeof(indices);
            indexDesc.data = {indices, sizeof(indices)};
            indexDesc.label = "test-indices";
            SokolDrawRangeCheck::onMakeBuffer(INDICES, &indexDesc);

            sg_buffer_desc instanceDesc = {};
            instanceDesc.size = 2 * 64;
            instanceDesc.usage.vertex_buffer = true;
            instanceDesc.usage.stream_update = true;
            instanceDesc.label = "test-instances";
            SokolDrawRangeCheck::onMakeBuffer(INSTANCES, &instanceDesc);

            sg_shader_desc shaderDesc = {};
            shaderDesc.attrs[0].glsl_name = "a_position";
            shaderDesc.attrs[1].glsl_name = "i_vector";
            SokolDrawRangeCheck::onMakeShader(SHADER, &shaderDesc);

            sg_pipeline_desc pipelineDesc = {};
            pipelineDesc.shader.id = SHADER;
            pipelineDesc.index_type = SG_INDEXTYPE_UINT16;
            pipelineDesc.layout.attrs[0].buffer_index = 0;
            pipelineDesc.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
            pipelineDesc.layout.attrs[1].buffer_index = 1;
            pipelineDesc.layout.attrs[1].offset = 48;
            pipelineDesc.layout.attrs[1].format = SG_VERTEXFORMAT_FLOAT4;
            pipelineDesc.layout.buffers[0].stride = 12;
            pipelineDesc.layout.buffers[1].stride = 64;
            pipelineDesc.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_INSTANCE;
            pipelineDesc.label = "test-pipeline";
            SokolDrawRangeCheck::onMakePipeline(PIPELINE, &pipelineDesc);

            sg_pass pass = {};
            pass.label = "test-pass";
            SokolDrawRangeCheck::onBeginPass(&pass);
            SokolDrawRangeCheck::onApplyPipeline(PIPELINE);
            sg_bindings bindings = {};
            bindings.vertex_buffers[0].id = VERTICES;
            bindings.vertex_buffers[1].id = INSTANCES;
            bindings.index_buffer.id = INDICES;
            SokolDrawRangeCheck::onApplyBindings(&bindings);
        }

        void TearDown() override{
            SokolDrawRangeCheck::onDestroyPipeline(PIPELINE);
            SokolDrawRangeCheck::onDestroyShader(SHADER);
            SokolDrawRangeCheck::onDestroyBuffer(VERTICES);
            SokolDrawRangeCheck::onDestroyBuffer(INDICES);
            SokolDrawRangeCheck::onDestroyBuffer(INSTANCES);
            SokolDrawRangeCheck::onDestroyImage(IMAGE);
        }
    };

}

TEST_F(DrawRangeCheck, ADrawWithinItsBuffersCountsNothing){
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    EXPECT_TRUE(SokolDrawRangeCheck::onDraw(0, 3, 2));
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before);
}

TEST_F(DrawRangeCheck, AnIndexPastTheVertexBufferIsCountedAndLogged){
    const LogCapture log;
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    // the third index names vertex 5 of 3
    const uint16_t past[3] = {0, 1, 5};
    const sg_range data = {past, sizeof(past)};
    SokolDrawRangeCheck::onUpdateBuffer(INDICES, &data);
    SokolDrawRangeCheck::onDraw(0, 3, 1);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);
    if (before < SokolDrawRangeCheck::LOGGED_VIOLATIONS){
        EXPECT_EQ(log.count(D_LOG_ERROR, "vertex buffer"), 1u) << log.describeErrors();
        EXPECT_EQ(log.count(D_LOG_ERROR, "test-vertices"), 1u) << log.describeErrors();
    }
}

TEST_F(DrawRangeCheck, MoreInstancesThanTheInstanceBufferHoldsAreCounted){
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    SokolDrawRangeCheck::onDraw(0, 3, 3);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);
}

TEST_F(DrawRangeCheck, IndicesPastTheIndexBufferAreCounted){
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    SokolDrawRangeCheck::onDraw(1, 3, 1);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);
}

TEST_F(DrawRangeCheck, AnAppendPastTheEndAndAnOversizedUpdateAreCounted){
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    const uint8_t bytes[64] = {};
    const sg_range data = {bytes, 32};
    SokolDrawRangeCheck::onAppendBuffer(INSTANCES, &data, 112);
    const sg_range oversized = {bytes, 64};
    SokolDrawRangeCheck::onUpdateBuffer(VERTICES, &oversized);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 2);
}

TEST_F(DrawRangeCheck, AnImageUpdateSmallerThanTheImageIsCounted){
    sg_image_desc desc = {};
    desc.type = SG_IMAGETYPE_2D;
    desc.width = 4;
    desc.height = 4;
    desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    desc.label = "test-image";
    SokolDrawRangeCheck::onMakeImage(IMAGE, &desc);
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    const uint8_t texels[64] = {};
    sg_image_data whole = {};
    whole.mip_levels[0] = {texels, 64};
    SokolDrawRangeCheck::onUpdateImage(IMAGE, &whole);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before);
    sg_image_data part = {};
    part.mip_levels[0] = {texels, 48};
    SokolDrawRangeCheck::onUpdateImage(IMAGE, &part);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);
}

// the data an image is created with: each level's whole size, compressed blocks, every face of a
// cube; an image made without data (a target, a dynamic one) is not counted
TEST_F(DrawRangeCheck, ImageCreationDataShorterThanItsLevelsIsCounted){
    const uint8_t bytes[256] = {};
    const uint64_t before = SokolDrawRangeCheck::getViolations();

    sg_image_desc etc = {};
    etc.type = SG_IMAGETYPE_2D;
    etc.width = 8;
    etc.height = 8;
    etc.pixel_format = SG_PIXELFORMAT_ETC2_RGB8;
    etc.label = "test-etc2";
    // 2 x 2 blocks of 8 bytes
    etc.data.mip_levels[0] = {bytes, 32};
    SokolDrawRangeCheck::onMakeImage(IMAGE, &etc);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before);
    etc.data.mip_levels[0] = {bytes, 16};
    SokolDrawRangeCheck::onMakeImage(IMAGE, &etc);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);

    sg_image_desc cube = {};
    cube.type = SG_IMAGETYPE_CUBE;
    cube.width = 2;
    cube.height = 2;
    cube.pixel_format = SG_PIXELFORMAT_RGBA8;
    cube.label = "test-cube";
    cube.data.mip_levels[0] = {bytes, 6 * 16};
    SokolDrawRangeCheck::onMakeImage(IMAGE, &cube);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);
    // one face's worth
    cube.data.mip_levels[0] = {bytes, 16};
    SokolDrawRangeCheck::onMakeImage(IMAGE, &cube);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 2);

    sg_image_desc target = {};
    target.type = SG_IMAGETYPE_2D;
    target.width = 64;
    target.height = 64;
    target.pixel_format = SG_PIXELFORMAT_RGBA8;
    SokolDrawRangeCheck::onMakeImage(IMAGE, &target);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 2);
}

// a skinned draw (its shader reads a_boneIds) of a mesh whose vertices name a joint past its
// palette's rows: logged once per mesh, every such draw reported (and skipped when asked); the
// draws of a one-row palette are counted
TEST_F(DrawRangeCheck, ASkinnedDrawPastItsPaletteIsReported){
    constexpr uint32_t SKINNED_SHADER = 0x7F000007u;
    constexpr uint32_t SKINNED_PIPELINE = 0x7F000008u;
    constexpr uint32_t ENTITY = 4242;
    sg_shader_desc shaderDesc = {};
    shaderDesc.attrs[0].glsl_name = "a_position";
    shaderDesc.attrs[1].glsl_name = "a_boneIds";
    SokolDrawRangeCheck::onMakeShader(SKINNED_SHADER, &shaderDesc);
    sg_pipeline_desc pipelineDesc = {};
    pipelineDesc.shader.id = SKINNED_SHADER;
    pipelineDesc.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    // (the joint ids in a slot of their own, not bound here: only the palette is checked)
    pipelineDesc.layout.attrs[1].buffer_index = 1;
    pipelineDesc.layout.attrs[1].format = SG_VERTEXFORMAT_FLOAT;
    pipelineDesc.layout.buffers[0].stride = 12;
    pipelineDesc.layout.buffers[1].stride = 4;
    pipelineDesc.label = "test-skinned";
    SokolDrawRangeCheck::onMakePipeline(SKINNED_PIPELINE, &pipelineDesc);
    SokolDrawRangeCheck::onApplyPipeline(SKINNED_PIPELINE);
    sg_bindings bindings = {};
    bindings.vertex_buffers[0].id = VERTICES;
    SokolDrawRangeCheck::onApplyBindings(&bindings);
    SokolDrawRangeCheck::setOwner(ENTITY, "test-skinned-mesh");

    const LogCapture log;
    const uint64_t before = SokolDrawRangeCheck::getViolations();
    const uint64_t oneRow = SokolDrawRangeCheck::getOneRowPaletteDraws();
    // joint 5 named, one row
    SokolDrawRangeCheck::onSkinPalette(ENTITY, "test-skinned-mesh", 5, 1);
    EXPECT_FALSE(SokolDrawRangeCheck::onDraw(0, 3, 1));
    EXPECT_FALSE(SokolDrawRangeCheck::onDraw(0, 3, 1));
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1) << "once per mesh";
    EXPECT_EQ(SokolDrawRangeCheck::getOneRowPaletteDraws(), oneRow + 2);
    if (before < SokolDrawRangeCheck::LOGGED_VIOLATIONS){
        EXPECT_EQ(log.count(D_LOG_ERROR, "names joint 5, its palette has 1 rows"), 1u) << log.describeErrors();
    }

    SokolDrawRangeCheck::setSkipViolatingDraws(true);
    const uint64_t skipped = SokolDrawRangeCheck::getSkippedDraws();
    EXPECT_FALSE(SokolDrawRangeCheck::allowDraw(0, 3, 1));
    EXPECT_EQ(SokolDrawRangeCheck::getSkippedDraws(), skipped + 1);
    SokolDrawRangeCheck::setSkipViolatingDraws(false);
    EXPECT_TRUE(SokolDrawRangeCheck::allowDraw(0, 3, 1)) << "reported, made";
    EXPECT_EQ(SokolDrawRangeCheck::getSkippedDraws(), skipped + 1);

    // the palette as large as the joints: in range
    SokolDrawRangeCheck::onSkinPalette(ENTITY, "test-skinned-mesh", 5, 6);
    EXPECT_TRUE(SokolDrawRangeCheck::onDraw(0, 3, 1));
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);

    SokolDrawRangeCheck::onDestroyPipeline(SKINNED_PIPELINE);
    SokolDrawRangeCheck::onDestroyShader(SKINNED_SHADER);
}

// a uniform block applied shorter than its shader declares it is counted; a draw before a block
// its shader declares is applied (since the pipeline was) is reported, and not after
TEST_F(DrawRangeCheck, UniformBlocksShortOrNotAppliedAreReported){
    constexpr uint32_t UNIFORM_SHADER = 0x7F000009u;
    constexpr uint32_t UNIFORM_PIPELINE = 0x7F00000Au;
    sg_shader_desc shaderDesc = {};
    shaderDesc.attrs[0].glsl_name = "a_position";
    shaderDesc.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    shaderDesc.uniform_blocks[0].size = 32;
    shaderDesc.label = "test-uniforms";
    SokolDrawRangeCheck::onMakeShader(UNIFORM_SHADER, &shaderDesc);
    sg_pipeline_desc pipelineDesc = {};
    pipelineDesc.shader.id = UNIFORM_SHADER;
    pipelineDesc.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    pipelineDesc.layout.buffers[0].stride = 12;
    pipelineDesc.label = "test-uniform-pipeline";
    SokolDrawRangeCheck::onMakePipeline(UNIFORM_PIPELINE, &pipelineDesc);
    SokolDrawRangeCheck::onApplyPipeline(UNIFORM_PIPELINE);
    sg_bindings bindings = {};
    bindings.vertex_buffers[0].id = VERTICES;
    SokolDrawRangeCheck::onApplyBindings(&bindings);

    const uint64_t before = SokolDrawRangeCheck::getViolations();
    const uint64_t unapplied = SokolDrawRangeCheck::getUnappliedUniformDraws();
    const uint64_t shortApplies = SokolDrawRangeCheck::getShortUniforms();
    EXPECT_FALSE(SokolDrawRangeCheck::onDraw(0, 3, 1)) << "block 0 not applied yet";
    EXPECT_EQ(SokolDrawRangeCheck::getUnappliedUniformDraws(), unapplied + 1);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 1);

    const uint8_t bytes[32] = {};
    const sg_range part = {bytes, 16};
    SokolDrawRangeCheck::onApplyUniforms(0, &part);
    EXPECT_EQ(SokolDrawRangeCheck::getShortUniforms(), shortApplies + 1);
    EXPECT_EQ(SokolDrawRangeCheck::getViolations(), before + 2);
    const sg_range whole = {bytes, 32};
    SokolDrawRangeCheck::onApplyUniforms(0, &whole);
    EXPECT_EQ(SokolDrawRangeCheck::getShortUniforms(), shortApplies + 1);
    EXPECT_TRUE(SokolDrawRangeCheck::onDraw(0, 3, 1));
    EXPECT_EQ(SokolDrawRangeCheck::getUnappliedUniformDraws(), unapplied + 1);

    // applying the pipeline again wants the block again
    SokolDrawRangeCheck::onApplyPipeline(UNIFORM_PIPELINE);
    SokolDrawRangeCheck::onApplyBindings(&bindings);
    EXPECT_FALSE(SokolDrawRangeCheck::onDraw(0, 3, 1));
    EXPECT_EQ(SokolDrawRangeCheck::getUnappliedUniformDraws(), unapplied + 2);

    SokolDrawRangeCheck::onDestroyPipeline(UNIFORM_PIPELINE);
    SokolDrawRangeCheck::onDestroyShader(UNIFORM_SHADER);
}

// lit and unlit meshes, an instanced one and a dynamic one drawn on the device for a few frames:
// none of their draws reads past a buffer
TEST(DrawRangeCheckGpu, ANormalSceneDrawsWithinItsBuffers){
    JASPER_REQUIRE_GPU();
    Scene scene;
    Camera camera(&scene);
    camera.setType(CameraType::CAMERA_PERSPECTIVE);
    camera.setPosition(0.0f, 3.0f, 8.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    camera.activate();
    Primitive plane(&scene);
    plane.createPlane(6.0f, 6.0f);
    Primitive box(&scene);
    box.createBox(0.5f, 0.5f, 0.5f);
    box.setPosition(0.0f, 0.5f, 0.0f);
    Primitive boxes(&scene);
    boxes.createBox(0.2f, 0.2f, 0.2f);
    boxes.setReceiveLights(false);
    boxes.createInstancedMesh();
    for (int i = 0; i < 40; i++)
        boxes.addInstance((float)(i % 8) - 4.0f, 1.5f, (float)(i / 8) - 2.0f);
    Engine::setScene(&scene);
    const uint64_t before = SystemRender::getDrawRangeViolations();
    Scene* current = &scene;
    EXPECT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }, 5000));
    GpuEnvironment::drawFrames(3);
    EXPECT_EQ(SystemRender::getDrawRangeViolations(), before) << "see the [DrawRangeCheck] errors in the log";
    Engine::removeScene(&scene);
}

}

#endif // JASPERENGINE_DRAW_RANGE_CHECK
