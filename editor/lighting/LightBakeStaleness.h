// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKESTALENESS_H
#define LIGHTBAKESTALENESS_H

// Which Mixed lights still match the scene's bake, and why not (docs/specs/S105-baked-dynamic-lighting.md
// R11, R12, R30). A light is compared with the bake inputs the file stores by R11's rule (a position
// within 1 cm and a range at or under the baked one count as unchanged; with bake bounce, a spot
// light's direction and outer cone are inputs too); contributors by R30's hashes, a changed, added or
// removed one making stale every light whose baked range reaches its bounds (before and after the
// change); a changed setting makes every light stale. Free fields (R11) never enter. Main thread.

#include "ecs/Entity.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightingTypes.h"
#include "math/AABB.h"

#include <cstdint>
#include <set>
#include <unordered_map>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    class Project;

    // Why a light is STALE (R30), as bits
    enum LightStaleReason : uint32_t {
        LIGHT_STALE_LIGHT_MOVED = 1u << 0,
        LIGHT_STALE_LIGHT_RANGE = 1u << 1,
        LIGHT_STALE_LIGHT_SOURCE_RADIUS = 1u << 2,
        LIGHT_STALE_LIGHT_BOUNCE = 1u << 3,
        LIGHT_STALE_LIGHT_ROTATED = 1u << 4,
        LIGHT_STALE_MESH_MOVED = 1u << 5,
        LIGHT_STALE_MESH_CHANGED = 1u << 6,
        LIGHT_STALE_MESH_ADDED = 1u << 7,
        LIGHT_STALE_MESH_REMOVED = 1u << 8,
        LIGHT_STALE_SETTINGS_CHANGED = 1u << 9
    };
    inline constexpr int LIGHT_STALE_REASON_COUNT = 10;
    // "light_moved", ... for one bit
    const char* lightStaleReasonName(uint32_t reason);
    // the names of the bits set, in bit order
    std::vector<const char*> lightStaleReasonNames(uint32_t reasons);

    struct LightBakeLightStatus {
        Entity entity = NULL_ENTITY;
        LightBakeState state = LightBakeState::NOT_BAKED;   // NOT_BAKED, BAKED, STALE or OVERFLOWED
        uint32_t reasons = 0;           // LightStaleReason bits; with STALE only
        float movedBy = 0.0f;           // metres from its baked position (light_moved)
        int baked = -1;                 // its index in the bake's lights, -1: none
    };

    // docs/specs/baked-probes-and-indirect.md R36: why the bake's indirect light and probes no longer
    // match, as bits
    enum IndirectStaleReason : uint32_t {
        INDIRECT_STALE_MESH_MOVED = 1u << 0,
        INDIRECT_STALE_MESH_CHANGED = 1u << 1,
        INDIRECT_STALE_MESH_ADDED = 1u << 2,
        INDIRECT_STALE_MESH_REMOVED = 1u << 3,
        INDIRECT_STALE_MATERIAL_CHANGED = 1u << 4,
        INDIRECT_STALE_AMBIENT_CHANGED = 1u << 5,
        INDIRECT_STALE_SETTINGS_CHANGED = 1u << 6,
        INDIRECT_STALE_NOT_BAKED = 1u << 7
    };
    inline constexpr int INDIRECT_STALE_REASON_COUNT = 8;
    std::vector<const char*> indirectStaleReasonNames(uint32_t reasons);   // "mesh_moved", ..., "not_baked"

    // R29, R37: why a Baked Reflection Probe's capture no longer matches, as bits
    enum ReflectionStaleReason : uint32_t {
        REFLECTION_STALE_NOT_BAKED = 1u << 0,
        REFLECTION_STALE_PROBE_MOVED = 1u << 1,
        REFLECTION_STALE_PROBE_CHANGED = 1u << 2,
        REFLECTION_STALE_LIGHTING_CHANGED = 1u << 3,
        REFLECTION_STALE_SCENE_CHANGED = 1u << 4
    };
    inline constexpr int REFLECTION_STALE_REASON_COUNT = 5;
    std::vector<const char*> reflectionStaleReasonNames(uint32_t reasons);   // "not_baked", "probe_moved", ...

    struct LightBakeReflectionStatus {
        Entity entity = NULL_ENTITY;
        uint32_t reasons = 0;           // ReflectionStaleReason bits; 0: its capture matches
        float movedBy = 0.0f;           // metres from where it was captured
        int baked = -1;                 // its index in the bake's reflection probes, -1: none
    };

    // A contributor that differs from the bake (R30)
    struct LightBakeContributorChange {
        Entity entity = NULL_ENTITY;
        uint32_t reasons = 0;           // MESH_MOVED, MESH_CHANGED, MESH_ADDED or MESH_REMOVED bits
    };

    struct LightBakeStaleness {
        bool hasData = false;
        bool settingsChanged = false;
        // every Mixed point and spot light of the scene, by entity
        std::vector<LightBakeLightStatus> lights;
        std::vector<LightBakeContributorChange> contributors;
        // baked lights the scene no longer has as Mixed point or spot lights
        std::vector<Entity> removedLights;
        // docs/specs/baked-probes-and-indirect.md R35-R37: the scene asks for Baked Indirect or Light
        // Probes, and what no longer matches of them; every Baked Reflection Probe, by entity
        bool indirectWanted = false;
        uint32_t indirectReasons = 0;
        std::vector<LightBakeReflectionStatus> reflectionProbes;

        const LightBakeReflectionStatus* findReflectionProbe(Entity probe) const;
        // the probes whose captures still match (a dirty bake keeps them)
        std::vector<Entity> freshReflectionProbes() const;

        const LightBakeLightStatus* find(Entity light) const;
        // R86: the Mixed lights that are not BAKED (stale, overflowed, not baked)
        std::set<Entity> unbaked() const;
        // R25: only lights changed since the bake (no contributor, no setting): a dirty bake can
        // keep the atlas
        bool onlyLightsChanged() const { return hasData && !settingsChanged && contributors.empty(); }
        // the lights a dirty bake re-traces: STALE and OVERFLOWED ones (an overflowed light may
        // find a channel now)
        std::vector<Entity> retrace() const;
    };

    // `bakedBounds`: the world bounds each contributor had at the bake, as far as the editor knows
    // them this session. The check adds the bounds of every contributor it finds unchanged (they
    // are the baked ones), so a later move or removal knows where it was; a change whose old
    // bounds are unknown, and that was no receiver, stales every light ("when in doubt", §2).
    // The scene's world transforms must be current (the editor updates them first).
    // A contributor still loading (LightBakeCollector::loadingReason with `project`) is compared by
    // its transform alone: its geometry is not there to compare yet.
    LightBakeStaleness computeLightBakeStaleness(const Scene& scene, const BakedLightingData* data,
                                                 std::unordered_map<Entity, AABB>& bakedBounds, const Project* project = nullptr);

    // R11's comparison of one light with its baked inputs: the reasons it is stale for its own
    // inputs (LIGHT_* bits); `movedBy` receives its distance from the baked position
    uint32_t lightInputChanges(const Scene& scene, Entity light, const BakedLight& baked, float* movedBy = nullptr);

}

#endif
