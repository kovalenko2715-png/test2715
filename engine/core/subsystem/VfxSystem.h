// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_SYSTEM_H
#define VFX_SYSTEM_H

// Contract (docs/specs/VFX-visual-effects.md R24-R36, R56, R57, D14)
// - Purpose: plays a scene's Visual Effects: one vfx::VfxInstance per Visual Effect component and
//   one per spawn handle. Each frame it works out each instance's step (Speed, hit-stop, Unscaled
//   Time, Drive Time, Edit mode), gives it its transform, bindings and overrides, culls it,
//   updates it, and routes what it reports: markers (Sound Event, onMarker), shakes (CameraShake)
//   and its end (Stop Action, onFinished). Its instances reach RenderSystem as queue items
//   (VfxQueueSource), registered only while it has an instance: a scene with no Visual Effect does
//   no work and draws nothing more (R57).
// - Spawns (R31, D14): instances recycled per asset (a free list: no allocation after warm-up),
//   owned by this scene (gone with it), following a parent GameObject and ending with it.
// - Edit mode (the editor pauses the system): nothing advances; a keyed Time (R27) seeks and shows
//   the instance, and the Inspector's test strip previews one component (previewPlay/Seek/Stop)
//   without touching its saved values.
// - Module: `vfx` (JASPERENGINE_VFX). Without it this system is not built nor registered, and the
//   component loads but plays nothing.
// - Thread-safety: main thread.

#include "Export.h"
#include "ecs/SubSystem.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "math/Matrix4.h"
#include "util/FunctionSubscribe.h"
#include "component/VisualEffectComponent.h"
#include "shader/ShaderBuildTypes.h"
#include "spline/SplineData.h"
#include "vfx/VfxInstance.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace jasperengine{


    // What VisualEffect.spawn takes (R31, R100)
    struct JASPERENGINE_API VfxSpawnOptions{
        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion rotation;
        Vector3 scale = Vector3(1.0f, 1.0f, 1.0f);
        // follows this GameObject (position, rotation and scale are then local to it) and ends with it
        Entity parent = NULL_ENTITY;
        // Endpoints for `path` (the effect's first path when empty), world space
        bool hasEndpoints = false;
        Vector3 from = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 to = Vector3(0.0f, 0.0f, 0.0f);
        std::string path;
        // 0: a new seed for this play (Auto Random Seed)
        uint32_t seed = 0;
        std::vector<VisualEffectOverride> overrides;
        bool exemptFromHitStop = false;
    };

    // A spawned instance's handle: valid while its scene lives and the effect plays (R31)
    struct JASPERENGINE_API VfxSpawnHandle{
        std::weak_ptr<char> sceneLifetime;
        Scene* scene = nullptr;
        uint32_t slot = 0;
        uint32_t generation = 0;     // 0: none

        bool isValid() const;
        bool isPlaying() const;
        // seconds since it started (0 once it ended)
        double getTime() const;
        void stop();
    };

    class JASPERENGINE_API VfxSystem : public SubSystem, public vfx::VfxQueueSource {
    public:
        // What the system calls outside itself; tests replace them (a fake instance and effect,
        // recorded shakes and sounds) so the system is tested without a GPU or the real instance
        struct Services{
            std::unique_ptr<vfx::VfxInstance> (*createInstance)() = nullptr;
            std::shared_ptr<vfx::VfxEffectAsset> (*loadEffect)(const std::string& path, std::string* error) = nullptr;
            // S32: requests the keys; how many are not ready yet
            size_t (*warmUp)(const std::set<ShaderKey>& keys) = nullptr;
            void (*startShake)(Scene* scene, const vfx::VfxShakeStart& shake) = nullptr;
            // a marker's .soundevent at `position` (R33)
            void (*playSound)(Scene* scene, const std::string& sound, const Vector3& position) = nullptr;
        };
        static Services defaultServices();
        static void setServices(const Services& services);
        static const Services& getServices();

        explicit VfxSystem(Scene* scene);
        ~VfxSystem() override;

        void load() override;
        void draw() override;
        void destroy() override;
        void update(double dt) override;
        void onComponentRemoved(Entity entity, ComponentId componentId) override;

        // VfxQueueSource
        const std::vector<vfx::VfxQueueItem>& vfxQueueItems() const override;
        bool mayDrawImpactFrames() const override;

        // ---- a component's playback (R26; Lua's VisualEffect)
        void play(Entity entity);
        void pause(Entity entity);
        void stop(Entity entity);
        void seek(Entity entity, double seconds);
        bool isPlaying(Entity entity) const;
        // the system's own pause (Edit mode) stays callable beside a component's
        using SubSystem::isPaused;
        bool isPaused(Entity entity) const;
        double getTime(Entity entity) const;
        // the effect's duration (0 before it loads)
        double getDuration(Entity entity);
        // exposed values of this play (R30): false when the effect has none of that name and type
        bool setFloat(Entity entity, const std::string& name, float value);
        bool setColor(Entity entity, const std::string& name, const Vector4& rgba);
        bool setGradient(Entity entity, const std::string& name, const Gradient& gradient);
        // path bindings of this play (R29): false when the effect has no such path
        bool setPathEndpoints(Entity entity, const std::string& path, const Vector3& from, const Vector3& to);
        bool setPathSpline(Entity entity, const std::string& path, Entity splineEntity);
        bool clearPath(Entity entity, const std::string& path);
        // the script's handlers (cleared at Stop and by tag on a hot reload)
        FunctionSubscribe<void()>* getOnFinished(Entity entity);
        FunctionSubscribe<void(const std::string&)>* getOnMarker(Entity entity, const std::string& marker);

        // ---- the editor's test strip (R61): plays, scrubs and stops one component in Edit mode
        // without writing its saved values
        void previewPlay(Entity entity);
        void previewSeek(Entity entity, double seconds);
        void previewStop(Entity entity);
        bool isPreviewing(Entity entity) const;

        // ---- spawns (R31)
        VfxSpawnHandle spawn(const std::string& asset, const VfxSpawnOptions& options);
        bool isSpawnPlaying(uint32_t slot, uint32_t generation) const;
        double getSpawnTime(uint32_t slot, uint32_t generation) const;
        void stopSpawn(uint32_t slot, uint32_t generation);
        // live spawned instances, and the instances made for spawns so far (recycling)
        size_t getSpawnCount() const;
        size_t getSpawnInstanceCount() const;

        // the instance of a component (null before its first update or without an effect)
        vfx::VfxInstance* getInstance(Entity entity);

        // R35: scales every Flash amount and Impact Frame opacity (0 removes them); 0..1, default 1
        static void setReduceFlashing(float scale);
        static float getReduceFlashing();

        // Engine::clearComponentSubscriptions (Stop) and Scene::removeSubscriptionsByTag
        void clearSubscriptions();
        void removeSubscriptionsByTag(const std::string& substring);

    private:
        struct Bound{
            std::string effectPath;
            std::vector<VisualEffectOverride> overrides;
            std::vector<VisualEffectPathBinding> paths;
            // a Spline binding's spline as last sent (its version, its GameObject's matrix)
            std::vector<uint64_t> splineVersions;
            std::vector<Matrix4> splineMatrices;
            // an Endpoints binding's world points as last sent (with From / To Objects they move)
            std::vector<Vector3> endpointFrom;
            std::vector<Vector3> endpointTo;
            int loop = -1;
            int renderMode = -1;
        };
        struct VfxComponentState{
            std::unique_ptr<vfx::VfxInstance> instance;
            Bound bound;
            bool started = false;       // Play On Awake ran
            bool playing = false;
            bool paused = false;
            bool finishedSent = false;
            bool previewing = false;    // Edit mode: the test strip plays it
            bool editShown = false;     // Edit mode: a keyed Time or a scrub shows it
            // Edit mode: the test strip's last step (paused game events give it no frame time)
            std::chrono::steady_clock::time_point previewLast;
            bool wasActive = false;
            float lastTime = -1.0f;     // Drive Time: the time last sought
            FunctionSubscribe<void()> onFinished;
            std::map<std::string, FunctionSubscribe<void(const std::string&)>, std::less<>> onMarker;

            // every script event above: clearSubscriptions at Stop and removeSubscriptionsByTag on
            // a reload walk them (tools/check_event_clears.py keeps it whole)
            template<typename F> void forEachEvent(F&& f) {
                f(onFinished);
                for (auto& entry : onMarker) f(entry.second);
            }
        };
        struct SpawnSlot{
            std::unique_ptr<vfx::VfxInstance> instance;
            std::string asset;
            uint32_t generation = 0;
            bool alive = false;
            Entity parent = NULL_ENTITY;
            bool exempt = false;
            Matrix4 local;
        };
        struct PendingWarmUp{
            std::set<ShaderKey> keys;
        };
        // an effect this scene loaded, and what was worked out from the revision it had then:
        // a hot reload or an editor commit bumps the revision, so it is worked out again
        struct KnownEffect{
            std::weak_ptr<vfx::VfxEffectAsset> effect;
            uint32_t revision = 0;
            bool impactFrames = false;
        };

        std::unordered_map<Entity, VfxComponentState> components;
        std::vector<SpawnSlot> spawns;
        // free spawn slots by asset path (their instances keep that effect), and any free slot
        std::map<std::string, std::vector<uint32_t>, std::less<>> freeByAsset;
        size_t liveSpawns = 0;
        size_t madeSpawnInstances = 0;
        std::vector<vfx::VfxQueueItem> items;
        std::map<std::string, PendingWarmUp, std::less<>> warmUps;
        std::map<std::string, KnownEffect, std::less<>> knownEffects;
        bool registered = false;
        bool impactFrames = false;
        uint64_t seedState = 0;
        // a Spline binding's world-space copy, reused so following a moving spline allocates
        // nothing once its knots fit
        spline::SplineData splineScratch;

        VfxComponentState* stateOf(Entity entity);
        const VfxComponentState* stateOf(Entity entity) const;
        // the component's instance, made and bound on first use (null without an effect that loads)
        vfx::VfxInstance* ensureInstance(Entity entity, VisualEffectComponent& component, VfxComponentState& state);
        std::shared_ptr<vfx::VfxEffectAsset> loadEffect(const std::string& path);
        void bindComponent(Entity entity, VisualEffectComponent& component, VfxComponentState& state);
        void applyBindings(const std::vector<VisualEffectPathBinding>& paths, vfx::VfxInstance& instance, Bound& bound, bool force);
        bool splineToWorld(Entity splineEntity, spline::SplineData& out, uint64_t* version, Matrix4* matrix);
        void applyOverride(vfx::VfxInstance& instance, const VisualEffectOverride& entry);
        void startPlay(vfx::VfxInstance& instance, uint32_t fixedSeed, bool autoSeed);
        uint32_t nextSeed();

        void updateComponent(Entity entity, VisualEffectComponent& component, VfxComponentState& state, double dt, const vfx::VfxUpdate& frame);
        void updateSpawn(uint32_t index, SpawnSlot& slot, double dt, const vfx::VfxUpdate& frame);
        void endSpawn(uint32_t index, SpawnSlot& slot);
        // false when a handler destroyed `owner` or removed its Visual Effect (state is gone)
        bool routeEvents(vfx::VfxInstance& instance, const Vector3& origin, bool screenEffects, Entity owner, VfxComponentState* state);
        void pushItem(vfx::VfxInstance& instance, Entity owner);
        bool frameCamera(vfx::VfxUpdate& frame);
        bool anyCameraSees(const vfx::VfxInstance& instance);
        bool simulationFrozen(Entity entity) const;
        void runWarmUps();
        // R56: requests the variants of `effect`'s revision and notes whether it may draw an
        // Impact Frame
        void noteEffect(const std::string& path, const std::shared_ptr<vfx::VfxEffectAsset>& effect, KnownEffect& known);
        // effects whose revision changed since they were noted are noted again
        void refreshKnownEffects();
        void setRegistered(bool on);
    };

}

#endif // VFX_SYSTEM_H
