// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SokolTraceHub.h"

#include "SokolPassRecorder.h"
#if JASPERENGINE_PROFILER
#include "SokolVramTracker.h"
#endif
#include "SokolDrawRangeCheck.h"
#include "sokol_gfx.h"
#if JASPERENGINE_DRAW_RANGE_CHECK
#include "Log.h"
#endif

using namespace jasperengine;

namespace {

    bool installed = false;
    sg_trace_hooks previous = {};

    // ---- the pass recorder

    void beginPass(const sg_pass* pass, void* userData){
        SokolPassRecorder::onBeginPass(pass);
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onBeginPass(pass);
#endif
        if (previous.begin_pass) previous.begin_pass(pass, previous.user_data);
    }

    void endPass(void* userData){
        SokolPassRecorder::onEndPass();
        if (previous.end_pass) previous.end_pass(previous.user_data);
    }

    void commit(void* userData){
        SokolPassRecorder::onCommit();
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onCommit();
#endif
        if (previous.commit) previous.commit(previous.user_data);
    }

#if JASPERENGINE_PROFILER || JASPERENGINE_DRAW_RANGE_CHECK
    // the rest of the pass recorder: counts, draws, pipeline and shader labels

    void applyPipeline(sg_pipeline pipeline, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onApplyPipeline(pipeline.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onApplyPipeline(pipeline.id);
#endif
        if (previous.apply_pipeline) previous.apply_pipeline(pipeline, previous.user_data);
    }

    void applyBindings(const sg_bindings* bindings, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onApplyBindings();
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onApplyBindings(bindings);
#endif
        if (previous.apply_bindings) previous.apply_bindings(bindings, previous.user_data);
    }

    void applyUniforms(int slot, const sg_range* data, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onApplyUniforms(data ? data->size : 0);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onApplyUniforms(slot, data);
#endif
        if (previous.apply_uniforms) previous.apply_uniforms(slot, data, previous.user_data);
    }

    void draw(int baseElement, int numElements, int numInstances, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDraw(baseElement, numElements, numInstances);
#endif
        if (previous.draw) previous.draw(baseElement, numElements, numInstances, previous.user_data);
    }

    void drawEx(int baseElement, int numElements, int numInstances, int baseVertex, int baseInstance, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDraw(baseElement, numElements, numInstances);
#endif
        if (previous.draw_ex) previous.draw_ex(baseElement, numElements, numInstances, baseVertex, baseInstance, previous.user_data);
    }

    void makePipeline(const sg_pipeline_desc* desc, sg_pipeline result, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onMakePipeline(result.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakePipeline(result.id, desc);
#endif
        if (previous.make_pipeline) previous.make_pipeline(desc, result, previous.user_data);
    }

    void initPipeline(sg_pipeline pipeline, const sg_pipeline_desc* desc, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onMakePipeline(pipeline.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakePipeline(pipeline.id, desc);
#endif
        if (previous.init_pipeline) previous.init_pipeline(pipeline, desc, previous.user_data);
    }

    void destroyPipeline(sg_pipeline pipeline, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDestroyPipeline(pipeline.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyPipeline(pipeline.id);
#endif
        if (previous.destroy_pipeline) previous.destroy_pipeline(pipeline, previous.user_data);
    }

    void uninitPipeline(sg_pipeline pipeline, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDestroyPipeline(pipeline.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyPipeline(pipeline.id);
#endif
        if (previous.uninit_pipeline) previous.uninit_pipeline(pipeline, previous.user_data);
    }

    void makeShader(const sg_shader_desc* desc, sg_shader result, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onMakeShader(result.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeShader(result.id, desc);
#endif
        if (previous.make_shader) previous.make_shader(desc, result, previous.user_data);
    }

    void initShader(sg_shader shader, const sg_shader_desc* desc, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onMakeShader(shader.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeShader(shader.id, desc);
#endif
        if (previous.init_shader) previous.init_shader(shader, desc, previous.user_data);
    }

    void destroyShader(sg_shader shader, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDestroyShader(shader.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyShader(shader.id);
#endif
        if (previous.destroy_shader) previous.destroy_shader(shader, previous.user_data);
    }

    void uninitShader(sg_shader shader, void* userData){
#if JASPERENGINE_PROFILER
        SokolPassRecorder::onDestroyShader(shader.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyShader(shader.id);
#endif
        if (previous.uninit_shader) previous.uninit_shader(shader, previous.user_data);
    }

    // ---- the VRAM tracker: make_* and init_* create (deduplicated by id), destroy_* and
    // uninit_* free

    void makeImage(const sg_image_desc* desc, sg_image result, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onImageCreated(result.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeImage(result.id, desc);
#endif
        if (previous.make_image) previous.make_image(desc, result, previous.user_data);
    }

    void initImage(sg_image image, const sg_image_desc* desc, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onImageCreated(image.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeImage(image.id, desc);
#endif
        if (previous.init_image) previous.init_image(image, desc, previous.user_data);
    }

    void destroyImage(sg_image image, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onImageDestroyed(image.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyImage(image.id);
#endif
        if (previous.destroy_image) previous.destroy_image(image, previous.user_data);
    }

    void uninitImage(sg_image image, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onImageDestroyed(image.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyImage(image.id);
#endif
        if (previous.uninit_image) previous.uninit_image(image, previous.user_data);
    }

    void makeBuffer(const sg_buffer_desc* desc, sg_buffer result, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onBufferCreated(result.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeBuffer(result.id, desc);
#endif
        if (previous.make_buffer) previous.make_buffer(desc, result, previous.user_data);
    }

    void initBuffer(sg_buffer buffer, const sg_buffer_desc* desc, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onBufferCreated(buffer.id, desc);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onMakeBuffer(buffer.id, desc);
#endif
        if (previous.init_buffer) previous.init_buffer(buffer, desc, previous.user_data);
    }

    void destroyBuffer(sg_buffer buffer, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onBufferDestroyed(buffer.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyBuffer(buffer.id);
#endif
        if (previous.destroy_buffer) previous.destroy_buffer(buffer, previous.user_data);
    }

#if JASPERENGINE_DRAW_RANGE_CHECK
    void updateBuffer(sg_buffer buffer, const sg_range* data, void* userData){
        SokolDrawRangeCheck::onUpdateBuffer(buffer.id, data);
        if (previous.update_buffer) previous.update_buffer(buffer, data, previous.user_data);
    }

    void appendBuffer(sg_buffer buffer, const sg_range* data, int result, void* userData){
        SokolDrawRangeCheck::onAppendBuffer(buffer.id, data, result);
        if (previous.append_buffer) previous.append_buffer(buffer, data, result, previous.user_data);
    }

    void updateImage(sg_image image, const sg_image_data* data, void* userData){
        SokolDrawRangeCheck::onUpdateImage(image.id, data);
        if (previous.update_image) previous.update_image(image, data, previous.user_data);
    }
#endif

    void uninitBuffer(sg_buffer buffer, void* userData){
#if JASPERENGINE_PROFILER
        SokolVramTracker::onBufferDestroyed(buffer.id);
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
        SokolDrawRangeCheck::onDestroyBuffer(buffer.id);
#endif
        if (previous.uninit_buffer) previous.uninit_buffer(buffer, previous.user_data);
    }
#endif

}

void SokolTraceHub::install(bool frameStats){
    if (installed)
        return;
#if !JASPERENGINE_PROFILER && !JASPERENGINE_DRAW_RANGE_CHECK
    // a release game: only the frame stats' pass list, only when asked for
    if (!frameStats)
        return;
#endif
    sg_trace_hooks hooks = {};
    hooks.begin_pass = beginPass;
    hooks.end_pass = endPass;
    hooks.commit = commit;
#if JASPERENGINE_PROFILER || JASPERENGINE_DRAW_RANGE_CHECK
    hooks.apply_pipeline = applyPipeline;
    hooks.apply_bindings = applyBindings;
    hooks.apply_uniforms = applyUniforms;
    hooks.draw = draw;
    hooks.draw_ex = drawEx;
    hooks.make_pipeline = makePipeline;
    hooks.init_pipeline = initPipeline;
    hooks.destroy_pipeline = destroyPipeline;
    hooks.uninit_pipeline = uninitPipeline;
    hooks.make_shader = makeShader;
    hooks.init_shader = initShader;
    hooks.destroy_shader = destroyShader;
    hooks.uninit_shader = uninitShader;
    hooks.make_image = makeImage;
    hooks.init_image = initImage;
    hooks.destroy_image = destroyImage;
    hooks.uninit_image = uninitImage;
    hooks.make_buffer = makeBuffer;
    hooks.init_buffer = initBuffer;
    hooks.destroy_buffer = destroyBuffer;
    hooks.uninit_buffer = uninitBuffer;
#endif
#if JASPERENGINE_DRAW_RANGE_CHECK
    hooks.update_buffer = updateBuffer;
    hooks.append_buffer = appendBuffer;
    hooks.update_image = updateImage;
    SokolDrawRangeCheck::reset();
    Log::print("Draw range check: on (JASPERENGINE_DRAW_RANGE_CHECK): draws reading past their buffers are logged as [DrawRangeCheck]\n");
    // (says whether a violating draw is skipped: JASPERENGINE_DRAW_RANGE_SKIP)
    SokolDrawRangeCheck::skipsViolatingDraws();
#endif
#if JASPERENGINE_PROFILER
    SokolPassRecorder::setEnabled(true);
#endif
    previous = sg_install_trace_hooks(&hooks);
    installed = true;
}

void SokolTraceHub::uninstall(){
    if (!installed)
        return;
    sg_install_trace_hooks(&previous);
    previous = {};
    installed = false;
    SokolPassRecorder::setEnabled(false);
    SokolPassRecorder::clear();
}

bool SokolTraceHub::isInstalled(){
    return installed;
}
