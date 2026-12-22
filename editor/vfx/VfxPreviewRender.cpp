// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The one renderer of Visual Effect previews (VfxPreviewRender.h, docs/specs/VFX-visual-effects.md
// D11, R43-R45, R93). Every function draws through private VfxPreviewScenes kept between calls,
// so a call that returns `not_ready:` (a shader, a pipeline or a pattern still being made: the
// scene waits instead of reading back a stand-in) finds what it loaded when called again on a
// later frame, as Title Art's renders do (TitleArtRenderHost.h).
//
// A cell is drawn twice, on opaque black and on opaque white, without the Look or the Figure: its
// statistics (coverage, luma, clipped pixels, bounds) and the run's hash come from that pair, and
// on a plain background (dark, light, checker) the shown cell is composed from it as the particle
// preview composes its cells. A Look, the scene's sky, the preview plates or the Figure make the
// shown cell a third draw of its own, in a second sweep, through a second scene: a scene whose
// Look went on and off within a call reloaded every object's post-colour variant at each switch,
// and a call made again on a later frame switched it back before the reload ended, so a Look
// without the uber pass (one that leaves the colour in the objects' shaders) never finished.
// The pair's scene never has a Look; the shown cells' scene keeps the request's.

#include "VfxPreviewRender.h"

#include "PostProcessingPresets.h"
#include "Project.h"
#include "Scene.h"
#include "VfxBakeAlpha.h"
#include "VfxBuiltinResources.h"
#include "VfxPreviewMath.h"
#include "VfxPreviewScene.h"
#include "VfxTiming.h"
#include "asset/AssetRef.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "reflect/Reflect.h"
#include "render/RenderUtil.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxEffectAsset.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <memory>
#include <utility>

namespace jasperengine::editor::vfxedit {

namespace {

    // evaluations boundsOverRun spreads over the run to frame it once
    constexpr uint32_t kVfxRenderBoundsSamples = 33;
    constexpr int kVfxRenderMaxSide = 4096;
    constexpr size_t kVfxRenderMaxVariants = 9;
    // R44: a bake holds at most 256 frames
    constexpr int kVfxRenderMaxCaptureFrames = 256;
    constexpr size_t kVfxRenderAssetCache = 12;

    // the renderer's private scene, kept between calls (a render that waited goes on from there)
    VfxPreviewScene& vfxRenderScene(){
        static VfxPreviewScene* scene = new VfxPreviewScene(VFX_PREVIEW_VIEW_ID);
        return *scene;
    }

    // the scene of the shown cells (a Look, the sky, the plates, the Figure): their own, so the
    // measuring scene's post-processing never changes (a view id keys a scene's caches per scene)
    VfxPreviewScene& vfxRenderShownScene(){
        static VfxPreviewScene* scene = new VfxPreviewScene(VFX_PREVIEW_VIEW_ID);
        return *scene;
    }

    // one shared effect per document text, so the variants of a grid and a call made again keep
    // what they loaded. A document that is no project file (a library entry, a variant) has its
    // built-in images loaded under their paths first, each call: the caches may have dropped them
    std::shared_ptr<vfx::VfxEffectAsset> vfxRenderAsset(const vfx::VfxDocument& document, bool outsideProject){
        if (outsideProject)
            primeBuiltinTextures(document);
        static std::map<std::string, std::shared_ptr<vfx::VfxEffectAsset>>* cache = new std::map<std::string, std::shared_ptr<vfx::VfxEffectAsset>>();
        std::string text = vfx::VfxCodec::write(document);
        auto found = cache->find(text);
        if (found != cache->end())
            return found->second;
        if (cache->size() >= kVfxRenderAssetCache)
            cache->clear();
        std::shared_ptr<vfx::VfxEffectAsset> asset = vfx::VfxEffectAsset::fromDocument(document);
        cache->emplace(std::move(text), asset);
        return asset;
    }

    // how one render draws
    struct VfxRenderSetup {
        std::shared_ptr<vfx::VfxEffectAsset> asset;
        uint32_t seed = 1;
        VfxCameraSetup camera;
        int width = 192;
        int height = 192;
        VfxSceneBackground background = VfxSceneBackground::Dark;   // a shown cell drawn on its own
        VfxBackdrop backdrop = VfxBackdrop::Dark;                    // a shown cell composed from black and white
        // the shown cells are draws of their own (a Look, the sky, the plates, the Figure)
        bool sceneDraw = false;
        Scene* skySource = nullptr;
        bool figure = false;
        // the pair draws the Figure too: an effect of screen layers alone (a flash, an Impact
        // Frame, a shake) acts on the world in front of it, and the Figure is that world
        bool pairFigure = false;
        bool look = false;
        PostProcessingSettings lookSettings;
        std::vector<PostProcessPass> lookPasses;
        std::string backdropPlate;
        std::string foregroundPlate;
        // the effect has a Particles layer: the labels count particles
        bool particles = false;
    };

    // the cells of one run, in vfxPlanCells order
    struct VfxRenderRun {
        std::vector<VfxCellPlan> plan;
        std::vector<PoseImage> images;
        std::vector<std::string> labels;
        std::vector<VfxFrameStats> stats;
        uint64_t hash = 0;
    };

    Scene* vfxRenderOpenScene(Project* project){
        SceneProject* selected = project ? project->getSelectedScene() : nullptr;
        return selected ? selected->scene : nullptr;
    }

    PoseImage vfxRenderImage(VfxPixels&& pixels){
        PoseImage image;
        const int width = pixels.width;
        const int height = pixels.height;
        if (!image.assign(width, height, std::move(pixels.rgba)))
            image.create(width, height, PoseColor(0, 0, 0, 255));
        return image;
    }

    VfxLayerStats vfxRenderStats(const VfxPixelMeasure& measure, const std::string& layer, bool live, int64_t particles){
        VfxLayerStats stats;
        stats.layer = layer;
        stats.live = live;
        stats.coveragePixels = measure.coveragePixels;
        stats.maxLuma = measure.maxLuma;
        stats.clippedPixels = measure.clippedPixels;
        stats.bounds.empty = measure.empty;
        stats.bounds.minX = measure.minX;
        stats.bounds.minY = measure.minY;
        stats.bounds.maxX = measure.maxX;
        stats.bounds.maxY = measure.maxY;
        stats.particles = particles;
        return stats;
    }

    std::string vfxRenderLayerName(const vfx::CompiledLayer& layer){
        return layer.name.empty() ? layer.id : layer.name;
    }

    bool vfxRenderLook(const std::string& id, VfxRenderSetup& setup, std::string& error){
        setup.look = false;
        if (id.empty())
            return true;
        if (!resolvePostProcessingLook(id, setup.lookSettings, setup.lookPasses)){
            error = "Unknown Look \"" + id + "\": list_vfx_library {kind: \"looks\"} lists them. Nothing was rendered.";
            return false;
        }
        setup.look = true;
        return true;
    }

    bool vfxRenderBackground(Project* project, const std::string& name, const vfx::VfxDocument& document, VfxRenderSetup& setup, std::string& error){
        if (name.empty() || name == "dark"){
            setup.background = VfxSceneBackground::Dark;
            setup.backdrop = VfxBackdrop::Dark;
        }else if (name == "light"){
            setup.background = VfxSceneBackground::Light;
            setup.backdrop = VfxBackdrop::Light;
        }else if (name == "checker"){
            // a cell drawn on its own (a Look) has no checker: dark under it
            setup.background = VfxSceneBackground::Dark;
            setup.backdrop = VfxBackdrop::Checker;
        }else if (name == "sky"){
            setup.background = VfxSceneBackground::Sky;
            setup.skySource = vfxRenderOpenScene(project);
            setup.sceneDraw = true;
        }else if (name == "plates"){
            setup.background = VfxSceneBackground::Plates;
            setup.backdropPlate = document.preview.backdrop;
            setup.foregroundPlate = document.preview.foreground;
            setup.sceneDraw = true;
        }else{
            error = "background is dark, light, checker, sky or plates. Nothing was rendered.";
            return false;
        }
        return true;
    }

    // what a render of `document` needs: its effect, the camera framed once from `bounds` (or the
    // document's preview camera for the default view), the cells' size, background and Look
    bool vfxRenderPrepare(Project* project, const std::string& view, const std::string& background, const std::string& look,
                          const vfx::VfxDocument& document, bool outsideProject, uint32_t seed, const vfx::VfxBounds& bounds, int width,
                          int height, VfxRenderSetup& setup, std::string& error, bool frameFigure = true){
        if (!vfxPreviewViewKnown(view)){
            error = "view is front, side, top or three_quarter. Nothing was rendered.";
            return false;
        }
        setup.asset = vfxRenderAsset(document, outsideProject);
        setup.seed = seed;
        setup.width = std::clamp(width, 16, kVfxRenderMaxSide);
        setup.height = std::clamp(height, 16, kVfxRenderMaxSide);
        const float aspect = (float)setup.width / (float)setup.height;
        // R9: the document's camera is what the default view shows
        vfx::VfxBounds framed = bounds;
        if (frameFigure && document.preview.figure){
            // the 1.75 m dummy is in view whole (an effect of screen layers alone frames nothing else)
            framed.add(Vector3(-0.3f, 0.0f, -0.3f));
            framed.add(Vector3(0.3f, 1.75f, 0.3f));
        }
        if (view == "three_quarter" && !(document.preview.camera == vfx::PreviewCamera()))
            setup.camera = vfxOrbitCamera(document.preview.camera, aspect);
        else
            setup.camera = vfxFrameBounds(framed, view, aspect);
        if (!vfxRenderBackground(project, background, document, setup, error))
            return false;
        if (!vfxRenderLook(look, setup, error))
            return false;
        setup.figure = document.preview.figure;
        setup.sceneDraw = setup.sceneDraw || setup.look || setup.figure;
        setup.particles = false;
        bool world = false;
        for (const vfx::CompiledLayer& layer : setup.asset->compiled().layers){
            setup.particles = setup.particles || layer.type == vfx::LayerType::Particles;
            if (layer.enabled && layer.type != vfx::LayerType::Screen && layer.type != vfx::LayerType::Overlay && !layer.screenSpace())
                world = true;
        }
        setup.pairFigure = setup.figure && !world;
        return true;
    }

    // the scene as a render starts it: nothing of an earlier render (solo, hidden layers, values) left
    void vfxRenderConfigure(VfxPreviewScene& scene, const VfxRenderSetup& setup){
        scene.setEffect(setup.asset);
        scene.setSeed(setup.seed);
        scene.setTransform(Matrix4());
        scene.clearInstanceValues();
        scene.setSoloLayer(-1);
        scene.clearHiddenLayers();
        scene.setScreenEffects(true);
        scene.setCamera(setup.camera);
        scene.setShake(true);
        scene.setGuides(std::vector<VfxGuideLine>());
        scene.setPlates(setup.backdropPlate, setup.foregroundPlate);
    }

    // one draw of the scene as it stands; false with a `not_ready:` error while it waits
    bool vfxRenderPass(VfxPreviewScene& scene, VfxSceneBackground background, Scene* sky, bool figure, const VfxRenderSetup* look,
                       int width, int height, VfxPixels& out, std::string& error){
        scene.setBackground(background, sky);
        scene.setFigure(figure);
        if (look && look->look)
            scene.setLook(&look->lookSettings, &look->lookPasses);
        else
            scene.setLook(nullptr, nullptr);
        std::string waiting;
        if (scene.draw(width, height, &out, waiting) == VfxPreviewScene::Status::Wait){
            error = "not_ready: the preview waits for " + waiting + ". Call again on a later frame.";
            return false;
        }
        return true;
    }

    // a cell on black and on white, without the Look (and the Figure, but in front of screen layers alone)
    bool vfxRenderPair(VfxPreviewScene& scene, const VfxRenderSetup& setup, VfxPixels& black, VfxPixels& white, std::string& error){
        return vfxRenderPass(scene, VfxSceneBackground::Black, nullptr, setup.pairFigure, nullptr, setup.width, setup.height, black, error) &&
               vfxRenderPass(scene, VfxSceneBackground::White, nullptr, setup.pairFigure, nullptr, setup.width, setup.height, white, error);
    }

    // Every cell of a run: the composite row (and one row per layer above it with layerRows) at each
    // time, with each time's statistics and the run's hash (state and pixels on black) from `scene`,
    // the shown cells of a scene draw from `shown`
    bool vfxRenderRunCells(VfxPreviewScene& scene, VfxPreviewScene& shown, const VfxRenderSetup& setup, const std::vector<double>& times,
                           bool layerRows, VfxRenderRun& run, std::string& error){
        const vfx::CompiledEffect& compiled = setup.asset->compiled();
        std::vector<int32_t> rows;
        if (layerRows){
            for (size_t i = 0; i < compiled.layers.size(); i++)
                rows.push_back((int32_t)i);
        }
        run.plan = vfxPlanCells(times, rows);
        run.images.assign(run.plan.size(), PoseImage());
        run.labels.assign(run.plan.size(), std::string());
        run.stats.clear();
        run.hash = vfxHashMix(1469598103934665603ull, setup.seed);
        const size_t columns = times.size();
        const size_t compositeRow = rows.size();

        for (size_t col = 0; col < columns; col++){
            const double t = times[col];
            scene.setSoloLayer(-1);
            scene.seek(t);
            VfxPixels black, white;
            if (!vfxRenderPair(scene, setup, black, white, error))
                return false;
            const vfx::FrameState* frame = scene.frame();
            const uint32_t live = frame ? frame->totals.liveLayers : 0u;
            const int64_t particles = (int64_t)scene.particleCount();
            VfxFrameStats stats;
            stats.time = t;
            stats.width = setup.width;
            stats.height = setup.height;
            stats.composite = vfxRenderStats(vfxMeasurePixels(black, white), std::string(), live > 0, particles);
            run.hash = vfxHashMix(run.hash, scene.stateHash());
            run.hash = vfxPixelHash(black, run.hash);
            const size_t composite = compositeRow * columns + col;
            run.labels[composite] = vfxCellLabel(t, live, setup.particles ? particles : -1);
            if (!setup.sceneDraw){
                VfxPixels shown;
                vfxComposeOver(black, white, setup.backdrop, shown);
                run.images[composite] = vfxRenderImage(std::move(shown));
            }
            for (size_t r = 0; r < rows.size(); r++){
                const int32_t index = rows[r];
                scene.setSoloLayer(index);
                VfxPixels layerBlack, layerWhite;
                if (!vfxRenderPair(scene, setup, layerBlack, layerWhite, error))
                    return false;
                const vfx::FrameState* layerFrame = scene.frame();
                const bool layerLive = layerFrame && (size_t)index < layerFrame->layers.size() && layerFrame->layers[(size_t)index].live;
                const vfx::CompiledLayer& layer = compiled.layers[(size_t)index];
                stats.layers.push_back(vfxRenderStats(vfxMeasurePixels(layerBlack, layerWhite), layer.id, layerLive, -1));
                const size_t cell = r * columns + col;
                char when[32];
                std::snprintf(when, sizeof(when), "  t=%.2fs", t);
                run.labels[cell] = vfxRenderLayerName(layer) + when;
                if (!setup.sceneDraw){
                    VfxPixels shown;
                    vfxComposeOver(layerBlack, layerWhite, setup.backdrop, shown);
                    run.images[cell] = vfxRenderImage(std::move(shown));
                }
            }
            scene.setSoloLayer(-1);
            run.stats.push_back(std::move(stats));
        }

        if (setup.sceneDraw){
            // the shown cells: the background, the Figure and the Look of the request
            for (size_t col = 0; col < columns; col++){
                shown.setSoloLayer(-1);
                shown.seek(times[col]);
                for (size_t row = 0; row <= compositeRow; row++){
                    shown.setSoloLayer(row < rows.size() ? rows[row] : -1);
                    VfxPixels pixels;
                    if (!vfxRenderPass(shown, setup.background, setup.skySource, setup.figure, &setup, setup.width, setup.height, pixels, error))
                        return false;
                    run.images[row * columns + col] = vfxRenderImage(std::move(pixels));
                }
            }
            shown.setSoloLayer(-1);
        }
        return true;
    }

    // The determinism pass: the same times again (a Simulated emitter re-simulates from zero on the
    // first, backward, seek), hashed as the first run was
    bool vfxRenderRunHash(VfxPreviewScene& scene, const VfxRenderSetup& setup, const std::vector<double>& times, uint64_t& hash, std::string& error){
        hash = vfxHashMix(1469598103934665603ull, setup.seed);
        scene.setSoloLayer(-1);
        for (double t : times){
            scene.seek(t);
            VfxPixels black;
            if (!vfxRenderPass(scene, VfxSceneBackground::Black, nullptr, setup.pairFigure, nullptr, setup.width, setup.height, black, error))
                return false;
            hash = vfxHashMix(hash, scene.stateHash());
            hash = vfxPixelHash(black, hash);
        }
        return true;
    }

    void vfxRenderCompose(const VfxRenderRun& run, const vfx::CompiledEffect& compiled, size_t columns, size_t rows, int width, int height,
                          VfxFilmstrip& out){
        out.cells.clear();
        out.cellWidth = width;
        out.cellHeight = height;
        if (run.plan.empty() || columns == 0){
            out.image.clear();
            return;
        }
        PoseSheetLayout layout;
        layout.columns = (int)columns;
        layout.rows = (int)rows;
        layout.cellWidth = width;
        layout.cellHeight = height;
        PoseContactSheet sheet(layout);
        for (size_t k = 0; k < run.plan.size(); k++){
            const VfxCellPlan& plan = run.plan[k];
            sheet.setCell(plan.col, plan.row, run.images[k]);
            sheet.setLabel(plan.col, plan.row, run.labels[k]);
            VfxFilmstripCell cell;
            cell.time = plan.time;
            cell.row = plan.row;
            cell.col = plan.col;
            if (plan.layer >= 0 && (size_t)plan.layer < compiled.layers.size())
                cell.layer = compiled.layers[(size_t)plan.layer].id;
            cell.label = run.labels[k];
            out.cells.push_back(std::move(cell));
        }
        out.image = sheet.getImage();
    }

    // ---- the scene mode's component, read by its reflected field names (VisualEffectComponent)

    struct VfxRenderComponent {
        struct Binding {
            std::string path;
            int mode = 0;               // 0 Authored, 1 Endpoints, 2 Spline
            Vector3 from;
            Vector3 to;
        };
        struct Override {
            std::string name;
            std::string type;
            float value = 0.0f;
            Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
            Gradient gradient;
            bool hasGradient = false;
        };
        std::string effect;
        uint32_t seed = 0;
        bool screenEffects = true;
        std::vector<Binding> bindings;
        std::vector<Override> overrides;
    };

    const void* vfxRenderFieldOf(const reflect::ComponentDesc& desc, void* component, const std::string& path, reflect::Kind kind){
        const reflect::FieldRef ref = reflect::resolve(desc, component, path);
        if (!ref || ref.field->kind != kind)
            return nullptr;
        return ref.ref;
    }

    size_t vfxRenderArraySize(const reflect::ComponentDesc& desc, void* component, const std::string& path){
        const reflect::FieldRef ref = reflect::resolve(desc, component, path);
        if (!ref || !ref.field->arrayOps)
            return 0;
        return ref.field->arrayOps->size(ref.ref);
    }

    std::string vfxRenderString(const reflect::ComponentDesc& desc, void* component, const std::string& path){
        const void* value = vfxRenderFieldOf(desc, component, path, reflect::Kind::String);
        return value ? *static_cast<const std::string*>(value) : std::string();
    }

    bool vfxRenderReadComponent(const reflect::ComponentDesc& desc, void* component, VfxRenderComponent& out, std::string& error){
        const reflect::FieldRef effect = reflect::resolve(desc, component, "effect");
        if (!effect || effect.field->asset != reflect::AssetKind::VisualEffect){
            error = "The Visual Effect component of this build has no Effect field to read. Nothing was rendered.";
            return false;
        }
        out.effect = static_cast<const AssetRef*>(effect.ref)->path;
        if (const void* seed = vfxRenderFieldOf(desc, component, "seed", reflect::Kind::UInt))
            out.seed = *static_cast<const uint32_t*>(seed);
        if (const void* autoSeed = vfxRenderFieldOf(desc, component, "autoRandomSeed", reflect::Kind::Bool)){
            // R32: an automatic seed changes on every play; the preview shows the effect's own
            if (*static_cast<const bool*>(autoSeed))
                out.seed = 0;
        }
        if (const void* screen = vfxRenderFieldOf(desc, component, "screenEffects", reflect::Kind::Bool))
            out.screenEffects = *static_cast<const bool*>(screen);
        const size_t bindings = vfxRenderArraySize(desc, component, "paths");
        for (size_t i = 0; i < bindings; i++){
            const std::string at = "paths[" + std::to_string(i) + "].";
            VfxRenderComponent::Binding binding;
            binding.path = vfxRenderString(desc, component, at + "path");
            const reflect::FieldRef mode = reflect::resolve(desc, component, at + "mode");
            if (mode && mode.field->kind == reflect::Kind::Enum)
                binding.mode = reflect::readEnum(*mode.field, mode.ref);
            if (const void* from = vfxRenderFieldOf(desc, component, at + "from", reflect::Kind::Vector3))
                binding.from = *static_cast<const Vector3*>(from);
            if (const void* to = vfxRenderFieldOf(desc, component, at + "to", reflect::Kind::Vector3))
                binding.to = *static_cast<const Vector3*>(to);
            out.bindings.push_back(binding);
        }
        const size_t overrides = vfxRenderArraySize(desc, component, "overrides");
        for (size_t i = 0; i < overrides; i++){
            const std::string at = "overrides[" + std::to_string(i) + "].";
            VfxRenderComponent::Override value;
            value.name = vfxRenderString(desc, component, at + "name");
            value.type = vfxRenderString(desc, component, at + "type");
            if (const void* number = vfxRenderFieldOf(desc, component, at + "value", reflect::Kind::Float))
                value.value = *static_cast<const float*>(number);
            if (const void* color = vfxRenderFieldOf(desc, component, at + "color", reflect::Kind::Vector4))
                value.color = *static_cast<const Vector4*>(color);
            // the component's `gradient` member is a Gradient (its reflection's own type)
            const reflect::FieldRef gradient = reflect::resolve(desc, component, at + "gradient");
            if (gradient){
                value.gradient = *static_cast<const Gradient*>(gradient.ref);
                value.hasGradient = true;
            }
            out.overrides.push_back(value);
        }
        return true;
    }

}

vfx::VfxBounds vfxRenderFraming(const VfxRunInputs& inputs){
    vfx::EvalContext base;
    base.seed = inputs.seed;
    vfx::VfxBounds bounds = vfx::boundsOverRun(inputs.compiled, kVfxRenderBoundsSamples, &base);
    // the evaluator knows where an emitter is, not where its particles go
    bounds.add(estimateVfx(inputs).bounds);
    return bounds;
}

// ---------------------------------------------------------------- filmstrip

bool renderVfxFilmstrip(Project* project, const VfxPreviewRequest& request, VfxRunInputs& inputs, VfxFilmstrip& out, std::string& error){
    out = VfxFilmstrip();
    inputs.stats.clear();
    inputs.firstRunHash.clear();
    inputs.secondRunHash.clear();
    if (inputs.times.empty())
        return true;
    int width = 0, height = 0;
    vfxCellSize(request.cellSize, vfxHasScreenLayers(inputs.compiled), width, height);
    VfxRenderSetup setup;
    const std::string& look = request.look.empty() ? inputs.document.preview.look : request.look;
    if (!vfxRenderPrepare(project, request.view, request.background, look, inputs.document, request.path.empty(), inputs.seed,
                          vfxRenderFraming(inputs), width, height, setup, error))
        return false;
    VfxPreviewScene& scene = vfxRenderScene();
    VfxPreviewScene& shown = vfxRenderShownScene();
    vfxRenderConfigure(scene, setup);
    if (setup.sceneDraw)
        vfxRenderConfigure(shown, setup);
    VfxRenderRun run;
    if (!vfxRenderRunCells(scene, shown, setup, inputs.times, request.layers, run, error))
        return false;
    uint64_t second = 0;
    if (!vfxRenderRunHash(scene, setup, inputs.times, second, error))
        return false;
    const size_t rows = request.layers ? setup.asset->compiled().layers.size() + 1 : 1;
    vfxRenderCompose(run, setup.asset->compiled(), inputs.times.size(), rows, setup.width, setup.height, out);
    inputs.stats = std::move(run.stats);
    inputs.firstRunHash = vfxHashText(run.hash);
    inputs.secondRunHash = vfxHashText(second);
    return true;
}

// ---------------------------------------------------------------- variants

bool renderVfxVariants(Project* project, const VfxPreviewRequest& request, const std::vector<VfxVariant>& variants, VfxFilmstrip& out,
                       std::string& error){
    out = VfxFilmstrip();
    if (variants.empty()){
        error = "No variant to render. Nothing was rendered.";
        return false;
    }
    if (variants.size() > kVfxRenderMaxVariants){
        error = "At most " + std::to_string(kVfxRenderMaxVariants) + " variants render in one image; " + std::to_string(variants.size()) +
                " were given. Nothing was rendered.";
        return false;
    }
    // every variant's times and compile, and one framing for all of them so they compare
    std::vector<VfxRunInputs> runs(variants.size());
    std::vector<VfxPreviewRequest> requests(variants.size(), request);
    vfx::VfxBounds bounds;
    bool screenLayers = false;
    size_t columns = 0;
    for (size_t i = 0; i < variants.size(); i++){
        VfxPreviewRequest& r = requests[i];
        r.path.clear();
        r.hasDocument = true;
        r.document = variants[i].document;
        r.layers = false;
        if (!buildVfxRunInputs(project, r, runs[i], error)){
            error = "Variant \"" + variants[i].label + "\": " + error;
            return false;
        }
        bounds.add(vfxRenderFraming(runs[i]));
        screenLayers = screenLayers || vfxHasScreenLayers(runs[i].compiled);
        columns = std::max(columns, runs[i].times.size());
    }
    if (columns == 0)
        return true;
    int width = 0, height = 0;
    vfxCellSize(request.cellSize, screenLayers, width, height);
    PoseSheetLayout layout;
    layout.columns = (int)columns;
    layout.rows = (int)variants.size();
    layout.cellWidth = width;
    layout.cellHeight = height;
    PoseContactSheet sheet(layout);
    VfxPreviewScene& scene = vfxRenderScene();
    VfxPreviewScene& shown = vfxRenderShownScene();
    // The rows already drawn by the same request, kept across its `not_ready:` returns: a call made
    // again started over at the first row, whose effect replaced the next row's in the scene, so the
    // later rows' loads (shaders, pipelines, patterns) never ended and a sheet of two effects waited
    // for ever (test_vfx's library sheet and try rows)
    std::string signature = request.view + "\n" + request.background + "\n" + request.look + "\n" + std::to_string(width) + "x" +
                            std::to_string(height);
    for (size_t i = 0; i < variants.size(); i++)
        signature += "\n" + variants[i].label + "\n" + std::to_string(runs[i].seed) + "\n" + vfx::VfxCodec::write(runs[i].document);
    static std::string* doneSignature = new std::string();
    static std::vector<VfxRenderRun>* doneRuns = new std::vector<VfxRenderRun>();
    if (*doneSignature != signature){
        *doneSignature = signature;
        doneRuns->clear();
    }
    for (size_t i = 0; i < variants.size(); i++){
        if (i >= doneRuns->size()){
            const VfxRunInputs& inputs = runs[i];
            VfxRenderSetup setup;
            const std::string& look = request.look.empty() ? inputs.document.preview.look : request.look;
            if (!vfxRenderPrepare(project, request.view, request.background, look, inputs.document, true, inputs.seed, bounds, width, height,
                                  setup, error))
                return false;
            vfxRenderConfigure(scene, setup);
            if (setup.sceneDraw)
                vfxRenderConfigure(shown, setup);
            VfxRenderRun next;
            if (!vfxRenderRunCells(scene, shown, setup, inputs.times, false, next, error))
                return false;
            doneRuns->push_back(std::move(next));
        }
        const VfxRenderRun& run = (*doneRuns)[i];
        for (size_t k = 0; k < run.plan.size(); k++){
            const VfxCellPlan& plan = run.plan[k];
            // the variant's name heads its row
            const std::string label = plan.col == 0 ? variants[i].label + "  " + run.labels[k] : run.labels[k];
            sheet.setCell(plan.col, (int)i, run.images[k]);
            sheet.setLabel(plan.col, (int)i, label);
            VfxFilmstripCell cell;
            cell.time = plan.time;
            cell.row = (int)i;
            cell.col = plan.col;
            cell.label = label;
            out.cells.push_back(std::move(cell));
        }
    }
    doneSignature->clear();
    doneRuns->clear();
    out.image = sheet.getImage();
    out.cellWidth = width;
    out.cellHeight = height;
    return true;
}

// ---------------------------------------------------------------- still

bool renderVfxStill(Project* project, const VfxPreviewRequest& request, double time, int width, int height, PoseImage& out, std::string& error){
    out.clear();
    VfxPreviewRequest r = request;
    r.frames = 0;
    r.times.clear();
    r.layers = false;
    VfxRunInputs inputs;
    if (!buildVfxRunInputs(project, r, inputs, error))
        return false;
    double at = time;
    if (at < 0.0){
        // the busiest time of the whole run (a one-shot's particle tail too): the most live layers,
        // then the most particles (R59)
        inputs.sampleEnd = vfxRunEnd(VfxTimingTable::compute(inputs.document, inputs.resolve));
        const VfxEstimates estimates = estimateVfx(inputs);
        std::vector<VfxBusySample> samples;
        for (const VfxSample& sample : estimates.samples)
            samples.push_back({sample.t, sample.liveLayers, sample.particles});
        at = vfxBusiestTime(samples);
    }
    VfxRenderSetup setup;
    const std::string& look = request.look.empty() ? inputs.document.preview.look : request.look;
    if (!vfxRenderPrepare(project, request.view, request.background, look, inputs.document, request.path.empty(), inputs.seed,
                          vfxRenderFraming(inputs), width, height, setup, error))
        return false;
    VfxPreviewScene& scene = vfxRenderScene();
    VfxPreviewScene& shown = vfxRenderShownScene();
    vfxRenderConfigure(scene, setup);
    if (setup.sceneDraw)
        vfxRenderConfigure(shown, setup);
    VfxRenderRun run;
    if (!vfxRenderRunCells(scene, shown, setup, std::vector<double>{at}, false, run, error))
        return false;
    out = std::move(run.images.front());
    return true;
}

// ---------------------------------------------------------------- scene mode

bool renderVfxSceneFilmstrip(Project* project, uint32_t sceneId, Entity entity, const VfxPreviewRequest& request, VfxRunInputs& inputs,
                             VfxFilmstrip& out, std::string& error){
    out = VfxFilmstrip();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    Scene* live = sceneProject ? sceneProject->scene : nullptr;
    if (!live){
        error = "Scene " + std::to_string(sceneId) + " is not open. Nothing was rendered.";
        return false;
    }
    if (entity == NULL_ENTITY || !live->isEntityCreated(entity)){
        error = "GameObject " + std::to_string(entity) + " is not in scene " + std::to_string(sceneId) + ". Nothing was rendered.";
        return false;
    }
    const reflect::ComponentDesc* desc = reflect::findByKey("visualeffect");
    void* component = desc ? desc->find(live, entity) : nullptr;
    if (!component){
        error = "\"" + live->getEntityName(entity) + "\" has no Visual Effect component: add_component adds one. Nothing was rendered.";
        return false;
    }
    // what the component plays, copied: the live scene is only read (AC30)
    VfxRenderComponent values;
    if (!vfxRenderReadComponent(*desc, component, values, error))
        return false;
    if (values.effect.empty()){
        error = "The Visual Effect of \"" + live->getEntityName(entity) + "\" has no Effect: set its effect property. Nothing was rendered.";
        return false;
    }
    VfxPreviewRequest r = request;
    r.path = values.effect;
    r.hasDocument = false;
    if (r.seed == 0)
        r.seed = values.seed;
    if (!buildVfxRunInputs(project, r, inputs, error))
        return false;
    inputs.stats.clear();
    inputs.firstRunHash.clear();
    inputs.secondRunHash.clear();
    if (inputs.times.empty())
        return true;

    // the scene's main camera, as it is now
    const Entity cameraEntity = live->getCamera();
    const CameraComponent* camera = cameraEntity != NULL_ENTITY ? live->findComponent<CameraComponent>(cameraEntity) : nullptr;
    const Transform* cameraTransform = cameraEntity != NULL_ENTITY ? live->findComponent<Transform>(cameraEntity) : nullptr;
    if (!camera || !cameraTransform){
        error = "Scene " + std::to_string(sceneId) + " has no main camera to look through. Nothing was rendered.";
        return false;
    }
    const float aspect = camera->aspect > 0.0f && std::isfinite(camera->aspect) ? camera->aspect : 16.0f / 9.0f;
    const int height = std::clamp(request.cellSize, 16, kVfxRenderMaxSide);
    int width = (int)std::lround((double)height * aspect);
    width = std::clamp(width + (width & 1), 16, kVfxRenderMaxSide);

    VfxRenderSetup setup;
    if (!vfxRenderPrepare(project, request.view, std::string(), std::string(), inputs.document, false, inputs.seed, vfx::VfxBounds(), width,
                          height, setup, error))
        return false;
    // R93: through the scene's camera and post-processing, over its sky; the effect's preview
    // settings (its camera, background, Look, Figure, plates) do not apply
    setup.camera.position = cameraTransform->worldPosition;
    setup.camera.target = cameraTransform->worldPosition + (camera->worldDirection.squaredLength() > 0.0f ? camera->worldDirection : Vector3(0.0f, 0.0f, -1.0f));
    setup.camera.up = camera->worldUp.squaredLength() > 0.0f ? camera->worldUp : Vector3(0.0f, 1.0f, 0.0f);
    setup.camera.fovY = camera->yfov > 0.0f ? camera->yfov : kVfxPreviewFov;
    setup.camera.aspect = (float)width / (float)height;
    setup.camera.nearClip = std::max(0.001f, camera->nearClip);
    setup.camera.farClip = std::max(setup.camera.nearClip * 2.0f, camera->farClip);
    setup.look = true;
    setup.lookSettings = live->getPostProcessing();
    setup.lookPasses = live->getPostProcessPasses();
    setup.background = VfxSceneBackground::Sky;
    setup.skySource = live;
    setup.figure = false;
    setup.backdropPlate.clear();
    setup.foregroundPlate.clear();
    setup.sceneDraw = true;

    VfxPreviewScene& scene = vfxRenderScene();
    VfxPreviewScene& shown = vfxRenderShownScene();
    const Transform* transform = live->findComponent<Transform>(entity);
    // the measuring scene and the shown cells' play the component's instance alike
    for (VfxPreviewScene* each : {&scene, &shown}){
        vfxRenderConfigure(*each, setup);
        each->setTransform(transform ? transform->modelMatrix : Matrix4());
        each->setScreenEffects(values.screenEffects);
        vfx::VfxInstance& instance = each->editInstance();
        for (const VfxRenderComponent::Binding& binding : values.bindings){
            // Endpoints land the path on two points (R29); a Spline binding draws the authored path
            if (binding.mode == 1)
                instance.setPathEndpoints(binding.path, binding.from, binding.to);
        }
        for (const VfxRenderComponent::Override& value : values.overrides){
            if (value.type == "color")
                instance.setColor(value.name, value.color);
            else if (value.type == "gradient" && value.hasGradient)
                instance.setGradient(value.name, value.gradient);
            else
                instance.setFloat(value.name, value.value);
        }
    }

    VfxRenderRun run;
    if (!vfxRenderRunCells(scene, shown, setup, inputs.times, request.layers, run, error))
        return false;
    uint64_t second = 0;
    if (!vfxRenderRunHash(scene, setup, inputs.times, second, error))
        return false;
    const size_t rows = request.layers ? setup.asset->compiled().layers.size() + 1 : 1;
    vfxRenderCompose(run, setup.asset->compiled(), inputs.times.size(), rows, setup.width, setup.height, out);
    inputs.stats = std::move(run.stats);
    inputs.firstRunHash = vfxHashText(run.hash);
    inputs.secondRunHash = vfxHashText(second);
    // nothing of the instance's values reaches the next render
    for (VfxPreviewScene* each : {&scene, &shown}){
        each->clearInstanceValues();
        each->setTransform(Matrix4());
    }
    return true;
}

// ---------------------------------------------------------------- capture

bool captureVfxFrames(Project* project, const VfxCaptureRequest& request, VfxCapture& out, std::string& error){
    out = VfxCapture();
    if (!(request.fps > 0.0) || request.fps > 120.0){
        error = "fps is above 0 and at most 120. Nothing was captured.";
        return false;
    }
    if (request.cellWidth < 16 || request.cellHeight < 16 || request.cellWidth > kVfxRenderMaxSide || request.cellHeight > kVfxRenderMaxSide){
        error = "A cell is 16 to " + std::to_string(kVfxRenderMaxSide) + " pixels a side. Nothing was captured.";
        return false;
    }
    VfxPreviewRequest r;
    r.path = request.path;
    r.hasDocument = request.hasDocument;
    r.document = request.document;
    r.seed = request.seed;
    r.frames = 0;
    r.view = request.view;
    r.background = request.background;
    VfxRunInputs inputs;
    if (!buildVfxRunInputs(project, r, inputs, error))
        return false;
    const vfx::VfxDocument& document = inputs.document;

    // the range: the effect's duration, and a one-shot's last particles (R43)
    const double start = std::max(0.0, request.start);
    double end = request.end;
    if (end < 0.0)
        end = vfxRunEnd(VfxTimingTable::compute(document, inputs.resolve));
    if (!(end > start)){
        error = "The range is empty: end is after start. Nothing was captured.";
        return false;
    }
    const double count = std::ceil((end - start) * request.fps - 1e-6);
    if (count > (double)kVfxRenderMaxCaptureFrames){
        char text[160];
        std::snprintf(text, sizeof(text), "%.0f frames at %.3g fps over %.3g s: at most %d. Lower fps or the range. Nothing was captured.",
                      count, request.fps, end - start, kVfxRenderMaxCaptureFrames);
        error = text;
        return false;
    }
    const std::vector<double> times = vfxCaptureTimes(request.fps, start, end, kVfxRenderMaxCaptureFrames);

    VfxRenderSetup setup;
    const std::string look = request.includeLook ? (request.look.empty() ? document.preview.look : request.look) : std::string();
    if (!vfxRenderPrepare(project, request.view, request.background, look, document, request.path.empty(), inputs.seed,
                          vfxRenderFraming(inputs), request.cellWidth, request.cellHeight, setup, error, false))
        return false;
    // a capture holds the effect, not the preview's dummy
    setup.figure = false;
    setup.pairFigure = false;
    // with a Look (or the shown background) it draws through the shown cells' scene: the measuring
    // scene never has one
    VfxPreviewScene& scene = (setup.look || request.opaque) ? vfxRenderShownScene() : vfxRenderScene();
    vfxRenderConfigure(scene, setup);
    const vfx::CompiledEffect& compiled = setup.asset->compiled();

    if (!request.opaque){
        // R45: the screen-space kinds stay live in a game; a sheet never holds them
        scene.setScreenEffects(false);
        for (size_t i = 0; i < compiled.layers.size(); i++){
            const vfx::CompiledLayer& layer = compiled.layers[i];
            if (layer.type != vfx::LayerType::Screen && layer.type != vfx::LayerType::Overlay && !layer.screenSpace())
                continue;
            scene.setLayerHidden((uint32_t)i, true);
            out.warnings.push_back("\"" + vfxRenderLayerName(layer) + "\" (" + std::string(vfx::layerTypeLabel(layer.type)) +
                                   ") is not captured: Screen, Overlay and Screen-space Lettering layers stay live.");
        }
        if (setup.look)
            out.warnings.push_back("The Look makes the alpha approximate: post-processing changes pixels the effect does not cover. Capture opaque for an "
                                   "exact Look.");
    }
    for (const vfx::CompiledLayer& layer : compiled.layers){
        if (layer.hasSurface() && layer.surface.params.softIntersection > 0.0f)
            out.warnings.push_back("Soft Intersection of \"" + vfxRenderLayerName(layer) + "\" is dropped: a capture has no scene to read.");
    }
    if (setup.background == VfxSceneBackground::Plates && !scene.platesMissing().empty())
        out.warnings.push_back("Plates: " + scene.platesMissing() + ".");

    // where the effect's origin lands, and the world a frame spans (a Baked quad's pivot and size)
    const Vector3 origin(0.0f, 0.0f, 0.0f);
    Vector2 pixel;
    if (vfxWorldToPixel(setup.camera, origin, (float)setup.width, (float)setup.height, pixel)){
        out.originX = pixel.x;
        out.originY = pixel.y;
    }
    out.worldSize = vfxViewWidthAt(setup.camera, origin);
    bool additive = true;
    bool baked = false;
    for (const vfx::CompiledLayer& layer : compiled.layers){
        if (!layer.enabled)
            continue;
        switch (layer.type){
            case vfx::LayerType::Ribbon:
            case vfx::LayerType::Mesh:
                baked = true;
                additive = additive && layer.surface.params.additive >= 0.999f;
                break;
            case vfx::LayerType::Media:
                baked = true;
                additive = additive && layer.media.params.additive >= 0.999f;
                break;
            case vfx::LayerType::Particles:
            case vfx::LayerType::Lettering:
                if (!layer.screenSpace()){
                    baked = true;
                    additive = false;
                }
                break;
            default:
                break;
        }
    }
    out.additive = baked && additive;
    out.recipe = vfx::bakeRecipeHash(document);
    out.look = request.opaque ? std::string() : look;

    for (double t : times){
        scene.seek(t);
        if (request.opaque){
            // Record Video: the frame as the preview shows it, on its background with the Look (R46)
            VfxPixels shown;
            if (!vfxRenderPass(scene, setup.background, setup.skySource, false, &setup, setup.width, setup.height, shown, error))
                return false;
            out.frames.push_back(vfxRenderImage(std::move(shown)));
            continue;
        }
        VfxPixels black, white;
        if (!vfxRenderPass(scene, VfxSceneBackground::Black, nullptr, false, &setup, setup.width, setup.height, black, error) ||
            !vfxRenderPass(scene, VfxSceneBackground::White, nullptr, false, &setup, setup.width, setup.height, white, error))
            return false;
        const PoseImage onBlack = vfxRenderImage(std::move(black));
        const PoseImage onWhite = vfxRenderImage(std::move(white));
        PoseImage frame;
        if (!vfxDeriveAlpha(onBlack, onWhite, frame, error, VfxAlphaMode::Straight))
            return false;
        out.frames.push_back(std::move(frame));
    }
    scene.clearHiddenLayers();
    scene.setScreenEffects(true);
    return true;
}

}
