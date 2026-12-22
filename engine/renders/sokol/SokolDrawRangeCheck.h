// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SokolDrawRangeCheck_h
#define SokolDrawRangeCheck_h

// A diagnostic, compiled only with the CMake option JASPERENGINE_DRAW_RANGE_CHECK (issue #347: a
// draw on GLES that reads past a buffer): sokol's trace hooks (SokolTraceHub) record each buffer's
// size (and an index buffer's bytes), each pipeline's vertex layout and index type and each image's
// size; every draw is checked against the buffers bound to it (the instances of each per-instance
// buffer, the index range in the index buffer, the largest vertex those indices or the vertex range
// reach in each per-vertex buffer), every buffer update and append against the buffer's size and
// every image update against the image's. A draw that would read past is counted
// (SystemRender::getDrawRangeViolations) and the first ones are logged as errors with the buffer and
// pipeline labels, the pass and the last entity RenderSystem drew. A violation is written at once
// (Android's log, stderr elsewhere), not through the logger's queue: the line must leave a process
// that dies on that draw. Also checked: each image's data at creation (compressed, cube, array and
// 3D formats too), and every skinned draw's joint indices against the rows of the palette bound to
// it (RenderSystem reports each mesh's). A heartbeat line a second says how far the frames got.
// With the environment variable JASPERENGINE_DRAW_RANGE_SKIP=1 at run time a violating draw is not
// made (does the crash go with that draw?). Without the option this header declares nothing.

#if JASPERENGINE_DRAW_RANGE_CHECK

#include <cstdint>
#include <string>

struct sg_buffer_desc;
struct sg_image_desc;
struct sg_pipeline_desc;
struct sg_shader_desc;
struct sg_bindings;
struct sg_range;
struct sg_image_data;
struct sg_pass;

namespace jasperengine{

    class SokolDrawRangeCheck{
    public:
        // the trace hooks' events (SokolTraceHub; tests call them directly)
        static void onMakeBuffer(uint32_t buffer, const sg_buffer_desc* desc);
        static void onDestroyBuffer(uint32_t buffer);
        static void onUpdateBuffer(uint32_t buffer, const sg_range* data);
        static void onAppendBuffer(uint32_t buffer, const sg_range* data, int offset);
        static void onMakeImage(uint32_t image, const sg_image_desc* desc);
        static void onDestroyImage(uint32_t image);
        static void onUpdateImage(uint32_t image, const sg_image_data* data);
        static void onMakeShader(uint32_t shader, const sg_shader_desc* desc);
        static void onDestroyShader(uint32_t shader);
        static void onMakePipeline(uint32_t pipeline, const sg_pipeline_desc* desc);
        static void onDestroyPipeline(uint32_t pipeline);
        static void onBeginPass(const sg_pass* pass);
        static void onApplyPipeline(uint32_t pipeline);
        static void onApplyBindings(const sg_bindings* bindings);
        // a uniform block applied: shorter than the shader declares it is a violation (sokol's GL
        // backend reads the declared size from the pointer); a draw is one too when a block its
        // shader declares was not applied since the pipeline was (the program keeps another
        // draw's values, or zeros)
        static void onApplyUniforms(int slot, const sg_range* data);
        // false: the draw reads past (counted, the first ones logged); the caller skips it when
        // skipsViolatingDraws() (SokolSystem::draw, the only sg_draw)
        static bool onDraw(int baseElement, int numElements, int numInstances);
        // onDraw, and false when that draw is to be skipped (counted)
        static bool allowDraw(int baseElement, int numElements, int numInstances);
        // the end of a frame: a heartbeat line a second
        static void onCommit();

        // a skinned mesh's palette as a load bound it (RenderSystem): the largest joint index its
        // vertices name (UNKNOWN_JOINT: its bytes were not on the CPU) and the palette's rows; its
        // draws with a skinned pipeline are checked against it
        static constexpr uint32_t UNKNOWN_JOINT = 0xFFFFFFFFu;
        static void onSkinPalette(uint32_t entity, const std::string& name, uint32_t maxJoint, uint32_t rows);

        static bool skipsViolatingDraws();
        static void setSkipViolatingDraws(bool skip);

        // a readback that would write more than its destination holds (FrameReadback, GL core's
        // glGetTexImage writes the whole level whatever size the caller asked for)
        static void onReadback(uint32_t glTexture, int width, int height, int textureWidth, int textureHeight);

        // what drew last (RenderSystem, before a mesh's draws): named in a violation's log
        static void setOwner(uint32_t entity, const std::string& name);

        // the violations since start (or reset), and how many are logged in full
        static uint64_t getViolations();
        // every draw checked, the ones not made (skipping), the skinned draws of a one-row palette
        static uint64_t getDraws();
        static uint64_t getSkippedDraws();
        static uint64_t getOneRowPaletteDraws();
        // short uniform applies, and draws with a declared block not applied since their pipeline
        static uint64_t getShortUniforms();
        static uint64_t getUnappliedUniformDraws();
        static constexpr uint64_t LOGGED_VIOLATIONS = 8;
        // forgets every record and the count (sokol set up again, tests)
        static void reset();
    };

}

#endif // JASPERENGINE_DRAW_RANGE_CHECK

#endif //SokolDrawRangeCheck_h
