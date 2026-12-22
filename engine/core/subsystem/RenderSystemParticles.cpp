// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// RenderSystem's particle systems (docs/specs/S20-particles.md D2 steps 3-4, D6, D7, R11-R13,
// R17): per (system, view) the live particles are packed (interpolated, the appearance modules
// at their age, thinned, sorted when the blend needs it) into this frame's streams with
// sg_append_buffer, then drawn in one instanced draw (one per mesh in Mesh mode, one more for
// trails) with only per-instance vertex attributes: no storage buffers, no compute. A system's
// sub-emitter children each draw with their own Renderer: in the transparent queue by their own
// Sort Priority and distance, under a UI hierarchy right after it in the effect's order.

#include "RenderSystem.h"
#include "render/DrawSource.h"
#include "component/Transform.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "jobs/JobSystem.h"
#include "memory/Arena.h"
#include "particles/AnalyticParticles.h"
#include "particles/ParticleMeshes.h"
#include "particles/ParticleRender.h"
#include "pool/ShaderPool.h"
#include "profiler/Profile.h"
#include "render/SystemRender.h"
#include "subsystem/ParticleSubsystem.h"
#include "util/Color.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace {

    constexpr int kMaxSpriteRects = 64;

    // std140 prefix of u_vs_particlesParams (includes/particles_vs.glsl); the lights and the
    // sprite rects follow when the variant declares them
    struct vs_particles_params_t {
        Matrix4 modelMatrix;
        Vector4 mode;
        Vector4 sheet;
        Vector4 stretch;
        Vector4 pivot;
        Vector4 screenSize;
        Vector4 cameraVelocity;
        Vector4 tiling;
    };
    static_assert(sizeof(vs_particles_params_t) == 64 + 7 * 16, "vs_particles_params_t must match u_vs_particlesParams");

    struct fs_particles_params_t {
        Vector4 blend;
        Vector4 emissionColor;
        Vector4 sixWay;
        // the 'Pxl' variant's members (includes/particles_fs.glsl, S49)
        Vector4 pixelFade;
        Vector4 pixelSecondary;
        Vector4 pixelShape;
        Vector4 pixelStreak;
        Vector4 pixelInfo;
        Vector4 pixelRamp[particles::kMaxRampColors];
    };
    constexpr size_t kFsParticlesBaseSize = 3 * 16;
    static_assert(sizeof(fs_particles_params_t) == kFsParticlesBaseSize + (5 + particles::kMaxRampColors) * 16, "fs_particles_params_t must match u_fs_particlesParams");

    // the 'Pxl' variant's vertex members, after the lights and the sprite rects
    struct vs_particles_pixel_t {
        Vector4 pixel;
        Vector4 pixelGrid;
        Vector4 pixelStreak;
    };

    MaterialBlendMode materialBlend(particles::ParticleBlend blend){
        switch (blend){
            case particles::ParticleBlend::Premultiplied: return MaterialBlendMode::PREMULTIPLIED;
            case particles::ParticleBlend::Additive:      return MaterialBlendMode::ADDITIVE;
            case particles::ParticleBlend::Multiply:      return MaterialBlendMode::MULTIPLY;
            case particles::ParticleBlend::Alpha:
            default:                           return MaterialBlendMode::ALPHA;
        }
    }

    Matrix4 matrixOf(const float m[16]){
        Matrix4 out;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++) out[c][r] = m[c * 4 + r];
        return out;
    }

    std::shared_ptr<const ShaderManifest> manifestOf(const std::string& shader){
        if (shader.empty())
            return nullptr;
        std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(shader);
        return (manifest && manifest->present) ? manifest : nullptr;
    }

    // the engine-written members, as every other custom block gets them: a fork's sceneTime
    // holds while the scene is paused and follows its time scale
    void applyCustomBlock(ObjectRender& render, CustomUniformBlock& block, float frameTime, float sceneTime, const Vector2& resolution){
        if (block.slot == -1)
            return;
        block.writeTime(frameTime);
        block.writeSceneTime(sceneTime);
        block.writeResolution(resolution.x, resolution.y);
        render.applyUniformBlock(block.slot, (unsigned int)block.data.size(), block.data.data());
    }

    uint64_t mix(uint64_t h, uint64_t v){
        h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        return h;
    }

    uint64_t mixString(uint64_t h, const std::string& s){
        for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        return mix(h, s.size());
    }

    // what a ring mesh is made from
    uint64_t ringSource(const particles::RendererModule& r){
        uint64_t h = 0x52494e47ull;
        for (float v : {r.ringOuterRadius, r.ringInnerRadius, r.ringArc})
            h = mix(h, (uint64_t)std::hash<float>()(v));
        return mix(h, (uint64_t)r.ringSegments);
    }

    uint64_t meshSource(const particles::MeshSource& m){
        uint64_t h = mix(mix(0x4d455348ull, (uint64_t)m.type), (uint64_t)m.primitive);
        h = mixString(h, m.model);
        return mix(h, (uint64_t)m.submesh);
    }

    // what a system's tree has to draw now. A root with trails always draws (as its bounds do not
    // cover them); a child's count only while it lives, so it does not hold its parent out of culling
    void drawablesOf(const particles::EmitterRuntime& emitter, bool root, bool& hasParticles, bool& hasTrails){
        const particles::CompiledEffect* effect = emitter.effect();
        if (!effect)
            return;
        // an Analytic emitter stores no particles: it draws while any slot can be alive (S49)
        const bool any = emitter.isAnalytic() ? emitter.isAlive() : emitter.count() > 0;
        hasParticles = hasParticles || (any && effect->document.renderer.renderMode != particles::RenderMode::None);
        hasTrails = hasTrails || (effect->program.trails.enabled && (root || emitter.isAlive()));
        for (size_t c = 0; c < emitter.childCount(); c++){
            if (const particles::EmitterRuntime* child = emitter.child(c))
                drawablesOf(*child, false, hasParticles, hasTrails);
        }
    }

}

// ---------------------------------------------------------------- the frame's streams

bool RenderSystem::ensureParticleBuffers(){
    if (particleStaticBuffers)
        return true;
    JE_GPU_ALLOC_SCOPE(Particles, "Particle quads");
    static const float corners[8] = {-0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f};
    static const uint16_t quad[6] = {0, 1, 2, 0, 2, 3};
    static const unsigned char zeros[64] = {};
    bool ok = particleCornerBuffer.createBuffer(sizeof(corners), (void*)corners, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE);
    ok = particleQuadIndexBuffer.createBuffer(sizeof(quad), (void*)quad, BufferType::INDEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    ok = particleInstancePlaceholder.createBuffer(sizeof(zeros), (void*)zeros, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    ok = particleRotationPlaceholder.createBuffer(sizeof(zeros), (void*)zeros, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    ok = particleCustomPlaceholder.createBuffer(sizeof(zeros), (void*)zeros, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    ok = particleTrailPlaceholder.createBuffer(sizeof(zeros), (void*)zeros, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    ok = particlePixelPlaceholder.createBuffer(sizeof(zeros), (void*)zeros, BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) && ok;
    particleStaticBuffers = ok;
    return ok;
}

void RenderSystem::destroyParticleBuffers(){
    for (ParticleStream* stream : {&particleInstanceStream, &particleRotationStream, &particleCustomStream, &particleTrailStream, &particlePixelStream}){
        for (auto& page : stream->pages) page->destroyBuffer();
        for (auto& page : stream->retired) page.first->destroyBuffer();
        stream->pages.clear();
        stream->retired.clear();
        stream->capacity = 0;
        stream->used = 0;
    }
    if (particleStaticBuffers){
        particleCornerBuffer.destroyBuffer();
        particleQuadIndexBuffer.destroyBuffer();
        particleInstancePlaceholder.destroyBuffer();
        particleRotationPlaceholder.destroyBuffer();
        particleCustomPlaceholder.destroyBuffer();
        particleTrailPlaceholder.destroyBuffer();
        particlePixelPlaceholder.destroyBuffer();
        particleStaticBuffers = false;
    }
    if (particleSlotCapacity > 0){
        particleSlotBuffer.destroyBuffer();
        particleSlotCapacity = 0;
    }
}

bool RenderSystem::ensureParticleSlots(uint32_t count){
    if (count <= particleSlotCapacity)
        return true;
    // 0, 1, 2, ... as floats, in powers of two up to Analytic's most (256 KB)
    uint32_t capacity = std::max<uint32_t>(particleSlotCapacity, 256u);
    while (capacity < count) capacity *= 2;
    capacity = std::min(capacity, particles::kAnalyticMaxSlots);
    std::vector<float> slots(capacity);
    for (uint32_t i = 0; i < capacity; i++) slots[i] = (float)i;
    if (particleSlotCapacity > 0)
        particleSlotBuffer.destroyBuffer();
    JE_GPU_ALLOC_SCOPE(Particles, "Analytic slots");
    if (!particleSlotBuffer.createBuffer((unsigned int)(capacity * sizeof(float)), slots.data(), BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE)){
        particleSlotCapacity = 0;
        return false;
    }
    particleSlotCapacity = capacity;
    // every Analytic system binds the new buffer at its next load
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        if (particles.state && particles.state->runtime.isAnalytic())
            particles.state->render.needReload = true;
    }
    return count <= particleSlotCapacity;
}

bool RenderSystem::appendParticleStream(ParticleStream& stream, const void* data, size_t bytes, BufferRender*& buffer, size_t& offset){
    const uint64_t frame = SystemRender::getFrameCount();
    if (stream.frame != frame){
        stream.frame = frame;
        stream.used = 0;
        // the pages that filled two frames ago are no longer read by the GPU
        for (size_t i = 0; i < stream.retired.size();){
            if (stream.retired[i].second + 2 <= frame){
                stream.retired[i].first->destroyBuffer();
                stream.retired.erase(stream.retired.begin() + (long)i);
            }else{
                i++;
            }
        }
        // a frame's appends go to the newest page only
        while (stream.pages.size() > 1){
            stream.retired.push_back({std::move(stream.pages.front()), frame});
            stream.pages.erase(stream.pages.begin());
        }
    }
    // sokol advances the append position by the size rounded up to 4
    const size_t step = (bytes + 3) / 4 * 4;
    if (stream.pages.empty() || stream.used + step > stream.capacity){
        // a page twice the last (outside the steady state: the streams keep their high water)
        size_t capacity = std::max<size_t>(stream.capacity * 2, 256 * 1024);
        while (capacity < step) capacity *= 2;
        if (!stream.pages.empty())
            stream.retired.push_back({std::move(stream.pages.back()), frame});
        stream.pages.clear();
        std::unique_ptr<BufferRender> page = std::make_unique<BufferRender>();
        JE_GPU_ALLOC_SCOPE(Particles, "Particle stream");
        if (!page->createBuffer((unsigned int)capacity, nullptr, stream.type, BufferUsage::STREAM)){
            Log::error("[Particles] could not create a %u-byte particle stream", (unsigned int)capacity);
            return false;
        }
        stream.pages.push_back(std::move(page));
        stream.capacity = capacity;
        stream.used = 0;
    }
    BufferRender* page = stream.pages.back().get();
    const int appended = page->appendBuffer((unsigned int)bytes, data);
    if (appended < 0)
        return false;
    buffer = page;
    offset = (size_t)appended;
    stream.used = (size_t)appended + step;
    return true;
}

// ---------------------------------------------------------------- loading

RenderSystem::ParticleVariantSet RenderSystem::getParticleVariants(const particles::CompiledEffect& effect, bool fog){
    const particles::RendererModule& r = effect.document.renderer;
    const particles::RenderParams& rp = effect.program.render;
    ParticleVariantSet set;
    // a Ring is a mesh made from the ring settings: the mesh variant, nothing of its own
    set.quads = r.renderMode != particles::RenderMode::Mesh && r.renderMode != particles::RenderMode::Ring && r.renderMode != particles::RenderMode::None;
    set.meshes = r.renderMode == particles::RenderMode::Mesh || r.renderMode == particles::RenderMode::Ring;
    set.trails = effect.program.trails.enabled;
    set.reference = r.shader.empty() ? std::string() : getComponentShaderReference(r.shader, r.shaderFeatures, materialBlend(r.blend));

    ParticlesShaderFlags flags;
    flags.texture = !r.texture.empty();
    flags.stretch = r.renderMode == particles::RenderMode::StretchedBillboard;
    flags.frameBlend = rp.frameBlending != 0;
    flags.lit = r.lighting == particles::LightingMode::Lit;
    flags.sixWay = r.lighting == particles::LightingMode::SixWay;
    flags.customData = rp.customData != 0;
    flags.receiveShadows = r.receiveShadows;
    flags.fog = fog;
    // S49: pixel boxes, shapes and dither ('Pxl'); each particle from its slot ('Ana')
    flags.pixel = rp.pixel.active != 0;
    flags.analytic = effect.program.analytic;
    // an Analytic effect on the bound path: its second block (VFX R11, D5)
    flags.path = effect.program.analytic && (effect.program.pathShape || effect.program.followPath);
    // every particle blend is a blend: written to depth, the clear corners of a quad would hide
    // what draws after it behind them
    flags.alphaClip = r.depthWrite;
    set.quadProperties = ShaderPool::getParticlesProperties(flags);
    ParticlesShaderFlags meshFlags = flags;
    meshFlags.mesh = true;
    meshFlags.stretch = false;
    meshFlags.pixel = false;
    meshFlags.analytic = false;
    meshFlags.path = false;
    set.meshProperties = ShaderPool::getParticlesProperties(meshFlags);
    ParticlesShaderFlags trailFlags;
    trailFlags.trail = true;
    trailFlags.texture = !r.trailTexture.empty() || !r.texture.empty();
    trailFlags.fog = fog;
    set.trailProperties = ShaderPool::getParticlesProperties(trailFlags);
    return set;
}

uint64_t RenderSystem::particleRenderKey(const particles::CompiledEffect& effect) const{
    // what the load reads: the effect's render settings (not its simulation), the scene's fog
    // and post colour, the pipelines
    const particles::ParticleEffectDocument& d = effect.document;
    const particles::RendererModule& r = d.renderer;
    uint64_t h = 1469598103934665603ull;
    h = mix(h, (uint64_t)r.renderMode);
    h = mix(h, (uint64_t)r.blend);
    h = mix(h, (uint64_t)r.lighting);
    h = mix(h, (uint64_t)r.sixWayLayout);
    h = mix(h, (uint64_t)r.depthWrite);
    h = mix(h, (uint64_t)r.receiveShadows);
    h = mixString(h, r.shader);
    for (const std::string& f : r.shaderFeatures) h = mixString(h, f);
    for (const particles::ShaderProperty& p : r.shaderProperties){
        h = mixString(h, p.name);
        h = mix(h, (uint64_t)std::hash<float>()(p.value.x) ^ ((uint64_t)std::hash<float>()(p.value.y) << 1) ^
                       ((uint64_t)std::hash<float>()(p.value.z) << 2) ^ ((uint64_t)std::hash<float>()(p.value.w) << 3));
    }
    for (const particles::ShaderTexture& t : r.shaderTextures){
        h = mixString(h, t.name);
        h = mixString(h, t.path);
    }
    h = mixString(h, r.texture);
    h = mix(h, (uint64_t)r.textureFilter);
    h = mixString(h, r.trailTexture);
    h = mixString(h, r.sixWayMapA);
    h = mixString(h, r.sixWayMapB);
    h = mixString(h, r.emissionMap);
    for (const particles::MeshSource& m : r.meshes){
        h = mix(h, (uint64_t)m.type);
        h = mix(h, (uint64_t)m.primitive);
        h = mixString(h, m.model);
        h = mix(h, (uint64_t)m.submesh);
    }
    if (r.renderMode == particles::RenderMode::Ring)
        h = mix(h, ringSource(r));
    const particles::RenderParams& rp = effect.program.render;
    h = mix(h, (uint64_t)rp.frameBlending);
    h = mix(h, (uint64_t)rp.customData);
    // S49: the Pixel and Analytic variants, and the slot stream an Analytic draw binds
    h = mix(h, (uint64_t)rp.pixel.active | ((uint64_t)rp.pixel.shapes << 1) | ((uint64_t)effect.program.analytic << 2) |
               ((uint64_t)(effect.program.pathShape || effect.program.followPath) << 3));
    h = mix(h, effect.program.analytic ? (uint64_t)particleSlotCapacity : 0u);
    h = mix(h, (uint64_t)effect.program.trails.enabled);
    h = mix(h, (uint64_t)hasFog);
    h = mix(h, (uint64_t)postColorProperty(ShaderType::PARTICLES));
    h = mix(h, (uint64_t)pixelSnapVariants);
    h = mix(h, (uint64_t)particlePipelines);
    h = mix(h, (uint64_t)msaaPipelineSamples);
    return h;
}

void RenderSystem::destroyParticles(ParticleSystemComponent& particles){
    if (particles.state)
        destroyParticleRender(particles.state->render);
}

void RenderSystem::destroyParticleRender(particles::ParticleRenderData& rd){
    if (rd.loaded){
        rd.quads.destroy();
        for (ObjectRender& m : rd.meshes) m.destroy();
        rd.trails.destroy();
    }
    for (particles::ParticleMeshBuffers& m : rd.meshBuffers){
        if (m.created){
            m.vertices.destroyBuffer();
            m.indices.destroyBuffer();
            m.created = false;
        }
    }
    if (rd.trailIndexCapacity > 0){
        rd.trailIndices.destroyBuffer();
        rd.trailIndexCapacity = 0;
        rd.trailIndexPoints = 0;
    }
    rd.loaded = false;
    rd.needReload = true;
    for (std::unique_ptr<particles::ParticleRenderData>& child : rd.children){
        if (child)
            destroyParticleRender(*child);
    }
    rd.children.clear();
}

uint32_t RenderSystem::particleSceneInputs(const particles::ParticleRenderData& rd){
    uint32_t inputs = rd.sceneInputs;
    for (const std::unique_ptr<particles::ParticleRenderData>& child : rd.children){
        if (child)
            inputs |= particleSceneInputs(*child);
    }
    return inputs;
}

bool RenderSystem::isParticleTreeLoaded(const particles::EmitterRuntime& emitter, const particles::ParticleRenderData& rd){
    if (!rd.loaded)
        return false;
    for (size_t c = 0; c < emitter.childCount(); c++){
        const particles::EmitterRuntime* child = emitter.child(c);
        if (!child || !child->effect())
            continue;
        const particles::ParticleRenderData* render = c < rd.children.size() ? rd.children[c].get() : nullptr;
        if (!render || !isParticleTreeLoaded(*child, *render))
            return false;
    }
    return true;
}

bool RenderSystem::loadParticles(Entity entity, ParticleSystemComponent& particles, uint16_t pipelines){
    if (!particles.state || !particles.state->effect)
        return false;
    particles::ParticleSystemState& state = *particles.state;
    if (!loadParticleEmitter(entity, state.runtime, *state.effect, state.render, pipelines))
        return false;
    setParticleSceneInputUser(entity, particleSceneInputs(state.render));
    return true;
}

bool RenderSystem::updateParticleChildren(Entity entity, const particles::EmitterRuntime& emitter, particles::ParticleRenderData& rd, uint16_t pipelines){
    bool loaded = false;
    const size_t count = emitter.childCount();
    while (rd.children.size() > count){
        if (rd.children.back())
            destroyParticleRender(*rd.children.back());
        rd.children.pop_back();
    }
    rd.children.resize(count);
    for (size_t c = 0; c < count; c++){
        const particles::EmitterRuntime* child = emitter.child(c);
        std::unique_ptr<particles::ParticleRenderData>& render = rd.children[c];
        if (!child || !child->effect()){
            // an entry whose effect cannot be read has no runtime, so nothing to draw
            if (render){
                destroyParticleRender(*render);
                render.reset();
            }
            continue;
        }
        if (!render)
            render = std::make_unique<particles::ParticleRenderData>();
        if (!render->loaded || render->needReload || render->loadedKey != particleRenderKey(*child->effect()))
            loaded = loadParticleEmitter(entity, *child, *child->effect(), *render, pipelines) || loaded;
        if (child->childCount() > 0 || !render->children.empty())
            loaded = updateParticleChildren(entity, *child, *render, pipelines) || loaded;
    }
    return loaded;
}

bool RenderSystem::loadParticleEmitter(Entity entity, const particles::EmitterRuntime& runtime, const particles::CompiledEffect& effect, particles::ParticleRenderData& rd, uint16_t pipelines){
    ObjectRender::LoadOwner loadOwner = entityLoadOwner("particles", scene, entity);
    const ObjectRender::LoadOwnerScope loadOwnerScope(loadOwner);
    if (!Engine::isViewLoaded())
        return false;
    if (!ensureParticleBuffers())
        return false;
    const particles::ParticleEffectDocument& d = effect.document;
    const particles::RendererModule& r = d.renderer;
    const particles::ParticleProgram& prog = effect.program;
    const particles::RenderParams& rp = prog.render;

    // the textures: none still loading (an empty path is no texture, not a file to load). A
    // texture of the same file is kept as it is, its load and its failure with it: this runs
    // again until everything is ready, and a file that cannot be read is read once, not at every
    // attempt (a failed one draws as no texture)
    auto assign = [](Texture& texture, const std::string& path){
        if (path.empty()){
            texture = Texture();
            return;
        }
        Texture named;
        named.setPath(path);
        if (texture.isFramebuffer() || named.getId() != texture.getId())
            texture.setPath(path);
    };
    // the Renderer's Filter Mode; a pixel-art particle samples its texels whole (S49 R13)
    TextureFilter minFilter = Engine::getDefaultTextureFilter(), magFilter = Engine::getDefaultTextureFilter();
    if (rp.pixel.active){
        minFilter = magFilter = TextureFilter::NEAREST;
    }else if (r.textureFilter == particles::ParticleTextureFilter::Point){
        minFilter = magFilter = TextureFilter::NEAREST;
    }else if (r.textureFilter == particles::ParticleTextureFilter::Bilinear){
        minFilter = magFilter = TextureFilter::LINEAR;
    }else if (r.textureFilter == particles::ParticleTextureFilter::Trilinear){
        minFilter = TextureFilter::LINEAR_MIPMAP_LINEAR;
        magFilter = TextureFilter::LINEAR;
    }
    auto filter = [](Texture& texture, TextureFilter minFilter, TextureFilter magFilter){
        if (texture.getMinFilter() != minFilter) texture.setMinFilter(minFilter);
        if (texture.getMagFilter() != magFilter) texture.setMagFilter(magFilter);
    };
    assign(rd.texture, r.texture);
    filter(rd.texture, minFilter, magFilter);
    // a trail texture of its own samples as the project's default; the particles' one as they do
    assign(rd.trailTexture, r.trailTexture.empty() ? r.texture : r.trailTexture);
    if (r.trailTexture.empty())
        filter(rd.trailTexture, minFilter, magFilter);
    else
        filter(rd.trailTexture, Engine::getDefaultTextureFilter(), Engine::getDefaultTextureFilter());
    assign(rd.sixWayA, r.sixWayMapA);
    assign(rd.sixWayB, r.sixWayMapB);
    assign(rd.emission, r.emissionMap);
    for (Texture* t : {&rd.texture, &rd.trailTexture, &rd.sixWayA, &rd.sixWayB, &rd.emission}){
        if (t->empty())
            continue;
        TextureRender* tr = t->getRender(&emptyWhite);
        if (!tr || !tr->isCreated())
            return false;
    }
    rd.shaderTextures.clear();
    for (const particles::ShaderTexture& t : r.shaderTextures)
        rd.shaderTextures.push_back({t.name, Texture(t.path)});
    rd.shaderUniforms.clear();
    for (const particles::ShaderProperty& p : r.shaderProperties)
        rd.shaderUniforms.push_back({p.name, p.value});

    // the shader and its variants: the Renderer's (library:particles by default), with the
    // variant bits of the effect's modules and the BLEND_* define of its blend
    const std::string base = r.shader;
    const MaterialBlendMode blend = materialBlend(r.blend);
    const ParticleVariantSet variants = getParticleVariants(effect, hasFog);
    const std::string& reference = variants.reference;
    const uint16_t customId = reference.empty() ? 0 : ShaderPool::registerCustomShader(reference);
    std::shared_ptr<const ShaderManifest> manifest = manifestOf(base);
    const uint64_t postColor = postColorProperty(ShaderType::PARTICLES);
    const bool drawsQuads = variants.quads;
    const bool drawsMeshes = variants.meshes;
    const bool drawsTrails = variants.trails;
    const bool customData = rp.customData != 0;
    const bool sixWay = r.lighting == particles::LightingMode::SixWay;
    const bool receiveShadows = r.receiveShadows;
    // the quads of an Analytic effect on the bound path bind its block (VFX R11)
    const bool analyticPath = prog.analytic && (prog.pathShape || prog.followPath);

    auto shaderFor = [&](uint64_t properties, uint16_t id) -> std::shared_ptr<ShaderRender> {
        std::shared_ptr<ShaderRender> shader = ShaderPool::get(ShaderType::PARTICLES, properties, id);
        if (!shader->isCreated() && id != 0 && ShaderPool::isShaderBuildFailed(ShaderType::PARTICLES, properties, id)){
            // a fork that failed to compile: the built-in shader keeps the system visible
            Log::error("Particles shader '%s' failed to compile; using the built-in shader", reference.c_str());
            shader = ShaderPool::get(ShaderType::PARTICLES, properties, 0);
        }
        return shader;
    };
    // the centres on a Pixel Perfect Camera's grid (S41; trails stay continuous)
    const uint64_t pixelSnap = pixelSnapVariants ? ShaderPool::getPixelSnapProperty(ShaderType::PARTICLES) : 0;
    rd.properties = variants.quadProperties | postColor | pixelSnap;
    rd.meshProperties = variants.meshProperties | postColor | pixelSnap;
    rd.trailProperties = variants.trailProperties | postColor;
    rd.customShaderId = customId;
    rd.shader = drawsQuads ? shaderFor(rd.properties, customId) : nullptr;
    rd.meshShader = drawsMeshes ? shaderFor(rd.meshProperties, customId) : nullptr;
    rd.trailShader = drawsTrails ? shaderFor(rd.trailProperties, customId) : nullptr;
    for (const std::shared_ptr<ShaderRender>& shader : {rd.shader, rd.meshShader, rd.trailShader}){
        if (shader && !shader->isCreated())
            return false;
    }
    rd.manifest = manifest;

    const RenderState renderState = resolveComponentRenderState(blend, r.depthWrite ? MaterialDepthWrite::ENABLED : MaterialDepthWrite::DISABLED,
                                                                manifest.get(), r.shaderFeatures, false);
    rd.state = renderState;
    rd.sortPriority = r.sortPriority + (manifest ? manifest->resolveState(ShaderReference::getEnabledFeatures(base, r.shaderFeatures)).priority : 0);
    rd.sceneInputs = manifest ? (manifest->resolveRequire(ShaderReference::getEnabledFeatures(base, r.shaderFeatures)) & ShaderRequire_SceneInputs) : 0u;

    // what every program binds: its blocks, the particle textures, the library's
    auto bindCommon = [&](ObjectRender& render, ShaderData& shaderData, particles::ParticleRenderData::Slots& slots, bool trail) -> bool {
        slots.vsParams = shaderData.getUniformBlockIndex(UniformBlockType::PARTICLES_VS_PARAMS);
        slots.fsParams = shaderData.getUniformBlockIndex(UniformBlockType::PARTICLES_FS_PARAMS);
        slots.fsShadowData = receiveShadows && !trail ? shaderData.getUniformBlockIndexByName("u_fs_shadow_data") : -1;
        slots.vsPath = analyticPath && !trail ? shaderData.getUniformBlockIndexByName("u_vs_particlesPath") : -1;
        slots.customVS.resolve(shaderData, "u_vs_customParams");
        slots.customFS.resolve(shaderData, "u_fs_customParams");
        slots.customVS.writeValues(rd.shaderUniforms, nullptr, manifest.get());
        slots.customFS.writeValues(rd.shaderUniforms, nullptr, manifest.get());
        // (a texture whose file could not be read is empty: white, so the textured variant still binds one)
        Texture& base = trail ? rd.trailTexture : rd.texture;
        render.addTexture(shaderData.getTextureIndex(TextureShaderType::PARTICLES), ShaderStageType::FRAGMENT,
                          base.empty() ? &emptyWhite : base.getRender(&emptyWhite));
        render.addTexture(shaderData.getTextureIndex(TextureShaderType::PARTICLEEMISSION), ShaderStageType::FRAGMENT,
                          rd.emission.empty() ? &emptyWhite : rd.emission.getRender(&emptyWhite));
        if (sixWay && !trail){
            render.addTexture(shaderData.getTextureIndex(TextureShaderType::PARTICLESIXWAYA), ShaderStageType::FRAGMENT,
                              rd.sixWayA.empty() ? &emptyWhite : rd.sixWayA.getRender(&emptyWhite));
            render.addTexture(shaderData.getTextureIndex(TextureShaderType::PARTICLESIXWAYB), ShaderStageType::FRAGMENT,
                              rd.sixWayB.empty() ? &emptyWhite : rd.sixWayB.getRender(&emptyWhite));
        }
        slots.shadowAtlasSlot = slots.fsShadowData != -1 ? shaderData.getTextureIndex(TextureShaderType::SHADOWATLAS) : std::pair<int, int>(-1, -1);
        if (!loadShaderLibraryBindings(slots.bindings, shaderData, render, rd.shaderTextures, manifest.get()))
            return false;
        // the built-in shader shapes its colour for the blend itself (particlesFsParams)
        slots.bindings.postColorBlend = 0;
        return true;
    };

    const bool analytic = prog.analytic && runtime.isAnalytic();
    if (analytic && !ensureParticleSlots(runtime.analytic()->slotCount))
        return false;
    // per-instance attributes of the 32-byte record, from the stream's placeholder; Analytic
    // reads only its slot (S49)
    auto addInstanceAttributes = [&](ObjectRender& render, ShaderData& shaderData, bool perInstance){
        if (analytic && perInstance){
            render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLESLOT), &particleSlotBuffer, 1, AttributeDataType::FLOAT, sizeof(float), 0, false, true);
            return;
        }
        // the pixel record is per instance only where a stream replaces the placeholder (Render
        // Mode Pixel); a billboard of the Pixel Art module reads the placeholder's zeros per corner,
        // inside its 64 bytes however many particles it draws
        if (rp.pixel.active && perInstance)
            render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEPIXEL), &particlePixelPlaceholder, 4, AttributeDataType::UNSIGNED_BYTE,
                                sizeof(particles::ParticlePixelInstance), 0, true, rp.pixel.needsStream());
        const unsigned int stride = sizeof(particles::ParticleInstance);
        BufferRender* source = &particleInstancePlaceholder;
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEPOSITION), source, 3, AttributeDataType::FLOAT, stride, 0, false, perInstance);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLECOLOR), source, 4, AttributeDataType::UNSIGNED_BYTE, stride, 12, true, perInstance);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLESIZE), source, 2, AttributeDataType::HALF, stride, 16, false, perInstance);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEROTATIONFRAME), source, 2, AttributeDataType::UNSIGNED_SHORT, stride, 20, true, perInstance);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEVELOCITY), source, 4, AttributeDataType::HALF, stride, 24, false, perInstance);
        if (customData)
            render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLECUSTOM), &particleCustomPlaceholder, 4, AttributeDataType::HALF,
                                sizeof(particles::ParticleCustomInstance), 0, false, perInstance);
    };

    if (rd.loaded){
        rd.quads.destroy();
        for (ObjectRender& m : rd.meshes) m.destroy();
        rd.trails.destroy();
        rd.loaded = false;
    }

    if (drawsQuads){
        ObjectRender& render = rd.quads;
        ShaderData& shaderData = rd.shader->shaderData;
        render.beginLoad(PrimitiveType::TRIANGLES);
        render.setShader(rd.shader.get());
        render.setIndex(&particleQuadIndexBuffer, AttributeDataType::UNSIGNED_SHORT, 0);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLECORNER), &particleCornerBuffer, 2, AttributeDataType::FLOAT, 8, 0, false, false);
        addInstanceAttributes(render, shaderData, true);
        if (!bindCommon(render, shaderData, rd.quadSlots, false))
            return false;
        if (!render.endLoad(pipelines, renderState, msaaPipelineSamples))
            return false;
    }

    if (drawsMeshes){
        rd.meshCount = 0;
        const bool ring = r.renderMode == particles::RenderMode::Ring;
        const size_t meshCount = ring ? 1 : std::min(r.meshes.size(), particles::kMaxRendererMeshes);
        for (size_t m = 0; m < meshCount; m++){
            particles::ParticleMeshBuffers& gpu = rd.meshBuffers[m];
            const uint64_t sourceKey = ring ? ringSource(r) : meshSource(r.meshes[m]);
            if (gpu.created && gpu.source != sourceKey){
                // another mesh (or ring) in this slot: made again
                gpu.vertices.destroyBuffer();
                gpu.indices.destroyBuffer();
                gpu.created = false;
            }
            if (!gpu.created){
                particles::ParticleMeshData data;
                bool ok = true;
                if (ring){
                    particles::ParticleMeshes::ring(r.ringOuterRadius, r.ringInnerRadius, r.ringArc, r.ringSegments, data);
                }else{
                    const particles::MeshSource& source = r.meshes[m];
                    switch (source.type){
                        case particles::MeshSourceType::Primitive: particles::ParticleMeshes::primitive(source.primitive, data); break;
                        case particles::MeshSourceType::Model: ok = particles::ParticleMeshes::model(source.model, source.submesh, data); break;
                        case particles::MeshSourceType::GameObject: {
                            // (an emitter with no entity, a Visual Effect's, has no GameObject mesh: a cube)
                            MeshComponent* mesh = entity != NULL_ENTITY ? scene->findComponent<MeshComponent>(entity) : nullptr;
                            ok = mesh && particles::ParticleMeshes::meshComponent(*mesh, source.submesh, data);
                            break;
                        }
                    }
                }
                if (!ok){
                    // a mesh that cannot be read draws as a cube (and says so once)
                    Log::warn("[Particles] Renderer mesh %u cannot be read: drawn as a cube", (unsigned int)m);
                    particles::ParticleMeshes::primitive(particles::PrimitiveMesh::Cube, data);
                }
                JE_GPU_ALLOC_SCOPE(Particles, "Particle meshes");
                if (!gpu.vertices.createBuffer((unsigned int)(data.vertices.size() * sizeof(float)), data.vertices.data(), BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) ||
                    !gpu.indices.createBuffer((unsigned int)(data.indices.size() * sizeof(uint32_t)), data.indices.data(), BufferType::INDEX_BUFFER, BufferUsage::IMMUTABLE)){
                    return false;
                }
                gpu.indexCount = (uint32_t)data.indices.size();
                gpu.created = true;
                gpu.source = sourceKey;
            }
            ObjectRender& render = rd.meshes[m];
            ShaderData& shaderData = rd.meshShader->shaderData;
            const unsigned int stride = particles::ParticleMeshData::kFloatsPerVertex * sizeof(float);
            render.beginLoad(PrimitiveType::TRIANGLES);
            render.setShader(rd.meshShader.get());
            render.setIndex(&gpu.indices, AttributeDataType::UNSIGNED_INT, 0);
            render.addAttribute(shaderData.getAttrIndex(AttributeType::POSITION), &gpu.vertices, 3, AttributeDataType::FLOAT, stride, 0, false, false);
            render.addAttribute(shaderData.getAttrIndex(AttributeType::NORMAL), &gpu.vertices, 3, AttributeDataType::FLOAT, stride, 12, false, false);
            render.addAttribute(shaderData.getAttrIndex(AttributeType::TEXCOORD1), &gpu.vertices, 2, AttributeDataType::FLOAT, stride, 24, false, false);
            addInstanceAttributes(render, shaderData, true);
            render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEROTATION), &particleRotationPlaceholder, 4, AttributeDataType::SHORT,
                                sizeof(particles::ParticleMeshInstance), 0, true, true);
            if (!bindCommon(render, shaderData, rd.meshSlots, false))
                return false;
            // a mesh hides its back faces (particles draw without depth writes by default);
            // a flipped one turns some inside out, so with Flip it draws both sides, as a flat
            // ring does
            RenderState meshState = renderState;
            meshState.faceCulling = !ring && r.flip.x == 0.0f && r.flip.y == 0.0f && r.flip.z == 0.0f;
            if (!render.endLoad(pipelines, meshState, msaaPipelineSamples))
                return false;
            rd.meshCount++;
        }
    }

    if (drawsTrails){
        ObjectRender& render = rd.trails;
        ShaderData& shaderData = rd.trailShader->shaderData;
        const unsigned int stride = sizeof(particles::TrailVertex);
        BufferRender* source = &particleTrailPlaceholder;
        // the strips' triangles: every pair of points a quad (sized for the rings, or the ribbons
        // at their fixed stride)
        const bool ribbons = prog.trails.mode == particles::TrailMode::Ribbon;
        const uint32_t points = ribbons ? particles::ParticleRenderPrep::ribbonStripPoints(prog) : prog.trails.maxPoints + 1;
        const uint32_t strips = ribbons ? std::max(prog.trails.ribbonCount, 1u) : std::max<uint32_t>(runtime.trails().ringCount(), 1u);
        if (rd.trailIndexCapacity < strips || rd.trailIndexPoints != points){
            if (rd.trailIndexCapacity > 0)
                rd.trailIndices.destroyBuffer();
            std::vector<uint32_t> indices;
            indices.reserve((size_t)strips * (points - 1) * 6);
            for (uint32_t s = 0; s < strips; s++){
                const uint32_t base = s * points * 2;
                for (uint32_t k = 0; k + 1 < points; k++){
                    const uint32_t a = base + k * 2;
                    indices.insert(indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
                }
            }
            JE_GPU_ALLOC_SCOPE(Particles, "Trail strips");
            if (!rd.trailIndices.createBuffer((unsigned int)(indices.size() * sizeof(uint32_t)), indices.data(), BufferType::INDEX_BUFFER, BufferUsage::IMMUTABLE))
                return false;
            rd.trailIndexCapacity = strips;
            rd.trailIndexPoints = points;
        }
        render.beginLoad(PrimitiveType::TRIANGLES);
        render.setShader(rd.trailShader.get());
        render.setIndex(&rd.trailIndices, AttributeDataType::UNSIGNED_INT, 0);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEPOSITION), source, 3, AttributeDataType::FLOAT, stride, 0, false, false);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEVELOCITY), source, 4, AttributeDataType::HALF, stride, 12, false, false);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLECOLOR), source, 4, AttributeDataType::UNSIGNED_BYTE, stride, 20, true, false);
        render.addAttribute(shaderData.getAttrIndex(AttributeType::PARTICLEROTATIONFRAME), source, 2, AttributeDataType::UNSIGNED_SHORT, stride, 24, true, false);
        if (!bindCommon(render, shaderData, rd.trailSlots, true))
            return false;
        // trails never write depth: they cross themselves
        RenderState trailState = renderState;
        trailState.depthWrite = false;
        trailState.faceCulling = false;
        if (!render.endLoad(pipelines, trailState, msaaPipelineSamples))
            return false;
    }

    rd.loaded = true;
    rd.needReload = false;
    rd.loadedKey = particleRenderKey(effect);
    // the records held for Hold Frames were packed for the objects this replaces
    rd.held.clear();
    return true;
}

void RenderSystem::setParticleSceneInputUser(Entity entity, uint32_t inputs){
    inputs &= ShaderRequire_SceneInputs;
    if (inputs){
        auto found = sceneInputParticles.find(entity);
        if (found != sceneInputParticles.end() && found->second == inputs)
            return;
        sceneInputParticles[entity] = inputs;
    }else if (sceneInputParticles.empty() || sceneInputParticles.erase(entity) == 0){
        return;
    }
    // the usage of every reader (setSceneInputUser adds the meshes' and the points')
    uint32_t usage = 0;
    for (const auto& user : sceneInputMeshes) usage |= user.second;
    for (const auto& user : sceneInputPoints) usage |= user.second;
    for (const auto& user : sceneInputParticles) usage |= user.second;
#if JASPERENGINE_VFX_ENABLED
    usage |= vfxSceneInputUsage;
#endif
    sceneInputUsage = usage;
}

void RenderSystem::updateParticleRenders(uint16_t pipelines){
    auto systems = scene->getComponentArray<ParticleSystemComponent>();
    if (systems->size() == 0){
        if (!sceneInputParticles.empty()){
            sceneInputParticles.clear();
            setParticleSceneInputUser(NULL_ENTITY, 0);
        }
        return;
    }
    for (size_t i = 0; i < systems->size(); i++){
        ParticleSystemComponent& particles = systems->getComponentFromIndex(i);
        const Entity entity = systems->getEntity(i);
        if (!particles.state || !particles.state->effect)
            continue;
        particles::ParticleRenderData& rd = particles.state->render;
        if (!rd.loaded || rd.needReload || rd.loadedKey != particleRenderKey(*particles.state->effect))
            loadParticles(entity, particles, pipelines);
        const particles::EmitterRuntime& runtime = particles.state->runtime;
        if ((runtime.childCount() > 0 || !rd.children.empty()) && updateParticleChildren(entity, runtime, rd, pipelines))
            setParticleSceneInputUser(entity, particleSceneInputs(rd));
    }
}

// ---------------------------------------------------------------- drawing

bool RenderSystem::isParticleRenderActive(Entity entity, uint32_t cullingMask) const{
    if (!scene->isEntityActiveInHierarchy(entity))
        return false;
#ifdef JASPERENGINE_EDITOR
    if (!passDrawsOverlays && isEditorOverlay(entity))
        return false;
    if (entity == passExcludedEntity)
        return false;
#endif
    return isLayerVisible(entity, cullingMask);
}

bool RenderSystem::particleBoundsVisible(const particles::ParticleSystemState& state, CameraComponent& camera){
    if (!state.hasBounds)
        return false;
    const AABB box(Vector3(state.boundsMin[0], state.boundsMin[1], state.boundsMin[2]), Vector3(state.boundsMax[0], state.boundsMax[1], state.boundsMax[2]));
    return isInsideCamera(camera, box);
}

void RenderSystem::queueParticleTree(Entity entity, ParticleSystemComponent& particles, const particles::EmitterRuntime& emitter, particles::ParticleRenderData& rd,
                                     Transform& transform, const CameraComponent& camera, const Transform& cameraTransform, bool root, uint32_t& order){
    // a child with nothing alive has nothing to draw
    if (root || emitter.isAlive()){
        Vector3 center = transform.worldPosition;
        if (emitter.hasBounds()){
            float lo[3], hi[3];
            emitter.bounds(lo, hi);
            center = matrixOf(emitter.simToWorld()) * Vector3((lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f);
        }
        TransparentRenderData data{TransparentRenderType::PARTICLES, entity, nullptr, nullptr, nullptr, nullptr, nullptr, &transform,
                                   transparentSortDistance(camera, cameraTransform, center), rd.sortPriority, order++};
        data.particles = &particles;
        data.emitter = &emitter;
        data.emitterRender = &rd;
        transparentQueue.push_back(data);
    }
    for (size_t c = 0; c < emitter.childCount() && c < rd.children.size(); c++){
        const particles::EmitterRuntime* child = emitter.child(c);
        if (child && child->effect() && rd.children[c])
            queueParticleTree(entity, particles, *child, *rd.children[c], transform, camera, cameraTransform, false, order);
    }
}

void RenderSystem::drawParticles(Entity entity, ParticleSystemComponent& particles, Transform& transform, CameraComponent& camera, Transform& camTransform, PipelineType pipType,
                                 const particles::EmitterRuntime* only, particles::ParticleRenderData* onlyRender){
    // the draws below are this GameObject's in the draw list (docs/specs/profiler-attribution.md R5)
    const DrawSourceScope drawSource(scene, entity);
    if (!particles.state || !particles.state->effect)
        return;
    particles::ParticleSystemState& state = *particles.state;
    particles::ParticleRenderData& rd = state.render;
    if (!rd.loaded || state.runtime.isPrewarming())
        return;
#if JASPERENGINE_PROFILER
    // (the editor's and the profiler's statistic: a release game reads no clock here)
    const auto start = std::chrono::steady_clock::now();
#endif
    bool hasParticles = false, hasTrails = false;
    drawablesOf(state.runtime, true, hasParticles, hasTrails);
    if (!hasParticles && !hasTrails)
        return;
    // culling by last frame's bounds (a system the cameras miss pauses, ParticleSubsystem)
    const bool boundsVisible = particleBoundsVisible(state, camera);
    if (!boundsVisible && !hasTrails)
        return;
    scene->getSystem<ParticleSubsystem>()->markVisible(entity);

    uint32_t drawn = 0;
    bool sorted = false;
    if (only){
        if (onlyRender->loaded && !only->isPrewarming())
            drawn = drawParticleEmitter(state, *only, *onlyRender, transform, camera, camTransform, pipType, boundsVisible, sorted);
    }else{
        drawParticleTree(state, state.runtime, rd, transform, camera, camTransform, pipType, boundsVisible, drawn, sorted);
    }

    state.drawnViews += drawn;
    // a tree draws as several queue items: a view counts once
    if (sorted){
        const uint64_t view = mix(mix(SystemRender::getFrameCount(), (uint64_t)(uintptr_t)&camera), (uint64_t)pipType);
        if (state.sortedViewKey != view){
            state.sortedViewKey = view;
            state.sortedViews++;
        }
    }
#if JASPERENGINE_PROFILER
    state.renderMicros += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
#endif
}

void RenderSystem::drawParticleTree(const particles::ParticleSystemState& state, const particles::EmitterRuntime& runtime, particles::ParticleRenderData& rd, Transform& transform,
                                    CameraComponent& camera, Transform& camTransform, PipelineType pipType, bool boundsVisible, uint32_t& drawn, bool& sorted){
    if (rd.loaded && !runtime.isPrewarming())
        drawn += drawParticleEmitter(state, runtime, rd, transform, camera, camTransform, pipType, boundsVisible, sorted);
    for (size_t c = 0; c < runtime.childCount() && c < rd.children.size(); c++){
        const particles::EmitterRuntime* child = runtime.child(c);
        if (child && child->effect() && rd.children[c])
            drawParticleTree(state, *child, *rd.children[c], transform, camera, camTransform, pipType, boundsVisible, drawn, sorted);
    }
}

uint32_t RenderSystem::drawParticleEmitter(const particles::ParticleSystemState& state, const particles::EmitterRuntime& runtime, particles::ParticleRenderData& rd, Transform& transform,
                                           CameraComponent& camera, Transform& camTransform, PipelineType pipType, bool boundsVisible, bool& sorted){
    const particles::CompiledEffect& effect = *runtime.effect();
    const particles::ParticleEffectDocument& d = effect.document;
    const particles::ParticleProgram& prog = effect.program;
    const particles::RenderParams& rp = prog.render;
    const particles::RendererModule& r = d.renderer;
    const bool analytic = prog.analytic && runtime.isAnalytic();
    const bool hasParticles = (analytic ? runtime.isAlive() : runtime.count() > 0) && r.renderMode != particles::RenderMode::None;
    const bool hasTrails = prog.trails.enabled;
    if ((!hasParticles || !boundsVisible) && !hasTrails)
        return 0;

    memory::Arena& arena = memory::frameArena().current();
    const Matrix4 simToWorld = matrixOf(runtime.simToWorld());
    const Matrix4 worldToSim = simToWorld.inverse();

    // the view in simulation space
    particles::RenderView view;
    const Vector3 eye = worldToSim * camTransform.worldPosition;
    view.position[0] = eye.x; view.position[1] = eye.y; view.position[2] = eye.z;
    Vector3 forward = -camera.worldDirection;
    forward = Vector3(worldToSim[0][0] * forward.x + worldToSim[1][0] * forward.y + worldToSim[2][0] * forward.z,
                      worldToSim[0][1] * forward.x + worldToSim[1][1] * forward.y + worldToSim[2][1] * forward.z,
                      worldToSim[0][2] * forward.x + worldToSim[1][2] * forward.y + worldToSim[2][2] * forward.z);
    if (forward.length() > 0.0f) forward.normalize();
    view.forward[0] = forward.x; view.forward[1] = forward.y; view.forward[2] = forward.z;
    if (rp.mesh && rp.meshAlignment != particles::MeshAlignment::Simulation && rp.meshAlignment != particles::MeshAlignment::Velocity){
        // the simulation space's rotation in the world: the emitter's (Local), or none (World)
        const Quaternion simRotation = prog.space == particles::SimulationSpace::Local ? transform.worldRotation : Quaternion();
        const Quaternion toSim = simRotation.inverse();
        const Vector3 up = toSim * (camTransform.worldRotation * Vector3(0.0f, 1.0f, 0.0f));
        view.up[0] = up.x; view.up[1] = up.y; view.up[2] = up.z;
        Quaternion align;
        switch (rp.meshAlignment){
            case particles::MeshAlignment::View: align = toSim * camTransform.worldRotation; break;
            case particles::MeshAlignment::World: align = toSim; break;
            case particles::MeshAlignment::Local: align = toSim * transform.worldRotation; break;
            default: break;
        }
        align.normalize();
        view.alignQuat[0] = align.x; view.alignQuat[1] = align.y; view.alignQuat[2] = align.z; view.alignQuat[3] = align.w;
    }
    view.sort = rp.sort != particles::SortMode::None && (rp.blend == particles::ParticleBlend::Alpha || rp.blend == particles::ParticleBlend::Premultiplied);
    if (d.lod.enabled && d.lod.maxDistance > 0.0f){
        const Vector3 center((state.boundsMin[0] + state.boundsMax[0]) * 0.5f, (state.boundsMin[1] + state.boundsMax[1]) * 0.5f,
                             (state.boundsMin[2] + state.boundsMax[2]) * 0.5f);
        const float t = std::min((center - camTransform.worldPosition).length() / d.lod.maxDistance, 1.0f);
        view.keep = std::clamp(d.lod.renderThinning.evaluate(t, 0.5f), 0.0f, 1.0f);
    }

    // the grid of a pixel particle (S49 R2): a Pixel Perfect Camera's is in the frame block; an
    // orthographic camera without one has 1 / PPU world units a base pixel; a perspective one
    // the screen's pixels at the emitter's depth (Wobble's scale only)
    const particles::PixelParams& pix = rp.pixel;
    float worldPerPixel = 1.0f / (float)std::max(Engine::getPixelsPerUnit(), 1);
    if (pix.active){
        const float heightUnits = std::fabs(camera.topClip - camera.bottomClip);
        if (passPixelSnap && passSnapGrid.height > 0.0f && camera.type != CameraType::CAMERA_PERSPECTIVE){
            worldPerPixel = heightUnits / passSnapGrid.height;
        }else if (camera.type == CameraType::CAMERA_PERSPECTIVE){
            const Vector3 centre((state.boundsMin[0] + state.boundsMax[0]) * 0.5f, (state.boundsMin[1] + state.boundsMax[1]) * 0.5f,
                                 (state.boundsMin[2] + state.boundsMax[2]) * 0.5f);
            const float depth = std::max((centre - camTransform.worldPosition).length(), 1.0e-3f);
            worldPerPixel = 2.0f * std::tan(camera.yfov * 0.5f) * depth / std::max(passResolution.y, 1.0f);
        }
        if (pix.wobble){
            const Vector3 right = camTransform.worldRotation * Vector3(1.0f, 0.0f, 0.0f) * worldPerPixel;
            const Vector3 up = camTransform.worldRotation * Vector3(0.0f, 1.0f, 0.0f) * worldPerPixel;
            auto toSim = [&](const Vector3& v, float out[3]){
                out[0] = worldToSim[0][0] * v.x + worldToSim[1][0] * v.y + worldToSim[2][0] * v.z;
                out[1] = worldToSim[0][1] * v.x + worldToSim[1][1] * v.y + worldToSim[2][1] * v.z;
                out[2] = worldToSim[0][2] * v.x + worldToSim[1][2] * v.y + worldToSim[2][2] * v.z;
            };
            toSim(right, view.pixelRight);
            toSim(up, view.pixelUp);
        }
    }

    // the uniform blocks
    alignas(16) unsigned char vsBlock[sizeof(vs_particles_params_t) + 2 * MAX_PARTICLE_LIGHTS * 16 + kMaxSpriteRects * 16 +
                                      sizeof(vs_particles_pixel_t) + sizeof(particles::AnalyticBlock)] = {};
    vs_particles_params_t& vs = *reinterpret_cast<vs_particles_params_t*>(vsBlock);
    vs.modelMatrix = simToWorld;
    const float sheetKind = rp.sheet == particles::SheetKind::Sprites ? 2.0f : (rp.sheet == particles::SheetKind::Grid ? 1.0f : 0.0f);
    // (a ring draws as the mesh it is)
    const particles::RenderMode shaderMode = r.renderMode == particles::RenderMode::Ring ? particles::RenderMode::Mesh : r.renderMode;
    vs.mode = Vector4((float)(int)shaderMode, rp.verticalEmitter ? 1.0f : 0.0f, (float)std::max<uint32_t>(rp.frameCount, 1u), sheetKind);
    vs.sheet = Vector4((float)std::max<uint32_t>(rp.tilesX, 1u), (float)std::max<uint32_t>(rp.tilesY, 1u), rp.meshAlignment == particles::MeshAlignment::Velocity ? 1.0f : 0.0f,
                       prog.trails.textureMode == particles::TrailTextureMode::Tile ? particles::kTrailTileRange : 1.0f);
    vs.stretch = Vector4(rp.cameraScale, rp.speedScale, rp.lengthScale, rp.freezeInView ? 1.0f : 0.0f);
    const bool perspective = camera.type == CameraType::CAMERA_PERSPECTIVE;
    const float viewHeight = perspective ? 2.0f * std::tan(camera.yfov * 0.5f) : std::fabs(camera.topClip - camera.bottomClip);
    vs.screenSize = Vector4(rp.minScreenSize, rp.maxScreenSize, perspective ? 1.0f : 0.0f, viewHeight);
    vs.cameraVelocity = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
    vs.tiling = r.textureTiling;
    vs.pivot = Vector4(rp.pivot[0], rp.pivot[1], rp.pivot[2], 0.0f);
    auto vsLights = [&](size_t offset){
        // the point and spot lights nearest the system, in range
        Vector4* positions = reinterpret_cast<Vector4*>(vsBlock + offset);
        Vector4* colors = positions + MAX_PARTICLE_LIGHTS;
        const Vector3 center((state.boundsMin[0] + state.boundsMax[0]) * 0.5f, (state.boundsMin[1] + state.boundsMax[1]) * 0.5f,
                             (state.boundsMin[2] + state.boundsMax[2]) * 0.5f);
        struct Near { float distance; Vector4 position; Vector4 color; };
        Near nearest[MAX_PARTICLE_LIGHTS];
        int found = 0;
        auto lights = scene->getComponentArray<LightComponent>();
        for (size_t i = 0; i < lights->size(); i++){
            const LightComponent& light = lights->getComponentFromIndex(i);
            const Entity lightEntity = lights->getEntity(i);
            if (light.type == LightType::DIRECTIONAL || light.resolvedIntensity <= 0.0f || !isLightActive(lightEntity, light))
                continue;
            const Transform* lt = scene->findComponent<Transform>(lightEntity);
            if (!lt)
                continue;
            const float range = light.range > 0.0f ? light.range : 1.0e4f;
            const float distance = (lt->worldPosition - center).length();
            if (distance > range + 0.5f * Vector3(state.boundsMax[0] - state.boundsMin[0], state.boundsMax[1] - state.boundsMin[1], state.boundsMax[2] - state.boundsMin[2]).length())
                continue;
            Near n{distance, Vector4(lt->worldPosition, range), Vector4(light.resolvedColor * (light.resolvedIntensity * light.effectValue), 1.0f)};  // S105 R5: the light effect
            int slot = found < MAX_PARTICLE_LIGHTS ? found++ : -1;
            if (slot < 0){
                int far = 0;
                for (int k = 1; k < MAX_PARTICLE_LIGHTS; k++){
                    if (nearest[k].distance > nearest[far].distance) far = k;
                }
                if (nearest[far].distance <= distance)
                    continue;
                slot = far;
            }
            nearest[slot] = n;
        }
        for (int k = 0; k < found; k++){
            positions[k] = nearest[k].position;
            colors[k] = nearest[k].color;
        }
    };

    fs_particles_params_t fs;
    // a billboard without a texture (nor a sheet over it) draws a soft disc unless it asks for squares
    const bool sheet = d.textureSheetAnimation.present && d.textureSheetAnimation.enabled;
    const bool disc = r.texture.empty() && r.untexturedShape == particles::UntexturedShape::Disc && !sheet;
    fs.blend = Vector4((float)(int)r.blend, disc ? 1.0f : 0.0f, 0.0f, 0.0f);
    const Vector3 emissionLinear = Color::sRGBToLinear(Vector3(r.emissionColor.x, r.emissionColor.y, r.emissionColor.z));
    fs.emissionColor = Vector4(emissionLinear, rd.emission.empty() ? 0.0f : 1.0f);
    fs.sixWay = Vector4((float)(int)r.sixWayLayout, r.sixWayContrast, 0.0f, 0.0f);
    vs_particles_pixel_t vsPixel{};
    if (pix.active){
        const float shape = pix.shapes ? (float)(int)pix.shape : -1.0f;
        vsPixel.pixel = Vector4(shape, pix.snap ? 1.0f : 0.0f, pix.pixelSizes ? 1.0f : 0.0f, pix.integerSize ? 1.0f : 0.0f);
        const bool onGrid = passPixelPerfect && passPixelPerfect->rotation == PixelRotation::ON_GRID;
        vsPixel.pixelGrid = Vector4(1.0f / (float)std::max(Engine::getPixelsPerUnit(), 1), onGrid ? 1.0f : 0.0f,
                                    camera.type == CameraType::CAMERA_PERSPECTIVE ? 1.0f : 0.0f, (float)pix.rotationSteps);
        vsPixel.pixelStreak = Vector4(pix.streakLengthScale, pix.streakMaxLength, (float)pix.streakWidth, 0.0f);
        fs.pixelFade = Vector4((float)(int)pix.fade, (float)pix.ditherSize, pix.ditherSpace == particles::DitherSpace::Particle ? 1.0f : 0.0f,
                               pix.secondary == particles::SecondaryColorMode::Color ? 1.0f : 0.0f);
        // positive offsets move toward the end of the ramp as it is read (after Reverse, R6)
        const float offset = (float)pix.secondaryOffset * (pix.ramp.rampReverse ? -1.0f : 1.0f);
        fs.pixelSecondary = Vector4(pix.secondaryColor[0], pix.secondaryColor[1], pix.secondaryColor[2], offset);
        fs.pixelShape = Vector4(shape, (float)pix.ringWidth, (float)pix.glowBands, (float)((pix.discRim ? 1 : 0) | (pix.dotShadeBottom ? 2 : 0)));
        fs.pixelStreak = Vector4(pix.streakHeadFraction, (float)pix.streakWidth, 0.0f, 0.0f);
        const uint32_t rampCount = (pix.rampSource && pix.ramp.kind == particles::GradientParam::Ramp) ? std::min<uint32_t>(pix.ramp.lutSize, particles::kMaxRampColors) : 0u;
        fs.pixelInfo = Vector4((float)rampCount, 0.0f, 0.0f, 0.0f);
        const uint32_t* bytes = rampCount ? prog.uints(pix.ramp.lut1) : nullptr;
        for (uint32_t k = 0; k < rampCount; k++){
            const uint32_t c = bytes[k];
            fs.pixelRamp[k] = Vector4((float)(c & 255u) / 255.0f, (float)((c >> 8) & 255u) / 255.0f, (float)((c >> 16) & 255u) / 255.0f,
                                      (float)(c >> 24) / 255.0f);
        }
    }

    auto applyBlocks = [&](ObjectRender& render, particles::ParticleRenderData::Slots& slots, uint64_t properties){
        size_t size = sizeof(vs_particles_params_t);
        if (properties & ((1u << 5) | (1u << 6))){        // 'Lit', 'Sxw'
            vsLights(size);
            size += 2 * MAX_PARTICLE_LIGHTS * 16;
        }
        if (properties & (1u << 0)){                      // 'Tex': the sprite rects
            Vector4* rects = reinterpret_cast<Vector4*>(vsBlock + size);
            if (rp.sheet == particles::SheetKind::Sprites && rp.spriteCount > 0){
                const float* source = reinterpret_cast<const float*>(reinterpret_cast<const unsigned char*>(prog.pool.data()) + rp.sprites);
                for (uint32_t k = 0; k < std::min<uint32_t>(rp.spriteCount, kMaxSpriteRects); k++)
                    rects[k] = Vector4(source[k * 4], source[k * 4 + 1], source[k * 4 + 2], source[k * 4 + 3]);
            }
            size += kMaxSpriteRects * 16;
        }
        if (properties & (1u << 12)){                     // 'Pxl'
            std::memcpy(vsBlock + size, &vsPixel, sizeof(vsPixel));
            size += sizeof(vsPixel);
        }
        if (properties & (1u << 13)){                     // 'Ana': this frame's time and forces
            std::memcpy(vsBlock + size, &runtime.analytic()->block, sizeof(particles::AnalyticBlock));
            size += sizeof(particles::AnalyticBlock);
        }
        render.applyUniformBlock(slots.vsParams, (unsigned int)size, vsBlock);
        if ((properties & (1u << 15)) && slots.vsPath != -1){     // 'Pth': the bound path (VFX R11)
            particles::PathBlock pathBlock = runtime.analytic()->path;
            render.applyUniformBlock(slots.vsPath, (unsigned int)sizeof(pathBlock), &pathBlock);
        }
        render.applyUniformBlock(slots.fsParams, (properties & (1u << 12)) ? (unsigned int)sizeof(fs) : (unsigned int)kFsParticlesBaseSize, &fs);
        if (slots.fsShadowData != -1){
            render.applyUniformBlock(slots.fsShadowData, sizeof(fs_shadow_data_t), &ps().fs_shadow_data);
            const CameraShadows& shadows = ps();
            TextureRender* atlas = shadows.projectiveAtlas ? &shadows.projectiveAtlas->getDepthTexture()
                                                           : (hasShadowAtlas ? &shadowAtlasFramebuffer.getDepthTexture() : &emptyShadowDepth);
            render.addTexture(slots.shadowAtlasSlot, ShaderStageType::FRAGMENT, atlas);
        }
        applyCustomBlock(render, slots.customVS, frameTime, frameSceneTime, passResolution);
        applyCustomBlock(render, slots.customFS, frameTime, frameSceneTime, passResolution);
        applyFrameBlock(render, slots.bindings);
        applySceneInputs(render, slots.bindings);
    };

    uint32_t drawn = 0;
    if (hasParticles && analytic && boundsVisible){
        // one draw of every slot: the vertex stage computes each particle (S49 R15, R28)
        ObjectRender& render = rd.quads;
        if (render.beginDraw(pipType)){
            applyBlocks(render, rd.quadSlots, rd.properties);
            render.draw(0, 6, runtime.analytic()->slotCount);
            drawn++;
        }
    }else if (hasParticles && boundsVisible){
        particles::PackResult pack;
        if (pix.holdFrameRate > 0.0f && !rp.customData){
            // Hold Frames (S49 R5): packed only when the emitter's time crosses a step; between
            // steps the step's records are drawn again (one pack per view)
            pack = rd.held.of((uint64_t)(uintptr_t)&camera).get(runtime, view, arena, &jobs::system(), pix.holdFrameRate);
        }else{
            pack = particles::ParticleRenderPrep::pack(runtime, view, arena, &jobs::system());
        }
        if (pack.count > 0){
            BufferRender* instanceBuffer = nullptr;
            size_t instanceOffset = 0;
            BufferRender* customBuffer = nullptr;
            size_t customOffset = 0;
            bool streamed = appendParticleStream(particleInstanceStream, pack.instances, sizeof(particles::ParticleInstance) * pack.count, instanceBuffer, instanceOffset);
            if (streamed && rp.customData)
                streamed = appendParticleStream(particleCustomStream, pack.custom, sizeof(particles::ParticleCustomInstance) * pack.count, customBuffer, customOffset);
            if (streamed && rp.mesh){
                BufferRender* rotationBuffer = nullptr;
                size_t rotationOffset = 0;
                if (appendParticleStream(particleRotationStream, pack.mesh, sizeof(particles::ParticleMeshInstance) * pack.count, rotationBuffer, rotationOffset)){
                    for (uint32_t m = 0; m < rd.meshCount; m++){
                        if (pack.meshCount[m] == 0)
                            continue;
                        ObjectRender& render = rd.meshes[m];
                        if (!render.beginDraw(pipType))
                            continue;
                        render.replaceVertexBuffer(&particleInstancePlaceholder, instanceBuffer, instanceOffset + (size_t)pack.meshFirst[m] * sizeof(particles::ParticleInstance));
                        render.replaceVertexBuffer(&particleRotationPlaceholder, rotationBuffer, rotationOffset + (size_t)pack.meshFirst[m] * sizeof(particles::ParticleMeshInstance));
                        if (customBuffer)
                            render.replaceVertexBuffer(&particleCustomPlaceholder, customBuffer, customOffset + (size_t)pack.meshFirst[m] * sizeof(particles::ParticleCustomInstance));
                        applyBlocks(render, rd.meshSlots, rd.meshProperties);
                        render.draw(0, rd.meshBuffers[m].indexCount, pack.meshCount[m]);
                        drawn++;
                    }
                }
            }else if (streamed){
                ObjectRender& render = rd.quads;
                BufferRender* pixelBuffer = nullptr;
                size_t pixelOffset = 0;
                // Render Mode Pixel reads its record per instance (loadParticleEmitter): without the
                // stream it would read pack.count records past the 64-byte placeholder, so a refused
                // one (the frame's stream budget, a buffer not made) draws nothing, as the instances'
                const bool pixelStreamed = !rp.pixel.needsStream() ||
                    (pack.pixel && appendParticleStream(particlePixelStream, pack.pixel, sizeof(particles::ParticlePixelInstance) * pack.count,
                                                        pixelBuffer, pixelOffset));
                if (pixelStreamed && render.beginDraw(pipType)){
                    render.replaceVertexBuffer(&particleInstancePlaceholder, instanceBuffer, instanceOffset);
                    if (customBuffer)
                        render.replaceVertexBuffer(&particleCustomPlaceholder, customBuffer, customOffset);
                    if (pixelBuffer)
                        render.replaceVertexBuffer(&particlePixelPlaceholder, pixelBuffer, pixelOffset);
                    applyBlocks(render, rd.quadSlots, rd.properties);
                    render.draw(0, 6, pack.count);
                    drawn++;
                }
            }
        }
    }

    if (hasTrails){
        const particles::TrailPack trails = particles::ParticleRenderPrep::packTrails(runtime, arena);
        // the triangles cover one strip of up to their points, or strips of exactly that many
        const bool fits = trails.strips <= rd.trailIndexCapacity &&
                          (trails.strips == 1 ? trails.pointsPerStrip <= rd.trailIndexPoints : trails.pointsPerStrip == rd.trailIndexPoints);
        if (trails.strips > 0 && fits){
            BufferRender* trailBuffer = nullptr;
            size_t trailOffset = 0;
            const size_t bytes = sizeof(particles::TrailVertex) * (size_t)trails.strips * trails.pointsPerStrip * 2;
            ObjectRender& render = rd.trails;
            if (appendParticleStream(particleTrailStream, trails.vertices, bytes, trailBuffer, trailOffset) && render.beginDraw(pipType)){
                render.replaceVertexBuffer(&particleTrailPlaceholder, trailBuffer, trailOffset);
                vs.pivot = Vector4(rp.pivot[0], rp.pivot[1], rp.pivot[2], trails.worldSpace ? 1.0f : 0.0f);
                applyBlocks(render, rd.trailSlots, rd.trailProperties);
                render.draw(0, trails.strips * (trails.pointsPerStrip - 1) * 6, 1);
                drawn++;
            }
        }else if (trails.strips > 0){
            // more rings than the index buffer was made for: it grows on the next load
            rd.needReload = true;
        }
    }

    if (view.sort && drawn > 0)
        sorted = true;
    return drawn;
}

// ---------------------------------------------------------------- Visual Effects' emitters

#if JASPERENGINE_VFX_ENABLED

bool RenderSystem::loadVfxParticles(particles::ParticleSystemState& state){
    if (!state.effect)
        return false;
    // the pipelines of this update (the ones the scene's own particle systems load with)
    const uint16_t pipelines = vfxPipelines != 0 ? vfxPipelines : getScenePipelines();
    particles::ParticleRenderData& rd = state.render;
    if (!rd.loaded || rd.needReload || rd.loadedKey != particleRenderKey(*state.effect))
        loadParticleEmitter(NULL_ENTITY, state.runtime, *state.effect, rd, pipelines);
    if (state.runtime.childCount() > 0 || !rd.children.empty())
        updateParticleChildren(NULL_ENTITY, state.runtime, rd, pipelines);
    return rd.loaded;
}

uint32_t RenderSystem::drawVfxEmitter(particles::ParticleSystemState& state, Transform& layerTransform, CameraComponent& camera, Transform& camTransform,
                                      PipelineType pipType){
    if (!loadVfxParticles(state) || state.runtime.isPrewarming())
        return 0;
    bool hasParticles = false, hasTrails = false;
    drawablesOf(state.runtime, true, hasParticles, hasTrails);
    if (!hasParticles && !hasTrails)
        return 0;
    // the instance's item was culled by its bounds already: state bounds its owner never set
    // keep it drawn
    const bool boundsVisible = !state.hasBounds || particleBoundsVisible(state, camera);
    if (!boundsVisible && !hasTrails)
        return 0;
    uint32_t drawn = 0;
    bool sorted = false;
    drawParticleTree(state, state.runtime, state.render, layerTransform, camera, camTransform, pipType, boundsVisible, drawn, sorted);
    state.drawnViews += drawn;
    return drawn;
}

void RenderSystem::releaseVfxParticles(particles::ParticleSystemState& state){
    destroyParticleRender(state.render);
}

uint32_t RenderSystem::getVfxParticleSceneInputs(const particles::ParticleSystemState& state){
    return particleSceneInputs(state.render);
}

#endif // JASPERENGINE_VFX_ENABLED
