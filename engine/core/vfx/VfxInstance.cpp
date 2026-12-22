// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vfx/VfxInstance.h"

#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "device/Device.h"
#include "math/Quaternion.h"
#include "particles/EmitterRuntime.h"
#include "render/ShaderRender.h"
#include "particles/ParticlePath.h"
#include "shader/ShaderManifest.h"
#include "spline/SplineData.h"
#include "subsystem/ParticleSystemState.h"
#include "subsystem/RenderSystem.h"
#include "texture/Texture.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxGeometry.h"
#include "vfx/VfxRamp.h"
#include "vfx/VfxRandom.h"
#include "vfx/VfxTitleSource.h"
#include "vfx/VfxVideoSource.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace {

    constexpr float kVfxiDegrees = 3.14159265358979f / 180.0f;
    // a channel of the instance seed's hash that only the emitters use
    constexpr uint32_t kVfxiEmitterChannel = 0x5eedu;
    constexpr size_t kVfxiMaxMarkers = 64;

    Vector3 vfxiColumn(const Matrix4& m, unsigned int i){
        const Vector4 c = m.column(i);
        return Vector3(c.x, c.y, c.z);
    }

    Vector3 vfxiCross(const Vector3& a, const Vector3& b){
        return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }

    float vfxiDot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Vector3 vfxiNormalized(const Vector3& v, const Vector3& fallback){
        const float length = std::sqrt(vfxiDot(v, v));
        return length > 1e-8f ? v * (1.0f / length) : fallback;
    }

    // the cube root of the volume a matrix scales by (an instance's uniform scale)
    float vfxiMeanScale(const Matrix4& m){
        return std::cbrt(std::fabs(vfxiDot(vfxiColumn(m, 0), vfxiCross(vfxiColumn(m, 1), vfxiColumn(m, 2)))));
    }

    Matrix4 vfxiColumns(const Vector3& x, const Vector3& y, const Vector3& z, const Vector3& translation){
        Matrix4 m;
        m.setColumn(0, Vector4(x, 0.0f));
        m.setColumn(1, Vector4(y, 0.0f));
        m.setColumn(2, Vector4(z, 0.0f));
        m.setColumn(3, Vector4(translation, 1.0f));
        return m;
    }

    // The rotation turning unit `from` onto unit `to` the shortest way, applied to v
    // (Rodrigues with k = from x to, c = from . to; a half turn about any perpendicular when they
    // are opposite)
    Vector3 vfxiTurn(const Vector3& from, const Vector3& to, const Vector3& v){
        const float c = vfxiDot(from, to);
        if (c > 1.0f - 1e-6f)
            return v;
        if (c < -1.0f + 1e-6f){
            const Vector3 axis = vfxiNormalized(vfxiCross(from, std::fabs(from.y) < 0.9f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f)),
                                                Vector3(0.0f, 0.0f, 1.0f));
            return axis * (2.0f * vfxiDot(axis, v)) - v;
        }
        const Vector3 k = vfxiCross(from, to);
        return v * c + vfxiCross(k, v) + k * (vfxiDot(k, v) / (1.0f + c));
    }

    // The shape module's place in the emitter, as ParticleCompiler builds it: translation, the
    // Euler turn (Ry Rx Rz, degrees), scale
    Matrix4 vfxiShapeMatrix(const particles::ShapeModule& shape){
        const float x = shape.rotation.x * kVfxiDegrees;
        const float y = shape.rotation.y * kVfxiDegrees;
        const float z = shape.rotation.z * kVfxiDegrees;
        const float cx = std::cos(x), sx = std::sin(x), cy = std::cos(y), sy = std::sin(y), cz = std::cos(z), sz = std::sin(z);
        const Vector3 c0(cy * cz + sy * sx * sz, cx * sz, -sy * cz + cy * sx * sz);
        const Vector3 c1(-cy * sz + sy * sx * cz, cx * cz, sy * sz + cy * sx * cz);
        const Vector3 c2(sy * cx, -sx, cy * cx);
        return vfxiColumns(c0 * shape.scale.x, c1 * shape.scale.y, c2 * shape.scale.z, shape.position);
    }

    // RenderSystem::destroyParticleRender's work, which needs no system: an instance frees its
    // emitters' GPU objects wherever it goes
    void vfxiReleaseParticleRender(particles::ParticleRenderData& rd){
        if (rd.loaded){
            rd.quads.destroy();
            for (ObjectRender& m : rd.meshes)
                m.destroy();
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
                vfxiReleaseParticleRender(*child);
        }
        rd.children.clear();
    }

    // an emitter's particles and its children's, each in its own simulation space, into a world
    // box (ParticleSubsystem's addEmitterBounds)
    void vfxiEmitterBounds(const particles::EmitterRuntime& emitter, float lo[3], float hi[3], bool& any){
        if (emitter.hasBounds()){
            float simLo[3], simHi[3];
            emitter.bounds(simLo, simHi);
            const float* m = emitter.simToWorld();
            for (int corner = 0; corner < 8; corner++){
                const float p[3] = {(corner & 1) ? simHi[0] : simLo[0], (corner & 2) ? simHi[1] : simLo[1], (corner & 4) ? simHi[2] : simLo[2]};
                for (int k = 0; k < 3; k++){
                    const float w = m[k] * p[0] + m[4 + k] * p[1] + m[8 + k] * p[2] + m[12 + k];
                    lo[k] = std::min(lo[k], w);
                    hi[k] = std::max(hi[k], w);
                }
            }
            any = true;
        }
        for (size_t c = 0; c < emitter.childCount(); c++){
            if (const particles::EmitterRuntime* child = emitter.child(c))
                vfxiEmitterBounds(*child, lo, hi, any);
        }
    }

    // ---------------------------------------------------------------- per-layer state

    // a Particles layer's emitter, owned by the instance as a sub-emitter child is by its parent
    struct VfxiEmitter {
        particles::ParticleSystemState state;
        // the layer's place: Mesh render mode alignment and the fallback sort centre
        Transform place;
        // the emitter time it was driven to (-1: not started)
        double clock = -1.0;
        // the time below a whole tick an exact run left over
        double carry = 0.0;
        bool stopped = false;
        bool hasPath = false;
        particles::ParticlePath path;
        // the gradient override its Color Role was compiled with (an instance's exposed gradient)
        bool ownColor = false;

        ~VfxiEmitter(){
            vfxiReleaseParticleRender(state.render);
        }
    };

    // live particles an emitter's draw left out because its render is still being made (a shader
    // variant compiling); one whose shader failed is not made later
    bool vfxiEmitterLoading(const VfxiEmitter& emitter){
        const auto& render = emitter.state.render;
        if (render.loaded || (render.shader && render.shader->isFailed()))
            return false;
        const particles::EmitterRuntime& runtime = emitter.state.runtime;
        return (runtime.isAnalytic() ? runtime.analyticAlive() : runtime.totalCount()) > 0;
    }

    struct VfxiLayer {
        bool hidden = false;
        // something to draw this frame (set by update)
        bool prepared = false;
        // the last draw left its live particles out: their render was still being made
        bool emitterLoading = false;
        bool shakeLive = false;
        std::unique_ptr<vfx::SurfaceLayerGpu> surface;     // Mesh, Occluder, Media, Lettering
        std::unique_ptr<vfx::RibbonLayerGpu> ribbon;
        std::unique_ptr<VfxiEmitter> emitter;
        // the asset's emitter the layer was bound from: a hot reload of its .particles replaces it
        std::shared_ptr<const particles::CompiledEffect> emitterSource;
        vfx::SurfaceDraw surfaceDraw;
        vfx::RibbonDraw ribbonDraw;
        vfx::CardDraw cardDraw;
        vfx::OccluderDraw occluderDraw;
        // Lettering: the card before the title's aspect and pose
        Matrix4 letteringWorld;
        float letteringTime = 0.0f;
        float letteringOpacity = 0.0f;
        bool letteringScreen = false;
        // Lettering: this instance's title (R16: its own Realtime render when the bake cannot
        // answer), made the first time the layer is live
        std::unique_ptr<vfx::VfxTitleSource> title;
        // a video Media layer: this instance's video at this instance's time (R20, R49), let go
        // after a while not live
        std::unique_ptr<vfx::VfxVideoSource> video;
        vfx::VfxVideoHold videoHold;
    };

    // a path binding (R29), kept by path id across document revisions
    struct VfxiBinding {
        enum class Mode : uint8_t { None, Endpoints, Spline };
        std::string id;
        Mode mode = Mode::None;
        Vector3 from;
        Vector3 to;
        // Spline: the given spline's table, world space (built once per setPathSpline, so moving
        // the instance only maps it again into storage the table already has)
        vfx::CompiledPath world;
        vfx::CompiledPath table;
        bool dirty = true;
        Matrix4 builtWith;
    };

    struct VfxiNamedValue {
        std::string name;
        vfx::ExposedOverride value;
    };

    struct VfxiNamedGradient {
        std::string name;
        Gradient gradient;
    };

    // The SurfaceUniforms of a frame as the renderer's draw takes them (the textures and features
    // are bound at the draw, after the asset's patterns are resolved)
    void vfxiSurface(const vfx::SurfaceUniforms& s, float visibility, vfx::SurfaceDrawParams& out){
        out.tiling = s.tiling;
        // whole tiles of a tileable pattern change nothing: kept small for the GPU's precision
        out.scroll = Vector2(s.scrollOffset.x - std::floor(s.scrollOffset.x), s.scrollOffset.y - std::floor(s.scrollOffset.y));
        out.contrast = s.contrast;
        out.skew = s.skew;
        out.distortion = s.distortion;
        out.distortionTiling = s.distortionTiling;
        out.distortionScroll = Vector2(s.distortionScrollOffset.x - std::floor(s.distortionScrollOffset.x),
                                       s.distortionScrollOffset.y - std::floor(s.distortionScrollOffset.y));
        out.cutoff = s.cutoff;
        out.fill = s.fill;
        out.softness = s.softness;
        out.edgeBoost = s.edgeBoost;
        out.edgeWidth = s.edgeWidth;
        out.core = s.core;
        out.coreThreshold = s.coreThreshold;
        out.bands = s.bands;
        out.gradientSource = s.gradientSource;
        out.additive = s.additive;
        out.intensity = s.intensity;
        out.softIntersection = s.softIntersection;
        out.opacity = 1.0f;
        out.visibility = visibility;
        out.life = s.u;
        out.rampRow = s.rampRow;
    }

    // ---------------------------------------------------------------- the instance

    class VfxInstanceImpl final : public vfx::VfxInstance {
    public:
        VfxInstanceImpl() = default;
        ~VfxInstanceImpl() override = default;

        void setEffect(std::shared_ptr<vfx::VfxEffectAsset> next) override{
            effectAsset = std::move(next);
            data = dynamic_cast<vfx::VfxEffectData*>(effectAsset.get());
            boundRevision = 0;
            layerStates.clear();
            restartClock();
            if (data)
                bind();
        }

        const std::shared_ptr<vfx::VfxEffectAsset>& effect() const override{
            return effectAsset;
        }

        void setTransform(const Matrix4& world) override{
            worldTransform = world;
        }

        void setSeed(uint32_t value) override{
            if (seedGiven && seedNumber == value)
                return;
            seedGiven = true;
            seedNumber = value;
            // the emitters' streams are the seed's: they start over at the current time
            for (VfxiLayer& layer : layerStates)
                resetEmitter(layer);
        }

        uint32_t seed() const override{
            if (seedGiven)
                return seedNumber;
            return data ? data->compiled().seed : 1u;
        }

        void setLoop(vfx::LoopMode mode) override{
            loopMode = mode;
        }

        void setRenderMode(vfx::RenderMode mode) override{
            renderModeAsked = mode;
        }

        vfx::RenderMode resolvedRenderMode() const override{
            if (!data || !data->hasCurrentBake())
                return vfx::RenderMode::Live;
            if (renderModeAsked == vfx::RenderMode::Baked)
                return vfx::RenderMode::Baked;
            if (renderModeAsked == vfx::RenderMode::Auto && Device::isTierApplied() && Device::getTier() == DeviceTier::Low)
                return vfx::RenderMode::Baked;
            return vfx::RenderMode::Live;
        }

        void setTime(double seconds) override{
            clockSeconds = std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0;
            seekPending = true;
        }

        double time() const override{
            return clockSeconds;
        }

        double duration() const override{
            return data ? (double)data->compiled().duration : 0.0;
        }

        void restart() override{
            restartClock();
            for (VfxiLayer& layer : layerStates){
                layer.shakeLive = false;
                resetEmitter(layer);
            }
        }

        bool finished() const override{
            if (!data)
                return true;
            if (loops())
                return false;
            double end = duration();
            if (bakedNow){
                if (const vfx::BakedSheet* sheet = data->bakedSheet())
                    end = std::max(end, sheet->duration());
            }
            if (clockSeconds < end)
                return false;
            for (const VfxiLayer& layer : layerStates){
                if (layer.emitter && layer.emitter->clock >= 0.0 && layer.emitter->state.runtime.isAlive())
                    return false;
            }
            return true;
        }

        bool setFloat(std::string_view name, float value) override{
            vfx::ExposedOverride given;
            given.set = true;
            given.value = value;
            return setExposed(name, vfx::ExposedType::Float, given);
        }

        bool setColor(std::string_view name, const Vector4& rgba) override{
            vfx::ExposedOverride given;
            given.set = true;
            given.color = rgba;
            return setExposed(name, vfx::ExposedType::Color, given);
        }

        bool setGradient(std::string_view name, const Gradient& gradient) override{
            if (!data)
                return false;
            const vfx::CompiledEffect& compiled = data->compiled();
            const int32_t index = compiled.findExposed(name);
            if (index < 0 || compiled.exposed[(size_t)index].type != vfx::ExposedType::Gradient || compiled.exposed[(size_t)index].roleIndex < 0)
                return false;
            bool found = false;
            for (VfxiNamedGradient& named : namedGradients){
                if (named.name == name){
                    named.gradient = gradient;
                    found = true;
                }
            }
            if (!found)
                namedGradients.push_back(VfxiNamedGradient{std::string(name), gradient});
            applyGradients();
            return true;
        }

        void clearOverrides() override{
            namedValues.clear();
            namedGradients.clear();
            std::fill(overrides.begin(), overrides.end(), vfx::ExposedOverride());
            applyGradients();
        }

        bool setPathEndpoints(std::string_view pathId, const Vector3& from, const Vector3& to) override{
            VfxiBinding* binding = bindingFor(pathId);
            if (!binding)
                return false;
            binding->mode = VfxiBinding::Mode::Endpoints;
            binding->from = from;
            binding->to = to;
            binding->dirty = true;
            return true;
        }

        bool setPathSpline(std::string_view pathId, const spline::SplineData& world) override{
            VfxiBinding* binding = bindingFor(pathId);
            if (!binding)
                return false;
            binding->mode = VfxiBinding::Mode::Spline;
            vfx::buildPathTable(world, binding->world);
            binding->dirty = true;
            return true;
        }

        bool clearPath(std::string_view pathId) override{
            if (!data || data->compiled().findPath(pathId) < 0)
                return false;
            // kept with no mode: a recycled spawn or a moving spline binds the same id again into
            // the storage it already has
            for (VfxiBinding& binding : bindings){
                if (binding.id == pathId){
                    binding.mode = VfxiBinding::Mode::None;
                    binding.dirty = true;
                }
            }
            return true;
        }

        void update(const vfx::VfxUpdate& step) override{
            // last update's starts go back to the spares with their curve and string storage
            for (vfx::VfxShakeStart& done : shakeStarts)
                shakeSpare.push_back(std::move(done));
            shakeStarts.clear();
            markerEvents.clear();
            anyPrepared = false;
            screenLettering = false;
            sceneInputs = 0;
            preparedBounds = vfx::VfxBounds();
            if (!data){
                bakedNow = false;
                return;
            }
            if (data->revision() != boundRevision)
                bind();
            data->refreshEmitters();
            const vfx::CompiledEffect& compiled = data->compiled();
            const bool loop = loops();

            // the clock (R2, R4, R26): a seek takes the frame and fires nothing (R33)
            const double previous = lastClock;
            const bool seeked = seekPending;
            seekPending = false;
            if (!seeked && step.dt > 0.0 && std::isfinite(step.dt))
                clockSeconds += step.dt;
            const bool forward = clockSeconds > previous;
            if (!seeked && forward){
                const size_t crossed = vfx::markersCrossed(compiled, (float)previous, (float)clockSeconds, loop, markerScratch);
                for (size_t k = 0; k < crossed; k++){
                    const vfx::CompiledMarker& marker = compiled.markers[markerScratch[k]];
                    vfx::VfxMarkerEvent event;
                    event.name = marker.id;
                    event.time = marker.time;
                    event.sound = marker.sound;
                    markerEvents.push_back(std::move(event));
                }
            }
            lastClock = clockSeconds;

            // the frame (a pure function of the context: R2, R23)
            refreshBindings();
            evalContext.time = (float)clockSeconds;
            evalContext.seed = seed();
            evalContext.loop = (int8_t)(loop ? 1 : 0);
            evalContext.cameraPosition = step.cameraPosition;
            evalContext.cameraForward = step.cameraForward;
            evalContext.cameraUp = step.cameraUp;
            evalContext.cameraRight = step.cameraRight;
            evalContext.viewProjection = step.viewProjection;
            evalContext.viewportAspect = step.viewportAspect;
            evalContext.transform = worldTransform;
            evalContext.overrides = std::span<const vfx::ExposedOverride>(overrides.data(), overrides.size());
            evalContext.paths = std::span<const vfx::CompiledPath* const>(pathTable.data(), pathTable.size());
            vfx::evaluate(compiled, evalContext, frameState);

            bakedNow = resolvedRenderMode() == vfx::RenderMode::Baked;
            std::vector<vfx::VfxLayerShared>& shared = data->layers();
            for (size_t i = 0; i < layerStates.size(); i++){
                VfxiLayer& layer = layerStates[i];
                const vfx::CompiledLayer& source = compiled.layers[i];
                const vfx::LayerFrame& f = frameState.layers[i];
                layer.prepared = false;
                const bool shown = !layer.hidden && (soloLayer < 0 || soloLayer == (int32_t)i) && !shared[i].skipped;
                switch (source.type){
                    case vfx::LayerType::Particles:
                        // refreshEmitters() replaced the layer's emitter (its .particles changed)
                        if (shared[i].emitter != layer.emitterSource)
                            bindEmitter(i);
                        // a Baked instance plays the sheet: its emitters are in it
                        if (!bakedNow)
                            driveEmitter(i, f, seeked, shown && step.visible);
                        break;
                    case vfx::LayerType::Screen:
                        // R26, R33: like a marker, a shake starts only on forward play, never on a
                        // seek into its window (the frame's previewOffset still shakes a scrub)
                        prepareScreen(i, f, step, shown, forward && !seeked);
                        break;
                    case vfx::LayerType::Overlay:
                        if (shown && f.live && step.screenEffects && step.submitScreen)
                            submitOverlay(f, step.flashScale);
                        break;
                    default:
                        // a video not live for a while is let go (opened again when it is)
                        if (layer.video && layer.videoHold.step(shown && f.live && !bakedNow))
                            layer.video.reset();
                        if (step.visible && shown && f.live)
                            prepareWorld(i, f);
                        break;
                }
            }
            if (bakedNow && step.visible)
                prepareBaked(step);
        }

        const vfx::FrameState& frame() const override{
            return frameState;
        }

        const std::vector<vfx::VfxShakeStart>& shakes() const override{
            return shakeStarts;
        }

        const std::vector<vfx::VfxMarkerEvent>& markers() const override{
            return markerEvents;
        }

        vfx::VfxBounds bounds() const override{
            return preparedBounds;
        }

        bool hasDraws() const override{
            return anyPrepared;
        }

        void fillQueueItem(vfx::VfxQueueItem& item) const override{
            item.drawable = const_cast<VfxInstanceImpl*>(this);
            item.bounds = AABB();
            // a screen-space Lettering draws for every camera: no bounds then
            if (!preparedBounds.empty && !screenLettering){
                item.bounds = AABB(preparedBounds.min, preparedBounds.max);
                item.sortPoint = (preparedBounds.min + preparedBounds.max) * 0.5f;
            }else{
                item.sortPoint = vfxiColumn(worldTransform, 3);
            }
            item.sceneInputs = sceneInputs;
        }

        uint32_t particleCount() const override{
            uint32_t count = 0;
            for (const VfxiLayer& layer : layerStates){
                if (!layer.emitter || layer.emitter->clock < 0.0)
                    continue;
                const particles::EmitterRuntime& runtime = layer.emitter->state.runtime;
                count += runtime.isAnalytic() ? runtime.analyticAlive() : runtime.totalCount();
            }
            return count;
        }

        uint64_t stateHash() const override{
            uint64_t hash = vfx::frameStateHash(frameState);
            const auto mix = [&hash](uint64_t value){
                for (int k = 0; k < 8; k++){
                    hash ^= (value >> (k * 8)) & 0xffu;
                    hash *= 1099511628211ull;
                }
            };
            for (const VfxiLayer& layer : layerStates){
                if (!layer.emitter || layer.emitter->clock < 0.0){
                    mix(0u);
                    continue;
                }
                // a Simulated emitter's particles; an Analytic one's state is its seed and time
                const particles::EmitterRuntime& runtime = layer.emitter->state.runtime;
                uint64_t clockBits = 0;
                std::memcpy(&clockBits, &layer.emitter->clock, sizeof(clockBits));
                mix(runtime.stateHash());
                mix(runtime.seedValue());
                mix(clockBits);
            }
            return hash;
        }

        void setSoloLayer(int32_t layer) override{
            soloLayer = layer;
        }

        void setLayerHidden(uint32_t layer, bool hidden) override{
            if (hiddenLayers.size() <= layer)
                hiddenLayers.resize((size_t)layer + 1, false);
            hiddenLayers[layer] = hidden;
            if (layer < layerStates.size())
                layerStates[layer].hidden = hidden;
        }

        void drawVfx(vfx::VfxDrawContext& context) override{
            for (VfxiLayer& layer : layerStates)
                layer.emitterLoading = false;
            // a document replaced since update() (an editor commit, a hot reload) has other
            // layers than the prepared ones: nothing draws until the next update rebinds
            if (!data || !anyPrepared || data->revision() != boundRevision)
                return;
            data->prepareDraw();
            const std::vector<vfx::VfxLayerShared>& shared = data->layers();
            vfx::RampTexture* ramp = useOwnRamp ? ownRamp.get() : &data->rampTexture();

            if (bakedNow && bakedLayer.geometry){
                bakedDraw.texture = data->bakedTexture();
                if (bakedDraw.texture)
                    context.drawCard(bakedLayer, bakedDraw);
            }
            // R19: the occluders first, so every other layer of the instance is hidden behind them
            for (size_t i = 0; i < layerStates.size(); i++){
                VfxiLayer& layer = layerStates[i];
                if (layer.prepared && layer.surface && data->compiled().layers[i].type == vfx::LayerType::Occluder)
                    context.drawOccluder(*layer.surface, layer.occluderDraw);
            }
            for (size_t i = 0; i < layerStates.size(); i++){
                VfxiLayer& layer = layerStates[i];
                if (!layer.prepared)
                    continue;
                const vfx::VfxLayerShared& s = shared[i];
                const vfx::CompiledLayer& source = data->compiled().layers[i];
                switch (source.type){
                    case vfx::LayerType::Ribbon:
                        bindSurface(s, ramp, layer.ribbonDraw.surface);
                        context.drawRibbon(*layer.ribbon, layer.ribbonDraw);
                        break;
                    case vfx::LayerType::Mesh:
                        bindSurface(s, ramp, layer.surfaceDraw.surface);
                        context.drawSurface(*layer.surface, layer.surfaceDraw);
                        break;
                    case vfx::LayerType::Media:
                        context.drawCard(*layer.surface, layer.cardDraw);
                        break;
                    case vfx::LayerType::Lettering:
                        drawLettering(context, layer, s, source);
                        break;
                    case vfx::LayerType::Particles:
                        if (layer.emitter)
                            layer.emitterLoading = context.drawEmitter(layer.emitter->state, layer.emitter->place) == 0 &&
                                                   vfxiEmitterLoading(*layer.emitter);
                        break;
                    default:
                        break;
                }
            }
        }

    private:
        bool loops() const{
            if (loopMode == vfx::LoopMode::On)
                return true;
            if (loopMode == vfx::LoopMode::Off)
                return false;
            return data && data->compiled().loop;
        }

        // back to 0: the next update advances from there (a marker at 0 fires), the emitters
        // starting over exactly
        void restartClock(){
            clockSeconds = 0.0;
            lastClock = 0.0;
            seekPending = false;
        }

        // the layers' per-instance state for the asset's current revision (once per revision)
        void bind(){
            boundRevision = data->revision();
            const vfx::CompiledEffect& compiled = data->compiled();
            const std::vector<vfx::VfxLayerShared>& shared = data->layers();
            layerStates.clear();
            layerStates.resize(compiled.layers.size());
            for (size_t i = 0; i < compiled.layers.size(); i++){
                VfxiLayer& layer = layerStates[i];
                layer.hidden = i < hiddenLayers.size() && hiddenLayers[i];
                switch (compiled.layers[i].type){
                    case vfx::LayerType::Ribbon:
                        layer.ribbon = std::make_unique<vfx::RibbonLayerGpu>();
                        break;
                    case vfx::LayerType::Mesh:
                    case vfx::LayerType::Occluder:
                    case vfx::LayerType::Media:
                    case vfx::LayerType::Lettering:
                        layer.surface = std::make_unique<vfx::SurfaceLayerGpu>();
                        layer.surface->geometry = shared[i].geometry;
                        break;
                    default:
                        break;
                }
            }
            bakedLayer.release();
            bakedLayer.geometry = data->cardGeometry();
            vfx::prepareFrameState(compiled, frameState);
            ribbonScratch.resize(compiled.maxRibbonVertices);
            stripScratch.reserve(compiled.maxRibbonVertices);
            shakeStarts.reserve(compiled.layers.size());
            shakeSpare.reserve(compiled.layers.size());
            markerEvents.reserve(std::min(compiled.markers.size(), kVfxiMaxMarkers));

            // the overrides set by name before this revision, where it still has them
            overrides.assign(compiled.exposed.size(), vfx::ExposedOverride());
            for (const VfxiNamedValue& named : namedValues){
                const int32_t index = compiled.findExposed(named.name);
                if (index >= 0)
                    overrides[(size_t)index] = named.value;
            }
            pathTable.assign(compiled.paths.size(), nullptr);
            for (VfxiBinding& binding : bindings)
                binding.dirty = true;
            applyGradients();
            for (size_t i = 0; i < layerStates.size(); i++){
                if (compiled.layers[i].type == vfx::LayerType::Particles)
                    bindEmitter(i);
            }
        }

        bool setExposed(std::string_view name, vfx::ExposedType type, const vfx::ExposedOverride& given){
            if (!data)
                return false;
            const vfx::CompiledEffect& compiled = data->compiled();
            const int32_t index = compiled.findExposed(name);
            if (index < 0 || compiled.exposed[(size_t)index].type != type)
                return false;
            bool found = false;
            for (VfxiNamedValue& named : namedValues){
                if (named.name == name){
                    named.value = given;
                    found = true;
                }
            }
            if (!found)
                namedValues.push_back(VfxiNamedValue{std::string(name), given});
            if ((size_t)index < overrides.size())
                overrides[(size_t)index] = given;
            return true;
        }

        // the gradient this instance gives a role (null: the asset's)
        const Gradient* roleOverride(int32_t roleIndex) const{
            if (!data || roleIndex < 0)
                return nullptr;
            const vfx::CompiledEffect& compiled = data->compiled();
            for (const VfxiNamedGradient& named : namedGradients){
                const int32_t index = compiled.findExposed(named.name);
                if (index >= 0 && compiled.exposed[(size_t)index].roleIndex == roleIndex)
                    return &named.gradient;
            }
            return nullptr;
        }

        // R8: an instance with a gradient override draws from its own copy of the atlas, the
        // role's rows rewritten; one without draws the asset's (one atlas per document, R50)
        void applyGradients(){
            if (!data)
                return;
            const vfx::CompiledEffect& compiled = data->compiled();
            // the own atlas is kept when unused: a recycled spawn given a gradient again reuses it
            useOwnRamp = !namedGradients.empty();
            if (useOwnRamp){
                ownPixels = data->rampPixels();
                for (const VfxiNamedGradient& named : namedGradients){
                    const int32_t index = compiled.findExposed(named.name);
                    if (index < 0 || compiled.exposed[(size_t)index].roleIndex < 0)
                        continue;
                    vfx::rewriteRampRole(compiled, compiled.roles[(size_t)compiled.exposed[(size_t)index].roleIndex].name, named.gradient, ownPixels);
                }
                if (!ownRamp)
                    ownRamp = std::make_unique<vfx::RampTexture>();
                ownRamp->setPixels((int)ownPixels.rows, ownPixels.pixels.data());
            }
            // a Particles layer's Color Role follows the role's gradient (compiled again only when
            // its gradient is this instance's own)
            for (size_t i = 0; i < layerStates.size(); i++){
                const vfx::CompiledLayer& layer = compiled.layers[i];
                if (layer.type != vfx::LayerType::Particles || layer.particles.colorRoleIndex < 0)
                    continue;
                const bool own = roleOverride(layer.particles.colorRoleIndex) != nullptr;
                if (own || (layerStates[i].emitter && layerStates[i].emitter->ownColor))
                    bindEmitter(i);
            }
        }

        // a Particles layer's emitter state for its compiled emitter, started over (R10)
        void bindEmitter(size_t index){
            VfxiLayer& layer = layerStates[index];
            const vfx::CompiledLayer& source = data->compiled().layers[index];
            const Gradient* role = roleOverride(source.particles.colorRoleIndex);
            layer.emitterSource = data->layers()[index].emitter;
            std::shared_ptr<const particles::CompiledEffect> compiled = data->compileEmitter(index, role);
            if (!compiled){
                layer.emitter.reset();
                return;
            }
            if (!layer.emitter)
                layer.emitter = std::make_unique<VfxiEmitter>();
            VfxiEmitter& e = *layer.emitter;
            vfxiReleaseParticleRender(e.state.render);
            e.state.effect = compiled;
            e.state.runtime.bind(compiled);
            e.state.runtime.bindSubEmitters([](const particles::SubEmitterEntry& entry){ return vfx::compileSubEmitter(entry); });
            e.state.render.needReload = true;
            e.ownColor = role != nullptr;
            e.hasPath = false;
            resetEmitter(layer);
        }

        // back to before its start: the next update runs it to the layer's emitter time. Its
        // particles go but the runtime is not reset here: driveEmitter's start resets it once
        // with the seed it then has (a reset rebuilds an Analytic program)
        void resetEmitter(VfxiLayer& layer){
            if (!layer.emitter)
                return;
            VfxiEmitter& e = *layer.emitter;
            e.clock = -1.0;
            e.carry = 0.0;
            e.stopped = false;
            e.state.runtime.stop(false);
            e.state.runtime.clear();
        }

        uint32_t emitterSeed(const vfx::CompiledLayer& layer) const{
            // R32 with R23: the instance seed and the layer's id, so layers never share a stream
            return vfx::hashBits(seed(), layer.idHash, 0u, kVfxiEmitterChannel);
        }

        // one stretch of emitter time: a seek runs whole ticks as a seek does (no events), a
        // frame advances as a particle system does (at most four ticks)
        void runEmitter(VfxiEmitter& e, const particles::EmitterInput& input, double seconds, bool exact){
            particles::EmitterRuntime& runtime = e.state.runtime;
            const particles::ParticleProgram* program = runtime.program();
            if (!program)
                return;
            if (seconds == 0.0 && runtime.isAnalytic()){
                // an Analytic emitter takes the frame's transform when it advances: at exactly its
                // start (nothing to run) its age-0 particles would draw where the runtime last was,
                // the origin on a fresh one (surge_cannon's determinism finding)
                runtime.advance(input, 0.0);
                return;
            }
            if (!(seconds > 0.0))
                return;
            if (!exact || runtime.isAnalytic()){
                // an Analytic emitter's time is its state: advancing is exact
                runtime.advance(input, seconds);
                return;
            }
            const double tick = program->tickRate > 0 ? 1.0 / program->tickRate : particles::kMaxVariableStep;
            double total = e.carry + seconds;
            const uint32_t ticks = (uint32_t)std::floor((total + tick * 1e-6) / tick);
            for (uint32_t k = 0; k < ticks; k++)
                runtime.seekStep(input, tick);
            total -= (double)ticks * tick;
            e.carry = std::max(0.0, total);
            runtime.settleSeek(e.carry, tick);
        }

        // R10, R11, R26: the layer's emitter at the layer's emitter time this frame
        void driveEmitter(size_t index, const vfx::LayerFrame& f, bool exact, bool show){
            VfxiLayer& layer = layerStates[index];
            if (!layer.emitter)
                return;
            VfxiEmitter& e = *layer.emitter;
            particles::EmitterRuntime& runtime = e.state.runtime;
            const particles::ParticleProgram* program = runtime.program();
            if (!program)
                return;
            const vfx::CompiledLayer& source = data->compiled().layers[index];
            const vfx::ParticlesFrame& p = f.particles;

            // the emitter sits at the layer's world matrix; its path in the shape's space (R7, R11)
            const float* world = f.world;
            std::memcpy(e.state.transform, world, sizeof(e.state.transform));
            Vector3 scale;
            f.world.decompose(e.place.worldPosition, scale, e.place.worldRotation);
            bindEmitterPath(e, f);

            particles::EmitterInput input;
            input.transform = e.state.transform;
            input.seed = emitterSeed(source);
            e.state.seed = input.seed;

            // R4: a Looping emitter runs on the effect's unwrapped clock, a one-shot one restarts
            // with a looping effect's wrap
            const double target = program->looping ? (double)p.emitterTime : (double)p.emitterTimeWrapped;
            if (target < 0.0){
                if (e.clock >= 0.0)
                    resetEmitter(layer);
                return;
            }
            bool run = exact;
            if (e.clock < 0.0 || target < e.clock - 1e-6){
                // started, or a backward seek: from zero (R26: a Simulated emitter re-simulates).
                // One reset: play() resets a stopped runtime itself, and a stop first makes play()
                // start the emission again (and its prewarm) on a runtime that was emitting
                if (runtime.state() == particles::PlayState::Stopped && runtime.seedValue() == input.seed){
                    runtime.play();
                }else{
                    runtime.stop(false);
                    runtime.reset(input.seed);
                    runtime.play();
                }
                e.clock = 0.0;
                e.carry = 0.0;
                e.stopped = false;
                run = true;
            }
            double at = e.clock;
            // R10: emission stops at the layer's duration
            if (p.stopTime >= 0.0f && !e.stopped && target >= (double)p.stopTime){
                runEmitter(e, input, (double)p.stopTime - at, run);
                runtime.stop(false);
                e.stopped = true;
                at = std::max(at, (double)p.stopTime);
            }
            runEmitter(e, input, target - at, run);
            e.clock = target;

            float lo[3] = {3.0e38f, 3.0e38f, 3.0e38f};
            float hi[3] = {-3.0e38f, -3.0e38f, -3.0e38f};
            bool any = false;
            vfxiEmitterBounds(runtime, lo, hi, any);
            e.state.hasBounds = any;
            if (any){
                std::memcpy(e.state.boundsMin, lo, sizeof(lo));
                std::memcpy(e.state.boundsMax, hi, sizeof(hi));
            }
            if (show && (runtime.isAlive() || runtime.isEmitting())){
                layer.prepared = true;
                anyPrepared = true;
                if (any){
                    preparedBounds.add(Vector3(lo[0], lo[1], lo[2]));
                    preparedBounds.add(Vector3(hi[0], hi[1], hi[2]));
                }else{
                    preparedBounds.add(e.place.worldPosition);
                }
                sceneInputs |= RenderSystem::getVfxParticleSceneInputs(e.state);
            }
        }

        // The path the Path shape and Follow Path read, in the emitter's shape space: the effect's
        // path (or its binding) through the instance transform, back through the layer's world
        // matrix and the shape module's place (EmitterRuntime::setPath takes shape space)
        void bindEmitterPath(VfxiEmitter& e, const vfx::LayerFrame& f){
            const vfx::CompiledPath* path = vfx::resolvePath(data->compiled(), evalContext, f.particles.pathIndex);
            if (!path || path->positions.size() < 2){
                if (e.hasPath){
                    e.state.runtime.clearPath();
                    e.hasPath = false;
                }
                return;
            }
            const particles::CompiledEffect* effect = e.state.runtime.effect();
            const Matrix4 shape = effect ? vfxiShapeMatrix(effect->document.shape) : Matrix4();
            const Matrix4 toShape = shape.inverse() * f.world.inverse() * worldTransform;
            const uint32_t count = particles::kPathMaxSamples;
            std::array<Vector3, particles::kPathMaxSamples> positions;
            std::array<Vector3, particles::kPathMaxSamples> normals;
            for (uint32_t i = 0; i < count; i++){
                const float u = path->closed ? (float)i / (float)count : (float)i / (float)(count - 1);
                vfx::PathSample sample;
                vfx::samplePath(*path, u, sample);
                positions[i] = toShape.transformAffine(sample.position);
                const Vector3 n = toShape.transformAffine(sample.position + sample.normal) - positions[i];
                normals[i] = vfxiNormalized(n, Vector3(0.0f, 1.0f, 0.0f));
            }
            const particles::ParticlePath next = particles::ParticlePath::fromPoints(positions.data(), normals.data(), count, path->closed);
            if (e.hasPath && std::memcmp(&next, &e.path, sizeof(next)) == 0)
                return;
            e.path = next;
            e.hasPath = true;
            e.state.runtime.setPath(e.path);
        }

        // R15, R34, R35: the Screen layer's flash to the screen pass and its shake to the owner
        void prepareScreen(size_t index, const vfx::LayerFrame& f, const vfx::VfxUpdate& step, bool shown, bool forward){
            VfxiLayer& layer = layerStates[index];
            const bool on = shown && f.live && step.screenEffects;
            if (on && f.flash.active && step.submitScreen){
                vfx::ScreenFlash flash;
                flash.flashColor = Vector4(f.flash.color.x, f.flash.color.y, f.flash.color.z, 1.0f);
                flash.flashAmount = f.flash.amount * std::max(0.0f, step.flashScale);
                flash.flashBlend = f.flash.blend;
                vfx::ScreenCollector::instance().submitFlash(flash);
            }
            const bool shaking = on && f.shake.active;
            if (shaking && !layer.shakeLive && forward){
                const vfx::CompiledEffect& compiled = data->compiled();
                const vfx::CompiledLayer& source = compiled.layers[index];
                // a spare's curve and string storage take the copies (no allocation once warm)
                if (shakeSpare.empty())
                    shakeSpare.emplace_back();
                shakeStarts.push_back(std::move(shakeSpare.back()));
                shakeSpare.pop_back();
                vfx::VfxShakeStart& start = shakeStarts.back();
                start.layer = (uint32_t)index;
                start.amplitude = f.shake.amplitude;
                start.frequency = f.shake.frequency;
                start.duration = f.shake.duration;
                start.radius = f.shake.radius;
                start.position = vfxiColumn(worldTransform, 3);
                start.envelope = source.screen.shakeCurve;
                start.preset.clear();
                if (f.shake.presetIndex >= 0 && (size_t)f.shake.presetIndex < compiled.assets.size())
                    start.preset = compiled.assets[(size_t)f.shake.presetIndex];
            }
            layer.shakeLive = shaking;
        }

        // R18, R35: an Overlay layer to the screen pass, in the renderer's units
        void submitOverlay(const vfx::LayerFrame& f, float flashScale){
            const vfx::OverlayUniforms& o = f.overlay;
            // a World-anchored line overlay whose point is behind the camera has no centre
            if (!o.centreOnScreen)
                return;
            vfx::ScreenOverlay overlay;
            overlay.kind = o.kind;
            overlay.color = o.color;
            overlay.color2 = o.color2;
            overlay.opacity = o.opacity * (o.kind == vfx::OverlayKind::ImpactFrame ? std::max(0.0f, flashScale) : 1.0f);
            overlay.density = o.density;
            overlay.thickness = o.thickness;
            overlay.innerRadius = o.innerRadius;
            overlay.innerVariation = o.innerVariation;
            overlay.skip = o.skip;
            overlay.seed = (float)(o.lineSeed & 0xFFFFFFu);
            overlay.scrollSpeed = o.scrollOffset;
            overlay.angle = o.angle / kVfxiDegrees;
            overlay.dotSize = o.dotSize;
            overlay.gradientRange = o.gradientRange;
            overlay.threshold = o.threshold;
            overlay.invert = o.invert;
            overlay.center = o.centre;
            vfx::ScreenCollector::instance().submitOverlay(overlay);
        }

        // a Ribbon, Mesh, Occluder, Media or Lettering layer's draw values this frame
        void prepareWorld(size_t index, const vfx::LayerFrame& f){
            if (bakedNow && !(f.type == vfx::LayerType::Lettering && f.lettering.screenSpace))
                return;
            VfxiLayer& layer = layerStates[index];
            const vfx::VfxLayerShared& s = data->layers()[index];
            const vfx::CompiledEffect& compiled = data->compiled();
            switch (f.type){
                case vfx::LayerType::Ribbon: {
                    if (!layer.ribbon || !f.ribbon.drawable || s.stripIndices.empty())
                        return;
                    const uint32_t n = vfx::buildRibbonFrame(compiled, index, f, evalContext, std::span<vfx::RibbonVertex>(ribbonScratch.data(), ribbonScratch.size()));
                    if (n == 0)
                        return;
                    // the strip as vfx_ribbon reads it: already expanded (half width 0, no
                    // tangents), uv.x = s + 2 x strand, uv.y = v; full coverage along it (the
                    // dissolve and tail erosion are the shader's, from visibility and tailErode)
                    stripScratch.resize(n);
                    for (uint32_t v = 0; v < n; v++){
                        const vfx::RibbonVertex& from = ribbonScratch[v];
                        LineRibbonVertex& to = stripScratch[v];
                        to.position = from.position;
                        to.color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
                        to.uv = Vector2(from.s + 2.0f * from.strand, from.v);
                        to.tangentIn = Vector3(0.0f, 0.0f, 0.0f);
                        to.tangentOut = Vector3(0.0f, 0.0f, 0.0f);
                        to.params = Vector4(from.v * 2.0f - 1.0f, 0.0f, 0.0f, 0.0f);
                    }
                    if (!layer.ribbon->setStrip(stripScratch, s.stripIndices))
                        return;
                    vfxiSurface(f.surface, f.ribbonUniforms.visibility, layer.ribbonDraw.surface);
                    layer.ribbonDraw.model = Matrix4();
                    layer.ribbonDraw.edgePower = f.ribbonUniforms.edgePower;
                    layer.ribbonDraw.edgeBias = f.ribbonUniforms.edgeBias;
                    layer.ribbonDraw.tailErode = f.ribbonUniforms.tailErode;
                    break;
                }
                case vfx::LayerType::Mesh:
                    if (!layer.surface || !s.geometry)
                        return;
                    vfxiSurface(f.surface, 1.0f - f.surface.dissolve, layer.surfaceDraw.surface);
                    layer.surfaceDraw.model = f.world;
                    layer.surfaceDraw.twist = f.mesh.twist;
                    layer.surfaceDraw.wobble = f.mesh.wobble;
                    layer.surfaceDraw.wobbleTiling = f.mesh.wobbleTiling;
                    layer.surfaceDraw.wobbleSpeed = f.mesh.wobblePhase;
                    layer.surfaceDraw.fresnel = f.mesh.fresnel;
                    layer.surfaceDraw.fresnelPower = f.mesh.fresnelPower;
                    layer.surfaceDraw.fadeStart = f.mesh.fadeStart;
                    layer.surfaceDraw.fadeEnd = f.mesh.fadeEnd;
                    break;
                case vfx::LayerType::Occluder:
                    if (!layer.surface || !s.geometry)
                        return;
                    layer.occluderDraw.model = f.world;
                    break;
                case vfx::LayerType::Media: {
                    if (!layer.surface || f.media.opacity <= 0.0f)
                        return;
                    Texture* texture = nullptr;
                    float aspect = 1.0f;
                    if (s.video){
                        if (!prepareVideo(index, f.media))
                            return;
                        texture = layer.video->texture();
                        aspect = layer.video->aspect();
                    }else if (s.image){
                        const unsigned int width = s.image->getWidth();
                        const unsigned int height = s.image->getHeight();
                        texture = s.image.get();
                        if (width > 0 && height > 0)
                            aspect = (float)width / (float)height;
                    }
                    if (!texture)
                        return;
                    vfx::CardDraw& card = layer.cardDraw;
                    card.features = s.features;
                    card.texture = texture;
                    card.uvRect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
                    card.model = f.world * Matrix4::scaleMatrix(Vector3(aspect, 1.0f, 1.0f));
                    card.opacity = f.media.opacity;
                    card.brightness = f.media.brightness;
                    card.additive = f.media.additive;
                    card.keyColor = f.media.keyColor;
                    card.keyThreshold = f.media.keyThreshold;
                    card.keySoftness = f.media.keySoftness;
                    card.keyInvert = f.media.keyInvert;
                    break;
                }
                case vfx::LayerType::Lettering:
                    if (!layer.surface || f.lettering.opacity <= 0.0f || !prepareTitle(index, f.lettering))
                        return;
                    layer.letteringWorld = f.world;
                    layer.letteringTime = f.lettering.animationTime;
                    layer.letteringOpacity = f.lettering.opacity;
                    layer.letteringScreen = f.lettering.screenSpace;
                    if (layer.letteringScreen)
                        screenLettering = true;
                    break;
                default:
                    return;
            }
            layer.prepared = true;
            anyPrepared = true;
            preparedBounds.add(f.bounds);
            if (f.type == vfx::LayerType::Ribbon || f.type == vfx::LayerType::Mesh){
                if (s.features & vfx::SurfaceFeature_Soft)
                    sceneInputs |= ShaderRequire_SceneDepth;
            }
        }

        // R37: the baked sheet's frame on one camera-facing quad, with frame blending
        void prepareBaked(const vfx::VfxUpdate& step){
            const vfx::BakedSheet* sheet = data->bakedSheet();
            if (!sheet || sheet->empty() || sheet->sourceWidth <= 0)
                return;
            const vfx::BakedFrameSample sample = sheet->frameAt(clockSeconds, loops());
            if (sample.frame < 0)
                return;
            const float pixel = sheet->worldSize / (float)sheet->sourceWidth * vfxiMeanScale(worldTransform);
            const float width = pixel * (float)sheet->cellWidth;
            const float height = pixel * (float)sheet->cellHeight;
            const Vector3 right = vfxiNormalized(step.cameraRight, Vector3(1.0f, 0.0f, 0.0f));
            const Vector3 up = vfxiNormalized(step.cameraUp, Vector3(0.0f, 1.0f, 0.0f));
            const Vector3 back = vfxiNormalized(step.cameraForward, Vector3(0.0f, 0.0f, -1.0f)) * -1.0f;
            // the effect's origin is at the pivot of the cell (0..1 from its top left)
            const Vector3 origin = vfxiColumn(worldTransform, 3);
            const Vector3 centre = origin + right * ((0.5f - sheet->pivotX) * width) + up * ((sheet->pivotY - 0.5f) * height);
            bakedDraw = vfx::CardDraw();
            bakedDraw.features = vfx::CardFeature_FrameBlend;
            bakedDraw.uvRect = Vector4(sample.cell.u0, sample.cell.v0, sample.cell.u1 - sample.cell.u0, sample.cell.v1 - sample.cell.v0);
            bakedDraw.uvRect2 = Vector4(sample.next.u0, sample.next.v0, sample.next.u1 - sample.next.u0, sample.next.v1 - sample.next.v0);
            bakedDraw.frameBlend = sample.blend;
            bakedDraw.additive = sheet->additive ? 1.0f : 0.0f;
            bakedDraw.model = vfxiColumns(right * width, up * height, back, centre);
            anyPrepared = true;
            const float reach = 0.5f * std::sqrt(width * width + height * height);
            preparedBounds.add(centre - Vector3(reach, reach, reach));
            preparedBounds.add(centre + Vector3(reach, reach, reach));
        }

        void bindSurface(const vfx::VfxLayerShared& s, vfx::RampTexture* ramp, vfx::SurfaceDrawParams& surface){
            surface.features = s.features;
            Texture* pattern = nullptr;
            if (s.pattern >= 0 && (size_t)s.pattern < data->patterns().size())
                pattern = data->patterns()[(size_t)s.pattern].texture.get();
            surface.pattern = pattern;
            surface.distortionPattern = pattern;
            surface.ramp = surface.rampRow >= 0 ? ramp : nullptr;
        }

        // R20, R49: a video Media layer's frame at its video time, through this instance's source
        // (opened on first use); false while there is no picture yet, or when the video fails
        // (the layer is skipped then, for every instance)
        bool prepareVideo(size_t index, const vfx::MediaFrame& m){
            VfxiLayer& layer = layerStates[index];
            const vfx::CompiledEffect& compiled = data->compiled();
            const vfx::CompiledLayer& source = compiled.layers[index];
            const std::string& path = compiled.assets[(size_t)source.media.sourceIndex];
            if (!layer.video){
                std::string error;
                layer.video = vfx::VfxVideoSource::create(path, &error);
                if (!layer.video){
                    data->skipLayer(index, "the video " + path + " is not drawn: " + error);
                    return false;
                }
                layer.videoHold = vfx::VfxVideoHold();
            }
            if (!layer.video->update((double)m.videoTime, m.videoLoop, (double)source.media.params.videoRate)){
                data->skipLayer(index, "the video " + path + " is not drawn: " + layer.video->error());
                layer.video.reset();
                return false;
            }
            return layer.video->texture() != nullptr;
        }

        // R16: this instance's title for a Lettering layer (made on first use), asked for the
        // layer's frame: a Realtime render is requested here, outside any render pass
        bool prepareTitle(size_t index, const vfx::LetteringFrame& l){
            VfxiLayer& layer = layerStates[index];
            const vfx::CompiledEffect& compiled = data->compiled();
            const vfx::CompiledLayer& source = compiled.layers[index];
            if (!layer.title){
                if (source.lettering.titleIndex < 0)
                    return false;
                std::string error;
                layer.title = vfx::VfxTitleSource::create(compiled.assets[(size_t)source.lettering.titleIndex], &error);
                if (!layer.title){
                    data->skipLayer(index, "the Lettering is not drawn: " + error);
                    return false;
                }
            }
            layer.title->request(source.lettering.animation, (double)l.animationTime);
            return true;
        }

        bool waitingFor(std::string& what) override{
            if (!data)
                return false;
            const vfx::CompiledEffect& compiled = data->compiled();
            for (size_t i = 0; i < layerStates.size() && i < compiled.layers.size(); i++){
                VfxiLayer& layer = layerStates[i];
                if (!layer.prepared || !layer.title || compiled.layers[i].type != vfx::LayerType::Lettering)
                    continue;
                if (layer.title->pending(compiled.layers[i].lettering.animation, layer.letteringTime)){
                    what = "the title of the Lettering layer '" + compiled.layers[i].name + "'";
                    return true;
                }
            }
            return false;
        }

        bool lastDrawLoading(std::string& what) const override{
            if (!data)
                return false;
            const vfx::CompiledEffect& compiled = data->compiled();
            for (size_t i = 0; i < layerStates.size() && i < compiled.layers.size(); i++){
                if (layerStates[i].emitterLoading){
                    what = "the particles of the layer '" + compiled.layers[i].name + "'";
                    return true;
                }
            }
            return false;
        }

        // R16: the title's frame at the layer's time on the instance's quad
        void drawLettering(vfx::VfxDrawContext& context, VfxiLayer& layer, const vfx::VfxLayerShared& s, const vfx::CompiledLayer& source){
            if (!layer.title || !layer.surface)
                return;
            vfx::VfxTitleFrame title;
            if (!layer.title->frameAt(source.lettering.animation, layer.letteringTime, title) || !title.texture)
                return;
            const float opacity = layer.letteringOpacity * title.opacity;
            if (opacity <= 0.0f)
                return;
            // the pose's turn is clockwise in degrees: about +Z the other way (Matrix4's rotations
            // take the project's angle unit, so built here in radians)
            const float turn = -title.rotation * kVfxiDegrees;
            const Matrix4 roll = vfxiColumns(Vector3(std::cos(turn), std::sin(turn), 0.0f), Vector3(-std::sin(turn), std::cos(turn), 0.0f),
                                             Vector3(0.0f, 0.0f, 1.0f), Vector3(0.0f, 0.0f, 0.0f));
            const Matrix4 local = layer.letteringWorld * roll * Matrix4::scaleMatrix(Vector3(title.aspect * title.scale.x, title.scale.y, 1.0f));
            vfx::CardDraw& card = layer.cardDraw;
            card = vfx::CardDraw();
            // the variant the layer loads with (Hides Effects Behind It), as a Media card's
            card.features = s.features;
            card.texture = title.texture;
            card.uvRect = title.uvRect;
            card.opacity = opacity;
            card.model = layer.letteringScreen ? screenToWorld(context, local) : local;
            context.drawCard(*layer.surface, card);
        }

        // A screen-space card (origin at the view's centre, x right, y up, one unit half the
        // view's height) as a world matrix of this camera: just past its near plane, so the
        // camera's view-projection takes it back exactly where it was placed
        Matrix4 screenToWorld(vfx::VfxDrawContext& context, const Matrix4& local) const{
            const CameraComponent& camera = context.getCamera();
            const Transform& eye = context.getCameraTransform();
            const Matrix4& viewProjection = camera.viewProjectionMatrix;
            const Vector3 position = eye.worldPosition;
            const Vector3 look = vfxiNormalized(camera.worldTarget - position, vfxiNormalized(evalContext.cameraForward, Vector3(0.0f, 0.0f, -1.0f)));
            const float span = camera.farClip - camera.nearClip;
            const float distance = camera.nearClip + std::max(std::max(span * 1e-3f, std::fabs(camera.nearClip) * 0.5f), 1e-3f);
            const Vector4 clip = viewProjection * Vector4(position + look * distance, 1.0f);
            const float depth = std::fabs(clip.w) > 1e-8f ? clip.z / clip.w : 0.0f;
            const float aspect = camera.aspect > 0.0f ? camera.aspect : evalContext.viewportAspect;
            const Matrix4 toClip = Matrix4::translateMatrix(Vector3(0.0f, 0.0f, depth)) * Matrix4::scaleMatrix(Vector3(1.0f / aspect, 1.0f, 1.0f)) * local;
            return viewProjection.inverse() * toClip;
        }

        VfxiBinding* bindingFor(std::string_view pathId){
            if (!data || data->compiled().findPath(pathId) < 0)
                return nullptr;
            for (VfxiBinding& binding : bindings){
                if (binding.id == pathId)
                    return &binding;
            }
            bindings.emplace_back();
            bindings.back().id = std::string(pathId);
            return &bindings.back();
        }

        // R29: each binding in the effect's space, built again when it or the transform changed
        void refreshBindings(){
            const vfx::CompiledEffect& compiled = data->compiled();
            std::fill(pathTable.begin(), pathTable.end(), nullptr);
            for (VfxiBinding& binding : bindings){
                const int32_t index = compiled.findPath(binding.id);
                if (index < 0 || (size_t)index >= pathTable.size() || binding.mode == VfxiBinding::Mode::None)
                    continue;
                if (binding.dirty || binding.builtWith != worldTransform){
                    buildBinding(binding, compiled.paths[(size_t)index]);
                    binding.dirty = false;
                    binding.builtWith = worldTransform;
                }
                pathTable[(size_t)index] = &binding.table;
            }
        }

        void buildBinding(VfxiBinding& binding, const vfx::CompiledPath& authored){
            const Matrix4 toEffect = worldTransform.inverse();
            if (binding.mode == VfxiBinding::Mode::Spline){
                // the world-space table brought into the effect's space (the evaluator applies the
                // instance transform to every path), sample by sample into the table's storage
                const vfx::CompiledPath& world = binding.world;
                vfx::CompiledPath& table = binding.table;
                table.id = authored.id;
                table.closed = world.closed;
                table.length = world.length * vfxiMeanScale(toEffect);
                table.positions.resize(world.positions.size());
                table.tangents.resize(world.positions.size());
                table.normals.resize(world.positions.size());
                for (size_t i = 0; i < world.positions.size(); i++){
                    const Vector3& p = world.positions[i];
                    table.positions[i] = toEffect.transformAffine(p);
                    table.tangents[i] = vfxiNormalized(toEffect.transformAffine(p + world.tangents[i]) - table.positions[i], Vector3(0.0f, 1.0f, 0.0f));
                    table.normals[i] = vfxiNormalized(toEffect.transformAffine(p + world.normals[i]) - table.positions[i], Vector3(0.0f, 1.0f, 0.0f));
                }
                table.boundsMin = table.positions.empty() ? Vector3(0.0f, 0.0f, 0.0f) : table.positions[0];
                table.boundsMax = table.boundsMin;
                for (const Vector3& p : table.positions){
                    table.boundsMin.makeFloor(p);
                    table.boundsMax.makeCeil(p);
                }
                return;
            }
            // Endpoints: the authored path moved, turned and scaled uniformly so its ends land on
            // the two points (a projectile from A to B)
            vfx::CompiledPath& table = binding.table;
            table.id = authored.id;
            table.closed = authored.closed;
            table.positions = authored.positions;
            table.tangents = authored.tangents;
            table.normals = authored.normals;
            if (authored.positions.size() < 2){
                table.length = authored.length;
                table.boundsMin = authored.boundsMin;
                table.boundsMax = authored.boundsMax;
                return;
            }
            const Vector3 a = authored.positions.front();
            const Vector3 b = authored.positions.back();
            const Vector3 target0 = toEffect.transformAffine(binding.from);
            const Vector3 target1 = toEffect.transformAffine(binding.to);
            const Vector3 span = b - a;
            const Vector3 wanted = target1 - target0;
            const float spanLength = std::sqrt(vfxiDot(span, span));
            const float wantedLength = std::sqrt(vfxiDot(wanted, wanted));
            // a path that ends where it starts (a ring) is only moved there
            const bool turnable = spanLength > 1e-6f && wantedLength > 1e-6f;
            const float scale = spanLength > 1e-6f ? wantedLength / spanLength : 1.0f;
            const Vector3 from = turnable ? span * (1.0f / spanLength) : Vector3(1.0f, 0.0f, 0.0f);
            const Vector3 to = turnable ? wanted * (1.0f / wantedLength) : Vector3(1.0f, 0.0f, 0.0f);
            for (size_t i = 0; i < table.positions.size(); i++){
                table.positions[i] = target0 + vfxiTurn(from, to, authored.positions[i] - a) * scale;
                table.tangents[i] = vfxiTurn(from, to, authored.tangents[i]);
                table.normals[i] = vfxiTurn(from, to, authored.normals[i]);
            }
            table.length = authored.length * scale;
            table.boundsMin = table.positions[0];
            table.boundsMax = table.positions[0];
            for (const Vector3& p : table.positions){
                table.boundsMin.makeFloor(p);
                table.boundsMax.makeCeil(p);
            }
        }

        std::shared_ptr<vfx::VfxEffectAsset> effectAsset;
        vfx::VfxEffectData* data = nullptr;
        uint32_t boundRevision = 0;
        Matrix4 worldTransform;
        uint32_t seedNumber = 1;
        bool seedGiven = false;
        vfx::LoopMode loopMode = vfx::LoopMode::Asset;
        vfx::RenderMode renderModeAsked = vfx::RenderMode::Live;
        bool bakedNow = false;

        double clockSeconds = 0.0;
        double lastClock = 0.0;
        bool seekPending = false;

        std::vector<VfxiNamedValue> namedValues;
        std::vector<VfxiNamedGradient> namedGradients;
        std::vector<vfx::ExposedOverride> overrides;
        std::unique_ptr<vfx::RampTexture> ownRamp;
        bool useOwnRamp = false;
        vfx::RampAtlas ownPixels;
        std::vector<VfxiBinding> bindings;
        std::vector<const vfx::CompiledPath*> pathTable;

        vfx::EvalContext evalContext;
        vfx::FrameState frameState;
        std::vector<VfxiLayer> layerStates;
        std::vector<bool> hiddenLayers;
        int32_t soloLayer = -1;
        std::vector<vfx::RibbonVertex> ribbonScratch;
        std::vector<LineRibbonVertex> stripScratch;
        std::array<uint32_t, kVfxiMaxMarkers> markerScratch{};
        std::vector<vfx::VfxShakeStart> shakeStarts;
        std::vector<vfx::VfxShakeStart> shakeSpare;
        std::vector<vfx::VfxMarkerEvent> markerEvents;

        vfx::SurfaceLayerGpu bakedLayer;
        vfx::CardDraw bakedDraw;

        bool anyPrepared = false;
        bool screenLettering = false;
        uint32_t sceneInputs = 0;
        vfx::VfxBounds preparedBounds;
    };

}

std::unique_ptr<vfx::VfxInstance> vfx::VfxInstance::create(){
    return std::make_unique<VfxInstanceImpl>();
}
