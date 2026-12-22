// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXINSTANCE_H
#define VFX_VFXINSTANCE_H

// Contract (docs/specs/VFX-visual-effects.md D2, D14, R24-R37)
// - Purpose: one playing Visual Effect that is NOT a GameObject. It owns a clock, a seed, its
//   per-instance GPU state and particle emitter states, evaluates its layers each frame
//   (VfxEvaluator) and draws them when RenderSystem reaches its queue item (VfxRender.h).
// - Owners: the game's VfxSystem (one instance per Visual Effect component and per spawn handle)
//   and the editor's private preview stage. An owner creates instances, calls update() once a frame
//   and puts the instance in the VfxQueueItems it gives RenderSystem. Nothing here knows about
//   entities, components, scenes' hit-stop or Lua.
// - An effect's shared, immutable-per-revision data (document, compiled effect, static geometry,
//   ramp atlas, baked sheet) lives in a VfxEffectAsset, shared by every instance of that file.
// - Thread-safety: main thread only.
// - Cost: an instance with no effect, or one that is finished or culled, prepares no draws.

#include "Export.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "math/Curve.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxRender.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine {
    namespace spline { class SplineData; }
}

namespace jasperengine { namespace vfx {

    // ---------------------------------------------------------------------------------------
    // The shared effect: one per `.vfx` path (or per in-memory document in the editor).
    // ---------------------------------------------------------------------------------------
    class JASPERENGINE_API VfxEffectAsset {
    public:
        virtual ~VfxEffectAsset() = default;

        // the assets path it was loaded from; empty for an in-memory document
        virtual const std::string& path() const = 0;
        // bumps every time the document is replaced (hot reload, an editor commit): instances
        // compare it to rebind without being told
        virtual uint32_t revision() const = 0;
        virtual const VfxDocument& document() const = 0;
        virtual const CompiledEffect& compiled() const = 0;
        // what compile() and the asset loads reported (missing assets, modules that are off)
        virtual const std::vector<Issue>& issues() const = 0;
        // a baked sheet exists beside the file and its recipe matches this revision (R37, R44)
        virtual bool hasCurrentBake() const = 0;

        // Replaces the document (the editor's live edits and previews of uncommitted documents).
        // Recompiles, rebuilds the shared GPU data, bumps revision().
        virtual void setDocument(const VfxDocument& document) = 0;

        // The cache every owner shares. `acquire` loads and compiles on first use and returns the
        // same object afterwards; null with `error` set when the file does not read.
        static std::shared_ptr<VfxEffectAsset> acquire(const std::string& path, std::string* error = nullptr);
        // an asset that is not in the cache and has no file (the editor's working copies)
        static std::shared_ptr<VfxEffectAsset> fromDocument(const VfxDocument& document);
        // hot reload: re-reads `path` if it is cached (no-op otherwise); false when it fails to read
        static bool reload(const std::string& path);
        // frees cached effects nobody holds, and every shared GPU object when `all` (shutdown, a
        // project switch); also clears the PatternCache then
        static void collect(bool all = false);
    };

    enum class RenderMode : uint8_t { Live, Baked, Auto };     // R37 (Auto: Baked on the Low tier with a current bake)
    enum class LoopMode : uint8_t { Asset, On, Off };          // R24

    // what an owner tells an instance each frame
    struct VfxUpdate {
        // seconds to advance; the owner has already applied Speed, hit-stop and unscaled time.
        // 0 while paused or when the time is driven (Drive Time, a scrub).
        double dt = 0.0;
        // the camera the frame is evaluated for (Facing Camera, lettering, World-anchored overlays);
        // with several cameras the owner passes the main one
        Vector3 cameraPosition = Vector3(0.0f, 0.0f, 10.0f);
        Vector3 cameraForward = Vector3(0.0f, 0.0f, -1.0f);
        Vector3 cameraUp = Vector3(0.0f, 1.0f, 0.0f);
        Vector3 cameraRight = Vector3(1.0f, 0.0f, 0.0f);
        Matrix4 viewProjection;
        float viewportAspect = 16.0f / 9.0f;
        // false: advance time and collect markers, but evaluate and prepare nothing (R36 culling)
        bool visible = true;
        // false: Screen and Overlay layers of this instance request nothing (R35 Screen Effects off)
        bool screenEffects = true;
        // scales Flash amounts and Impact Frame opacity (R35 Reduce Flashing; 1 = unchanged)
        float flashScale = 1.0f;
        // false: flashes and overlays are NOT submitted to ScreenCollector; the owner reads them
        // from frame() instead (the preview stage applies them to its own frame)
        bool submitScreen = true;
    };

    // a Screen layer's shake that became live by playing forward this update (R15, R34); a seek
    // into its window starts none (R26, R33). The instance never starts
    // camera shakes itself: the owner routes these (game: CameraShake; preview: its own camera)
    struct VfxShakeStart {
        uint32_t layer = 0;             // index into CompiledEffect layers
        float amplitude = 0.0f;
        float frequency = 0.0f;
        float duration = 0.0f;          // seconds the layer lasts
        float radius = 0.0f;            // 0: no distance falloff
        Vector3 position;               // the instance's origin, world space
        Curve envelope;                 // over the shake's normalised life; empty: none
        std::string preset;             // a `.shake` asset path, when the layer names one
    };

    // a marker crossed going forward this update (R33)
    struct VfxMarkerEvent {
        std::string name;
        float time = 0.0f;
        std::string sound;              // `.soundevent` path, or empty
    };

    class JASPERENGINE_API VfxInstance : public VfxDrawable {
    public:
        static std::unique_ptr<VfxInstance> create();
        ~VfxInstance() override = default;

        // ---- what plays -------------------------------------------------------------------
        virtual void setEffect(std::shared_ptr<VfxEffectAsset> effect) = 0;   // null: plays nothing
        virtual const std::shared_ptr<VfxEffectAsset>& effect() const = 0;
        virtual void setTransform(const Matrix4& world) = 0;                  // R25
        virtual void setSeed(uint32_t seed) = 0;                              // R32; default: the document's
        virtual uint32_t seed() const = 0;
        virtual void setLoop(LoopMode mode) = 0;
        virtual void setRenderMode(RenderMode mode) = 0;
        // the mode in use after Auto is resolved (device tier, a current bake)
        virtual RenderMode resolvedRenderMode() const = 0;

        // ---- clock ------------------------------------------------------------------------
        // Seeks (R26): exact for layers that are functions of time and for Analytic emitters; a
        // Simulated emitter re-simulates from zero when the time goes backwards. Fires no markers.
        virtual void setTime(double seconds) = 0;
        virtual double time() const = 0;            // unwrapped seconds since the play started
        virtual double duration() const = 0;        // the effect's
        // restarts at 0 with the current seed (the owner picks a new seed first for Auto Random Seed)
        virtual void restart() = 0;
        // a non-looping effect whose time passed its duration and whose last particle died
        virtual bool finished() const = 0;

        // ---- per-instance values ----------------------------------------------------------
        // Exposed parameters by name (R8, R30); false when the effect has none of that name/type.
        virtual bool setFloat(std::string_view name, float value) = 0;
        virtual bool setColor(std::string_view name, const Vector4& rgba) = 0;
        virtual bool setGradient(std::string_view name, const Gradient& gradient) = 0;
        virtual void clearOverrides() = 0;
        // Path bindings by path id (R29); false when the effect has no such path.
        virtual bool setPathEndpoints(std::string_view pathId, const Vector3& from, const Vector3& to) = 0;
        virtual bool setPathSpline(std::string_view pathId, const spline::SplineData& spline) = 0;   // world space
        virtual bool clearPath(std::string_view pathId) = 0;

        // ---- per frame --------------------------------------------------------------------
        // Advances the clock, evaluates, updates emitters and ribbon buffers, submits flashes and
        // overlays (when asked), and records the shakes and markers of this step.
        virtual void update(const VfxUpdate& update) = 0;
        // valid until the next update()
        virtual const FrameState& frame() const = 0;
        virtual const std::vector<VfxShakeStart>& shakes() const = 0;
        virtual const std::vector<VfxMarkerEvent>& markers() const = 0;
        // world-space bounds of what the last update prepared (culling, the queue item's bounds)
        virtual VfxBounds bounds() const = 0;
        // whether anything would draw: the owner skips the queue item otherwise
        virtual bool hasDraws() const = 0;
        // whether a layer the last update prepared has nothing on the GPU to draw yet and will
        // have (a Lettering layer's title loading or rendering), with what in `what`: a preview
        // waits for it, a game draws on. Asking starts the loads it waits for.
        virtual bool waitingFor(std::string& what){
            (void)what;
            return false;
        }
        // whether the last drawVfx left something out that is still being made (live particles
        // whose shader variant compiles), with what in `what`: a preview does not read that frame
        virtual bool lastDrawLoading(std::string& what) const{
            (void)what;
            return false;
        }
        // fills the queue item for this instance (drawable, bounds, sort point, scene inputs)
        virtual void fillQueueItem(VfxQueueItem& item) const = 0;
        // live particles over all Particles layers (statistics, reports), and a hash of the
        // emitters' state for determinism checks
        virtual uint32_t particleCount() const = 0;
        virtual uint64_t stateHash() const = 0;
        // draw only this layer (index into the compiled layers), or all with -1: the preview's
        // one-row-per-layer filmstrip and the Designer's solo
        virtual void setSoloLayer(int32_t layer) = 0;
        // layers the owner hides without touching the document (the Designer's eye)
        virtual void setLayerHidden(uint32_t layer, bool hidden) = 0;

        // VfxDrawable: draws the prepared layers in order (occluders first)
        void drawVfx(VfxDrawContext& context) override = 0;
    };

}}

#endif
