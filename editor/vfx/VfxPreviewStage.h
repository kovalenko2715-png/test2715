// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Contract (docs/specs/VFX-visual-effects.md D12, R60, R62)
// - Purpose: the interactive viewport of a Visual Effect that the Visual Effect Designer and the
//   Inspector's asset page embed: a VfxPreviewScene (the one preview renderer's scene) with its own
//   clock (play, pause, loop, speed, a loop range, frame steps, seeks) and preview seed (Reroll
//   changes it; an edit keeps both), an orbit, pan and zoom camera with Reframe, the view toggles
//   (Paths with one path highlighted, Grid, Figure, Bloom), the background, solo and hidden layers,
//   a statistics line, and the queries a tool drawing on top needs (rays, projections, the pivot,
//   the camera's basis). No path editing or gizmo here.
// - Drawing: draw(size) shows the last frame as an ImGui image and takes the view's input; the
//   frame itself is drawn by processFrame() (App::engineRender, inside the editor frame that draws),
//   only while the stage plays or something changed (a still stage draws nothing: an idle editor
//   does not draw). Its frame requester keeps an idle editor drawing while it plays or waits.
// - Edits: setDocument on a stage showing the same effect replaces its document in place (the
//   shared effect asset's setDocument): the clock and the seed hold, and the stage seeks to the
//   held time again. A VisualEffectDocument is followed through its listener.
// - Thread-safety: main thread.

#include "VfxPreviewMath.h"
#include "VfxPreviewScene.h"

#include "imgui.h"
#include "math/Vector3.h"
#include "vfx/VfxDocument.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    class VisualEffectDocument;

    enum class VfxStageBackground : uint8_t { Dark, Light, Checker, Sky, Plates };

    struct VfxStageStats {
        uint32_t particles = 0;         // live, over every Particles layer
        uint32_t draws = 0;             // the live layers' draws (R50) and the screen pass's
        uint32_t liveLayers = 0;
        uint32_t layers = 0;            // in the effect
    };

    class VfxPreviewStage {
    public:
        // frames a second of a frame step (comma and period)
        static constexpr double STEP_FPS = 30.0;

        explicit VfxPreviewStage(Project* project);
        ~VfxPreviewStage();
        VfxPreviewStage(const VfxPreviewStage&) = delete;
        VfxPreviewStage& operator=(const VfxPreviewStage&) = delete;

        // ---- what it shows
        // follows the document's changes (commits, undo, a reload) with the clock and seed held
        void setDocument(std::shared_ptr<VisualEffectDocument> document);
        // a document that is not a file (a working copy, a hover preview of a scheme or a style)
        void setDocument(const vfx::VfxDocument& document);
        void clear();
        bool hasEffect() const;

        // ---- clock
        void play();
        void pause();
        bool isPlaying() const { return playing; }
        // plays again from the start (or the loop range's) at the end
        void setLoop(bool on) { loop = on; }
        bool getLoop() const { return loop; }
        void setSpeed(float speed);
        float getSpeed() const { return speed; }
        // seconds of the clip; end <= start turns the range off
        void setLoopRange(double start, double end);
        bool hasLoopRange() const { return loopRangeOn; }
        double getLoopStart() const { return loopStart; }
        double getLoopEnd() const { return loopEnd; }
        void seek(double seconds);
        // frames of STEP_FPS (negative: back); pauses
        void stepFrames(int frames);
        double getTime() const { return time; }
        // the effect's duration
        double getDuration() const;
        // where a play ends: the duration, or a one-shot's last particle (its timing table)
        double getRunEnd() const { return runEnd; }

        // ---- seed
        // the seed the stage plays (the document's until Reroll)
        uint32_t getSeed() const { return seed; }
        void setSeed(uint32_t seed);
        // a new preview seed; the document is untouched (R62)
        void reroll();

        // ---- view
        void orbit(float yawDegrees, float pitchDegrees);
        // screen points of the image, as a middle-button drag moves its content
        void pan(float dx, float dy);
        // a factor of the distance (< 1 comes closer)
        void zoom(float factor);
        // the document's preview camera, else the whole run's bounds from three quarters
        void reframe();
        void setPivot(const Vector3& pivot);
        Vector3 getPivot() const { return pivot; }
        void setShowPaths(bool on);
        bool getShowPaths() const { return showPaths; }
        // the path drawn brighter ("" none)
        void setHighlightPath(const std::string& pathId);
        void setShowGrid(bool on);
        bool getShowGrid() const { return showGrid; }
        void setShowFigure(bool on);
        bool getShowFigure() const { return showFigure; }
        void setBloom(bool on);
        bool getBloom() const { return bloom; }
        void setBackground(VfxStageBackground background);
        VfxStageBackground getBackground() const { return background; }
        // a layer by id; "" for none
        void setSoloLayer(const std::string& layerId);
        const std::string& getSoloLayer() const { return soloLayer; }
        void setLayerHidden(const std::string& layerId, bool hidden);
        bool isLayerHidden(const std::string& layerId) const;
        // off: draw() leaves the mouse to a tool drawn on top (a gizmo drag)
        void setNavigationEnabled(bool on) { navigation = on; }

        VfxStageStats stats() const;
        // "Particles 412   Draws 5   Layers 3 / 6"
        std::string statsLine() const;
        // what the last draw waited for ("" when it drew)
        const std::string& waitingFor() const { return waiting; }

        // ---- the ImGui view
        // The last frame at `size` (the stage draws the next one at that size), its input, and
        // the statistics line over its top-left corner
        void draw(ImVec2 size);
        // the image's place on screen in the last draw()
        ImVec2 imageMin() const { return shownMin; }
        ImVec2 imageSize() const { return shownSize; }

        // ---- picking (screen points of ImGui, the image as the last draw placed it)
        void screenToRay(ImVec2 position, Vector3& origin, Vector3& direction) const;
        // false behind the camera
        bool worldToScreen(const Vector3& point, ImVec2& out) const;
        // the camera the frame is drawn with (its basis: forward(), right(), trueUp())
        VfxCameraSetup camera() const;

        // ---- the editor (App)
        // every live stage that plays or changed draws its frame; inside the editor's drawing frame
        static void processFrame();
        static void releaseAllGpu();
        static void setFrameRequester(std::function<void()> requester);

    private:
        Project* project = nullptr;
        VfxPreviewScene scene;
        std::shared_ptr<VisualEffectDocument> followed;
        int listener = 0;
        std::shared_ptr<vfx::VfxEffectAsset> asset;
        std::string assetText;

        double time = 0.0;
        double runEnd = 1.0;
        bool playing = false;
        bool loop = true;
        float speed = 1.0f;
        bool loopRangeOn = false;
        double loopStart = 0.0;
        double loopEnd = 0.0;
        double pendingAdvance = 0.0;
        bool pendingSeek = true;
        uint32_t seed = 1;
        bool seedFromDocument = true;

        Vector3 pivot = Vector3(0.0f, 1.0f, 0.0f);
        float yaw = 25.8f;
        float pitch = 20.0f;
        float distance = 9.0f;
        bool framed = false;
        bool showPaths = false;
        std::string highlightPath;
        bool showGrid = false;
        bool showFigure = false;
        bool bloom = false;
        VfxStageBackground background = VfxStageBackground::Dark;
        std::string soloLayer;
        std::vector<std::string> hiddenLayers;
        bool navigation = true;

        int width = 256;
        int height = 256;
        bool dirty = true;
        bool guidesDirty = true;
        bool lookDirty = true;
        // the ImGui frame of the last draw(): a stage nobody shows lets its GPU objects go
        int shownFrame = -1000;
        bool released = true;
        std::string waiting;
        ImVec2 shownMin = ImVec2(0.0f, 0.0f);
        ImVec2 shownSize = ImVec2(0.0f, 0.0f);

        void apply(const vfx::VfxDocument& document);
        void stopFollowing();
        void changed() { dirty = true; }
        void tick(double dt);
        void renderFrame();
        void applyView();
        void applyLayers();
        std::vector<VfxGuideLine> guideLines() const;
        int32_t layerIndex(const std::string& layerId) const;
    };

    // ---- the editor's wiring of every Visual Effect preview (App)

    // The preview renderer becomes the source runVfxCheck uses (setVfxPreviewSource: the Designer's
    // Checks, the Inspector, preview_vfx), rendering for `project`; `frameRequester` keeps an idle
    // editor drawing while a stage plays or a render waits
    void installVfxPreviews(Project* project, std::function<void()> frameRequester);
    void uninstallVfxPreviews();
    // App::engineRender's span of a frame that draws: the renders draw only inside it
    void setVfxPreviewInEditorFrame(bool inFrame);
    // once a frame from App::engineRender: the stages' frames and the thumbnails' renders
    void processVfxPreviewFrame();
    // the graphics view goes away: every preview's GPU objects
    void releaseVfxPreviewGpu();

}
