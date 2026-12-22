// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Contract (docs/specs/VFX-visual-effects.md D11, D12, R9, R15, R34, R42, R43, R62)
// - Purpose: the GPU half of the one Visual Effect preview renderer: a private scene (never the
//   open scene, never added to the Engine) holding a camera, a light, the background (a clear
//   colour, the open scene's sky, or image plates in front of and behind the effect), the 1.75 m
//   Figure, guide lines (grid, paths) and ONE vfx::VfxInstance, drawn as a secondary view of its
//   own (Engine::drawView) into a target of its own and read back. VfxPreviewRender.cpp (the
//   filmstrips, stills, capture), VfxPreviewStage (the Designer's and the Inspector's viewport)
//   and the thumbnails all draw through it.
// - The instance reaches the scene's RenderSystem through this object, the scene's
//   VfxQueueSource: RenderSystem::setVfxQueueSource is one slot per RenderSystem, so per scene, and
//   this scene has no Visual Effect component, so its own VfxSystem never takes the slot.
// - Screen layers: the instance's flashes and overlays never reach the game's screen pass (the
//   global ScreenCollector is saved around the instance's update and put back, and what the
//   update submitted is kept here); this scene draws them over its own frame with the engine's
//   screen program (vfx::ScreenPassGpu), an Impact Frame reading a second draw of the frame. The
//   Screen layers' shake moves this camera by the frame's preview offset.
// - Clock: seek() is setTime plus an update with dt 0 (exact for layers that are functions of
//   time and Analytic emitters; a Simulated emitter re-simulates); advance() plays on. Shader time
//   is pinned to the effect's time while it draws.
// - Readiness: draw() returns Wait (with what it waits for) outside an editor frame that draws,
//   while the view, the scene's loads, the effect's shader variants (vfx::requestWarmUp), its
//   pattern and card images, the first draw's pipelines or any pipeline being compiled hold it, or
//   while the screen program is not built: a stand-in is never read back. Call again on a later
//   frame; the scene keeps what it loaded.
// - Editor builds only: it draws through Engine::drawView. Its GPU behaviour is checked through
//   preview_vfx and bake_vfx (tools/mcp/tests/test_vfx.py).
// - Thread-safety: main thread.

#include "VfxPreviewMath.h"

#include "SceneSettings.h"
#include "math/Vector4.h"
#include "texture/Framebuffer.h"
#include "vfx/VfxInstance.h"
#include "vfx/VfxRender.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
    class Camera;
    class Light;
    class Primitive;
    class LineRenderer;
    class Skybox;
    class CameraRender;
}

namespace jasperengine::editor::vfxedit {

    enum class VfxSceneBackground : uint8_t {
        Black,      // opaque black (the alpha derivation's first draw)
        White,      // opaque white (its second)
        Dark,
        Light,
        Clear,      // transparent black: the caller shows something under it
        Sky,        // the sky of the scene given to setBackground (its colour without a Skybox)
        Plates      // the backdrop and foreground plates (setPlates) over Dark
    };

    // one line of the guides (a grid, a path, a knot marker), world space
    struct VfxGuideLine {
        Vector3 from;
        Vector3 to;
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    };

    class VfxPreviewScene : public vfx::VfxQueueSource {
    public:
        enum class Status { Done, Wait };

        // `viewId`: the secondary view key its draws use (editor/render/RenderUtil.h)
        explicit VfxPreviewScene(uint32_t viewId);
        ~VfxPreviewScene() override;
        VfxPreviewScene(const VfxPreviewScene&) = delete;
        VfxPreviewScene& operator=(const VfxPreviewScene&) = delete;

        // ---- what plays (each keeps the clock: the next seek or advance shows the change)
        // null plays nothing
        void setEffect(std::shared_ptr<vfx::VfxEffectAsset> effect);
        const std::shared_ptr<vfx::VfxEffectAsset>& getEffect() const { return effect; }
        // 0: the document's
        void setSeed(uint32_t seed);
        uint32_t getSeed() const { return seed; }
        // draw only this compiled layer (-1: all); hidden layers draw nothing
        void setSoloLayer(int32_t layer);
        int32_t getSoloLayer() const { return solo; }
        void setLayerHidden(uint32_t layer, bool hidden);
        void clearHiddenLayers();
        // false: the Screen and Overlay layers request nothing (a capture without them)
        void setScreenEffects(bool on);
        // where the effect is (R25; identity: at the origin)
        void setTransform(const Matrix4& world);
        // the instance, for its per-instance values (exposed overrides, path bindings: a scene's
        // component copied); clearInstanceValues() drops them
        vfx::VfxInstance& editInstance();
        void clearInstanceValues();

        // ---- clock
        void seek(double seconds);
        void advance(double dt);
        double getTime() const { return time; }
        // the last update's frame (null before one), its live particles and state hash
        const vfx::FrameState* frame() const;
        uint32_t particleCount() const;
        uint64_t stateHash() const;
        bool finished() const;

        // ---- view
        void setCamera(const VfxCameraSetup& camera);
        const VfxCameraSetup& getCamera() const { return camera; }
        // the camera as the last update shakes it (its Screen layers' preview offset)
        VfxCameraSetup drawnCamera() const;
        void setShake(bool on) { shakeOn = on; }
        // `skySource`: the scene whose first Skybox (or background colour) Sky copies
        void setBackground(VfxSceneBackground background, Scene* skySource = nullptr);
        VfxSceneBackground getBackground() const { return background; }
        // image asset paths behind and in front of the effect (Plates); "" for none. A video
        // plate is not drawn: platesMissing() says so
        void setPlates(const std::string& backdrop, const std::string& foreground);
        const std::string& platesMissing() const { return plateProblem; }
        // the scene's post-processing (a Look, R42): null for none
        void setLook(const PostProcessingSettings* settings, const std::vector<PostProcessPass>* passes);
        void setFigure(bool on);
        void setGuides(const std::vector<VfxGuideLine>& lines);

        // ---- draw
        // Draws the last update's frame into target() at width x height; with `out`, reads it
        // back. Wait (with `waitingFor`) until everything it draws is ready.
        Status draw(int width, int height, VfxPixels* out, std::string& waitingFor);
        // the colour of the last draw (null before one)
        TextureRender* texture();
        int drawnWidth() const { return targetWidth; }
        int drawnHeight() const { return targetHeight; }
        // the draws the last frame's instance prepared (one queue item; its layers' draws are R50's)
        bool hasDraws() const;

        // the GPU objects and the private scene go (made again by the next draw)
        void releaseGpu();

        // ---- vfx::VfxQueueSource
        const std::vector<vfx::VfxQueueItem>& vfxQueueItems() const override { return items; }

        // App::engineRender marks the span of a frame that draws: draw() refuses outside it
        static void setInEditorFrame(bool inFrame);
        static bool isInEditorFrame();
        // called when a draw waits, so an idle editor draws the frame it waits for
        static void setFrameRequester(std::function<void()> requester);
        // every live scene's releaseGpu (the graphics view goes away)
        static void releaseAllGpu();

    private:
        uint32_t viewId = 0;
        Scene* scene = nullptr;
        Camera* cameraObject = nullptr;
        Light* light = nullptr;
        std::unique_ptr<Primitive> figureBody;
        std::unique_ptr<Primitive> figureHead;
        std::unique_ptr<Primitive> backdropPlate;
        std::unique_ptr<Primitive> foregroundPlate;
        std::unique_ptr<LineRenderer> guides;
        std::unique_ptr<Skybox> sky;
        bool sceneLoaded = false;
        bool warmed = false;

        Framebuffer target;
        Framebuffer frameCopy;
        int targetWidth = 0;
        int targetHeight = 0;
        bool drawn = false;
        std::unique_ptr<vfx::ScreenPassGpu> screenGpu;
        std::unique_ptr<CameraRender> screenPass;

        std::shared_ptr<vfx::VfxEffectAsset> effect;
        std::unique_ptr<vfx::VfxInstance> instance;
        uint32_t seed = 0;
        int32_t solo = -1;
        std::vector<bool> hidden;
        bool screenEffects = true;
        Matrix4 transform;
        double time = 0.0;
        bool updated = false;
        std::vector<vfx::VfxQueueItem> items;
        vfx::ScreenCollector screen;
        Vector2 shake = Vector2(0.0f, 0.0f);
        bool shakeOn = true;
        // the shader variants the effect draws with, asked until ready (one revision's)
        std::set<ShaderKey> warmKeys;
        uint32_t warmRevision = UINT32_MAX;
        const vfx::VfxEffectAsset* warmEffect = nullptr;
        bool warmBake = false;

        VfxCameraSetup camera;
        VfxSceneBackground background = VfxSceneBackground::Dark;
        Scene* skySource = nullptr;
        std::string backdropPath;
        std::string foregroundPath;
        std::string plateProblem;
        bool lookOn = false;
        PostProcessingSettings lookSettings;
        std::vector<PostProcessPass> lookPasses;
        bool sceneLookApplied = false;
        bool figureOn = false;
        std::vector<VfxGuideLine> guideLines;
        bool guidesDirty = false;

        void ensureInstance();
        void applyInstanceState();
        void update(double dt);
        void ensureScene();
        void applyBackground();
        void applyPlates(const VfxCameraSetup& drawCamera, float aspect);
        void applyLook();
        bool effectReady(std::string& waitingFor);
        bool drawScreen(int width, int height, std::string& waitingFor);
        Status drawNow(int width, int height, VfxPixels* out, std::string& waitingFor);
        void destroyScene();
    };

}
