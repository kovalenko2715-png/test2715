// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Asynchronous shader and pipeline creation (docs/specs/S32-async-shaders.md): pipeline
// interning and its record format, the warm-up list's format (CPU), and on the
// headless device the pending state, deferred destroys, interning, immediate passes, failures,
// every GL mode drawing the LitCube golden, and a stand-in while a variant is pending (GPU).

#include "Engine.h"
#include "device/GpuQuirks.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "jobs/Primitives.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "object/Primitive.h"
#include "object/environment/Fog.h"
#include "jobs/JobSystem.h"
#include "player/RunControl.h"
#include "pool/ShaderPool.h"
#include "profiler/FrameTimes.h"
#include "render/GpuCreation.h"
#include "render/ShaderBinaryCache.h"
#include "render/ObjectRender.h"
#include "render/ShaderRender.h"
#include "render/SystemRender.h"
#include "script/LuaBinding.h"
#include "shader/RuntimeShaderCompiler.h"
#include "shader/ShaderVariantCompiler.h"
#include "shader/ShaderWarmup.h"
#include "sokol/SokolAsyncCreate.h"
#include "sokol/SokolPipelineCache.h"
#include "sokol/SokolPipelineRecord.h"
#include "sokol_async.h"
#include "subsystem/RenderSystem.h"

#include "json.hpp"
#include "lua.hpp"

#include "GpuEnvironment.h"
#include "support/AllocationCounter.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"
#include "TestSystem.h"
#include "support/AsyncReceipts.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace AsyncCreateTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    void setEnv(const char* name, const char* value){
    #if defined(_WIN32)
        _putenv_s(name, value ? value : "");
    #else
        if (value)
            setenv(name, value, 1);
        else
            unsetenv(name);
    #endif
    }

    // Cache Compiled Shaders for what follows (a change sets the creation up again): the tests of how
    // programs are compiled turn it off, so a program an earlier test cached is compiled anyway
    void setCompiledShaderCache(bool on){
        ShaderCreationSettings settings = SokolAsyncCreate::getSettings();
        settings.cacheCompiledShaders = on;
        SokolAsyncCreate::setSettings(settings);
    }

    void restartCreation(const char* mode){
        SokolAsyncCreate::shutdown();
        setEnv("JASPER_ASYNC_SHADERS", mode);
        setEnv("JASPER_ASYNC_SHADERS_DELAY_MS", nullptr);
        SokolAsyncCreate::setup();
    }

    // When the host owns a frame, it chooses when to publish the worker's shaders and
    // pipelines. Keep drawing with them pending until the next ordinary frame.
    void drawBeforePublication(){
        const bool external = FrameTimes::hasExternalFrames();
        FrameTimes::setExternalFrames(true);
        FrameTimes::beginFrame();
        Engine::latchShaderTime();
        Engine::systemDraw();
        FrameTimes::endFrameWork();
        FrameTimes::setExternalFrames(external);
    }

    sg_pipeline_desc sampleDesc(){
        sg_pipeline_desc d = {};
        d.shader.id = 7;
        d.layout.buffers[0].stride = 32;
        d.layout.buffers[1].stride = 16;
        d.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_INSTANCE;
        d.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
        d.layout.attrs[1].format = SG_VERTEXFORMAT_FLOAT2;
        d.layout.attrs[1].offset = 12;
        d.layout.attrs[2].format = SG_VERTEXFORMAT_UBYTE4N;
        d.layout.attrs[2].buffer_index = 1;
        d.depth.pixel_format = SG_PIXELFORMAT_DEPTH_STENCIL;
        d.depth.compare = SG_COMPAREFUNC_LESS_EQUAL;
        d.depth.write_enabled = true;
        d.depth.bias = 1.0f;
        d.stencil.enabled = true;
        d.stencil.front.compare = SG_COMPAREFUNC_EQUAL;
        d.stencil.back.pass_op = SG_STENCILOP_REPLACE;
        d.stencil.read_mask = 0xF0;
        d.stencil.ref = 3;
        d.color_count = 2;
        d.colors[0].pixel_format = SG_PIXELFORMAT_RGBA16F;
        d.colors[0].blend.enabled = true;
        d.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_ONE;
        d.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        d.colors[1].pixel_format = SG_PIXELFORMAT_RGBA8;
        d.colors[1].write_mask = SG_COLORMASK_RGB;
        d.primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP;
        d.index_type = SG_INDEXTYPE_UINT16;
        d.cull_mode = SG_CULLMODE_BACK;
        d.face_winding = SG_FACEWINDING_CCW;
        d.sample_count = 4;
        d.blend_color = {0.1f, 0.2f, 0.3f, 0.4f};
        d.alpha_to_coverage_enabled = true;
        return d;
    }

    // one change of every field interning compares
    std::vector<std::function<void(sg_pipeline_desc&)>> fieldChanges(){
        return {
            [](sg_pipeline_desc& d){ d.shader.id = 8; },
            [](sg_pipeline_desc& d){ d.compute = true; },
            [](sg_pipeline_desc& d){ d.layout.buffers[0].stride = 36; },
            [](sg_pipeline_desc& d){ d.layout.buffers[1].step_func = SG_VERTEXSTEP_PER_VERTEX; },
            [](sg_pipeline_desc& d){ d.layout.buffers[1].step_rate = 2; },
            [](sg_pipeline_desc& d){ d.layout.attrs[1].offset = 16; },
            [](sg_pipeline_desc& d){ d.layout.attrs[2].buffer_index = 0; },
            [](sg_pipeline_desc& d){ d.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT4; },
            [](sg_pipeline_desc& d){ d.depth.pixel_format = SG_PIXELFORMAT_DEPTH; },
            [](sg_pipeline_desc& d){ d.depth.compare = SG_COMPAREFUNC_LESS; },
            [](sg_pipeline_desc& d){ d.depth.write_enabled = false; },
            [](sg_pipeline_desc& d){ d.depth.bias = 2.0f; },
            [](sg_pipeline_desc& d){ d.depth.bias_slope_scale = 1.0f; },
            [](sg_pipeline_desc& d){ d.depth.bias_clamp = 1.0f; },
            [](sg_pipeline_desc& d){ d.stencil.enabled = false; },
            [](sg_pipeline_desc& d){ d.stencil.front.compare = SG_COMPAREFUNC_ALWAYS; },
            [](sg_pipeline_desc& d){ d.stencil.front.fail_op = SG_STENCILOP_ZERO; },
            [](sg_pipeline_desc& d){ d.stencil.back.depth_fail_op = SG_STENCILOP_INVERT; },
            [](sg_pipeline_desc& d){ d.stencil.back.pass_op = SG_STENCILOP_KEEP; },
            [](sg_pipeline_desc& d){ d.stencil.read_mask = 0x0F; },
            [](sg_pipeline_desc& d){ d.stencil.write_mask = 0x01; },
            [](sg_pipeline_desc& d){ d.stencil.ref = 4; },
            [](sg_pipeline_desc& d){ d.color_count = 1; },
            [](sg_pipeline_desc& d){ d.colors[0].pixel_format = SG_PIXELFORMAT_RGBA8; },
            [](sg_pipeline_desc& d){ d.colors[1].write_mask = SG_COLORMASK_RGBA; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.enabled = false; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.op_rgb = SG_BLENDOP_SUBTRACT; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ZERO; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE; },
            [](sg_pipeline_desc& d){ d.colors[0].blend.op_alpha = SG_BLENDOP_MAX; },
            [](sg_pipeline_desc& d){ d.primitive_type = SG_PRIMITIVETYPE_TRIANGLES; },
            [](sg_pipeline_desc& d){ d.index_type = SG_INDEXTYPE_UINT32; },
            [](sg_pipeline_desc& d){ d.cull_mode = SG_CULLMODE_NONE; },
            [](sg_pipeline_desc& d){ d.face_winding = SG_FACEWINDING_CW; },
            [](sg_pipeline_desc& d){ d.sample_count = 1; },
            [](sg_pipeline_desc& d){ d.blend_color.g = 0.5f; },
            [](sg_pipeline_desc& d){ d.alpha_to_coverage_enabled = false; },
        };
    }

}

TEST(PipelineIntern, EveryFieldChangesTheDescription){
    const sg_pipeline_desc base = sampleDesc();
    EXPECT_TRUE(SokolPipelineCache::descEqual(base, base));
    sg_pipeline_desc labelled = base;
    labelled.label = "another label";
    EXPECT_TRUE(SokolPipelineCache::descEqual(base, labelled)) << "the label is not part of the description";
    EXPECT_EQ(SokolPipelineCache::descHash(base), SokolPipelineCache::descHash(labelled));
    size_t index = 0;
    for (const auto& change : fieldChanges()){
        sg_pipeline_desc changed = base;
        change(changed);
        EXPECT_FALSE(SokolPipelineCache::descEqual(base, changed)) << "change " << index;
        EXPECT_NE(SokolPipelineCache::descHash(base), SokolPipelineCache::descHash(changed)) << "change " << index;
        index++;
    }
}

TEST(PipelineRecord, RoundTripsEveryField){
    sg_pipeline_desc base = sampleDesc();
    const std::string text = SokolPipelineRecord::toJson(base);
    sg_pipeline_desc read = {};
    std::string error;
    ASSERT_TRUE(SokolPipelineRecord::fromJson(text, read, &error)) << error;
    // the shader is the list's, never the record's
    EXPECT_EQ(read.shader.id, (uint32_t)SG_INVALID_ID);
    read.shader = base.shader;
    EXPECT_TRUE(SokolPipelineCache::descEqual(base, read)) << text;
    for (const auto& change : fieldChanges()){
        sg_pipeline_desc changed = base;
        change(changed);
        if (changed.compute || changed.shader.id != base.shader.id)
            continue;
        sg_pipeline_desc again = {};
        ASSERT_TRUE(SokolPipelineRecord::fromJson(SokolPipelineRecord::toJson(changed), again, &error)) << error;
        again.shader = changed.shader;
        EXPECT_TRUE(SokolPipelineCache::descEqual(changed, again));
    }
}

TEST(PipelineRecord, RefusesWhatItCannotRead){
    sg_pipeline_desc desc = {};
    std::string error;
    EXPECT_FALSE(SokolPipelineRecord::fromJson("not json", desc, &error));
    EXPECT_FALSE(SokolPipelineRecord::fromJson("[]", desc, &error));
    EXPECT_FALSE(SokolPipelineRecord::fromJson(R"({"primitive":"hexagons"})", desc, &error));
    EXPECT_NE(error.find("hexagons"), std::string::npos) << error;
    EXPECT_FALSE(SokolPipelineRecord::fromJson(R"({"layout":{"attrs":[{"buffer":99,"format":"float3"}]}})", desc, &error));
    EXPECT_FALSE(SokolPipelineRecord::fromJson(R"({"depth":{"write":"yes"}})", desc, &error));
}

namespace {

    // a saved list's pipeline desc of the shader with that key (the first)
    nlohmann::json pipelineOf(const nlohmann::json& list, const std::string& key){
        for (const nlohmann::json& pipeline : list["pipelines"]){
            const size_t shader = pipeline["shader"].get<size_t>();
            if (list["shaders"][shader]["key"] == key)
                return pipeline["desc"];
        }
        return nlohmann::json();
    }

}

// A frame under a held screen transition cover (spec S32 deviation 8): the creation gets twice the
// rest of the last frame (a slow GPU's frame is mostly raster), 50 ms at least and 500 ms at most,
// and 16 ms when something draws over the cover
TEST(CoveredCreationBudget, IsTwiceTheRestOfTheFrameWithinItsBounds){
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(16.0, 2.0, false), 50.0) << "a fast frame: the floor";
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(250.0, 50.0, false), 400.0) << "a 200 ms raster: twice it";
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(900.0, 50.0, false), 500.0) << "the ceiling";
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(30000.0, 29000.0, false), 500.0) << "a frame of loads: the ceiling";
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(40.0, 60.0, false), 50.0) << "creation longer than the frame measured";
    EXPECT_DOUBLE_EQ(coveredCreationBudgetMs(250.0, 50.0, true), 16.0) << "something drawn over the cover";
}

TEST(ShaderWarmup, ReadShaderKeysLeavesTheLoadedList){
    const std::string loaded = R"({"version":1,"family":"gl","shaders":[{"key":"0x20000001","custom":""}],"pipelines":[]})";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(loaded, &error)) << error;

    const std::string other = R"({"version":1,"family":"gl","shaders":[{"key":"0x20000002","custom":""},{"key":"0x20000004","custom":""}],"pipelines":[]})";
    std::vector<ShaderKey> keys;
    ASSERT_TRUE(ShaderWarmup::readShaderKeys(other, keys, &error)) << error;
    EXPECT_EQ(keys.size(), 2u);
    EXPECT_EQ(ShaderWarmup::getShaderCount(), 1u) << "the loaded list stays as it was";

    keys.clear();
    EXPECT_FALSE(ShaderWarmup::readShaderKeys("not json", keys, &error));
    EXPECT_TRUE(keys.empty());
    ShaderWarmup::clear();
}

// the export's worker filters the project's list while the main thread's frames use the loaded one
// (ShaderWarmup::update): the filter works on its own copy, so the loaded list is never written
TEST(ShaderWarmup, FilterStringLeavesTheLoadedList){
    const std::string loaded = R"({"version":1,"family":"gl","shaders":[{"key":"0x20000001","custom":""}],"pipelines":[]})";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(loaded, &error)) << error;
    const std::string before = ShaderWarmup::saveToString();

    const ShaderKey kept = ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(6));
    const ShaderKey dropped = ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(1));
    const std::string record = SokolPipelineRecord::toJson(sampleDesc());
    const std::string project = R"({"version":1,"shaders":[{"key":")" + ShaderPool::getShaderKeyText(kept) + R"(","custom":""},{"key":")" +
                                ShaderPool::getShaderKeyText(dropped) + R"(","custom":""}],"pipelines":[{"shader":0,"family":"gl","desc":)" +
                                record + R"(},{"shader":1,"family":"gl","desc":)" + record + "}]}";
    std::string filtered;
    ASSERT_TRUE(ShaderWarmup::filterString(project, {ShaderPool::normalizeKey(kept)}, filtered, &error)) << error;
    EXPECT_EQ(ShaderWarmup::saveToString(), before) << "the loaded list stays as it was";

    std::vector<ShaderKey> keys;
    ASSERT_TRUE(ShaderWarmup::readShaderKeys(filtered, keys, &error)) << error;
    ASSERT_EQ(keys.size(), 1u) << filtered;
    EXPECT_EQ(ShaderPool::normalizeKey(keys[0]), ShaderPool::normalizeKey(kept));
    EXPECT_EQ(nlohmann::json::parse(filtered)["pipelines"].size(), 1u) << "the kept variant's pipeline only";

    EXPECT_FALSE(ShaderWarmup::filterString("not json", {}, filtered, &error));
    EXPECT_EQ(ShaderWarmup::saveToString(), before);
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, RoundTrip){
    const std::string record = SokolPipelineRecord::toJson(sampleDesc());
    const std::string list = std::string(R"({"version":1,"shaders":[{"key":"0x1000000ff","custom":""},{"key":"0x200000001","custom":"shaders/myMesh"}],)") +
                             R"("pipelines":[{"shader":1,"family":"gl","desc":)" + record + "}]}";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(list, &error)) << error;
    EXPECT_EQ(ShaderWarmup::getShaderCount(), 2u);
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 1u);
    EXPECT_EQ(ShaderWarmup::getSkippedCount(), 0u);
    const std::string saved = ShaderWarmup::saveToString();
    ASSERT_TRUE(ShaderWarmup::loadFromString(saved, &error)) << error;
    EXPECT_EQ(ShaderWarmup::saveToString(), saved) << "a saved list reads back the same";
    // merged with itself: nothing new
    ASSERT_TRUE(ShaderWarmup::mergeFromString(saved, &error));
    EXPECT_EQ(ShaderWarmup::getShaderCount(), 2u);
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 1u);
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, UpgradesThreeAttachmentGBufferRecords){
    // a G-buffer pipeline recorded before the SSR occlusion attachment (colors[3], RGBA8 since it
    // holds the normal's fine bits too)
    sg_pipeline_desc old = {};
    old.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    old.depth.pixel_format = SG_PIXELFORMAT_DEPTH;
    old.depth.compare = SG_COMPAREFUNC_LESS_EQUAL;
    old.depth.write_enabled = true;
    old.color_count = 3;
    for (int i = 0; i < 3; i++)
        old.colors[i].pixel_format = SG_PIXELFORMAT_RGBA8;
    sg_pipeline_desc current = old;
    current.color_count = 4;
    current.colors[3].pixel_format = SG_PIXELFORMAT_RGBA8;

    const std::string gbufferKey = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::GBUFFER, shaderPropertyBit(1)));
    const std::string meshKey = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(6)));
    const std::string record = SokolPipelineRecord::toJson(old);
    const std::string list = R"({"version":1,"shaders":[{"key":")" + gbufferKey + R"(","custom":""},{"key":")" + meshKey +
                             R"(","custom":""}],"pipelines":[{"shader":0,"family":"gl","desc":)" + record +
                             R"(},{"shader":1,"family":"gl","desc":)" + record + "}]}";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(list, &error)) << error;
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 2u);
    EXPECT_EQ(ShaderWarmup::getSkippedCount(), 0u);

    const nlohmann::json saved = nlohmann::json::parse(ShaderWarmup::saveToString());
    ASSERT_EQ(saved["pipelines"].size(), 2u);
    // the G-buffer's is the layout the engine asks for now, the other kept as recorded (the list
    // is written sorted: found by its shader's key)
    sg_pipeline_desc read = {};
    ASSERT_TRUE(SokolPipelineRecord::fromJson(pipelineOf(saved, gbufferKey).dump(), read, &error)) << error;
    EXPECT_TRUE(SokolPipelineCache::descEqual(read, current)) << pipelineOf(saved, gbufferKey).dump();
    ASSERT_TRUE(SokolPipelineRecord::fromJson(pipelineOf(saved, meshKey).dump(), read, &error)) << error;
    EXPECT_TRUE(SokolPipelineCache::descEqual(read, old)) << pipelineOf(saved, meshKey).dump();
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, UpgradesR8OcclusionGBufferRecords){
    // a G-buffer pipeline recorded while colors[3] was the occlusion alone (R8): RGBA8 now (the
    // normal's fine bits), the G-buffer's only; another shader's R8 target is kept
    sg_pipeline_desc old = {};
    old.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    old.depth.pixel_format = SG_PIXELFORMAT_DEPTH;
    old.depth.compare = SG_COMPAREFUNC_LESS_EQUAL;
    old.depth.write_enabled = true;
    old.color_count = 4;
    for (int i = 0; i < 3; i++)
        old.colors[i].pixel_format = SG_PIXELFORMAT_RGBA8;
    old.colors[3].pixel_format = SG_PIXELFORMAT_R8;
    sg_pipeline_desc current = old;
    current.colors[3].pixel_format = SG_PIXELFORMAT_RGBA8;

    const std::string gbufferKey = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::GBUFFER, shaderPropertyBit(16)));
    const std::string meshKey = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(6)));
    const std::string record = SokolPipelineRecord::toJson(old);
    const std::string list = R"({"version":1,"shaders":[{"key":")" + gbufferKey + R"(","custom":""},{"key":")" + meshKey +
                             R"(","custom":""}],"pipelines":[{"shader":0,"family":"gl","desc":)" + record +
                             R"(},{"shader":1,"family":"gl","desc":)" + record + "}]}";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(list, &error)) << error;
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 2u);
    EXPECT_EQ(ShaderWarmup::getSkippedCount(), 0u);

    const nlohmann::json saved = nlohmann::json::parse(ShaderWarmup::saveToString());
    ASSERT_EQ(saved["pipelines"].size(), 2u);
    sg_pipeline_desc read = {};
    ASSERT_TRUE(SokolPipelineRecord::fromJson(pipelineOf(saved, gbufferKey).dump(), read, &error)) << error;
    EXPECT_TRUE(SokolPipelineCache::descEqual(read, current)) << pipelineOf(saved, gbufferKey).dump();
    ASSERT_TRUE(SokolPipelineRecord::fromJson(pipelineOf(saved, meshKey).dump(), read, &error)) << error;
    EXPECT_TRUE(SokolPipelineCache::descEqual(read, old)) << pipelineOf(saved, meshKey).dump();
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, SkipsMalformedEntriesAndUnknownVersions){
    std::string error;
    EXPECT_FALSE(ShaderWarmup::loadFromString(R"({"version":2,"shaders":[],"pipelines":[]})", &error));
    EXPECT_NE(error.find("version"), std::string::npos) << error;
    EXPECT_FALSE(ShaderWarmup::loadFromString("[1,2]", &error));
    ASSERT_TRUE(ShaderWarmup::loadFromString(R"({"version":1,"shaders":[{"key":7},{"key":"0x1000000ff"}],)"
                                             R"("pipelines":[{"shader":0,"desc":{}},{"shader":5,"desc":{}},{"shader":1,"desc":"x"},{"shader":1,"desc":{}}]})", &error)) << error;
    EXPECT_EQ(ShaderWarmup::getShaderCount(), 1u);
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 1u);
    EXPECT_EQ(ShaderWarmup::getSkippedCount(), 4u);
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, AddsVariantsWithoutPipelines){
    // what the editor's Play drew with and no scene holds (S98 REQ-27): a variant without a
    // pipeline, added once
    const std::string record = SokolPipelineRecord::toJson(sampleDesc());
    const ShaderKey recorded = ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(6));
    const std::string list = R"({"version":1,"shaders":[{"key":")" + ShaderPool::getShaderKeyText(recorded) +
                             R"(","custom":""}],"pipelines":[{"shader":0,"family":"gl","desc":)" + record + "}]}";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(list, &error)) << error;
    const ShaderKey drawn = ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(6) | shaderPropertyBit(7));
    EXPECT_EQ(ShaderWarmup::addShaderKeys({recorded, drawn, drawn}), 1u) << "only the variant the list lacks";
    EXPECT_EQ(ShaderWarmup::addShaderKeys({drawn}), 0u);
    EXPECT_EQ(ShaderWarmup::getShaderCount(), 2u);
    EXPECT_EQ(ShaderWarmup::getPipelineCount(), 1u) << "no pipeline comes with it";

    std::vector<ShaderKey> keys;
    ASSERT_TRUE(ShaderWarmup::readShaderKeys(ShaderWarmup::saveToString(), keys, &error)) << error;
    EXPECT_NE(std::find(keys.begin(), keys.end(), ShaderPool::normalizeKey(drawn)), keys.end()) << "the export reads it";
    ShaderWarmup::clear();
}

TEST(ShaderWarmup, SavesTheSameBytesWhateverTheOrderFound){
    // a committed ShaderWarmup.json changes only when an entry is new, not with the order a
    // session found its entries in
    const std::string record = SokolPipelineRecord::toJson(sampleDesc());
    const std::string a = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(3)));
    const std::string b = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::GBUFFER, shaderPropertyBit(1)));
    const std::string c = ShaderPool::getShaderKeyText(ShaderPool::getShaderKey(ShaderType::MESH, shaderPropertyBit(12)));
    const std::string first = R"({"version":1,"shaders":[{"key":")" + b + R"(","custom":""},{"key":")" + a + R"(","custom":""},{"key":")" + c +
                              R"(","custom":""}],"pipelines":[{"shader":1,"family":"gl","desc":)" + record + "}]}";
    const std::string second = R"({"version":1,"shaders":[{"key":")" + c + R"(","custom":""},{"key":")" + a + R"(","custom":""},{"key":")" + b +
                               R"(","custom":""}],"pipelines":[{"shader":1,"family":"gl","desc":)" + record + "}]}";
    std::string error;
    ASSERT_TRUE(ShaderWarmup::loadFromString(first, &error)) << error;
    const std::string fromFirst = ShaderWarmup::saveToString();
    ASSERT_TRUE(ShaderWarmup::loadFromString(second, &error)) << error;
    EXPECT_EQ(ShaderWarmup::saveToString(), fromFirst);
    const nlohmann::json saved = nlohmann::json::parse(fromFirst);
    ASSERT_EQ(saved["pipelines"].size(), 1u);
    EXPECT_EQ(saved["shaders"][saved["pipelines"][0]["shader"].get<size_t>()]["key"], a) << "a pipeline keeps its shader";
    ShaderWarmup::clear();
}

namespace {

    const char* ASYNC_CREATE_FLAT = R"(#version 450

in vec2 v_texcoord;
out vec4 frag_color;

void main(){
    frag_color = vec4(v_texcoord, 0.0, 1.0);
}
)";

    class AsyncCreateGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        std::unique_ptr<TempDir> cacheDirectory;

        void restartWithCache(const char* mode, bool on){
            // A relaunch reads this test's files. Other shards draw and populate the
            // process default while these tests clear, corrupt and count their entries.
            if (!cacheDirectory){
                cacheDirectory = std::make_unique<TempDir>();
                TestSystem::get().setUserDataPath(cacheDirectory->str());
            }
            setCompiledShaderCache(on);
            restartCreation(mode);
            SokolAsyncCreate::waitCacheIdle();
        }

        void SetUp() override{
            scene.setBackgroundColor(0.12f, 0.12f, 0.16f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 3.0f, 5.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
            // what an earlier test left in flight is published before this one counts
            ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            if (cacheDirectory)
                TestSystem::get().setUserDataPath("");
            // every test leaves the creation as the process started it
            setCompiledShaderCache(true);
            if (std::getenv("JASPER_ASYNC_SHADERS") || std::getenv("JASPER_ASYNC_SHADERS_DELAY_MS"))
                restartCreation(nullptr);
        }

        bool render(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){
                return current->getSystem<RenderSystem>()->isAllLoaded();
            });
        }

        // a custom POSTPROCESS program of FLAT, compiled for this backend
        bool compileFlat(const std::string& path, ShaderData& data, std::string& error){
            const uint16_t id = ShaderPool::registerCustomShader(path);
            const CustomShaderSources sources = ShaderVariantCompiler::resolveCustomShaderSources(path,
                [&](const std::string& file, std::string& content){
                    if (file != path)
                        return false;
                    content = ASYNC_CREATE_FLAT;
                    return true;
                }, ShaderType::POSTPROCESS);
            if (!sources.valid){
                error = sources.error;
                return false;
            }
            std::string log;
            return ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::POSTPROCESS, 0, id), ShaderPool::getShaderBackend(),
                                                  &sources, data, &error, &log);
        }

        std::vector<uint8_t> readAsyncCreateTarget(){
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }

        static double asyncMeanDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
            if (a.size() != b.size() || a.empty())
                return 255.0;
            double sum = 0.0;
            for (size_t i = 0; i + 3 < a.size(); i += 4){
                int largest = 0;
                for (int c = 0; c < 3; c++)
                    largest = std::max(largest, std::abs((int)a[i + c] - (int)b[i + c]));
                sum += largest;
            }
            return sum / (double)(a.size() / 4);
        }
    };

    void asyncCreateLitCube(Primitive& cube, Light& sun){
        cube.createBox(1.5f, 1.5f, 1.5f);
        cube.setColor(0.2f, 0.6f, 0.9f);
        cube.setRotation(0.0f, 30.0f, 0.0f);
        sun.setType(LightType::DIRECTIONAL);
        sun.setDirection(-0.4f, -1.0f, -0.6f);
        sun.setIntensity(1.5f);
        sun.setShadows(false);
    }

}

TEST_F(AsyncCreateGpu, AShaderIsPendingUntilItsCreationIsPublished){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_pending.frag", data, error)) << error;

    const GpuCreationStats before = SystemRender::getGpuCreationStats();
    ShaderRender shader;
    ASSERT_TRUE(shader.createShader(data));
    if (SokolAsyncCreate::getMode() != GpuCreationMode::Sync && SokolAsyncCreate::getMode() != GpuCreationMode::Thread){
        // published only by update(): pending however fast the worker is
        EXPECT_TRUE(shader.isPending());
        EXPECT_FALSE(shader.isCreated());
        EXPECT_FALSE(shader.isFailed());
        EXPECT_FALSE(SystemRender::isGpuCreationIdle());
        // a second request while it is pending creates nothing new
        EXPECT_FALSE(shader.createShader(data));
    }
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_TRUE(shader.isCreated());
    EXPECT_FALSE(shader.isPending());
    EXPECT_EQ(SystemRender::getGpuCreationStats().createdShaders, before.createdShaders + 1);
    shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}

// What a player says while shaders are created slowly (ShaderPool::updateCreationProgress, fed by
// Engine::updateGpuCreation): in `deferred` mode, the one the GPU quirks of a software GL choose (the
// Android emulator's SwiftShader made 553 programs one a frame for two minutes under a Transition's
// cover, with nothing in the log), a run longer than 2 s logs "N of M" and one ready line; a quick one
// logs nothing. Lua reads the same counts. The clock is given: the creation is real.
namespace {
    std::vector<std::string> shaderProgressLines(const LogCapture& log){
        std::vector<std::string> lines;
        for (const TestSystem::LogEntry& entry : log.entries(0, "[gpu] ")){
            if (entry.message.find("creating shaders") != std::string::npos || entry.message.find("shaders ready") != std::string::npos)
                lines.push_back(entry.message);
        }
        return lines;
    }

    // ShaderPool.getCreatedShaderCount() .. " of " .. ShaderPool.getShaderCreationTotal(), from Lua
    std::string luaShaderCreationCounts(){
        lua_State* L = LuaBinding::getLuaState();
        if (!L)
            return "no Lua state";
        const char* chunk = "return tostring(ShaderPool.getCreatedShaderCount()) .. ' of ' .. tostring(ShaderPool.getShaderCreationTotal())";
        if (luaL_loadstring(L, chunk) != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK){
            const std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        const std::string out = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return out;
    }
}

TEST_F(AsyncCreateGpu, ASlowCreationLogsItsProgressAndReadyOnce){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_progress.frag", data, error)) << error;
    setCompiledShaderCache(false);
    restartCreation("deferred");
    // what the tests before this one in the process left compiling or unpublished (a variant a
    // scene's last frame settled, a creation still running) is settled by frames first: the run
    // this test counts is its own
    const bool settled = ShaderPool::isCreationIdle() || GpuEnvironment::runFrames([](){ return ShaderPool::isCreationIdle(); }, 1);
    ASSERT_TRUE(settled && ShaderPool::isCreationIdle()) << "creation pending from earlier tests: "
        << ShaderPool::getPendingShaderCount() << " shaders compiling or being created ("
        << RuntimeShaderCompiler::getPendingCount() << " compiling), "
        << ShaderPool::getPendingPipelineCount() << " pipelines, GPU creation idle: " << SystemRender::isGpuCreationIdle();
    // the frames before this test fed the clock; whatever run they saw ends here
    const double t0 = Engine::getSystemTime() + 1000.0;
    ShaderPool::updateCreationProgress(t0);
    ASSERT_FALSE(ShaderPool::isShaderCreationRunning());

    // a slow run: three programs, still pending 2.5 s later
    {
        LogCapture log;
        ShaderRender shaders[3];
        for (ShaderRender& shader : shaders){
            ASSERT_TRUE(shader.createShader(data));
        }
        const size_t pending = ShaderPool::getPendingShaderCount();
        ShaderPool::updateCreationProgress(t0 + 0.1);
        ShaderPool::updateCreationProgress(t0 + 1.0);
        ShaderPool::updateCreationProgress(t0 + 2.7);
        ShaderPool::updateCreationProgress(t0 + 4.0);
        if (pending == 3){
            // GL's deferred mode, Metal: pending until a frame publishes them
            EXPECT_TRUE(ShaderPool::isShaderCreationRunning());
            EXPECT_EQ(ShaderPool::getCreatedShaderCount(), 0u);
            EXPECT_EQ(ShaderPool::getShaderCreationTotal(), 3u);
            EXPECT_EQ(luaShaderCreationCounts(), "0 of 3");
            EXPECT_EQ(shaderProgressLines(log), std::vector<std::string>{"[gpu] creating shaders: 0 of 3 (3 s)"})
                << "one line after 2 s, none again within 5 s";
            ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
            ShaderPool::updateCreationProgress(t0 + 4.4);
            ShaderPool::updateCreationProgress(t0 + 20.0);
            EXPECT_EQ(shaderProgressLines(log), (std::vector<std::string>{"[gpu] creating shaders: 0 of 3 (3 s)", "[gpu] shaders ready: 3 in 4 s"}));
            EXPECT_EQ(luaShaderCreationCounts(), "3 of 3") << "the last run's counts once idle";
        }else{
            // Vulkan makes shader modules at once (its pipelines are what it creates off the thread)
            EXPECT_EQ(pending, 0u);
            EXPECT_TRUE(shaderProgressLines(log).empty());
        }
        EXPECT_FALSE(ShaderPool::isShaderCreationRunning());
        for (ShaderRender& shader : shaders){
            shader.destroyShader();
        }
    }

    // a quick run: published within a second, nothing logged
    {
        LogCapture log;
        ShaderRender shader;
        ASSERT_TRUE(shader.createShader(data));
        ShaderPool::updateCreationProgress(t0 + 30.0);
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        ShaderPool::updateCreationProgress(t0 + 30.8);
        EXPECT_TRUE(shaderProgressLines(log).empty());
        shader.destroyShader();
    }
    EXPECT_NO_ENGINE_ERRORS();
}

#if defined(SOKOL_GLCORE) || defined(SOKOL_GLES3)
// GL's deferred mode (a software GL's, the Android emulator's): a visible frame takes one program
// (its link status can be the driver's whole compile, so a frame stays smooth), a frame under a
// held screen transition cover takes every one due within the covered budget (spec S32 deviation:
// the emulator's 553 programs took two minutes under a cover at one a frame)
namespace {
    // updates (frames) until nothing is pending, and the most programs one of them published
    int asyncCreateFramesToIdle(size_t& mostInAFrame){
        mostInAFrame = 0;
        for (int frame = 1; frame <= 2000; frame++){
            const uint64_t before = SystemRender::getGpuCreationStats().createdShaders;
            SystemRender::updateGpuCreation();
            mostInAFrame = std::max(mostInAFrame, (size_t)(SystemRender::getGpuCreationStats().createdShaders - before));
            if (SystemRender::isGpuCreationIdle())
                return frame;
        }
        return -1;
    }
}

TEST_F(AsyncCreateGpu, ACoveredFrameCreatesSeveralDeferredPrograms){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_covered.frag", data, error)) << error;
    setCompiledShaderCache(false);
    restartCreation("deferred");
    ASSERT_EQ(SokolAsyncCreate::getMode(), GpuCreationMode::GlDeferred);
    constexpr size_t PROGRAMS = 24;
    for (bool covered : {false, true}){
        SCOPED_TRACE(covered ? "covered" : "visible");
        SystemRender::setGpuCreationCoveredBudget(covered ? 50.0 : 0.0);
        std::vector<ShaderRender> shaders(PROGRAMS);
        for (ShaderRender& shader : shaders){
            ASSERT_TRUE(shader.createShader(data));
        }
        size_t most = 0;
        const int frames = asyncCreateFramesToIdle(most);
        ASSERT_GT(frames, 0) << "never idle";
        std::printf("[bench] AsyncCreateGpu deferred %s: %zu programs in %d frames, at most %zu a frame\n",
                    covered ? "covered" : "visible", PROGRAMS, frames, most);
        if (covered){
            EXPECT_LE(frames, 8) << "several programs a covered frame";
        }else{
            EXPECT_EQ(most, 1u) << "one program a visible frame";
            EXPECT_GE(frames, (int)PROGRAMS);
        }
        for (ShaderRender& shader : shaders){
            shader.destroyShader();
        }
    }
    SystemRender::setGpuCreationCoveredBudget(0.0);
    EXPECT_NO_ENGINE_ERRORS();
}

// A load that asks for many programs in one frame (a scene's first frame, a view restore) issues
// their compiles and links within the Main Thread Budget, one at least, and the rest in the frames
// after; parallel mode polls their completion within it too. Each step is held over the budget
// here, as a slow driver's round trips (the 1-CPU emulator, #1365): one of each a frame
TEST_F(AsyncCreateGpu, ManyProgramsIssueAndPollWithinTheFrameBudget){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_budget.frag", data, error)) << error;
    setCompiledShaderCache(false);
    const ShaderCreationSettings kept = SokolAsyncCreate::getSettings();
    ShaderCreationSettings tight = kept;
    tight.mainThreadBudgetMs = 0.5f;
    SokolAsyncCreate::setSettings(tight);
    test::setGlCreationStepDelayMs(2);
    constexpr uint64_t PROGRAMS = 6;
    for (const char* mode : {"deferred", "parallel"}){
        SCOPED_TRACE(mode);
        restartCreation(mode);
        ASSERT_STREQ(gpuCreationModeName(SokolAsyncCreate::getMode()), mode);
        const test::GlCreationSteps start = test::getGlCreationSteps();
        std::vector<ShaderRender> shaders(PROGRAMS);
        for (ShaderRender& shader : shaders){
            ASSERT_TRUE(shader.createShader(data));
        }
        EXPECT_EQ(test::getGlCreationSteps().issues - start.issues, 1u) << "the frame that asked issues one";
        uint64_t mostIssues = 0;
        uint64_t mostPolls = 0;
        for (int frame = 0; frame < 2000 && !SystemRender::isGpuCreationIdle(); frame++){
            const test::GlCreationSteps before = test::getGlCreationSteps();
            SystemRender::updateGpuCreation();
            const test::GlCreationSteps after = test::getGlCreationSteps();
            mostIssues = std::max(mostIssues, after.issues - before.issues);
            mostPolls = std::max(mostPolls, after.polls - before.polls);
        }
        ASSERT_TRUE(SystemRender::isGpuCreationIdle()) << "never idle";
        EXPECT_EQ(test::getGlCreationSteps().issues - start.issues, PROGRAMS) << "each issued once";
        EXPECT_EQ(mostIssues, 1u) << "one issue a frame";
        if (std::string(mode) == "parallel"){
            EXPECT_EQ(mostPolls, 1u) << "one poll a frame";
        }
        for (ShaderRender& shader : shaders){
            EXPECT_TRUE(shader.isCreated());
            shader.destroyShader();
        }
    }
    test::setGlCreationStepDelayMs(0);
    SokolAsyncCreate::setSettings(kept);
    EXPECT_NO_ENGINE_ERRORS();
}
#endif

// A strand has asked for a new variant: its MAKE_SHADER is queued, and the main thread gets there
// first, closing a project or reloading its shaders.
namespace {
    template<class MainThread>
    void withAVariantsMakeQueued(uint64_t properties, uint16_t customId, const MainThread& mainThread){
        jobs::Event queued, letGo, done;
        std::thread strand([&](){
            {
                Engine::AsyncThreadScope scope;
                {
                    std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::POSTPROCESS, properties, customId);
                    EXPECT_TRUE(shader->loading.load()) << "not queued";
                }
                queued.set();
                letGo.wait();
            }
            done.set();
        });
        queued.wait();
        mainThread();
        letGo.set();
        // The strand's final commit can need another render permit before it can join.
        while (!done.isSet())
            GpuEnvironment::drawFrames(1);
        strand.join();
        GpuEnvironment::drawFrames(2);
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        GpuEnvironment::drawFrames(2);
    }
}

// ShaderPool::clear (a project closing) destroys the handle: its MAKE_SHADER finds it gone. Nothing
// is made, nothing left over, in the slot's next owner either, on each way of creating (sync too).
TEST_F(AsyncCreateGpu, ClearWhileAVariantsMakeIsQueued){
    JASPER_REQUIRE_GPU();
    for (const char* mode : {(const char*)nullptr, "sync"}){
        if (mode)
            restartCreation(mode);
        ShaderData data;
        std::string error;
        ASSERT_TRUE(compileFlat("tests/async_queued_clear.frag", data, error)) << error;
        const uint16_t id = ShaderPool::registerCustomShader("tests/async_queued_clear.frag");
        ShaderPool::setShaderBuilder([data](ShaderKey){ return ShaderBuildResult(data, ResourceLoadState::Finished); });
        const uint32_t aliveBefore = sg_query_stats().total.shaders.alive;
        const uint64_t createdBefore = SystemRender::getGpuCreationStats().createdShaders;
        std::shared_ptr<ShaderRender> kept;
        withAVariantsMakeQueued(0, id, [&](){
            kept = ShaderPool::get(ShaderType::POSTPROCESS, 0, id);
            ShaderPool::clear();
            EXPECT_FALSE(kept->isCreated());
        });
        EXPECT_FALSE(kept->isCreated()) << "made after it was destroyed";
        EXPECT_FALSE(kept->isPending());
        EXPECT_FALSE(kept->loading.load()) << "its cleanup ran";
        kept.reset();
        ShaderPool::setShaderBuilder(nullptr);
        EXPECT_LE(sg_query_stats().total.shaders.alive, aliveBefore) << "a GPU shader was left over";
        EXPECT_TRUE(SystemRender::isGpuCreationIdle());
        EXPECT_EQ(SystemRender::getGpuCreationStats().createdShaders, createdBefore) << "the make that found its handle gone is counted";

        // the pool works on: the same source from a new id, and the slot its handle had is not it
        ShaderData again;
        ASSERT_TRUE(compileFlat("tests/async_queued_clear.frag", again, error)) << error;
        const uint16_t newId = ShaderPool::registerCustomShader("tests/async_queued_clear.frag");
        ShaderPool::setShaderBuilder([again](ShaderKey){ return ShaderBuildResult(again, ResourceLoadState::Finished); });
        std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::POSTPROCESS, 0, newId);
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        EXPECT_TRUE(shader->isCreated());
        shader.reset();
        ShaderPool::remove(ShaderType::POSTPROCESS, 0, newId);
        ShaderPool::setShaderBuilder(nullptr);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// ShaderPool::destroyCustomShaders (a shader's source edited) means what was asked for before is
// not what draws: a variant still queued, or being created, is built again from the new source.
TEST_F(AsyncCreateGpu, DestroyCustomShadersWhileAVariantsMakeIsQueuedBuildsItAgain){
    JASPER_REQUIRE_GPU();
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_queued_custom.frag", data, error)) << error;
    const uint16_t id = ShaderPool::registerCustomShader("tests/async_queued_custom.frag");
    std::atomic<int> builds{0};
    ShaderPool::setShaderBuilder([data, &builds](ShaderKey){
        builds.fetch_add(1);
        return ShaderBuildResult(data, ResourceLoadState::Finished);
    });
    withAVariantsMakeQueued(0, id, [](){ ShaderPool::destroyCustomShaders(); });
    EXPECT_EQ(builds.load(), 1);
    std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::POSTPROCESS, 0, id);
    EXPECT_EQ(builds.load(), 2) << "the edit is not in what draws: the queued make went through";
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_TRUE(shader->isCreated());

    // and one being created on the main thread's side
    shader->destroyShader();
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    builds.store(0);
    shader = ShaderPool::get(ShaderType::POSTPROCESS, 0, id);
    EXPECT_EQ(builds.load(), 1);
    ShaderPool::destroyCustomShaders();
    EXPECT_FALSE(shader->isCreated());
    EXPECT_FALSE(shader->isPending());
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_FALSE(shader->isCreated()) << "made after it was destroyed";
    shader.reset();
    ShaderPool::remove(ShaderType::POSTPROCESS, 0, id);
    ShaderPool::setShaderBuilder(nullptr);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, DestroyingAPendingShaderWaitsForItsCreation){
    JASPER_REQUIRE_GPU();
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_destroy.frag", data, error)) << error;
    ShaderRender shader;
    ASSERT_TRUE(shader.createShader(data));
    const sg_shader handle = shader.backend.get();
    // at once: the worker may still be writing its slot
    shader.destroyShader();
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_EQ(sg_query_shader_state(handle), SG_RESOURCESTATE_INVALID) << "the slot is freed once the creation ended";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, APipelineWaitsForItsShaderAndIsShared){
    JASPER_REQUIRE_GPU();
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_pipeline.frag", data, error)) << error;
    ShaderRender shader;
    ASSERT_TRUE(shader.createShader(data));

    RenderState state;
    state.depthWrite = false;
    ObjectRender first;
    first.beginLoad(PrimitiveType::TRIANGLES);
    first.setShader(&shader);
    ASSERT_TRUE(first.endLoad((uint16_t)PipelineType::PIP_RTT, state));
    if (shader.isPending()){
        EXPECT_FALSE(first.isReady()) << "a pipeline of a pending shader is pending too";
    }

    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_TRUE(first.isReady());

    // the same description: the same pipeline, ready at once (R3)
    ObjectRender second;
    second.beginLoad(PrimitiveType::TRIANGLES);
    second.setShader(&shader);
    ASSERT_TRUE(second.endLoad((uint16_t)PipelineType::PIP_RTT, state));
    EXPECT_EQ(second.getPipelineId(PipelineType::PIP_RTT), first.getPipelineId(PipelineType::PIP_RTT));
    EXPECT_TRUE(second.isReady());

    // another state: another pipeline
    RenderState culled = state;
    culled.faceCulling = true;
    ObjectRender third;
    third.beginLoad(PrimitiveType::TRIANGLES);
    third.setShader(&shader);
    ASSERT_TRUE(third.endLoad((uint16_t)PipelineType::PIP_RTT, culled));
    EXPECT_NE(third.getPipelineId(PipelineType::PIP_RTT), first.getPipelineId(PipelineType::PIP_RTT));

    // the first goes, the shared pipeline stays for the second
    first.destroy();
    EXPECT_TRUE(second.isReady());
    second.destroy();
    third.destroy();
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, AnImmediatePassIsCreatedAtOnce){
    JASPER_REQUIRE_GPU();
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_immediate.frag", data, error)) << error;
    ShaderRender shader;
    ASSERT_TRUE(shader.createShader(data));
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));

    RenderState state;
    state.depthWrite = false;
    state.blend = BlendMode::ADDITIVE;   // a state no other test made: a new pipeline
    ObjectRender pass;
    pass.beginLoad(PrimitiveType::TRIANGLES);
    pass.setShader(&shader);
    pass.setImmediatePipelines(true);
    ASSERT_TRUE(pass.endLoad((uint16_t)PipelineType::PIP_RTT, state));
    EXPECT_TRUE(pass.isReady()) << "a pass's pipeline is never pending";
    pass.destroy();
    shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, AFailedCreationIsFailed){
    JASPER_REQUIRE_GPU();
    // a pipeline of a shader that is gone (a stale handle): FAILED at prepare, never pending
    ShaderData gone;
    std::string goneError;
    ASSERT_TRUE(compileFlat("tests/async_gone.frag", gone, goneError)) << goneError;
    ShaderRender goneShader;
    ASSERT_TRUE(goneShader.createShader(gone));
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    const sg_shader stale = goneShader.backend.get();
    goneShader.destroyShader();
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    sg_pipeline_desc desc = {};
    desc.shader = stale;
    desc.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    const sg_pipeline pipeline = SokolAsyncCreate::makePipeline(desc);
    EXPECT_FALSE(SokolAsyncCreate::isPending(pipeline));
    EXPECT_NE(sg_query_pipeline_state(pipeline), SG_RESOURCESTATE_VALID);
    SokolAsyncCreate::destroyPipeline(pipeline);
    LogCapture::markTestStart();

#if defined(SOKOL_GLCORE) || defined(SOKOL_GLES3)
    // a program the driver refuses (its fragment entry point renamed after the cross-compile)
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_failed.frag", data, error)) << error;
    for (ShaderStage& stage : data.stages){
        if (stage.type != ShaderStageType::FRAGMENT)
            continue;
        const size_t at = stage.source.find("void main(");
        ASSERT_NE(at, std::string::npos);
        stage.source.replace(at, 10, "void mian(");
    }
    ShaderRender shader;
    shader.createShader(data);
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_TRUE(shader.isFailed());
    EXPECT_FALSE(shader.isCreated());
    EXPECT_FALSE(LogCapture::sinceTestStart().errors().empty()) << "the link failure is reported";
    shader.destroyShader();
#endif
}

#if defined(SOKOL_GLCORE) || defined(SOKOL_GLES3)
// every GL mode draws what the synchronous creation drew (the LitCube golden), and says it is the
// mode asked for (llvmpipe lists KHR_parallel_shader_compile; the headless context has a worker)
TEST_F(AsyncCreateGpu, EveryGlModeDrawsTheLitCube){
    JASPER_REQUIRE_GPU();
    scene.setLitQuality(LitQuality::STANDARD);
    for (const char* mode : {"worker", "parallel", "deferred", "sync"}){
        SCOPED_TRACE(mode);
        // the cube's programs, left by an earlier mode or test (RenderGpu.LitCube), go, so this mode makes its own
        GpuEnvironment::drawFrames(2);
        ShaderPool::clearUnused();
        restartCreation(mode);
        if (std::string(mode) == "worker" && SokolAsyncCreate::isSoftwareGl()){
            // no worker context on a software GL: the driver's compile threads or a deferred status
            EXPECT_NE(SokolAsyncCreate::getMode(), GpuCreationMode::GlWorker);
            EXPECT_NE(SokolAsyncCreate::getMode(), GpuCreationMode::Sync);
        }else{
            EXPECT_STREQ(gpuCreationModeName(SokolAsyncCreate::getMode()), mode);
        }
        const GpuCreationStats before = SystemRender::getGpuCreationStats();
        {
            Primitive cube(&scene);
            Light sun(&scene);
            asyncCreateLitCube(cube, sun);
            ASSERT_TRUE(render()) << "the scene never finished loading";
            EXPECT_GOLDEN("render_lit_cube");
            const GpuCreationStats after = SystemRender::getGpuCreationStats();
            EXPECT_GT(after.createdShaders, before.createdShaders) << "the programs were made in this mode";
            if (std::string(mode) == "worker" && SokolAsyncCreate::warmDrawsActive()){
                EXPECT_GT(after.warmDraws, before.warmDraws) << "the worker drew the new programs first";
            }else{
                EXPECT_EQ(after.warmDraws, before.warmDraws) << "no warm draws: off, another mode or a software GL";
            }
        }
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// GL Warm Draws asked for: they run in worker mode, never on a software GL, which has no worker
// context (the render thread crashed drawing programs the worker had drawn on llvmpipe,
// AtmosphereGpu.ScreenCloudsHideFarTerrain, and once hung in a draw)
TEST_F(AsyncCreateGpu, WarmDrawsNeverRunOnASoftwareGl){
    JASPER_REQUIRE_GPU();
    const ShaderCreationSettings kept = SokolAsyncCreate::getSettings();
    ShaderCreationSettings settings = kept;
    settings.glWarmDraws = true;
    SokolAsyncCreate::setSettings(settings);
    restartCreation("worker");
    EXPECT_EQ(SokolAsyncCreate::warmDrawsActive(), !SokolAsyncCreate::isSoftwareGl());
    // nor a worker context there: the platform's choice is another mode
    restartCreation(nullptr);
    if (SokolAsyncCreate::isSoftwareGl()){
        EXPECT_NE(SokolAsyncCreate::getMode(), GpuCreationMode::GlWorker);
    }
    settings.glWarmDraws = false;
    SokolAsyncCreate::setSettings(settings);
    EXPECT_FALSE(SokolAsyncCreate::warmDrawsActive()) << "off when not asked for";
    SokolAsyncCreate::setSettings(kept);
    EXPECT_NO_ENGINE_ERRORS();
}

// The three S32 decisions come from the GPU quirks (R17-R19, AC19): on a software GL the
// resolution activates them and the mode is not the worker; with gl_no_compile_threads forced off
// (JASPERENGINE_GPU_QUIRKS, as the editor and tests take it) the driver's compile threads are on in
// parallel mode while the worker context stays off
TEST_F(AsyncCreateGpu, SoftwareGlDecisionsComeFromQuirks){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(GpuQuirks::isResolved()) << "resolved when the render system was set up";
    if (!SokolAsyncCreate::isSoftwareGl()){
        // a hardware GL: the software-GL rule does not apply
        EXPECT_FALSE(GpuQuirks::state(GpuQuirk::GlNoWorkerContext).source == "rule");
        EXPECT_FALSE(GpuQuirks::state(GpuQuirk::GlNoCompileThreads).source == "rule");
        return;
    }
    EXPECT_TRUE(GpuQuirks::active(GpuQuirk::GlNoWorkerContext));
    EXPECT_TRUE(GpuQuirks::active(GpuQuirk::GlNoCompileThreads));
    restartCreation(nullptr);
    EXPECT_NE(SokolAsyncCreate::getMode(), GpuCreationMode::GlWorker);
    restartCreation("parallel");
    EXPECT_FALSE(SokolAsyncCreate::compileThreadsEnabled());

    setEnv("JASPERENGINE_GPU_QUIRKS", "gl_no_compile_threads:off");
    GpuQuirks::install(GpuQuirks::resolve(GpuQuirks::runningDevice(), GpuQuirks::builtInRules(), GpuQuirks::environmentOverrides()));
    setEnv("JASPERENGINE_GPU_QUIRKS", nullptr);
    EXPECT_EQ(GpuQuirks::state(GpuQuirk::GlNoCompileThreads).source, "forced_off");
    restartCreation("parallel");
    if (SokolAsyncCreate::getMode() == GpuCreationMode::GlParallel){
        EXPECT_TRUE(SokolAsyncCreate::compileThreadsEnabled());
    }
    restartCreation(nullptr);
    EXPECT_NE(SokolAsyncCreate::getMode(), GpuCreationMode::GlWorker) << "the worker context stays off";

    // the process's own set again, and the creation without the threads
    GpuQuirks::install(GpuQuirks::resolve(GpuQuirks::runningDevice(), GpuQuirks::builtInRules(), GpuQuirks::environmentOverrides()));
    restartCreation("parallel");
    EXPECT_FALSE(SokolAsyncCreate::compileThreadsEnabled());
    restartCreation(nullptr);
    EXPECT_NO_ENGINE_ERRORS();
}
#endif

// A mesh loading while its variant is held pending draws the nearest ready variant (here without
// the scene's fog), then the exact one; never nothing (R8, AC6)
TEST_F(AsyncCreateGpu, AStandInDrawsWhileTheVariantIsPending){
    JASPER_REQUIRE_GPU();
    scene.setLitQuality(LitQuality::STANDARD);
    auto first = std::make_unique<Primitive>(&scene);
    auto second = std::make_unique<Primitive>(&scene);
    Light sun(&scene);
    asyncCreateLitCube(*first, sun);
    first->setPosition(-1.2f, 0.0f, 0.0f);
    second->createBox(1.0f, 1.0f, 1.0f);
    second->setColor(0.9f, 0.4f, 0.2f);
    second->setPosition(1.4f, 0.0f, 0.0f);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> unfogged = readAsyncCreateTarget();

    // The second cube loads again into a fog.
    second.reset();
    GpuEnvironment::drawFrames(1);
    restartCreation(nullptr);
    if (SokolAsyncCreate::getMode() == GpuCreationMode::Sync)
        GTEST_SKIP() << "asynchronous creation is off in this run";
    Fog fog(&scene);
    fog.setType(FogType::LINEAR);
    fog.setColor(0.7f, 0.72f, 0.78f);
    fog.setLinearStartEnd(1.0f, 9.0f);
    second = std::make_unique<Primitive>(&scene);
    second->createBox(1.0f, 1.0f, 1.0f);
    second->setColor(0.9f, 0.4f, 0.2f);
    second->setPosition(1.4f, 0.0f, 0.0f);
    for (int frame = 0; frame < 3; frame++)
        drawBeforePublication();
    // GL, D3D11, Metal: the fogged programs are pending, so the second cube draws its stand-in.
    // Vulkan creates programs at once and only the pipelines wait: the cube shows up once they
    // are made (a pipeline has no stand-in)
    const bool programsPending = ShaderPool::getPendingShaderCount() > 0;
    ASSERT_TRUE(programsPending || SystemRender::getGpuCreationStats().pendingPipelines > 0) << "the fogged variants are still pending";
    if (programsPending){
        const std::vector<uint8_t> standIn = readAsyncCreateTarget();
        EXPECT_LT(asyncMeanDifference(standIn, unfogged), 1.0) << "both cubes draw their unfogged variants meanwhile";
    }

    Scene* current = &scene;
    ASSERT_TRUE(GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); }, 3000));
    const std::vector<uint8_t> fogged = readAsyncCreateTarget();
    EXPECT_GT(asyncMeanDifference(fogged, unfogged), 4.0) << "the exact (fogged) variants replaced the stand-ins";
    EXPECT_GOLDEN("async_standin_fogged");
    EXPECT_NO_ENGINE_ERRORS();
}

// A loaded mesh whose variant changes keeps drawing the one it has until the new variant's
// pipelines are created and warmed, then draws the new one at once: no frame without it, and
// no reload while it waits (a draw waiting for its pipeline is not a failed one, spec S32 R8)
TEST_F(AsyncCreateGpu, AVariantSwitchLeavesNoFrameEmpty){
    JASPER_REQUIRE_GPU();
    scene.setLitQuality(LitQuality::STANDARD);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> background = readAsyncCreateTarget();
    Primitive cube(&scene);
    Light sun(&scene);
    asyncCreateLitCube(cube, sun);
    ASSERT_TRUE(render());
    const std::vector<uint8_t> unfogged = readAsyncCreateTarget();
    const auto covered = [&background](const std::vector<uint8_t>& frame){
        size_t count = 0;
        for (size_t i = 0; i + 3 < frame.size() && i + 3 < background.size(); i += 4){
            int largest = 0;
            for (int c = 0; c < 3; c++)
                largest = std::max(largest, std::abs((int)frame[i + c] - (int)background[i + c]));
            count += largest > 8 ? 1 : 0;
        }
        return count;
    };
    const size_t cubePixels = covered(unfogged);
    ASSERT_GT(cubePixels, unfogged.size() / 4 / 50) << "the cube covers part of the view";

    restartCreation(nullptr);
    if (SokolAsyncCreate::getMode() == GpuCreationMode::Sync)
        GTEST_SKIP() << "asynchronous creation is off in this run";
    const uint64_t createdBefore = SystemRender::getGpuCreationStats().createdPipelines;
    Fog fog(&scene);
    fog.setType(FogType::LINEAR);
    fog.setColor(0.7f, 0.72f, 0.78f);
    fog.setLinearStartEnd(1.0f, 9.0f);

    RenderSystem* system = scene.getSystem<RenderSystem>().get();
    int emptyFrames = 0;
    int frames = 0;
    const auto observe = [&](){
        frames++;
        if (covered(readAsyncCreateTarget()) < cubePixels / 2)
            emptyFrames++;
    };
    for (int frame = 0; frame < 3; frame++){
        drawBeforePublication();
        observe();
    }
    ASSERT_TRUE(GpuEnvironment::runFrames([&](){
        observe();
        return system->isAllLoaded() && SystemRender::isGpuCreationIdle();
    }));
    ASSERT_TRUE(system->isAllLoaded() && SystemRender::isGpuCreationIdle()) << "the variant never came";
    EXPECT_EQ(emptyFrames, 0) << "of " << frames << " frames, some drew no cube";
    // a lit cube's pipelines and the frame's passes, once: none made again frame after frame
    EXPECT_LT(SystemRender::getGpuCreationStats().createdPipelines - createdBefore, 64u);
    ASSERT_TRUE(render());
    EXPECT_GT(asyncMeanDifference(readAsyncCreateTarget(), unfogged), 4.0) << "the fogged variant draws in the end";
    EXPECT_NO_ENGINE_ERRORS();
}

#if defined(SOKOL_GLCORE) || defined(SOKOL_GLES3)
// #1199: a visible mesh whose variant changes never misses a frame. On GL with warm draws (a
// hardware GL's worker context) the reload's first draw waits for the warm draw of its pipeline
// with its own bindings; the switch warms that draw ahead, while the loaded variant draws, with
// the bindings the load will make (SokolObject::bindingsFor, RenderSystem::bindSubmeshTextures).
// llvmpipe runs no warm draw, so the warm draws are held (setWarmDrawsHeld) and
// released once a frame before it draws: a first draw that asks for a warm draw nobody made ahead
// draws nothing in that frame. getWarmBackstopDrawCount counts the first draws that
// did not wait because their bindings could not be known ahead (spec S32 deviation 9)
namespace {

    struct VariantSwitchRun {
        int frames = 0;
        int emptyFrames = 0;
        uint32_t backstopDraws = 0;
        bool settled = false;
    };

    class VariantSwitchGpu : public AsyncCreateGpu {
    protected:
        Light sun{&scene};
        std::vector<std::unique_ptr<Mesh>> quads;

        void SetUp() override{
            AsyncCreateGpu::SetUp();
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            scene.setShadowQuality(ShadowQuality::LOW);
            camera.setPerspective(50.0f, 16.0f / 9.0f, 0.1f, 50.0f);
            camera.setPosition(0.0f, 0.0f, 14.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.3f, -0.5f, -1.0f);
            sun.setIntensity(3.0f);
            sun.setShadows(true);
            // the variants of an earlier test (or row) are made again, and their warm draws asked again
            GpuEnvironment::drawFrames(1);
            ShaderPool::clearUnused();
            SokolAsyncCreate::forgetWarmDraws();
        }

        void TearDown() override{
            setWarmDrawsHeld(false);
            quads.clear();
            AsyncCreateGpu::TearDown();
        }

        // count quads of the issue's shape (texture, UVs, vertex colours, custom block) in a grid
        // over the view; customShader empty: the built-in Lit
        void addQuads(int count, const std::string& customShader){
            const int columns = count == 1 ? 1 : 8;
            const float size = count == 1 ? 10.0f : 1.2f;
            for (int q = 0; q < count; q++){
                auto quad = std::make_unique<Mesh>(&scene);
                std::string error;
                const std::vector<Vector3> positions = {{-0.42f, -0.42f, 0.0f}, {0.42f, -0.42f, 0.0f}, {0.42f, 0.42f, 0.0f}, {-0.42f, 0.42f, 0.0f}};
                const std::vector<Vector3> normals(4, Vector3(0.0f, 0.0f, 1.0f));
                const std::vector<Vector2> uvs = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
                const std::vector<Vector4> colors(4, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
                EXPECT_TRUE(quad->setGeometry(positions, normals, uvs, colors, {0, 1, 2, 2, 3, 0}, false, error)) << error;
                quad->setScale(size, size, size);
                if (count > 1)
                    quad->setPosition(-5.6f + 1.6f * (float)(q % columns), -3.6f + 1.6f * (float)(q / columns), 0.0f);
                quad->setAllowGpuInstancing(false);
                if (!customShader.empty())
                    quad->setCustomShader(customShader);
                quad->setReceiveIBL(false);
                quad->setReceiveLights(true);
                quad->setCastShadows(true);
                quad->setReceiveShadows(true);
                quads.push_back(std::move(quad));
            }
        }

        MeshComponent& meshOf(size_t index){
            return scene.getComponent<MeshComponent>(quads[index]->getEntity());
        }

        size_t covered(const std::vector<uint8_t>& frame) const{
            size_t count = 0;
            for (size_t i = 0; i + 3 < frame.size(); i += 4)
                count += std::max({frame[i], frame[i + 1], frame[i + 2]}) > 32 ? 1 : 0;
            return count;
        }

        bool settled(){
            RenderSystem* system = scene.getSystem<RenderSystem>().get();
            return system->isAllLoaded() && SystemRender::isGpuCreationIdle();
        }

        // one frame as a held run draws it: last frame's warm draws done, then the frame
        void heldFrame(){
            releaseWarmDraws();
            GpuEnvironment::drawFrames(1);
        }

        // loaded and drawn; the pixels the quads cover
        size_t loadAndMeasure(){
            for (int frame = 0; frame < 3000 && !(frame > 2 && settled()); frame++)
                heldFrame();
            EXPECT_TRUE(settled()) << "the scene never finished loading";
            heldFrame();
            return covered(readAsyncCreateTarget());
        }

        // the frames from the change until the new variants are drawn, and a few after: those that
        // drew less than half the quads' pixels
        VariantSwitchRun runSwitch(size_t quadPixels){
            VariantSwitchRun run;
            const uint32_t backstopBefore = getWarmBackstopDrawCount();
            int settledFrames = 0;
            for (; run.frames < 3000 && settledFrames < 4; run.frames++){
                heldFrame();
                if (covered(readAsyncCreateTarget()) < quadPixels / 2)
                    run.emptyFrames++;
                settledFrames = (run.frames > 2 && settled()) ? settledFrames + 1 : 0;
            }
            run.settled = settledFrames >= 4;
            run.backstopDraws = getWarmBackstopDrawCount() - backstopBefore;
            return run;
        }
    };

}

// The reported case: shadows turned off under one textured quad. The shadow-less variant's
// u_baseTexture sits at another slot, so warmed with the loaded variant's bindings (as before
// #1199) its warm draw was not the one the reload's first draw asks for: frames with no quad
TEST_F(VariantSwitchGpu, ShadowsOffKeepsATexturedMeshDrawn){
    JASPER_REQUIRE_GPU();
    for (const char* mode : {(const char*)nullptr, "sync"}){
        SCOPED_TRACE(mode ? mode : "default");
        // the variants of the mode before are made again, and their warm draws asked again; what
        // the scene makes meanwhile (the shadow atlases' programs) is made before the creation is
        // set up again in the mode
        for (int frame = 0; frame < 3000 && !(settled() && ShaderPool::isCreationIdle()); frame++)
            GpuEnvironment::drawFrames(1);
        ASSERT_TRUE(settled() && ShaderPool::isCreationIdle());
        ShaderPool::clearUnused();
        SokolAsyncCreate::forgetWarmDraws();
        restartCreation(mode);
        setWarmDrawsHeld(true);
        sun.setShadows(true);
        addQuads(1, "variant_switch/probe");
        const size_t quadPixels = loadAndMeasure();
        ASSERT_GT(quadPixels, readAsyncCreateTarget().size() / 4 / 10) << "the quad covers part of the view";
        const std::pair<int, int> shadowedSlot = meshOf(0).submeshes[0].shader->shaderData.getTextureIndexByName("u_baseTexture");

        sun.setShadows(false);
        const VariantSwitchRun run = runSwitch(quadPixels);
        ASSERT_TRUE(run.settled) << "the shadow-less variant never came";
        const std::pair<int, int> plainSlot = meshOf(0).submeshes[0].shader->shaderData.getTextureIndexByName("u_baseTexture");
        EXPECT_NE(shadowedSlot, plainSlot) << "the case of #1199: the base texture moves to another slot";
        EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
        EXPECT_EQ(run.backstopDraws, 0u) << "its warm draw was made ahead with the load's bindings";
        quads.clear();
        setWarmDrawsHeld(false);
        GpuEnvironment::drawFrames(1);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// many quads of that shader, and each change of the rows after: every frame draws them, and no
// first draw needs the backstop (the load's bindings were predicted), or exactly the ones expected
TEST_F(VariantSwitchGpu, ManyMeshesKeepDrawingThroughShadowsOff){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(64, "variant_switch/probe");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    sun.setShadows(false);
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled);
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quads";
    EXPECT_EQ(run.backstopDraws, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// shadows on again: the new variant adds the shadow atlases, which the loaded one never bound;
// the load binds them (loadShadowTextures), so the prediction has them
TEST_F(VariantSwitchGpu, ShadowsOnKeepsATexturedMeshDrawn){
    JASPER_REQUIRE_GPU();
    sun.setShadows(false);
    setWarmDrawsHeld(true);
    addQuads(1, "variant_switch/probe");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    sun.setShadows(true);
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled);
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_EQ(run.backstopDraws, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// SSAO turned on adds its texture to the variant (Scene::setSSAOEnabled, needReloadMeshVariants)
TEST_F(VariantSwitchGpu, SsaoOnKeepsATexturedMeshDrawn){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(1, "variant_switch/probe");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    scene.setSSAOEnabled(true);
    const VariantSwitchRun run = runSwitch(quadPixels);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(run.settled);
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_EQ(run.backstopDraws, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// a material texture that flips the built-in Lit's variant (a normal map over its base colour
// texture: the same vertex inputs): the image loads while the loaded variant draws (the prediction
// waits for it as the load would), then the switch, its warm draw made ahead
TEST_F(VariantSwitchGpu, ANormalMapAddedKeepsTheMeshDrawn){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(1, "");
    quads[0]->setTexture("picking/tiles.png");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    const uint64_t before = meshOf(0).submeshes[0].shaderProperties;
    quads[0]->setNormalTexture("picking/tiles.png");
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled);
    EXPECT_NE(meshOf(0).submeshes[0].shaderProperties, before) << "the normal map is a variant of its own";
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_EQ(run.backstopDraws, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// a base colour texture on a mesh that had none: its variant reads the UVs (a vertex input the
// loaded one has not), so its pipelines are made by the reload and its warm draw cannot be made
// ahead (prewarmWith: another layout). The colour pass's first draw is the one backstop draw
TEST_F(VariantSwitchGpu, ATextureThatAddsUvsUsesTheBackstopOnce){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(1, "");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    const uint64_t before = meshOf(0).submeshes[0].shaderProperties;
    quads[0]->setTexture("picking/tiles.png");
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled);
    EXPECT_NE(meshOf(0).submeshes[0].shaderProperties, before) << "the textured variant reads the UVs";
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_EQ(run.backstopDraws, 1u) << "the colour pass's first draw on the new layout";
    EXPECT_NO_ENGINE_ERRORS();
}

// an image that does not exist: its failed load binds the fallback, nothing waits past it, and the
// mesh draws in every frame
TEST_F(VariantSwitchGpu, AMissingTextureNeverHoldsTheMesh){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(1, "");
    quads[0]->setTexture("picking/tiles.png");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    LogCapture missing;
    quads[0]->setNormalTexture("variant_switch/missing.png");
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled) << "the mesh waited past the failed load";
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_LT(run.frames, 120) << "nothing waits past the load's failure";
    EXPECT_GE(missing.count(D_LOG_ERROR, "missing.png"), 1u) << "the load failed (and said so)";
}

// a first appearance keeps S32 R4: a mesh never drawn waits for its warm draw
TEST_F(VariantSwitchGpu, AFirstAppearanceWaitsForItsWarmDraw){
    JASPER_REQUIRE_GPU();
    setWarmDrawsHeld(true);
    addQuads(1, "variant_switch/probe");
    const uint32_t backstopBefore = getWarmBackstopDrawCount();
    // never released: loaded, then waiting for its warm draws (a pending warm draw is not loaded
    // for isAllLoaded, R9)
    // (GpuEnvironment::runFrames waits for the creation to be idle, which a held warm draw is not)
    MeshComponent& loading = meshOf(0);
    for (int frame = 0; frame < 3000 && !(loading.loaded && SystemRender::getGpuCreationStats().pendingWarmDraws > 0); frame++)
        GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(loading.loaded && SystemRender::getGpuCreationStats().pendingWarmDraws > 0) << "loaded, its warm draws asked for";
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(covered(readAsyncCreateTarget()), 0u) << "drawn before its warm draw";
    heldFrame();
    heldFrame();
    EXPECT_GT(covered(readAsyncCreateTarget()), 0u) << "drawn once its warm draw is done";
    EXPECT_EQ(getWarmBackstopDrawCount(), backstopBefore);
    EXPECT_NO_ENGINE_ERRORS();
}

// without held warm draws (no warm draw on llvmpipe), with a slow creation: the switch of the
// reported case leaves no frame empty either
TEST_F(VariantSwitchGpu, ShadowsOffWithASlowCreationLeavesNoFrameEmpty){
    JASPER_REQUIRE_GPU();
    addQuads(1, "variant_switch/probe");
    const size_t quadPixels = loadAndMeasure();
    ASSERT_GT(quadPixels, 0u);
    restartCreation("deferred");
    sun.setShadows(false);
    // Keep drawing the previous variant until an ordinary frame can publish the new one.
    for (int frame = 0; frame < 3; frame++){
        drawBeforePublication();
        EXPECT_GE(covered(readAsyncCreateTarget()), quadPixels / 2) << "frame " << frame;
    }
    const VariantSwitchRun run = runSwitch(quadPixels);
    ASSERT_TRUE(run.settled);
    EXPECT_EQ(run.emptyFrames, 0) << "of " << run.frames << " frames, some drew no quad";
    EXPECT_NO_ENGINE_ERRORS();
}
#endif

#if defined(SOKOL_GLCORE) || defined(SOKOL_GLES3)
// The compiled-shader cache on GL (spec S32 deviation 10): a program compiled from source is saved as
// the driver's binary, and the next setup of the creation (a relaunch) loads it instead of compiling,
// drawing the same image; off, every mode takes the path it took before the cache (no
// glGetProgramBinary, no file); a binary the driver refuses is compiled again and replaced; a clear
// asked while writes are queued leaves nothing behind. Mesa offers program binaries only with its
// own shader cache on (the tests keep it on).
namespace {
    // the files of a directory (0 when it does not exist)
    size_t asyncCacheFiles(const std::string& directory){
        std::error_code error;
        size_t count = 0;
        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
            count++;
        return count;
    }
}

TEST_F(AsyncCreateGpu, ACachedProgramIsLoadedOnTheNextSetup){
    JASPER_REQUIRE_GPU();
    scene.setLitQuality(LitQuality::STANDARD);
    for (const char* mode : {"deferred", "parallel"}){
        SCOPED_TRACE(mode);
        restartWithCache(mode, true);
        const ShaderCacheInfo first = SokolAsyncCreate::getCacheInfo();
        ASSERT_TRUE(first.enabled) << "off: " << first.reason;
        SokolAsyncCreate::clearCache();
        SokolAsyncCreate::waitCacheIdle();
        // the cube's programs made by an earlier test go, so this run compiles them
        GpuEnvironment::drawFrames(2);
        ShaderPool::clearUnused();
        const GpuCreationStats before = SystemRender::getGpuCreationStats();
        {
            Primitive cube(&scene);
            Light sun(&scene);
            asyncCreateLitCube(cube, sun);
            ASSERT_TRUE(render());
        }
        SokolAsyncCreate::waitCacheIdle();
        const GpuCreationStats compiled = SystemRender::getGpuCreationStats();
        EXPECT_GT(compiled.cacheMisses, before.cacheMisses) << "compiled from source with the cache on";
        EXPECT_EQ(compiled.cachedShaders, before.cachedShaders);
        const size_t entries = SokolAsyncCreate::getCacheInfo().entries;
        EXPECT_GT(entries, 0u) << "their binaries were saved";
        EXPECT_EQ(asyncCacheFiles(first.path), entries);

        // a relaunch: the setup scans the directory, the same programs come from it
        GpuEnvironment::drawFrames(2);
        ShaderPool::clearUnused();
        restartWithCache(mode, true);
        EXPECT_EQ(SokolAsyncCreate::getCacheInfo().entries, entries) << "the scan finds what the last run wrote";
        {
            Primitive cube(&scene);
            Light sun(&scene);
            asyncCreateLitCube(cube, sun);
            ASSERT_TRUE(render());
            EXPECT_GOLDEN("render_lit_cube");
        }
        const GpuCreationStats loaded = SystemRender::getGpuCreationStats();
        EXPECT_GT(loaded.cachedShaders, 0u) << "loaded from the cache";
        EXPECT_EQ(loaded.cacheMisses, 0u) << "nothing compiled again";
        EXPECT_EQ(loaded.cacheRejected, 0u);
        // Lua reads the same count
        lua_State* L = LuaBinding::getLuaState();
        ASSERT_NE(L, nullptr);
        ASSERT_EQ(luaL_loadstring(L, "return ShaderPool.getCachedShaderCount()"), LUA_OK);
        ASSERT_EQ(lua_pcall(L, 0, 1, 0), LUA_OK);
        EXPECT_EQ((uint64_t)lua_tointeger(L, -1), loaded.cachedShaders);
        lua_pop(L, 1);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, TheCacheOffTakesTodaysPath){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_cache_off.frag", data, error)) << error;
    restartWithCache("deferred", true);
    const std::string directory = SokolAsyncCreate::getCacheInfo().path;
    ASSERT_FALSE(directory.empty()) << SokolAsyncCreate::getCacheInfo().reason;
    SokolAsyncCreate::clearCache();
    SokolAsyncCreate::waitCacheIdle();
    for (const char* mode : {"deferred", "parallel", "sync"}){
        SCOPED_TRACE(mode);
        restartWithCache(mode, false);
        const ShaderCacheInfo info = SokolAsyncCreate::getCacheInfo();
        EXPECT_FALSE(info.enabled);
        EXPECT_EQ(info.reason, "Cache Compiled Shaders is off");
        const uint64_t gets = sgj_gl_binary_get_count();
        ShaderRender shader;
        ASSERT_TRUE(shader.createShader(data) || std::string(mode) == "sync");
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        SokolAsyncCreate::waitCacheIdle();
        EXPECT_TRUE(shader.isCreated());
        EXPECT_EQ(sgj_gl_binary_get_count(), gets) << "no glGetProgramBinary with the cache off";
        EXPECT_EQ(asyncCacheFiles(directory), 0u) << "no file with the cache off";
        const GpuCreationStats stats = SystemRender::getGpuCreationStats();
        EXPECT_EQ(stats.cachedShaders + stats.cacheMisses + stats.cacheRejected, 0u);
        shader.destroyShader();
    }
    // the GPU quirk turns it off the same way
    GpuQuirks::install(GpuQuirks::resolve(GpuQuirks::runningDevice(), GpuQuirks::builtInRules(), {{GpuQuirk::GlNoProgramBinary, true}}));
    restartWithCache("deferred", true);
    EXPECT_EQ(SokolAsyncCreate::getCacheInfo().reason, "GPU quirk gl_no_program_binary");
    GpuQuirks::install(GpuQuirks::resolve(GpuQuirks::runningDevice(), GpuQuirks::builtInRules(), GpuQuirks::environmentOverrides()));
    setCompiledShaderCache(true);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, ARefusedBinaryIsCompiledAgain){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_cache_refused.frag", data, error)) << error;
    restartWithCache("deferred", true);
    const std::string directory = SokolAsyncCreate::getCacheInfo().path;
    ASSERT_FALSE(directory.empty()) << SokolAsyncCreate::getCacheInfo().reason;
    SokolAsyncCreate::clearCache();
    SokolAsyncCreate::waitCacheIdle();
    {
        ShaderRender shader;
        ASSERT_TRUE(shader.createShader(data));
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        shader.destroyShader();
    }
    SokolAsyncCreate::waitCacheIdle();
    ASSERT_EQ(asyncCacheFiles(directory), 1u);
    // the entry stays intact for the cache (its checksum matches) but holds bytes no driver takes
    std::filesystem::path file;
    for (const auto& entry : std::filesystem::directory_iterator(directory))
        file = entry.path();
    std::string bytes;
    {
        std::ifstream in(file, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    constexpr size_t headerSize = 48;
    ASSERT_GT(bytes.size(), headerSize);
    for (size_t i = headerSize; i < bytes.size(); i++)
        bytes[i] = (char)(0xA5 ^ (char)i);
    const uint64_t checksum = ShaderBinaryCache::hash64(std::string_view(bytes.data() + headerSize, bytes.size() - headerSize));
    std::memcpy(&bytes[40], &checksum, sizeof(checksum));
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)bytes.size());
    }

    restartWithCache("deferred", true);
    LogCapture log;
    ShaderRender shader;
    ASSERT_TRUE(shader.createShader(data));
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    SokolAsyncCreate::waitCacheIdle();
    EXPECT_TRUE(shader.isCreated()) << "compiled from source instead";
    const GpuCreationStats stats = SystemRender::getGpuCreationStats();
    EXPECT_EQ(stats.cacheRejected, 1u);
    EXPECT_EQ(stats.cachedShaders, 0u);
    EXPECT_EQ(log.count(D_LOG_WARN, "refused a cached program"), 1u);
    EXPECT_EQ(asyncCacheFiles(directory), 1u) << "replaced by the program compiled now";
    shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}

// The numbers of the compiled-shader cache, opt-in: PROGRAMS distinct programs (one fragment source
// salted per program) created in `deferred` mode, one update a frame; the seconds until all exist and
// the longest update (the render thread's creation work of a frame, the misses' glGetProgramBinary
// included). Run it twice in a row (a cold launch, then a warm one) with JASPER_SHADER_CACHE_BENCH_CLEAR=1
// on the first; with JASPERENGINE_GPU_QUIRKS=gl_no_program_binary:on for the cache off; a fresh
// MESA_SHADER_CACHE_DIR per launch keeps Mesa's own cache out of the second launch
TEST_F(AsyncCreateGpu, DISABLED_BenchTheCompiledShaderCache){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_cache_bench.frag", data, error)) << error;
    const char* countText = ::testing::internal::posix::GetEnv("JASPER_SHADER_CACHE_BENCH_PROGRAMS");
    const size_t programs = countText ? (size_t)std::max(1, std::atoi(countText)) : 300;
    restartCreation("deferred");
    SokolAsyncCreate::waitCacheIdle();
    if (::testing::internal::posix::GetEnv("JASPER_SHADER_CACHE_BENCH_CLEAR")){
        SokolAsyncCreate::clearCache();
        restartCreation("deferred");
        SokolAsyncCreate::waitCacheIdle();
    }
    std::vector<ShaderData> variants(programs, data);
    for (size_t i = 0; i < programs; i++){
        for (ShaderStage& stage : variants[i].stages){
            if (stage.type == ShaderStageType::FRAGMENT)
                stage.source += "\n// bench program " + std::to_string(i) + "\n";
        }
    }
    std::vector<ShaderRender> shaders(programs);
    const auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < programs; i++){
        ASSERT_TRUE(shaders[i].createShader(variants[i]));
    }
    double longestUpdateMs = 0.0;
    int frames = 0;
    while (!SystemRender::isGpuCreationIdle() && frames < 100000){
        const auto updateStart = std::chrono::steady_clock::now();
        SystemRender::updateGpuCreation();
        longestUpdateMs = std::max(longestUpdateMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - updateStart).count());
        frames++;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    SokolAsyncCreate::waitCacheIdle();
    const GpuCreationStats stats = SystemRender::getGpuCreationStats();
    const ShaderCacheInfo cache = SokolAsyncCreate::getCacheInfo();
    std::printf("[bench] compiled-shader cache %s: %zu programs in %.3f s over %d frames, longest update %.2f ms; "
                "%llu from the cache, %llu compiled, %llu refused; %zu entries, %llu bytes\n",
                cache.enabled ? "on" : ("off (" + cache.reason + ")").c_str(), programs, seconds, frames, longestUpdateMs,
                (unsigned long long)stats.cachedShaders, (unsigned long long)stats.cacheMisses, (unsigned long long)stats.cacheRejected,
                cache.entries, (unsigned long long)cache.bytes);
    for (ShaderRender& shader : shaders)
        shader.destroyShader();
}

// A cached program's read runs on the cache's own thread: with every Background job slot taken (a
// scene's texture decodes, a cook), it is still read and the program published while they hold the
// lane. The whole core binary on a build machine hung on that: a scene waited for a read queued
// behind the lane's jobs. The time is printed, and a budget only under perfSlack()
TEST_F(AsyncCreateGpu, ACachedProgramIsReadWhileTheBackgroundLaneIsFull){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_cache_lane.frag", data, error)) << error;
    restartWithCache("deferred", true);
    ASSERT_TRUE(SokolAsyncCreate::getCacheInfo().enabled) << SokolAsyncCreate::getCacheInfo().reason;
    {
        ShaderRender shader;
        ASSERT_TRUE(shader.createShader(data));
        ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
        shader.destroyShader();
    }
    restartWithCache("deferred", true);
    // more blocked Background jobs than the lane has slots: whatever queues on it waits
    std::atomic<bool> release{false};
    std::vector<jobs::Task<void>> blockers;
    for (int i = 0; i < 64; i++){
        blockers.push_back(jobs::submit([&release](){
            while (!release.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }, jobs::SubmitOptions{jobs::Lane::Background, jobs::GateClass::Default, "test-blocker"}));
    }
    ShaderRender shader;
    // Release every blocker even if creation fails. They borrow release from this frame.
    const bool submitted = shader.createShader(data);
    // published while the lane is still held (the 60 s only ends a red run that would wait forever)
    const auto start = std::chrono::steady_clock::now();
    const bool published = submitted && SystemRender::waitGpuCreationIdle(60000) && shader.isCreated();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const bool laneStillHeld = !release.load();
    release.store(true);
    for (jobs::Task<void>& blocker : blockers)
        blocker.wait();
    ASSERT_TRUE(submitted);
    EXPECT_TRUE(published && laneStillHeld) << "the cached program's read waited for the Background lane";
    std::printf("[bench] a cached program with the Background lane full: published in %.1f ms\n", ms);
    // the time is a wall-clock budget: enforced only where perfSlack() asks (the benchmark run)
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LT(ms, 10000.0 * testsupport::perfSlack());
    }
    EXPECT_EQ(SystemRender::getGpuCreationStats().cachedShaders, 1u);
    shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, AClearAskedWhileWritesAreQueuedLeavesNothing){
    JASPER_REQUIRE_GPU();
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable());
    ShaderData data;
    std::string error;
    ASSERT_TRUE(compileFlat("tests/async_cache_clear.frag", data, error)) << error;
    restartWithCache("deferred", true);
    const std::string directory = SokolAsyncCreate::getCacheInfo().path;
    ASSERT_FALSE(directory.empty()) << SokolAsyncCreate::getCacheInfo().reason;
    // distinct programs (the same source would be one entry): each its own custom shader
    std::vector<ShaderData> variants(6);
    for (size_t i = 0; i < variants.size(); i++){
        ASSERT_TRUE(compileFlat("tests/async_cache_clear_" + std::to_string(i) + ".frag", variants[i], error)) << error;
    }
    std::vector<ShaderRender> shaders(variants.size());
    for (size_t i = 0; i < shaders.size(); i++){
        ASSERT_TRUE(shaders[i].createShader(variants[i]));
    }
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    // the writes are queued, maybe not done: the clear goes after them on the same queue
    SokolAsyncCreate::clearCache();
    SokolAsyncCreate::waitCacheIdle();
    EXPECT_EQ(asyncCacheFiles(directory), 0u);
    EXPECT_EQ(SokolAsyncCreate::getCacheInfo().entries, 0u);
    for (ShaderRender& shader : shaders)
        shader.destroyShader();
    EXPECT_NO_ENGINE_ERRORS();
}
#endif

#if defined(SOKOL_VULKAN)
// the device's pipeline cache is saved, read back when intact, and ignored (then replaced) when it
// is damaged, another device's or cut short (R13, AC11)
// the pipeline cache follows Cache Compiled Shaders (spec S32 deviation 10): off, none is made and
// nothing is saved; on, get_render_stats' cache names its file
TEST_F(AsyncCreateGpu, ThePipelineCacheFollowsTheSetting){
    JASPER_REQUIRE_GPU();
    setCompiledShaderCache(true);
    restartCreation("thread");
    const std::string path = SokolAsyncCreate::getPipelineCachePath();
    ASSERT_FALSE(path.empty());
    const ShaderCacheInfo on = SokolAsyncCreate::getCacheInfo();
    EXPECT_TRUE(on.enabled);
    EXPECT_EQ(on.path, path);
    std::error_code error;
    std::filesystem::remove(path, error);
    setCompiledShaderCache(false);
    EXPECT_TRUE(SokolAsyncCreate::getPipelineCachePath().empty()) << "no pipeline cache with the setting off";
    const ShaderCacheInfo off = SokolAsyncCreate::getCacheInfo();
    EXPECT_FALSE(off.enabled);
    EXPECT_EQ(off.reason, "Cache Compiled Shaders is off");
    {
        Primitive cube(&scene);
        Light sun(&scene);
        asyncCreateLitCube(cube, sun);
        ASSERT_TRUE(render());
    }
    SokolAsyncCreate::savePipelineCache();
    restartCreation("thread");
    EXPECT_FALSE(std::filesystem::exists(path)) << "nothing saved with the setting off";
    setCompiledShaderCache(true);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(AsyncCreateGpu, ThePipelineCacheIsSavedAndValidated){
    JASPER_REQUIRE_GPU();
    {
        Primitive cube(&scene);
        Light sun(&scene);
        asyncCreateLitCube(cube, sun);
        ASSERT_TRUE(render());
    }
    SokolAsyncCreate::savePipelineCache();
    const std::string path = SokolAsyncCreate::getPipelineCachePath();
    ASSERT_FALSE(path.empty());
    ASSERT_TRUE(std::filesystem::exists(path));
    const auto readAll = [&path](){
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    const auto writeAll = [&path](const std::string& bytes){
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), (std::streamsize)bytes.size());
    };
    const std::string saved = readAll();
    ASSERT_GT(saved.size(), 64u);
    const auto warningsAbout = [](const char* text){
        return LogCapture::sinceTestStart().count(D_LOG_WARN, text);
    };

    restartCreation("thread");
    EXPECT_EQ(warningsAbout("pipeline cache"), 0u) << "an intact cache is read without a warning";

    std::string damaged = saved;
    damaged[damaged.size() - 1] = (char)(damaged[damaged.size() - 1] ^ 0x5A);
    writeAll(damaged);
    restartCreation("thread");
    EXPECT_EQ(warningsAbout("is damaged"), 1u);
    SokolAsyncCreate::savePipelineCache();
    EXPECT_EQ(readAll().size() >= 64u, true) << "a damaged cache is replaced";

    // another device (its pipelineCacheUUID, the header's bytes 20..35): ignored quietly
    std::string other = readAll();
    other[20] = (char)(other[20] ^ 0x01);
    writeAll(other);
    restartCreation("thread");
    EXPECT_EQ(warningsAbout("is damaged"), 1u);

    writeAll(saved.substr(0, 10));
    restartCreation("thread");
    SokolAsyncCreate::savePipelineCache();
    EXPECT_GT(readAll().size(), 64u) << "a cut-short file is replaced by the next save";
}
#endif

// A variant compiling at runtime is being made too: a screenshot waits for it as it waits for the
// GPU creation (spec S32, S30's --screenshot), or the captured frame has a stand-in where the
// variant goes. Before ShaderPool::isCreationIdle the player's wait read only the GPU creation,
// which is idle while the compile runs, and captured at once.
TEST_F(AsyncCreateGpu, AScreenshotWaitsForAVariantCompilingAtRuntime){
    JASPER_REQUIRE_GPU();
    if (!ShaderVariantCompiler::isAvailable() || !ShaderPool::isRuntimeCompilationEnabled())
        GTEST_SKIP() << "this build compiles no shader at runtime";
    // what the test changes is put back however it ends
    struct Restore {
        bool async = ShaderPool::isAsyncCompilation();
        ~Restore(){
            player::RunControl::reset();
            ShaderPool::setAsyncCompilation(async);
        }
    } restore;
    // on the main thread, one compile a frame: of two variants asked for in one frame, the second
    // compiles at the next frame start (RuntimeShaderCompiler::beginFrame), not before
    ShaderPool::setAsyncCompilation(false);
    // GL publishes by frame here, independent of how fast the driver compiles.
    restartCreation("deferred");
    // their filter form (Flt): pixelate has no other
    const uint64_t filter = 1;
    const uint16_t first = ShaderPool::registerCustomShader("@effects/pixelate");
    const uint16_t second = ShaderPool::registerCustomShader("@effects/cursor-trail");
    ShaderPool::remove(ShaderType::UI_EFFECT, filter, first);
    ShaderPool::remove(ShaderType::UI_EFFECT, filter, second);
    RuntimeShaderCompiler::shutdown();
    // not from an earlier run's cache either
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(RuntimeShaderCompiler::getCacheDirectory(), ec)){
        const std::string name = entry.path().filename().string();
        if (name.rfind("uieffect_fx_pixelate_", 0) == 0 || name.rfind("uieffect_fx_cursor_trail_", 0) == 0)
            std::filesystem::remove(entry.path(), ec);
    }
    std::shared_ptr<ShaderRender> compiled = ShaderPool::get(ShaderType::UI_EFFECT, filter, first);
    std::shared_ptr<ShaderRender> waiting = ShaderPool::get(ShaderType::UI_EFFECT, filter, second);
    if (waiting->isCreated())
        GTEST_SKIP() << "this build ships the effect precompiled";
    ASSERT_GT(RuntimeShaderCompiler::getPendingCount(), 0u);
    ASSERT_TRUE(SystemRender::waitGpuCreationIdle(30000));
    EXPECT_TRUE(SystemRender::isGpuCreationIdle()) << "nothing is being created on the GPU meanwhile";
    EXPECT_FALSE(ShaderPool::isCreationIdle()) << "the compile is counted";

    jasperengine::test::TempDir dir;
    player::LaunchOptions options;
    options.screenshotFrame = 1;
    options.screenshot = dir.path() / "compiled.png";
    // the player's own check (no probe): ShaderPool::isCreationIdle
    player::RunControl::configure(options);
    int reads = 0;
    const player::FrameReader reader = [&reads](std::vector<uint8_t>& rgba, int& width, int& height, std::string&){
        reads++;
        width = 1;
        height = 1;
        rgba = {0, 0, 0, 255};
        return true;
    };
    player::RunControl::frameDrawn(true, reader);
    EXPECT_EQ(reads, 0) << "the frame without the variant is not captured";

    // Update publishes earlier GPU work and runs the next compile. Supply the draw's
    // shader request and reader here so every frame goes through the player's wait.
    for (int frame = 0; frame < 600 && reads == 0; frame++){
        Engine::systemUpdate();
        waiting = ShaderPool::get(ShaderType::UI_EFFECT, filter, second);
        const bool created = waiting->isCreated();
        if (!created){
            EXPECT_FALSE(ShaderPool::isCreationIdle()) << "frame " << frame;
        }
        player::RunControl::frameDrawn(false, reader);
        if (!created){
            EXPECT_EQ(reads, 0) << "captured before the variant was ready on frame " << frame;
        }
    }
    EXPECT_EQ(reads, 1);
    EXPECT_TRUE(waiting->isCreated()) << "captured once the variant is made";
    EXPECT_TRUE(compiled->isCreated());
    EXPECT_EQ(player::RunControl::finish(), player::EXIT_OK);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace AsyncCreateTest_cpp
