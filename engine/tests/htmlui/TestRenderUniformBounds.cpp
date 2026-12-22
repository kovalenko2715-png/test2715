// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The HTML UI fragment shaders' dynamic indices into their uniform arrays stay inside the arrays
// whatever the blocks hold: an index past a uniform array is undefined on GLES3 (a driver may read
// any memory there). The renderer never writes such a count (it caps gradient stops and polygon
// points at 16 and the texture slots at 4), so these tests forge the blocks through raw sokol
// passes: a repeating gradient whose stop count is past the 16 stops, and a convex clip polygon
// whose point count is past the 16 points, each draw the pixels of the same block with the count
// 16. The quad's text slot (from its instance stream) is checked in the GLES3 source instead
// (HtmlUIShaderTest.PrimTextSlotIsBoundedOnGles).

#include "harness/GpuEnvironment.h"
#include "harness/Readback.h"

#include "pool/ShaderPool.h"
#include "render/FramebufferRender.h"
#include "render/PipelineState.h"
#include "render/SystemRender.h"
#include "render/TextureRender.h"
#include "sokol/SokolPipelineCache.h"
#include "sokol_gfx.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const int side = 64;

    // Rml::Vertex: position (2 floats), colour (4 bytes), tex_coord (2 floats)
    struct Vertex {
        float x, y;
        uint8_t rgba[4];
        float u, v;
    };
    static_assert(sizeof(Vertex) == 20, "Rml::Vertex is 20 bytes");

    // u_vs_htmluiParams: document px (0..side) to clip space, column-major
    struct VsParams {
        float transform[16];
        float translation[4];
    };

    VsParams documentToClip(){
        VsParams params = {};
        params.transform[0] = 2.0f / side;
        params.transform[5] = -2.0f / side;
        params.transform[10] = 1.0f;
        params.transform[12] = -1.0f;
        params.transform[13] = 1.0f;
        params.transform[15] = 1.0f;
        return params;
    }

    // u_fs_htmluiGradient (htmlui_gradient.frag)
    struct GradientBlock {
        float funcAndCount[4];
        float pv[4];
        float stopColors[16][4];
        float stopPositions[4][4];
    };
    static_assert(sizeof(GradientBlock) == 352, "u_fs_htmluiGradient is 352 bytes");

    // u_fs_htmluiClip (includes/htmlui_sdf.glsl)
    struct ClipBlock {
        float rect[2][4];
        float radiiX[2][4];
        float radiiY[2][4];
        float params[4];
        float text[4];
        float polygon[8][4];
        float map[2][4];
        float scale[4];
    };
    static_assert(sizeof(ClipBlock) == 304, "u_fs_htmluiClip is 304 bytes");

    struct Drawn {
        bool ok = false;
        std::string error;
        std::vector<uint8_t> rgba;
    };

    // one quad over the whole side x side target, drawn with the program and the fragment block
    Drawn drawQuad(ShaderRender& shader, const char* fsBlockName, const void* fsBlock, size_t fsSize){
        Drawn drawn;
        ShaderData& data = shader.shaderData;
        const int vsSlot = data.getUniformBlockIndexByName("u_vs_htmluiParams");
        const int fsSlot = data.getUniformBlockIndexByName(fsBlockName);
        const int position = data.getAttrIndex(AttributeType::POSITION);
        const int color = data.getAttrIndex(AttributeType::COLOR);
        const int texcoord = data.getAttrIndex(AttributeType::TEXCOORD1);
        if (vsSlot < 0 || fsSlot < 0 || position < 0 || color < 0 || texcoord < 0){
            drawn.error = "the program lacks a block or an attribute the test feeds";
            return drawn;
        }

        FramebufferDesc desc;
        desc.width = desc.height = side;
        desc.depth = DepthStencilFormat::NONE;
        desc.minFilter = desc.magFilter = TextureFilter::NEAREST;
        desc.label = "uniform-bounds-target";
        FramebufferRender target;
        TextureRender white;
        const uint8_t whiteTexel[4] = {255, 255, 255, 255};
        void* whiteData[1] = {const_cast<uint8_t*>(whiteTexel)};
        size_t whiteSize[1] = {sizeof(whiteTexel)};
        if (!target.createFramebuffer(desc) ||
            !white.createTexture("uniform-bounds-white", 1, 1, ColorFormat::RGBA, TextureType::TEXTURE_2D, 1, whiteData, whiteSize,
                                 TextureFilter::NEAREST, TextureFilter::NEAREST, TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE)){
            drawn.error = "the target or the white texture was not created";
            return drawn;
        }
        SystemRender::commit();

        const float s = (float)side;
        const Vertex corners[6] = {
            {0.0f, 0.0f, {255, 255, 255, 255}, 0.0f, 0.0f}, {s, 0.0f, {255, 255, 255, 255}, s, 0.0f}, {s, s, {255, 255, 255, 255}, s, s},
            {0.0f, 0.0f, {255, 255, 255, 255}, 0.0f, 0.0f}, {s, s, {255, 255, 255, 255}, s, s}, {0.0f, s, {255, 255, 255, 255}, 0.0f, s},
        };
        sg_buffer_desc bufferDesc = {};
        bufferDesc.usage.vertex_buffer = true;
        bufferDesc.usage.immutable = true;
        bufferDesc.data = sg_range{corners, sizeof(corners)};
        bufferDesc.label = "uniform-bounds-quad";
        const sg_buffer vertices = sg_make_buffer(&bufferDesc);

        sg_pipeline_desc base = {};
        base.shader = shader.backend.get();
        base.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
        base.layout.buffers[0].stride = sizeof(Vertex);
        base.layout.attrs[position].format = SG_VERTEXFORMAT_FLOAT2;
        base.layout.attrs[position].offset = 0;
        base.layout.attrs[color].format = SG_VERTEXFORMAT_UBYTE4N;
        base.layout.attrs[color].offset = 8;
        base.layout.attrs[texcoord].format = SG_VERTEXFORMAT_FLOAT2;
        base.layout.attrs[texcoord].offset = 12;
        base.label = "uniform-bounds-pipeline";
        PipelineState state;
        state.target.color = ColorFormat::RGBA;
        state.target.depth = DepthStencilFormat::NONE;
        state.blend = BlendMode::NONE;
        const sg_pipeline_desc pipelineDesc = SokolPipelineCache::makeDesc(base, state);
        const sg_pipeline pipeline = sg_make_pipeline(&pipelineDesc);
        if (sg_query_buffer_state(vertices) != SG_RESOURCESTATE_VALID || sg_query_pipeline_state(pipeline) != SG_RESOURCESTATE_VALID){
            drawn.error = "the quad's buffer or pipeline is not valid";
        }else{
            sg_pass pass = {};
            pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
            pass.action.colors[0].store_action = SG_STOREACTION_STORE;
            pass.action.colors[0].clear_value = {0.0f, 0.0f, 0.0f, 0.0f};
            pass.attachments = target.backend.get(0);
            sg_begin_pass(&pass);
            sg_apply_pipeline(pipeline);
            sg_bindings bindings = {};
            bindings.vertex_buffers[0] = vertices;
            const std::pair<int, int> textureSlot = data.getTextureIndexByName("u_htmluiTexture");
            if (textureSlot.first >= 0){
                bindings.views[textureSlot.first] = white.backend.getView();
                bindings.samplers[textureSlot.second] = white.backend.getSampler();
            }
            sg_apply_bindings(&bindings);
            const VsParams vs = documentToClip();
            sg_apply_uniforms(vsSlot, sg_range{&vs, sizeof(vs)});
            sg_apply_uniforms(fsSlot, sg_range{fsBlock, fsSize});
            sg_draw(0, 6, 1);
            sg_end_pass();
            SystemRender::commit();
            drawn.ok = readTexture(target.getColorTexture(), side, side, drawn.rgba);
            if (!drawn.ok)
                drawn.error = "readback failed";
        }
        sg_destroy_pipeline(pipeline);
        sg_destroy_buffer(vertices);
        white.destroyTexture();
        target.destroyFramebuffer();
        return drawn;
    }

    std::shared_ptr<ShaderRender> loadShader(ShaderType type, uint64_t properties){
        std::shared_ptr<ShaderRender> shader;
        GpuEnvironment::runFrames([&](){
            shader = ShaderPool::get(type, properties);
            return shader && shader->isCreated();
        });
        return shader;
    }

    // how many pixels differ, and the first of them (what the shader read past the array drew)
    std::string describeDifference(const std::vector<uint8_t>& expected, const std::vector<uint8_t>& actual, size_t& differing){
        differing = 0;
        std::string first;
        for (size_t i = 0; i + 3 < expected.size() && i + 3 < actual.size(); i += 4){
            if (std::memcmp(&expected[i], &actual[i], 4) == 0)
                continue;
            if (differing == 0){
                char line[160];
                std::snprintf(line, sizeof(line), "first at (%d, %d): count 16 drew (%d %d %d %d), the forged count drew (%d %d %d %d)",
                              (int)((i / 4) % side), (int)((i / 4) / side), expected[i], expected[i + 1], expected[i + 2], expected[i + 3],
                              actual[i], actual[i + 1], actual[i + 2], actual[i + 3]);
                first = line;
            }
            differing++;
        }
        return first;
    }

    // more than one colour: the draw is not empty, so equal images mean something
    bool hasVariation(const std::vector<uint8_t>& rgba){
        for (size_t i = 4; i + 3 < rgba.size(); i += 4){
            if (std::memcmp(&rgba[0], &rgba[i], 4) != 0)
                return true;
        }
        return false;
    }

}

// a repeating linear gradient across the quad, 16 stops over the first half: with the count 16
// it repeats at stop 15's position; a count past the array (4097: its last stop read as stop 4096,
// the x of a vector 1024 past the stops; a driver clamping to the block's last vector would read
// stop 12) drew another period on GLES3 before the count was bounded
TEST(RenderUniformBoundsGpu, GradientStopCountPastTheStops){
    JASPER_REQUIRE_GPU();
    std::shared_ptr<ShaderRender> shader = loadShader(ShaderType::HTMLUI_GRADIENT, 0);
    ASSERT_TRUE(shader && shader->isCreated()) << "the gradient program did not compile";

    GradientBlock block = {};
    block.funcAndCount[0] = 3.0f;                  // REPEATING_LINEAR
    block.pv[2] = (float)side;                     // p (0, 0), v to the end point (side, 0)
    for (int i = 0; i < 16; i++){
        block.stopColors[i][0] = (float)(i % 4) / 3.0f;
        block.stopColors[i][1] = (float)(i / 4) / 3.0f;
        block.stopColors[i][2] = (i % 2 == 0) ? 1.0f : 0.0f;
        block.stopColors[i][3] = 1.0f;
        block.stopPositions[i / 4][i % 4] = 0.5f * (float)i / 15.0f;
    }

    block.funcAndCount[1] = 16.0f;
    const Drawn bounded = drawQuad(*shader, "u_fs_htmluiGradient", &block, sizeof(block));
    ASSERT_TRUE(bounded.ok) << bounded.error;
    ASSERT_TRUE(hasVariation(bounded.rgba)) << "the gradient drew one colour";

    block.funcAndCount[1] = 4097.0f;
    const Drawn forged = drawQuad(*shader, "u_fs_htmluiGradient", &block, sizeof(block));
    ASSERT_TRUE(forged.ok) << forged.error;
    size_t differing = 0;
    const std::string first = describeDifference(bounded.rgba, forged.rgba, differing);
    EXPECT_EQ(differing, 0u) << "a stop count past the 16 stops read past u_fs_htmluiGradient's array: " << first;
}

// a convex 16-gon clip-path polygon: with the count 16 the polygon; a count past the array (4097:
// its closing edge from point 4096, 2048 vectors past polygon[]; a driver clamping to the block's
// last vector would read the colour scale (1, 0)) cut the polygon with another edge before the
// count was bounded
TEST(RenderUniformBoundsGpu, ClipPolygonPointCountPastThePoints){
    JASPER_REQUIRE_GPU();
    std::shared_ptr<ShaderRender> shader = loadShader(ShaderType::HTMLUI, ShaderPool::getHtmlUIProperties(true));
    ASSERT_TRUE(shader && shader->isCreated()) << "the geometry program did not compile";

    ClipBlock block = {};
    block.params[0] = 1.0f;                        // one clip shape
    block.params[2] = 1.0f;                        // shape 0 is the polygon
    block.map[0][0] = 1.0f;                        // the identity map
    block.map[1][1] = 1.0f;
    block.scale[0] = 1.0f;
    const float pi = 3.14159265358979f;
    for (int i = 0; i < 16; i++){
        // counter-clockwise in the shader's sense (inside to the left of each edge)
        const float angle = 2.0f * pi * (float)i / 16.0f;
        block.polygon[i / 2][(i % 2) * 2 + 0] = 32.0f + 24.0f * std::cos(angle);
        block.polygon[i / 2][(i % 2) * 2 + 1] = 32.0f + 24.0f * std::sin(angle);
    }

    block.params[3] = 16.0f;
    const Drawn bounded = drawQuad(*shader, "u_fs_htmluiClip", &block, sizeof(block));
    ASSERT_TRUE(bounded.ok) << bounded.error;
    ASSERT_TRUE(hasVariation(bounded.rgba)) << "the clip polygon covered all or nothing";

    block.params[3] = 4097.0f;
    const Drawn forged = drawQuad(*shader, "u_fs_htmluiClip", &block, sizeof(block));
    ASSERT_TRUE(forged.ok) << forged.error;
    size_t differing = 0;
    const std::string first = describeDifference(bounded.rgba, forged.rgba, differing);
    EXPECT_EQ(differing, 0u) << "a point count past the 16 points read past u_fs_htmluiClip's array: " << first;
}
