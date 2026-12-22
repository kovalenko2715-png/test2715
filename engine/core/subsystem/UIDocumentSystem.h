// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef UIDOCUMENTSYSTEM_H
#define UIDOCUMENTSYSTEM_H

#include "Export.h"

#if !JASPERENGINE_HTMLUI
// a build without the HTML UI: its scenes' document system has no documents
#include "UIDocumentSystemNone.h"
#else

#include "SubSystem.h"
#include "UIDocumentInput.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"
#include "math/Rect.h"
#include "render/PipelineState.h"
#include "render/Render.h"
#include "component/UIDocumentComponent.h"
#include "htmlui/UIWorldRaycast.h"
#include "System.h"
#include "htmlui/HtmlUIRenderStats.h"
#include "object/ui/UIWorldAnchor.h"

#include <cstdint>
#include <memory>
#include <string>
#include <optional>
#include <unordered_map>
#include <functional>
#include <vector>

typedef struct lua_State lua_State;

// RmlUi stays out of the engine API (swappable core): forward declarations only
namespace Rml {
    class Context;
    class Element;
    class ElementDocument;
}

namespace jasperengine::htmlui::compat {
    struct CompatDocument;
    struct Diagnostic;
}

namespace jasperengine{

    class Framebuffer;
    class HtmlUIContext;
    class UIElement;
    struct UIDocumentContext;
    struct CameraComponent;
    struct Transform;

    // Per-package state of the phase-1 work (phase-1 spec §3.0): each struct is defined, and
    // created lazily, in its package's .cpp, so no package edits another's private members
    struct HtmlUIRenderState;   // p1-render  (UIDocumentSystemRender.cpp)
    struct HtmlUIInputState;    // p1-input   (UIDocumentSystemInput.cpp)
    struct HtmlUIScriptState;   // p1-lua     (UIDocumentSystemScript.cpp)
    struct HtmlUIReloadState;   // p1-editor  (UIDocumentSystemReload.cpp)
    struct HtmlUITextureState;  // p1-rtt     (UIDocumentSystemTexture.cpp)
    struct HtmlUICompatState;   // p2-html    (UIDocumentSystemCompat.cpp)
    struct HtmlUIStyleSheetState;   // S93 R29 (UIDocumentSystemStyle.cpp)

    enum class HtmlUIMessageLevel { Info, Warning, Error };

    // an RmlUi message attributed to a document (Inspector "Messages", getDocumentMessages)
    struct HtmlUIMessage {
        HtmlUIMessageLevel level = HtmlUIMessageLevel::Info;
        std::string text;
        std::string file;   // asset-relative; empty when RmlUi gave none
        int line = 0;       // 0 = unknown
    };

    // The HTML/CSS documents of a scene (UIDocumentComponent): one RmlUi context, created
    // the first time the scene has a document, drawn offscreen and composited in front of
    // the component UI by RenderSystem.
    class JASPERENGINE_API UIDocumentSystem : public SubSystem {
    public:
        UIDocumentSystem(Scene* scene);
        virtual ~UIDocumentSystem();

        void load() override;                 // nothing heavy: the context is created lazily in update()
        void destroy() override;              // destroy context, HtmlUI::release() if acquired
        // a view loss: the contexts, documents, DOM, element handles, listeners, data models and
        // scroll stay; their textures, geometry buffers and targets go and are made again when
        // they draw next (restoreGpu is load(): only documents that never loaded load)
        void releaseGpu() override;
        void update(double dt) override;
        void draw() override;                 // empty: RenderSystem drives drawing
        void onComponentAdded(Entity entity, ComponentId componentId) override;    // mark needReload
        void onComponentRemoved(Entity entity, ComponentId componentId) override;  // unload that document

        // RenderSystem hooks; one-line delegations to the context
        void renderOffscreen(const Rect& viewRect, bool deferScreen = false);   // context->render(viewRect)
        // #1078: with deferScreen, a screen document whose <img> shows a render target
        // (UIElement::setTexture) is drawn by renderDeferred instead, which RenderSystem calls after
        // the cameras that render into targets and before any pass composites the documents; a
        // frame without such an <img> draws as before. renderDeferred does nothing when nothing
        // waits (or what waits was another frame's)
        void renderDeferred();
        bool isScreenRenderDeferred() const;
        // the screen documents filling the pass's viewport: the camera pass of a Screen Space -
        // Camera scene, or the pass that writes the main camera's output (S92 R13: the uber pass,
        // a blit) of a Screen Space - Overlay one; msaaSamples as below. viewCanvasWidth and
        // viewCanvasHeight: the canvas the camera shows (the editor's Game view outside Play frames
        // its game canvas, which the documents' layout may not be): the documents' frame keeps
        // its canvas pixels' size in it from the top-left corner; 0 fills the viewport
        void drawComposite(PipelineType colorPipeline, bool flipY, int msaaSamples = 1, float viewCanvasWidth = 0.0f,
                           float viewCanvasHeight = 0.0f);

        // Engine::system* hooks, canvas coordinates (top-left origin, y down); true = consumed
        bool eventOnPointerDown(int button, float x, float y, int mods);
        bool eventOnPointerUp(int button, float x, float y, int mods);
        bool eventOnPointerMove(float x, float y, int mods);

        // the editor lays documents out outside Play at the game canvas of its Game view, whatever
        // the size of the view drawing them (mirrors UISystem::setAnchorReferenceSize)
        void setReferenceSize(int width, int height);
        void clearReferenceSize();
        // where the editor lays a scaled document out at the UI size: the world size it covers
        // (0 = from the layout size, getFrameSize)
        void setFrameSize(float width, float height);

        // the scene of an RmlUi context a document system made (nullptr: none): the elements
        // that need their scene (<particle-system>) find it this way
        static Scene* sceneOfContext(const Rml::Context* context);
        // Engine::systemShutdown: every scene still alive (a game's static Scene) lets go of its contexts
        // and documents (destroy()) while the HTML UI layer exists, so the exit handlers that destroy
        // it later find nothing of that layer to tear down
        static void destroyAllContexts();
        // runtime entities a document made (a <particle-system>'s prefab): the editor does
        // not list them (nor their children) with what the game made
        void addRuntimeEntity(Entity entity);
        void removeRuntimeEntity(Entity entity);
        bool isRuntimeEntity(Entity entity) const;

        bool loadDocumentNow(Entity entity);           // UIDocument::load, getters in init: synchronous, also before the view loads
        bool isDocumentLoaded(Entity entity) const;
        UIElement getElementById(Entity entity, const std::string& id) const;
        UIElement getDocumentBody(Entity entity) const;

        bool hasDocuments() const;      // any UIDocumentComponent with a filename
        bool isAllLoaded() const;       // every enabled document loaded or failed, and (if any visible) a frame rendered
        HtmlUIContext* getContext() const;   // internal/tests
        // context dimensions: the reference size where set, else the Canvas Scaler's UI size
        // (Scene::isDocumentScaled), else the canvas
        void getLayoutSize(int& width, int& height) const;
        // the world rectangle (0,0)-(w,h) a screen document covers under a UI or 2D camera: the
        // frame size where set, else the UI size (UI camera) or the game canvas (2D camera) of a
        // scaled scene, else the layout size
        void getFrameSize(float& width, float& height) const;

        // ---- phase 1. Declared by the wave-0 commit, defined by each package in its own .cpp ----

        // --- p1-render (UIDocumentSystemRender.cpp, §3.5) ---
        // camera-aware composite: with throughCamera (the editor's Scene view, and every view of a
        // Screen Space - Camera scene, as before S92), UI and orthographic cameras draw the canvas
        // rectangle in world space, so the document shows in place; a perspective camera, and
        // every camera of a Screen Space - Overlay game view (S92 R15), fill the viewport like
        // drawComposite(PipelineType, bool, int, float, float). msaaSamples: the camera pass's sample
        // count when colorPipeline is PIP_MSAA* (the post-processed camera's multisampled scene target)
        void drawComposite(CameraComponent& camera, Transform& cameraTransform, PipelineType colorPipeline, bool flipY,
                           int msaaSamples = 1, bool throughCamera = false, float viewCanvasWidth = 0.0f, float viewCanvasHeight = 0.0f);
        const HtmlUIRenderStats& getRenderStats() const;    // last frame, summed over the scene's contexts
        // the last frame of the context that draws the entity's document (its own in texture mode,
        // else the screen context; empty without one)
        HtmlUIRenderStats getRenderStats(Entity entity) const;
        // MSAA samples of the UI targets (0 = Auto: 1 on Android, iOS and the web, 4 on desktop;
        // else 1/2/4/8; default 4): the exported entry to HtmlUIContext::setPreferredSampleCount
        // for the editor's project setting and the generated game init code (neither can reach
        // the internal HtmlUIContext). A scene's htmlUiMsaaSamples and a texture-mode document's
        // msaaSamples replace it for their context (renderOffscreen hands them over)
        static void setPreferredSampleCount(int samples);
        static int getPreferredSampleCount();
        // S16 (D1, R13): the glyph atlas budget in MiB (0: the platform's default), SDF primitives
        // and transform-aware text; the exported entry for the project's htmlUiGlyphAtlasMiB,
        // htmlUiSdfPrimitives and htmlUiTransformAwareText. Documents already drawn generate
        // their backgrounds and text again
        static void setHtmlUiRenderOptions(int glyphAtlasMiB, bool sdfPrimitives, bool transformAwareText);
        // S93 R19: MiB of released images the process's image cache keeps (negative: the platform's
        // default, 64 on desktop and 32 on Android, iOS and the web; 0: none); the exported entry
        // for the project's htmlUiImageCacheMiB
        static void setHtmlUiImageCacheMiB(int mib);

        // --- p1-input (UIDocumentSystemInput.cpp, §3.6.2); the phase-0 pointer methods above become wrappers ---
        // world = false: the screen documents only (and a pointer a texture-mode document
        // holds); the engine offers the event to the documents on meshes after the component
        // UI, which is drawn over the 3D world (dispatchWorldPointer)
        bool eventOnPointerDown(int pointer, int button, float x, float y, int mods, bool touch, bool world = true);
        bool eventOnPointerUp(int pointer, int button, float x, float y, int mods, bool touch, bool world = true);
        bool eventOnPointerMove(int pointer, float x, float y, int mods, bool touch, bool world = true);
        bool eventOnTouchCancel(int pointer);
        // ui-multitouch D6: a mouse button released outside the canvas. The mouse pointer ends
        // without a click or drop (pointercancel; every held button: one DOM pointer)
        bool eventOnMouseCancel(int button);
        // D6: every finger and the mouse end without a click (pause, focus loss)
        void cancelAllPointers();
        bool eventOnWheel(float dx, float dy, int mods);
        void eventOnMouseLeave();
        bool eventOnKeyDown(int key, bool repeat, int mods);
        bool eventOnKeyUp(int key, int mods);
        bool eventOnTextInput(const std::string& utf8);
        bool eventOnImeComposition(const std::string& utf8, int cursor);
        void eventOnImeCancel();
        bool hasFocusedTextInput() const;
        // a document took this pointer's down (touch: pointer id; mouse: button) and keeps it until the up
        bool hasPointerCapture(int pointer, int button, bool touch) const;
        // Input.isPointerOverUI (ui-multitouch D15), native pointer ids: -1 / -2 / -3 the mouse,
        // >= 0 a finger, INT_MIN the mouse or any finger. Over shown document content, or held
        // by a document since its press.
        bool isPointerOverUI(int pointerId) const;
        // the CSS cursor of the element under the pointer, ARROW when the pointer is not over content
        CursorType getPointerCursor() const;
        // p4-input: a gamepad key (Engine's routing turns buttons, the left stick and the triggers into
        // keys and repeats held directions) as a keydown/keyup at the focused element of the context keys
        // go to, with the keyboard's default actions where the key stands for one (d-pad and stick:
        // the arrows, A: Enter / Space, B: Escape) and spatial navigation for the directions. Consumed:
        // with an element focused, the directions and A always; the other keys when a listener or a
        // control stopped or prevented them. A key up is consumed when its down was
        bool eventOnGamepadKeyDown(int gamepad, GamepadUIKey key, bool repeat);
        bool eventOnGamepadKeyUp(int gamepad, GamepadUIKey key);
        // an element of a shown document has the focus of the context keys go to: the documents take the
        // gamepad's navigation (the d-pad, the left stick, A)
        bool hasGamepadFocus() const;

        // Back and menus (Engine::systemBack, Engine::isMenuShowing; docs/mcp/guide/html-ui.md "Back and menus")
        // a shown, interactive Is Menu document of this scene
        bool hasMenuDocument() const { return !menuEntities.empty(); }
        // the focus keys go to is an open <select> or sits in an open modal <dialog>: Escape and B
        // close it as keys (not a Back)
        bool hasBackOverlay() const;
        // the top menu document (highest sortOrder, then the later shown) gets a cancelable, bubbling
        // `back` at its focused element, else its root; unless prevented, its default action closes
        // an open <select>, else the topmost open modal <dialog>. True: prevented or something closed
        bool dispatchBack();
        // a menu opened (Engine, R19): the pointers this scene's non-menu documents hold end without a
        // click; the fingers over a menu document stay and are added to keptFingers
        void cancelPointersOutsideMenus(std::vector<int>& keptFingers);
        // bumped whenever a document of any scene starts or stops counting as a menu or a cursor document
        static uint32_t getMenuRevision();

        // The gamepad cursor (GamepadCursor; docs/mcp/guide/html-ui.md "Gamepad cursor"); canvas px
        // a shown, interactive, screen-mode Gamepad Cursor document of this scene
        bool hasCursorDocument() const { return !cursorEntities.empty(); }
        // the element under the documents' mouse pointer takes pointer input (a button, a link, a
        // form control, [onclick], a click or pointerdown listener)
        bool isMouseOverControl() const;
        // the element under the documents' mouse pointer (engine-internal; null: none)
        Rml::Element* getMouseHoverElement() const;
        // the focused element of a shown screen document: its centre; false when none
        bool getFocusCenter(float& x, float& y, const void*& focus) const;
        // nothing focused: the element under the mouse pointer (or its nearest ancestor in the Tab
        // order) takes the focus, so the d-pad navigates from it; true when one did
        bool focusHoveredElement();
        // the cursor graphic above every document of the screen context (an engine overlay document,
        // loaded the first time it shows): its hot spot at (x, y); graphic empty = the built-in arrow
        void setCursorOverlay(bool show, float x, float y, const std::string& graphic, float size, float hotX, float hotY);
        // overlay documents loaded (any scene): tests check an unused cursor costs nothing
        static uint32_t getCursorOverlayLoads();

        // --- p1-editor (UIDocumentSystemReload.cpp, §3.8.6-§3.8.7); paths are asset-relative ---
        struct Reloaded { Entity entity; bool stylesheetOnly; };
        std::vector<std::string> getDocumentFiles(Entity entity) const;   // document + union(scanner, runtime log)
        void reloadDocument(Entity entity, bool preserveState = true);
        // S17 (UIDocumentSystemPatch.cpp): preserveState with PATCH patches an .html document in
        // place (R27-R31), falling back to the rebuild when it cannot; the 2-argument form uses
        // the system's mode (setReloadMode: the editor preference, PATCH by default)
        void reloadDocument(Entity entity, bool preserveState, UIReloadMode mode);
        // Play's start in the editor, before the scripts' init (#65): the Unscaled Time documents with CSS animations
        // that loaded in edit mode load again, so their one-shot animations start with the game, as on an exported
        // game's first load
        void reloadDocumentsForPlay();
        // this system's mode (tests, tools); the editor preference is the process-wide default
        void setReloadMode(UIReloadMode mode);
        UIReloadMode getReloadMode() const;
        static void setDefaultReloadMode(UIReloadMode mode);
        static UIReloadMode getDefaultReloadMode();
        // the last reload's report of the document (empty mode before one)
        const UIReloadReport& getLastReloadReport(Entity entity) const;
        void reloadStyleSheets(Entity entity);
        void reloadTexture(const std::string& path);               // Rml::RenderManager::ReleaseTexture(path) on every context
        const std::vector<HtmlUIMessage>& getDocumentMessages(Entity entity) const;
        Rml::ElementDocument* getDocument(Entity entity) const;    // engine-internal; null until loaded
        uint32_t getLoadCount(Entity entity) const;                // +1 on every (re)load, a stylesheet-only refresh included
        // The one reload entry point for both the editor watcher and phase 4's McpAutoSync pick-up:
        // reloads each document of this scene that depends on one of `files` whose stamp
        // (mtime, size) differs from the one recorded at that document's last (re)load.
        // settleSeconds > 0 (the editor's poller; p5-tooling): a document with a changed file
        // modified less than that long ago is left for a later call, its stamps untouched, so
        // files written back to back (one edit) reload once, not once per file the poll saw
        std::vector<Reloaded> reloadChangedFiles(const std::vector<std::string>& files, double settleSeconds = 0.0);
        // The editor's hot reload knows these files changed since the documents read them (a
        // save can keep the time and size of the one before, in the same timestamp tick): the
        // next reloadChangedFiles naming them reloads the documents reading them
        void forgetFileStamps(const std::vector<std::string>& files);
        // Tests: called after a document's files were read by a (re)load and before the load
        // records what they were (p5-tooling: a file changed in that window is still seen as
        // changed by the next reloadChangedFiles); nullptr removes it
        static void setLoadedHookForTesting(std::function<void(Entity)> hook);
        bool setDebuggerVisible(bool visible);   // false when the debugger is not compiled in
        bool isDebuggerVisible() const;
        // seconds until a document of this scene needs the next update to animate (CSS
        // transitions, @keyframes): 0 while animating, infinity when nothing is scheduled.
        // The editor keeps the Scene view redrawing by it in edit mode
        double getNextUpdateDelay() const;

        // --- p1-lua (UIDocumentSystemScript.cpp, §3.9.5) ---
        std::vector<std::string> getDataModelNames(Entity entity) const;
        bool pushDataModel(lua_State* L, Entity entity, const std::string& name);   // pushes the model's Lua proxy
        // engine-internal (HtmlUIScriptInternal.h): data models and notifications of this scene
        HtmlUIScriptState& getScriptState();
        // the scene's scripts ended (LuaBinding::cleanupLuaScripts, play stop): their data models
        // are removed, and the documents unload (listeners, detached elements and DOM changes go)
        // and load again at the next update
        void releaseScriptState();

        // --- p1-rtt (UIDocumentSystemTexture.cpp, §3.12) ---
        // A pointer event the screen context did not consume, offered to the texture-mode
        // documents shown on meshes: a ray from the scene camera through the canvas point,
        // hit-tested against each interactive document's inputSurface (or own entity), nearest
        // first, at the document point of the hit's uv. A document that took a down keeps the
        // pointer until the up (capture). True = consumed. covered: screen-space UI in front of
        // the world (a screen document, the component UI) took the event, so the documents on
        // meshes only lose the pointer (hover, and key focus on a press)
        bool dispatchWorldPointer(int pointer, int button, float canvasX, float canvasY, int mods, PointerPhase phase, bool touch, bool covered = false);
        Framebuffer* getTargetTexture(Entity entity) const;        // TEXTURE mode target; nullptr otherwise
        HtmlUIContext* getTextureContext(Entity entity) const;     // internal/tests: a texture-mode document's own context
        // the texture-mode document that took the last pointer-down (it gets keys and text);
        // NULL_ENTITY when that was the screen context, the game or nothing
        Entity getTextureFocus() const;

        // --- S93 R36 World Space (UIDocumentSystemWorld.cpp) ---
        // a WORLD-mode document in the scene (RenderSystem then looks for their GameObjects)
        bool hasWorldDocuments() const;
        // a World Space document's quad: maps its corners (-1,1) top-left .. (1,-1)
        // bottom-right to the world (Billboard: turned to camera's view; no camera: unturned).
        // False when the entity has no WORLD-mode document with a target
        bool getWorldQuad(Entity entity, const CameraComponent* camera, Matrix4& worldFromQuad) const;
        // RenderSystem's transparent queue: the shown document's quad inside camera's pass of
        // format target (flipY: the pass renders flipped, as drawComposite's)
        void drawWorldDocument(Entity entity, CameraComponent& camera, const RenderTargetFormat& target, bool flipY);

        // --- #258 world anchors (UIDocumentSystem.cpp) ---
        // `element` of the screen document `entity` follows a world point: target's world
        // position plus offset (offset itself when target is NULL_ENTITY) in targetScene, seen
        // through that scene's `camera` (its main camera when NULL_ENTITY). Each frame its left
        // and top become the point's document px, and it is hidden (visibility) while the point is
        // behind the camera, the target inactive or gone, or targetScene not running. Resolved
        // before the layout of the update, and again after the late transform pass when something
        // moved then. False with `error` for an element of another document or a document drawn
        // into a texture or the world. A new anchor of the element replaces its old one.
        bool setWorldAnchor(Entity entity, const UIElement& element, Scene* targetScene, Entity target, Vector3 offset, Entity camera,
                            std::string& error);
        // with options (indicators-camera-avoidance-stick-response R2-R4): clamp to the safe area's
        // edge (less margin) instead of hiding; each frame the element gets data-offscreen,
        // data-occluded and data-in-range (written on change) and --anchor-angle, --anchor-distance
        // (written when their quantised value changes: 0.5 degree, 0.1 unit); occlusion is a 3D
        // raycast from the camera, at most OCCLUSION_TESTS_PER_FRAME a frame round robin
        bool setWorldAnchor(Entity entity, const UIElement& element, Scene* targetScene, Entity target, Vector3 offset, Entity camera,
                            const UIWorldAnchorOptions& options, std::string& error);
        // false when it had none; left, top and visibility keep the last values written
        bool clearWorldAnchor(const UIElement& element);
        size_t getWorldAnchorCount(Entity entity) const;
        // the state of the element's anchor at the last update; false without an anchor
        bool getWorldAnchorState(const UIElement& element, UIWorldAnchorState& out) const;
        // every live anchor of the document `entity`: its element, target scene and entity (NULL_ENTITY:
        // a point), offset (the point), options and state (inspect_ui)
        void forEachWorldAnchor(Entity entity, const std::function<void(const UIElement&, Scene*, Entity, const Vector3&,
                                                                        const UIWorldAnchorOptions&, const UIWorldAnchorState&)>& visit) const;
        // late: Engine::runFrame after the late transform pass (the context is laid out again
        // when an element moved); nothing to do without anchors
        void updateWorldAnchors(bool late);
        static constexpr size_t OCCLUSION_TESTS_PER_FRAME = 4;
        // the occlusion raycasts the last update made (the budget's test)
        size_t getOcclusionTestsLastUpdate() const { return occlusionTests; }

        // --- p2-html (UIDocumentSystemCompat.cpp, phase-2 §3.12, hooks H1b/H4) ---
        // the compile of an .html document (the compat layer's RML, source map, diagnostics);
        // null for .rml documents and before the load
        std::shared_ptr<const htmlui::compat::CompatDocument> getCompiledDocument(Entity entity) const;
        // compile-time + runtime diagnostics (RmlUi's messages mapped back, Lua script
        // errors): the list UIDocument::getDiagnostics() returns
        const std::vector<htmlui::compat::Diagnostic>& getDiagnostics(Entity entity) const;
        // prefers-color-scheme ("light", "dark") and prefers-reduced-motion of the context the
        // entity's document is in (RmlUi themes are per context)
        void setColorScheme(Entity entity, const std::string& scheme);
        void setReducedMotion(Entity entity, bool reduced);
        // the scene's Lua scripts started (LuaBinding::initializeLuaScripts): the documents'
        // <script type="text/lua"> run now and after every later (re)load, until the play stops
        void startDocumentScripts();
        // --- S93 R29 (UIDocumentSystemStyle.cpp): style sheets a script adds to an .html document ---
        // CSS text (its source "injected:<name>") or an asset .css file (path set, css ignored), compiled
        // with the document's sheets and cascading after them; kept with the component over reloads, live
        // patches and other files it loads. The id names it (never 0).
        uint64_t addStyleSheet(Entity entity, const std::string& css, const std::string& name, const std::string& path);
        bool removeStyleSheet(Entity entity, uint64_t id);   // false: no such sheet
        bool setStyleSheetEnabled(Entity entity, uint64_t id, bool enabled);
        // false when the sheet is not there (removed, or its component)
        bool getStyleSheet(Entity entity, uint64_t id, bool* enabled, std::string* name) const;
        // ---- phase 2 ----
        // --- p2-importers: the editor's AppSettings::htmlUiVerboseDiagnostics; document loads
        // build CompatOptions::verboseDiagnostics from it (Info diagnostics logged one by one) ---
        static void setVerboseDiagnostics(bool verbose);
        static bool getVerboseDiagnostics();

    private:
        // HtmlUI::acquire and the context, the first time the scene has a document
        bool ensureContext();
        // unloads every document, then drops the GPU objects, the RmlUi context and RmlUi
        void destroyContext();
        static std::unordered_map<const Rml::Context*, Scene*>& contextScenes();
        // load/unload, z-index and visibility of one component's document
        void applyComponent(Entity entity, UIDocumentComponent& document);
        void unloadEntityDocument(Entity entity);
        bool hasVisibleDocument() const;
        // canvas coordinates to context coordinates
        void toContext(float& x, float& y) const;

        // owned. The HtmlUIContext, through a type only UIDocumentSystem.cpp defines: a field
        // naming the hidden HtmlUIContext makes GCC warn (-Wattributes) wherever HtmlUIContext.h
        // is included before this header
        UIDocumentContext* context = nullptr;
        std::unordered_map<Entity, Rml::ElementDocument*> documents;
        bool acquired = false;
        int referenceWidth = 0, referenceHeight = 0;
        float frameWidth = 0.0f, frameHeight = 0.0f;
        std::vector<Entity> runtimeEntities;
        bool debuggerVisible = false;   // asked before the context existed
        // the documents counted as menus (applyComponent), with the order they started counting in
        std::unordered_map<Entity, uint64_t> menuEntities;
        std::unordered_map<Entity, bool> cursorEntities;
        void setInputFlagsApplied(Entity entity, UIDocumentComponent& document, bool menu, bool cursor);
        // the gamepad cursor's overlay document in the screen context (null until it first shows)
        Rml::ElementDocument* cursorOverlay = nullptr;
        Rml::Element* cursorOverlayImage = nullptr;   // its <img>, owned by the overlay
        std::string cursorOverlayGraphic;
        float cursorOverlayLook[3] = {-1.0f, 0.0f, 0.0f};   // the size and hot spot applied
        float cursorOverlayAt[2] = {0.0f, 0.0f};            // the position applied, context px
        // canvas px to context px and back
        void toCanvas(float& x, float& y) const;

        // #258: an element pinned over a world point, and what was written to it last
        struct WorldAnchor {
            std::shared_ptr<UIElement> element;
            Entity document = NULL_ENTITY;
            Scene* targetScene = nullptr;
            Entity target = NULL_ENTITY;
            Vector3 offset;
            Entity camera = NULL_ENTITY;
            UIWorldAnchorOptions options;
            UIWorldAnchorState state;
            float left = 0.0f;
            float top = 0.0f;
            bool written = false;
            bool hidden = false;
            // what the attributes and custom properties hold (-1: never written)
            int8_t offscreenAttribute = -1, occludedAttribute = -1, inRangeAttribute = -1;
            int32_t angleStep = INT32_MIN;      // --anchor-angle in 0.5 degree steps
            int32_t distanceStep = INT32_MIN;   // --anchor-distance in 0.1 unit steps
            bool testOcclusion = false;         // this update's budget includes it
            bool writesState = true;            // set with options: data-* and the custom properties
        };
        std::vector<WorldAnchor> worldAnchors;
        // the round robin of the occlusion tests, and how many the last update made
        size_t occlusionCursor = 0;
        size_t occlusionTests = 0;
        // where an anchor's point is this frame: in the camera's view space, on the canvas, the
        // camera's distance to it, whether the projection is orthographic and the camera's world
        // position; false when it is not to be shown (a target gone or inactive, no camera, a
        // stopped scene)
        struct AnchorView {
            Vector3 eye;
            Vector3 canvas;
            Vector3 world;
            Vector3 cameraPosition;
            Vector3 rayOrigin;
            float distance = 0.0f;
            bool orthographic = false;
        };
        bool resolveWorldAnchor(const WorldAnchor& anchor, AnchorView& view) const;
        bool testAnchorOcclusion(const WorldAnchor& anchor, const AnchorView& view);

        // safe-area spec 6.4: env(safe-area-inset-*) reads the --jasper-safe-area-inset-* custom
        // properties set on each document root; what each document got last
        struct SafeAreaApplied {
            Rml::ElementDocument* document = nullptr;
            uint64_t revision = 0;
            int width = 0, height = 0;
        };
        std::unordered_map<Entity, SafeAreaApplied> safeAreaApplied;
        // sets them on the documents whose values are out of date (a load, a reload, a change of
        // Screen's safe area or of the layout size)
        void updateSafeAreaProperties();

        // ---- phase 1: per-package state and private helpers (each package adds its own in its block) ----
        // shared_ptr: the deleter is bound where the state is created, so ~UIDocumentSystem
        // (UIDocumentSystem.cpp) never needs the complete types
        friend struct HtmlUIRenderState;
        friend struct HtmlUIInputState;
        friend struct HtmlUIScriptState;
        friend struct HtmlUIReloadState;
        friend struct HtmlUITextureState;
        friend struct HtmlUICompatState;

        // --- p1-render ---
        std::shared_ptr<HtmlUIRenderState> renderState;

        // --- p1-input ---
        std::shared_ptr<HtmlUIInputState> inputState;
        HtmlUIInputState& getInputState();
        // once per update(): control characters that came without their key down (§3.6.2)
        void updateInput();

        // --- p1-lua ---
        std::shared_ptr<HtmlUIScriptState> scriptState;
        // p1-editor's full reload with state preservation (§3.8.6 step 4) calls it after the new
        // document loaded, while the old one is still alive (RmlUi destroys unloaded documents
        // at the next context update): oldToNew maps the old document and its id-ed elements to
        // their counterparts in the new one. p1-lua moves those elements' listeners and warns
        // about the ones it drops
        void scriptDocumentReloaded(Entity entity, const std::unordered_map<Rml::Element*, Rml::Element*>& oldToNew);
        // one-line hooks of the phase-0 UIDocumentSystem.cpp (a reload path that bypasses
        // applyComponent/unloadEntityDocument calls scriptDocumentLoaded/scriptDocumentUnloading itself)
        void scriptLoadDocuments();                 // load(): every enabled document, so a script's init can query them
        void scriptContextCreated();                // ensureContext(): data models into the new context, DOM change events
        void scriptContextDestroying();             // destroyContext(), first: detached pools, RmlUi side of the data models
        // applyComponent, before a load: placeholder data models (in target, p1-rtt's texture
        // contexts; the screen context when null)
        void scriptDocumentLoading(const std::string& filename, HtmlUIContext* target = nullptr);
        void scriptDocumentLoaded(Entity entity);   // applyComponent, after a load: onLoad (fired after the context update)
        void scriptDocumentUnloading(Entity entity, Rml::ElementDocument* document);   // unloadEntityDocument: pool, onUnload
        void scriptComponentRemoved(Entity entity); // onComponentRemoved: the data models the document created
        void scriptUpdate();                        // end of update(): detached pool, onChange, onUnload/onLoad

        // --- p1-editor ---
        std::shared_ptr<HtmlUIReloadState> reloadState;
        HtmlUIReloadState& getReloadState();
        // context->loadDocument inside the runtime file log scope; records the document's
        // files, their stamps, its messages and the load count
        Rml::ElementDocument* loadEntityDocument(Entity entity, const std::string& filename);
        void reloadContextDestroyed();           // the context's lazy file log, the debugger owner

        // --- p1-rtt ---
        std::shared_ptr<HtmlUITextureState> textureState;
        HtmlUITextureState& getTextureState();
        // the phase-0 code's calls: a TEXTURE-mode document gets its own context (and target)
        Rml::ElementDocument* textureLoadDocument(Entity entity, UIDocumentComponent& document);   // applyComponent
        bool textureUnloadDocument(Entity entity);   // unloadEntityDocument: true when it was a texture document
        void textureRemoveEntity(Entity entity);     // onComponentRemoved: drops its context and target
        void textureUpdate();                        // update(): size/ratio sync, Context::Update
        void textureRenderOffscreen();               // renderOffscreen(): each texture context into its target
        bool textureAllRendered() const;             // isAllLoaded(): every shown texture document drawn once
        void textureDestroyAll();                    // destroyContext(): before RmlUi is released
        void textureReleaseGpu();                    // releaseGpu(): each texture context's GPU objects and target
        std::vector<HtmlUIContext*> getTextureContexts() const;   // renderOffscreen(): statistics
        // the context data models of owner live in (its texture context, else the screen one; p1-lua)
        HtmlUIContext* modelContext(Entity owner) const;
        // the context an entity's document lives in: its texture context, else the screen one (p1-editor's reload)
        HtmlUIContext* documentContext(Entity entity) const;
        // p1-input's calls: keys/text/IME go to the context that took the last press (a texture
        // document's, or the screen's when it has a shown document); null = no document's
        HtmlUIContext* keyContext() const;
        void textureFocusScreen();                   // the screen context took a press
        bool isWorldPointerCaptured(int pointer, int button, bool touch) const;   // button < 0: any mouse button
        bool dispatchWorldWheel(float dx, float dy, int mods);   // the hovered texture document
        void textureMouseLeave();
        void textureCancelAll();   // ui-multitouch D6: pause, focus loss
        // where a ray hits a document's input surface: a WORLD document's quad (unless a mesh
        // in front of it takes the ray, as its depth test does), else its mesh's uv
        UIWorldHit raycastDocumentSurface(Entity entity, const UIDocumentComponent& document, const Ray& ray) const;

        // --- p2-html ---
        std::shared_ptr<HtmlUICompatState> compatState;
        HtmlUICompatState& getCompatState();
        // scriptDocumentLoaded (every load and reload): navigation, themes, its Lua scripts queued
        void compatDocumentLoaded(Entity entity);
        // applyComponent, a freshly loaded document shown: autofocus
        void compatDocumentShown(Rml::ElementDocument* document);
        // the queued document scripts: update() before the context update, the end of a synchronous load
        void compatRunScripts();
        // releaseScriptState (play stop): no more document scripts
        void compatScriptsStopped();
        // hook H2: a stylesheet-only change of an .html document: the new compile's sheets swap
        // in place when its RML (and scripts, templates) did not change; false = needs a full reload
        bool compatRestyle(Entity entity);
        // one <script type="text/lua"> of a loaded .html document (its listeners scoped to it); errors
        // logged and kept with the document's diagnostics
        bool compatRunScript(Entity entity, Rml::ElementDocument* document, const htmlui::compat::CompatDocument& compiled, size_t index);
        // the document scripts run (play)
        bool compatScriptsRun() const;
        // hook H2: the compat dependencies of a loaded .html document (CSS, imports, Lua src, manifest)
        std::vector<std::string> compatDependencies(Rml::ElementDocument* document) const;

        // --- S93 R29 ---
        std::shared_ptr<HtmlUIStyleSheetState> styleSheetState;
        // the entity's enabled sheets compiled into its loaded document (a restyle) when they differ from
        // what it has; compatDocumentLoaded (every load) and every change
        void applyStyleSheets(Entity entity);
        void styleSheetsComponentRemoved(Entity entity);

        // --- S17 (UIDocumentSystemPatch.cpp) ---
        std::optional<UIReloadMode> reloadMode;   // unset: the default (setDefaultReloadMode)
        std::unordered_map<Entity, UIReloadReport> reloadReports;
        // the live tree patch; false (report.fallbackReason set) when the document needs the rebuild
        bool patchDocument(Entity entity, UIReloadReport& report);
        // the report kept, logged as one Console line and the document's message, onReload queued (patches)
        void finishReload(Entity entity, UIReloadReport report);
        // a reload that keeps the document (the live patch): `work` runs inside the runtime file
        // log; then the document's files, their stamps and the load count, as for a restyle
        bool reloadInPlace(Entity entity, const std::function<bool()>& work);
    };

}

#endif // JASPERENGINE_HTMLUI

#endif //UIDOCUMENTSYSTEM_H
