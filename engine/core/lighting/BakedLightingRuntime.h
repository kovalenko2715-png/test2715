// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef BAKEDLIGHTINGRUNTIME_H
#define BAKEDLIGHTINGRUNTIME_H

// A scene's baked lighting at run time (docs/specs/S105-baked-dynamic-lighting.md R12, R13,
// R31-R36, R85): it owns the scene's BakedLightingData, resolves its entity numbers against the
// scene, keeps the run-time state of each light and receiver, and answers the renderer. One per
// Scene (Scene::getBakedLightingRuntime); a scene that never had baked data never makes one
// (Scene::findBakedLightingRuntime is null), so nothing here runs for it.
//
// Who calls what:
//   - the scene's loader, and the editor after every bake, hand it the data (setData; clear to
//     unload). Replacing the data drops every STALE mark: the editor sets them again;
//   - the editor marks lights STALE (setLightStale). A player never does: it ships only what was
//     BAKED when it was built (R86);
//   - the renderer reports what changed (lightChanged, transformChanged) and calls update() once
//     a frame: R35's guards run only for what was reported, so a still frame does none.

#include "Export.h"
#include "ecs/Entity.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightingTypes.h"
#include "lighting/LightProbes.h"
#include "math/Vector4.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace jasperengine {

    class Scene;

    class JASPERENGINE_API BakedLightingRuntime {
    public:
        // What a light that samples baked data reads (BakedLightingData's conventions); -1: none
        struct LightSampling {
            int maskChannel = -1;
            int bounceChannel = -1;
            int depthTile = -1;
            float bounceScale = 0.0f;
            float bakedRange = 0.0f;    // its range at the bake (the depth tile's unit)
        };

        // Where a receiver's texels are in the array texture
        struct ReceiverPlacement {
            int firstMaskLayer = 0;     // its page's first mask layer
            int maskLayers = 0;         // mask layers of a page
            int firstBounceLayer = -1;  // its page's first bounce layer; -1: no bounce light baked
            int bounceLayers = 0;
            // docs/specs/baked-probes-and-indirect.md R7, R8: its page's indirect layer; -1: none
            int indirectLayer = -1;
            float indirectScale = 0.0f;
            int bounceColourLayer = -1;     // docs/specs/baked-probes-and-indirect.md R63, -1: grey bounce
            // lightmap UV to the page's normalised texture coordinate: uv * xy + zw
            Vector4 scaleOffset;
        };

        explicit BakedLightingRuntime(Scene* scene);

        BakedLightingRuntime(const BakedLightingRuntime&) = delete;
        BakedLightingRuntime& operator=(const BakedLightingRuntime&) = delete;

        // the scene's bake: loaded, replaced (the editor after a bake) or, null, unloaded
        void setData(std::shared_ptr<const BakedLightingData> data);
        void clear();
        bool hasData() const { return data != nullptr; }
        // null without data
        const BakedLightingData* getData() const { return data.get(); }
        std::shared_ptr<const BakedLightingData> getSharedData() const { return data; }
        // bumped by every setData and clear: the renderer remakes its texture and variants
        uint64_t getDataRevision() const { return dataRevision; }

        // the editor's staleness (R12, R30): a STALE light draws as a Realtime light
        void setLightStale(Entity light, bool stale);
        void clearStale();

        // R12: NONE for a Realtime light (or no light), else NOT_BAKED, BAKED, STALE or OVERFLOWED
        LightBakeState getLightState(Entity light) const;
        // R35: a BAKED light off its baked position or past its baked range, until it is back
        bool isLightDemoted(Entity light) const;
        // whether the light samples baked data now (R13: BAKED, not demoted, with a mask channel or
        // a depth tile) and what it reads
        bool getLightSampling(Entity light, LightSampling& sampling) const;

        // R34, R35: the receiver's placement while it samples (its world transform still the
        // baked one); false for a mesh or submesh that is not a receiver, or one that moved
        bool getReceiver(Entity mesh, uint32_t submesh, ReceiverPlacement& placement) const;
        // in the bake as a receiver at all, moved or not: what its shader variant follows, so a
        // receiver that moves keeps its variant
        bool isReceiver(Entity mesh, uint32_t submesh) const;
        // the same as the variant field it asks for (0 none, 2 masks, 3 masks and bounce:
        // ShaderPool::BakedLighting); safe from the scene loading thread, which loads meshes while the
        // main thread may hand new data over
        uint8_t receiverField(Entity mesh, uint32_t submesh) const;
        // the data has depth tiles (R37: the lit meshes that are not receivers read them)
        bool hasDepthTiles() const;
        // a receiver mesh that samples now (one of its submeshes is a receiver and it has not moved)
        bool isSamplingReceiver(Entity mesh) const;

        // docs/specs/baked-probes-and-indirect.md R8, R16-R18: the bake's indirect layers and probes
        bool hasIndirect() const { return data && data->hasIndirect(); }
        bool hasProbes() const { return data && !data->probes.empty(); }
        // a mesh that samples the bake's indirect light (a sampling receiver of a bake with indirect
        // layers): its ambient is the indirect light, not the probes
        bool samplesIndirect(Entity mesh) const { return hasIndirect() && isSamplingReceiver(mesh); }
        // R17: the probes' blend at a point; false (out the zero SH) when no probe is in reach
        bool sampleProbes(const Vector3& at, lightprobes::Blend& out) const;
        // how far a probe reaches (0: no probes)
        float getProbeReach() const { return probeIndex.getReach(); }
        // counts setData calls: what every mesh's ambient was picked from changed
        uint64_t getDataGeneration() const { return dataGeneration; }
        // the probe blends run (tests: a still mesh blends none)
        uint64_t getProbeBlends() const { return probeBlends; }
        // R23, R32: on a mesh that samples, a light's mean coverage (0..1, weighted by its
        // receivers' texels; 0 for a light listed for its bounce alone); NOT_LISTED when no list of
        // the mesh holds the light; NO_RESTRICTION when the mesh does not sample
        static constexpr float NO_RESTRICTION = -1.0f;
        static constexpr float NOT_LISTED = -2.0f;
        float getReceiverCoverage(Entity mesh, Entity light) const;

        // R35's guards, run on change: the renderer reports a light whose position, range or Mode
        // changed, and a transform that changed; update() checks only those
        void lightChanged(Entity light);
        void transformChanged(Entity entity);
        // the scene's lights or meshes were added, removed or reordered: resolve again (R85)
        void structureChanged();
        // once a frame; true when a light's or a receiver's sampling changed (state revision bumped)
        bool update();
        // bumped whenever what samples changes (data, staleness, a guard)
        uint64_t getStateRevision() const { return stateRevision; }
        // the guard checks made since the scene was made (tests: none in a still frame)
        uint64_t getGuardChecks() const { return guardChecks; }

    private:
        struct LightEntry {
            uint32_t index = 0;         // into data->lights
            bool demoted = false;
        };
        struct MeshEntry {
            std::vector<uint32_t> receivers;    // indices into data->receivers
            // its receivers' lights: data->lights index and mean coverage (0..1), by index
            std::vector<std::pair<uint32_t, float>> coverage;
            bool moved = false;
        };

        Scene* scene;
        // guards data and meshes against receiverField's reads from the loading thread (the main
        // thread is their only writer)
        mutable std::mutex structureMutex;
        std::shared_ptr<const BakedLightingData> data;
        std::unordered_map<Entity, LightEntry> lights;
        std::unordered_map<Entity, MeshEntry> meshes;
        std::unordered_set<Entity> staleLights;
        std::vector<Entity> dirtyLights;
        std::vector<Entity> dirtyMeshes;
        bool structureDirty = false;
        uint64_t dataRevision = 0;
        uint64_t stateRevision = 0;
        uint64_t guardChecks = 0;
        lightprobes::Index probeIndex;
        uint64_t dataGeneration = 0;
        mutable uint64_t probeBlends = 0;

        void resolve();
        // a guard: true when the entry's state changed
        bool checkLight(Entity entity, LightEntry& entry);
        bool checkMesh(Entity entity, MeshEntry& entry);
        const LightEntry* findLight(Entity light) const;
    };

}

#endif
