// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "CortaoRenderer.h"
#include "pool/ShaderPool.h"
#include "profiler/Profile.h"
#include "render/CortaoLut.h"
#include "render/SSAOVariants.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

CortaoView::Target::~Target(){
    release();
}

void CortaoView::Target::release(){
    if (framebuffer.isCreated())
        framebuffer.destroyFramebuffer();
}

bool CortaoView::Target::ensure(int width, int height, ColorFormat color, TextureFilter filter, const char* label){
    if (framebuffer.isCreated() && format == color && texture()->getWidth() == width && texture()->getHeight() == height)
        return true;
    release();
    FramebufferDesc desc;
    desc.width = width;
    desc.height = height;
    desc.color = format = color;
    desc.depth = DepthStencilFormat::NONE;
    desc.minFilter = desc.magFilter = filter;
    desc.label = label;
    JE_GPU_ALLOC_SCOPE(PostFX, "CORTAO");
    return framebuffer.createFramebuffer(desc);
}

CortaoRenderer::~CortaoRenderer(){
    if (lut.isCreated())
        lut.destroyTexture();
}

CortaoRenderer::Program::~Program(){
    release();
}

void CortaoRenderer::Program::release(){
    if (loaded){
        render.destroy();
        loaded = false;
    }
    if (shader){
        shader.reset();
        ShaderPool::remove(type, key);
    }
}

bool CortaoRenderer::Program::load(ShaderType family, uint64_t properties, const char* uniform,
                                   std::initializer_list<const char*> names){
    if (shader && (type != family || key != properties))
        release();
    if (loaded)
        return true;

    type = family;
    key = properties;
    shader = ShaderPool::get(type, key);
    if (!shader || !shader->isCreated())
        return false;
    ShaderData& data = shader->shaderData;
    block = uniform ? data.getUniformBlockIndexByName(uniform) : -1;
    if ((uniform && block < 0) || names.size() > slots.size())
        return false;
    size_t i = 0;
    for (const char* name : names){
        if (name){
            slots[i] = data.getTextureIndexByName(name);
            if (slots[i].first < 0 || slots[i].second < 0)
                return false;
        }
        ++i;
    }

    render.beginLoad(PrimitiveType::TRIANGLES);
    render.setShader(shader.get());
    render.setImmediatePipelines(true);
    loaded = render.endLoadDynamic(PrimitiveType::TRIANGLES, IndexType::NONE);
    if (!loaded)
        render.destroy();
    return loaded;
}

bool CortaoRenderer::Program::run(CameraRender& camera, CortaoView::Target& target, const char* label,
                                  SSAOFrameStats& stats, std::initializer_list<TextureRender*> inputs,
                                  void* data, unsigned int size){
    // A fullscreen triangle overwrites this depthless surface, including sky.
    // Avoid loading a previous frame into tile memory.
    camera.setColorActions(LoadAction::DONTCARE, StoreAction::STORE);
    camera.setLabel(label);
    camera.startRenderPass(&target.framebuffer);
    PipelineState state;
    state.target.color = target.format;
    state.target.depth = DepthStencilFormat::NONE;
    state.blend = BlendMode::NONE;
    bool submitted = false;
    if (render.beginDraw(state)){
        size_t i = 0;
        for (TextureRender* input : inputs){
            if (input)
                render.addTexture(slots[i], ShaderStageType::FRAGMENT, input);
            ++i;
        }
        if (data)
            render.applyUniformBlock(block, size, data);
        submitted = render.draw(0, 3, 1);
        if (submitted)
            ++stats.draws;
    }
    camera.endRenderPass();
    return submitted;
}

bool CortaoRenderer::prepare(const CortaoInputs& inputs, uint64_t key){
    // Request the whole chain together. In the editor each variant may need several
    // frames to arrive, and no partial chain may replace the working fallback.
    const bool pyramid = inputs.depthPyramid;
    bool ready = estimator.load(ShaderType::SSAO, key, "u_fs_cortao",
        {"u_depthTexture", "u_normalTexture", "u_extraTexture", "u_lutTexture",
         pyramid ? "u_depth2Texture" : nullptr, pyramid ? "u_depth4Texture" : nullptr, pyramid ? "u_depth8Texture" : nullptr});
    ready &= filter.load(ShaderType::SSAO_BLUR, ssao::FILTER, "u_fs_cortao",
        {"u_depthTexture", "u_normalTexture", "u_extraTexture", "u_aoTexture"});
    if (pyramid)
        ready &= reduce.load(ShaderType::SSAO_BLUR, ssao::REDUCE, "u_fs_cortaoReduce", {"u_depthTexture"});
    else
        reduce.release();
    if (inputs.temporal){
        ready &= temporal.load(ShaderType::SSAO_BLUR, ssao::TEMPORAL, "u_fs_cortaoTemporal",
            {"u_depthTexture", "u_aoTexture", "u_previousTexture", "u_previousDepthTexture"});
        ready &= history.load(ShaderType::SSAO_BLUR, ssao::HISTORY, nullptr, {"u_depthTexture"});
    }else{
        temporal.release();
        history.release();
    }
    if (inputs.scalarPost && inputs.bentNormals)
        ready &= publish.load(ShaderType::SSAO_BLUR, ssao::PUBLISH, nullptr, {"u_aoTexture"});
    else if (!inputs.bentNormals)
        publish.release();
    if (!ready)
        return false;

    if (!lut.isCreated()){
        // Two normalized bytes reproduce each integer mask on every backend,
        // independent of CPU byte order. The table is shared across all views.
        // A queued upload can retain its source until the render thread consumes it.
        static const auto bytes = [](){
            std::array<uint8_t, cortao::OCCLUDER_MASKS.size() * 4> packed{};
            for (size_t i = 0; i < cortao::OCCLUDER_MASKS.size(); ++i){
                const uint16_t mask = cortao::OCCLUDER_MASKS[i];
                packed[i * 4] = static_cast<uint8_t>(mask & 255);
                packed[i * 4 + 1] = static_cast<uint8_t>(mask >> 8);
            }
            return packed;
        }();
        JE_GPU_ALLOC_SCOPE(PostFX, "CORTAO");
        if (!lut.createTexture3D("cortao|mask", 24, 24, 16, bytes.data(), bytes.size(), TextureFilter::NEAREST, TextureWrap::CLAMP_TO_EDGE)){
            lut.destroyTexture();
            return false;
        }
    }
    return true;
}

bool CortaoRenderer::prepareTargets(CortaoView& view, const CortaoInputs& inputs, int width, int height, int rawWidth, int rawHeight){
    // Scalar intermediates need only R8. Resolve in two directions so half resolution
    // never needs a separate bilinear upscale across a depth or normal discontinuity.
    constexpr auto point = TextureFilter::NEAREST;
    constexpr auto linear = TextureFilter::LINEAR;
    constexpr auto rgba = ColorFormat::RGBA;
    const auto format = inputs.bentNormals ? rgba : ColorFormat::RED;
    if (!view.raw.ensure(rawWidth, rawHeight, format, point, "ssao cortao") ||
        !view.horizontal.ensure(width, rawHeight, format, point, "ssao cortao horizontal") ||
        !view.resolved.ensure(width, height, rgba, linear, "ssao cortao resolve"))
        return false;

    int w = width, h = height;
    for (auto& level : view.pyramid){
        if (inputs.depthPyramid){
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            if (!level.ensure(w, h, rgba, point, "ssao cortao depth"))
                return false;
        }else{
            level.release();
        }
    }

    if (inputs.temporal){
        if (!view.history[0].ensure(width, height, rgba, linear, "ssao cortao temporal") ||
            !view.history[1].ensure(width, height, rgba, linear, "ssao cortao temporal") ||
            !view.historyDepth.ensure(width, height, rgba, point, "ssao cortao history"))
            return false;
    }else{
        for (auto& target : view.history)
            target.release();
        view.historyDepth.release();
    }
    if (inputs.bentNormals && inputs.scalarPost)
        return view.published.ensure(width, height, rgba, linear, "ssao cortao publish");
    view.published.release();
    return true;
}

TextureRender* CortaoRenderer::draw(std::unique_ptr<CortaoView>& state, const CortaoInputs& inputs, SSAOFrameStats& stats, TextureRender*& scalar){
    const int width = inputs.depth->getWidth();
    const int height = inputs.depth->getHeight();
    const int rawWidth = inputs.halfResolution ? (width + 1) / 2 : width;
    const int rawHeight = inputs.halfResolution ? (height + 1) / 2 : height;
    const uint64_t key = ssao::estimatorKey(inputs.quality, inputs.depthPyramid, inputs.bentNormals);
    // A missing program may keep a view on Classic for many frames.
    if (width <= 0 || height <= 0 || !prepare(inputs, key))
        return nullptr;
    if (!state)
        state = std::make_unique<CortaoView>();
    CortaoView& view = *state;

    bool reuse = inputs.temporal && view.valid && view.frame + 1 == inputs.draw && view.camera == stats.camera &&
        view.estimator == key && view.halfResolution == inputs.halfResolution && view.gbuffer == inputs.gbuffer &&
        view.radius == inputs.radius && view.intensity == inputs.intensity && view.projection == inputs.projection &&
        view.history[view.read].framebuffer.isCreated() && view.history[view.read].texture()->getWidth() == width &&
        view.history[view.read].texture()->getHeight() == height && view.historyDepth.framebuffer.isCreated();
    view.valid = false;
    if (!prepareTargets(view, inputs, width, height, rawWidth, rawHeight))
        return nullptr;

    Matrix4 previousFromCurrent;
    const Matrix4 invProjection = inputs.projection.inverse();
    // The sample pattern is stable. With a fixed camera a different result
    // is object motion, for which the depth history has no motion vectors.
    const bool cameraMoved = reuse && view.view != inputs.view;
    if (cameraMoved){
        // A 45-degree cut or a jump of several radii makes little of the previous
        // footprint useful. Smaller motions still have to pass the per-tap depth test.
        const Matrix4 motion = view.view * inputs.view.inverse();
        const float dx = motion[3][0], dy = motion[3][1], dz = motion[3][2];
        const float maxStep = std::max(1.0f, inputs.radius * 4.0f);
        reuse = motion[0][0] + motion[1][1] + motion[2][2] >= 2.41421356f &&
            dx * dx + dy * dy + dz * dz <= maxStep * maxStep;
        if (reuse)
            previousFromCurrent = view.projection * motion * invProjection;
    }
    TextureRender* levels[3] = {};
    if (inputs.depthPyramid){
        static const char* const labels[] = {"ssao cortao depth 2", "ssao cortao depth 4", "ssao cortao depth 8"};
        for (int i = 0; i < 3; ++i){
            Vector4 source(static_cast<float>(1 << i), 0.0f, 0.0f, 0.0f);
            if (!reduce.run(pass, view.pyramid[i], labels[i], stats, {i ? levels[i - 1] : inputs.depth}, &source, sizeof(source)))
                return nullptr;
            levels[i] = view.pyramid[i].texture();
        }
    }

    struct {
        Matrix4 projection, invProjection, view;
        Vector4 params, dimensions, options;
    } surface{
        inputs.projection, invProjection, inputs.view,
        Vector4(inputs.radius, inputs.intensity, inputs.gbuffer ? 1.0f : 0.0f, inputs.orthographic ? 1.0f : 0.0f),
        Vector4((float)width, (float)height, (float)rawWidth, (float)rawHeight),
        Vector4(0.0f, inputs.bentNormals ? 1.0f : 0.0f, 0.0f, 0.0f)
    };
    if (!estimator.run(pass, view.raw, "ssao cortao", stats,
            {inputs.depth, inputs.normal, inputs.fine, &lut, levels[0], levels[1], levels[2]}, &surface, sizeof(surface)))
        return nullptr;
    if (!filter.run(pass, view.horizontal, "ssao cortao horizontal", stats,
            {inputs.depth, inputs.normal, inputs.fine, view.raw.texture()}, &surface, sizeof(surface)))
        return nullptr;
    surface.options.x = 1.0f;
    if (!filter.run(pass, view.resolved, "ssao cortao resolve", stats,
            {inputs.depth, inputs.normal, inputs.fine, view.horizontal.texture()}, &surface, sizeof(surface)))
        return nullptr;

    TextureRender* result = view.resolved.texture();
    if (inputs.temporal){
        // Reuse implies identical projections, so this also describes the previous camera.
        struct {
            Matrix4 previousFromCurrent;
            Vector4 history, projection;
        } reprojection{
            previousFromCurrent,
            Vector4(reuse && cameraMoved ? 1.0f : 0.0f, surface.options.y, 2.0f * std::abs(invProjection[0][0]) / (float)width,
                    2.0f * std::abs(invProjection[1][1]) / (float)height),
            Vector4(invProjection[2][2], invProjection[3][2], invProjection[2][3], invProjection[3][3])
        };
        // Bind current inputs on the very first frame. No backend may sample an
        // uninitialized attachment, even speculatively on a discarded branch.
        const int write = 1 - view.read;
        if (!temporal.run(pass, view.history[write], "ssao cortao temporal", stats,
                {inputs.depth, result, reuse ? view.history[view.read].texture() : result,
                 reuse ? view.historyDepth.texture() : inputs.depth}, &reprojection, sizeof(reprojection)))
            return nullptr;
        if (!history.run(pass, view.historyDepth, "ssao cortao history", stats, {inputs.depth}))
            return nullptr;
        result = view.history[write].texture();
        view.read = write;
        view.frame = inputs.draw;
        view.camera = stats.camera;
        view.projection = inputs.projection;
        view.view = inputs.view;
        view.radius = inputs.radius;
        view.intensity = inputs.intensity;
        view.gbuffer = inputs.gbuffer;
        view.halfResolution = inputs.halfResolution;
        view.estimator = key;
    }

    // Built-in Lit can use GBA for the bent direction. A custom post-process
    // sampling the public AO texture must continue to see (V,V,V,1).
    if (inputs.bentNormals && inputs.scalarPost){
        if (!publish.run(pass, view.published, "ssao cortao publish", stats, {result}))
            return nullptr;
        scalar = view.published.texture();
    }else if (!inputs.bentNormals){
        scalar = result;
    }

    view.valid = inputs.temporal;
    stats.active = true;
    stats.effective = "cortao";
    stats.samples = ssao::sampleCount(key);
    stats.width = rawWidth;
    stats.height = rawHeight;
    stats.outputWidth = width;
    stats.outputHeight = height;
    stats.normalSource = inputs.gbuffer ? "gbuffer" : "prepass";
    stats.bentNormals = inputs.bentNormals;
    stats.halfResolution = inputs.halfResolution;
    stats.depthPyramid = inputs.depthPyramid;
    stats.temporal = inputs.temporal;
    stats.historyValid = reuse;
    stats.rawPass = "ssao cortao";
    stats.finalPass = inputs.temporal ? "ssao cortao temporal" : "ssao cortao resolve";
    stats.reason = "";
    return result;
}
