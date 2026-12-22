// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Window > Visual Effects > Visual Effect Designer (docs/specs/VFX-visual-effects.md R62-R78;
// docs/editor/visual-effect-designer.md): where a person authors a `.vfx`. One window with internal
// regions, as the Title Designer (S82 D1): a toolbar, the Library (left, VfxLibraryPanel), the
// Viewport (centre: the private VfxPreviewStage with VfxViewportTools over it), Properties (right)
// and the Timeline (bottom, TimelineBars); regions resize and collapse, and below 960 px they become
// tabs. The Filmstrip and Checks region shares the right column.
//
// Every edit is a commit of the shared VisualEffectDocument: one named project undo step per
// gesture (a drag's commits merge by its key; Esc restores and leaves no step; a no-op makes none).
// Selection, the eye and solo, the clock and the view are view state, never undo steps (S82 D8).
//
// Every button, menu, shortcut and MCP call (focus_window {window: "vfx_designer"}) goes through the
// scripted API below, so tests drive what a person does.
//
// Closed, it costs nothing (R57): show() returns at its first line, and no stage, Library thumbnail,
// check run or In Context preview exists. Opening makes them; closing destroys them within the frame.
// Per-user view state is VfxDesignerPrefs (`.jasperengine/user/visual-effect-designer.yaml`).

#include "vfx/designer/VfxDesignerParts.h"
#include "widget/TimelineBars.h"

#include "ecs/Entity.h"
#include "texture/Texture.h"

#include "imgui.h"
#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::vfx {
    struct VfxDocument;
}

namespace jasperengine::editor {

    class Project;
    class PoseImage;

    namespace vfxedit {
        struct VfxPropertyRow;
        struct VfxCommitOptions;
        struct VfxTiming;
    }

    class VisualEffectDesignerWindow {
    public:
        static constexpr const char* WINDOW_NAME = "Visual Effect Designer";
        // MCP's JSON (editor_status, focus_window)
        using Json = nlohmann::json;

        explicit VisualEffectDesignerWindow(Project* project);
        ~VisualEffectDesignerWindow();
        VisualEffectDesignerWindow(const VisualEffectDesignerWindow&) = delete;
        VisualEffectDesignerWindow& operator=(const VisualEffectDesignerWindow&) = delete;

        void show();
        void setOpen(bool open);
        bool isOpen() const { return windowOpen; }
        bool isFocused() const { return focused; }
        void requestFocus();
        void resetForProjectSwitch();
        // the scene goes: an In Context preview on it ends without touching it
        void clearSceneState(uint32_t sceneId);
        // the editor settings were read: reopen on the effect it showed (per project)
        void restoreFromPrefs();
        // the ImGui rect of the window last frame (screenshot {view: "vfx_designer"})
        bool windowRect(ImVec2& min, ImVec2& max) const;
        // a text field has the keys: the window's commands wait
        bool typing() const;

        // ---- the scripted API: every UI entry and MCP call goes through these ----
        // opens a .vfx (absolute, project- or assets-relative) and shows the window
        bool open(const std::filesystem::path& path, std::string* error = nullptr);
        void closeDocument();
        std::filesystem::path documentPath() const;
        // layers by id or name ("id:<id>" too); empty clears; the last one is the primary
        bool selectLayers(const std::vector<std::string>& refs, std::string* error = nullptr);
        bool selectPath(const std::string& id, std::string* error = nullptr);
        void setTime(double seconds);
        double getTime() const;
        void play();
        void pause();
        void stepFrames(int frames);
        // "orbit" or "draw_path"
        bool setTool(const std::string& tool, std::string* error = nullptr);
        bool setLayerHidden(const std::string& ref, bool hidden, std::string* error = nullptr);
        // "" ends solo
        bool setSolo(const std::string& ref, std::string* error = nullptr);
        void setSearch(const std::string& query);
        // Add Layer (R70): a kind key ("ribbon") or a Layer Preset id; a Lettering layer from text
        // with an sfx template ("sfx/impact") creates its title in the same undo step (R17)
        bool addLayer(const std::string& kindOrPreset, const std::string& text, const std::string& templateRef, std::string* error = nullptr);
        // a bar's gesture as a drag makes it (TimelineBars' Gesture): edge "body", "start" or "end",
        // moved by `by` seconds over three steps, then released or (cancel) Esc; detach is Alt
        bool dragBar(const std::string& ref, const std::string& edge, float by, bool cancel, bool detach, std::string* error = nullptr);
        bool dragMarker(const std::string& marker, float by, bool cancel, std::string* error = nullptr);
        // the rows, front first (a row drag)
        bool reorderLayers(const std::vector<std::string>& refsFrontFirst, std::string* error = nullptr);
        bool setDuration(float seconds, std::string* error = nullptr);
        // a shape chip on a curve field of the selected layers
        bool applyCurveChip(const std::string& field, const std::string& chip, std::string* error = nullptr);
        // a field of the selected layers to a JSON value (null resets it), as a Properties row does
        bool setField(const std::string& field, const Json& value, std::string* error = nullptr);
        bool resetGroup(const std::string& group, std::string* error = nullptr);
        bool deleteSelection(std::string* error = nullptr);
        bool duplicateSelection(std::string* error = nullptr);
        bool copySelection();
        bool paste(std::string* error = nullptr);
        void selectAll();
        void frameSelection();
        // R71: the referenced .particles in the Particle Effect window, or the inline emitter as a
        // sub-document that commits through this effect's document
        bool openInParticleEffect(const std::string& ref, std::string* error = nullptr);
        // R75: the selected scene instance of this effect plays it over the open scene
        bool setInContext(bool on, std::string* error = nullptr);
        bool isInContext() const { return inContextEntity != NULL_ENTITY; }
        // R76: the Filmstrip and Checks run (frames 0: the report only); its rows show when done
        bool runChecks(int frames, std::string* error = nullptr);
        bool applyFix(int index, std::string* error = nullptr);
        void setChecksShown(bool shown);

        // the shortcut commands (vfxDesigner.*): true when it acted
        bool runCommand(const std::string& id);
        bool canRunCommand(const std::string& id) const;

        // editor_status' ui.vfx_designer and focus_window's `state`
        Json state() const;

    private:
        enum class Region : uint8_t { Viewport, Properties, Library, Timeline, Checks };

        Project* project = nullptr;
        bool windowOpen = false;
        bool focused = false;
        bool focusRequested = false;
        bool textActive = false;
        ImVec2 rectMin = ImVec2(0.0f, 0.0f), rectMax = ImVec2(0.0f, 0.0f);
        bool rectValid = false;
        bool narrow = false;
        Region narrowTab = Region::Viewport;
        bool narrowTabRequested = false;

        std::shared_ptr<vfxedit::VisualEffectDocument> document;
        std::string loadMessage;
        vfxedit::VfxDesignerSelection selection;

        // live while open (R57)
        std::unique_ptr<vfxedit::VfxPreviewStage> stage;
        std::unique_ptr<vfxedit::VfxViewportTools> tools;
        std::unique_ptr<vfxedit::VfxLibraryPanel> library;
        std::unique_ptr<vfxedit::VfxBakePanel> bake;

        // regions (per-user view state)
        float leftWidth = 260.0f;
        float rightWidth = 360.0f;
        float timelineHeight = 220.0f;
        bool libraryCollapsed = false;
        bool propertiesCollapsed = false;
        bool timelineCollapsed = false;
        bool checksShown = false;
        std::string statusMessage;

        // the timeline
        ui::TimelineBars timeline;
        uint32_t scriptGesture = 1u << 30;
        // the document as a timeline gesture found it (Esc puts it back), and the row a context menu is for
        std::unique_ptr<vfx::VfxDocument> timelineStart;
        std::string menuRow;
        // the timing table of the document's rev (recomputed when the document changes)
        mutable std::shared_ptr<vfxedit::VfxTiming> timingCache;
        mutable uint64_t timingRev = 0;
        mutable const vfxedit::VisualEffectDocument* timingDocument = nullptr;
        uint32_t durationDrag = 0;
        bool durationActive = false;
        float durationValue = 1.0f;

        // Add Layer's Lettering from text
        char letteringText[64] = "BOOM";
        int letteringTemplate = 0;

        // Properties
        std::string search;
        uint32_t propertySerial = 0;
        std::string propertyKey;                 // the merge key of the row gesture in flight
        std::unique_ptr<vfx::VfxDocument> propertyStart;

        // In Context (R75)
        uint32_t inContextScene = 0;
        Entity inContextEntity = NULL_ENTITY;
        double inContextTime = -1.0;

        // Filmstrip and Checks (R76)
        int checksFrames = 6;
        bool checksPending = false;
        bool checksQueued = false;
        uint64_t checksGeneration = 0;
        uint64_t checksRev = 0;
        std::string checksError;
        Json checksReport;
        Texture filmstrip;
        std::shared_ptr<PoseImage> filmstripPixels;
        std::vector<Texture> retiredTextures;
        int filmstripSerial = 0;

        // lifecycle
        void createLive();
        void releaseLive();
        void loadPrefs();
        void savePrefs();
        void pruneSelection();
        vfxedit::VfxDesignerContext context();
        std::string activePath() const;
        std::string layerId(const std::string& ref) const;
        // commits `next` as one step (`mergeKey` folds a drag); false with the reason in statusMessage
        bool commit(const vfx::VfxDocument& next, const std::string& stepName, const std::string& mergeKey = std::string(),
                    std::string* error = nullptr);
        bool commitWith(const vfx::VfxDocument& next, const vfxedit::VfxCommitOptions& options, std::string* error);
        // an op batch on the document as one step, with the Designer's op context; the added layers selected
        bool runOps(const nlohmann::ordered_json& ops, const std::string& stepName, std::string* error,
                    std::vector<std::string>* added = nullptr);

        // drawing (VisualEffectDesignerWindow.cpp)
        void showContents();
        void drawToolbar();
        void drawRegions(float width, float height);
        void drawNarrowTabs(float width, float height);
        void drawViewport(float width, float height);
        void drawLibrary(float width, float height);
        void drawRightColumn(float width, float height);
        void drawStatusBar();
        void tickInContext();
        void leaveInContext();

        // Timeline (VisualEffectDesignerTimeline.cpp)
        void drawTimeline(float width, float height);
        void drawTransport();
        void handleTimelineEdit(const timelinebars::Edit& edit);
        void drawRowMenu();
        timelinebars::Model timelineModel() const;
        const vfxedit::VfxTiming& timing() const;
        // a scripted gesture's edits, applied as the widget's are
        void flushGesture(std::vector<timelinebars::Edit>& edits);

        // Properties (VisualEffectDesignerProperties.cpp)
        void drawProperties();
        void drawLayerProperties();
        void drawDocumentProperties();
        void drawPathProperties();
        void drawParticlesSection(const std::string& layerId);
        void drawPropertyRow(const vfxedit::VfxPropertyRow& row);
        void drawGroupMenu(const std::string& group);
        // a row gesture's phase on the selected layers: values[i] is target i's new value (the
        // codec's JSON form; null resets it)
        void applyRowResult(const vfxedit::VfxPropertyRow& row, ui::EditPhase phase, const std::vector<nlohmann::ordered_json>& values);

        // Layers (VisualEffectDesignerLayers.cpp): Add Layer, the layer operations, Checks
        void drawAddLayerMenu();
        void drawChecks();
        void tickChecks();
        void runChecksNow(uint64_t generation);
        void releaseChecks();
    };

}
