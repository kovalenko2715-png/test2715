// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "NavigationSystem.h"
#include "NavigationAreas.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "object/TerrainEdit.h"
#include "component/MeshComponent.h"
#include "component/NavGridComponent.h"
#include "component/NavMeshAgentComponent.h"
#include "component/NavMeshLinkComponent.h"
#include "component/NavMeshModifierComponent.h"
#include "component/NavMeshObstacleComponent.h"
#include "component/NavMeshSurfaceComponent.h"
#include "component/TerrainComponent.h"
#include "navigation/NavHash.h"
#include "component/TilemapComponent.h"
#include "component/TilemapLayerComponent.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"
#include "component/Transform.h"
#include "io/Data.h"
#include "jobs/JobSystem.h"
#include "navigation/NavBakeCollector.h"
#include "navigation/NavBakeScheduler.h"
#include "navigation/NavCrowd.h"
#include "navigation/NavTerrainWorld.h"
#include "object/navigation/NavMeshAgent.h"
#include "object/navigation/NavMeshSurface.h"
#include "profiler/Profile.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/PhysicsSystem.h"

#ifdef JASPERENGINE_PHYSICS_2D
#include "component/CharacterController2DComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "object/physics/CharacterController2D.h"
#include "object/physics/Rigidbody2D.h"
#endif
#ifdef JASPERENGINE_PHYSICS_3D
#include "component/CharacterControllerComponent.h"
#include "component/RigidbodyComponent.h"
#include "object/physics/CharacterController.h"
#include "object/physics/Rigidbody.h"
#endif

#if JASPERENGINE_TERRAIN_WORLD
#include "subsystem/TerrainWorldSystem.h"
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <thread>
#include <unordered_map>

using namespace jasperengine;

namespace {

    constexpr float PI = 3.14159265358979323846f;
    // the Recast warning lines a bake result keeps (spec S74 R4)
    constexpr size_t MAX_BAKE_WARNINGS = 32;
    // Max Carving Obstacles' range (spec S74 R17)
    constexpr int MAX_CARVING_OBSTACLES = 4096;
    // Detour cuts an obstacle into at most this many tile-cache layers (DT_MAX_TOUCHED_TILES)
    constexpr int MAX_CUT_LAYERS = 8;
    // arrival never closer than this (spec R12)
    constexpr float MIN_STOPPING_DISTANCE = 0.01f;
    // auto braking: the final approach closes 1/8 of what is left per tick, and arrives within 5 mm
    constexpr float BRAKE_FINAL_TICKS = 8.0f;
    constexpr float ARRIVAL_TOLERANCE = 0.005f;
    // a grid agent waiting this long for an occupied cell plans around it
    constexpr float GRID_WAIT_SECONDS = 0.5f;
    // dtCrowd extends a corridor that does not end at the target once fewer polygons than this
    // are left (its CHECK_LOOKAHEAD)
    constexpr int EXTENSION_POLYS = 10;

    enum class EventType : uint8_t {
        DestinationReached,
        PathFailed,
        LinkStart,
        LinkEnd,
        BakeCompleted,
        // ---- S76 agents
        Stuck
    };

    struct Event {
        Entity entity;
        EventType type;
        // ---- S76 agents: PathFailed's nav::PathFailure
        uint8_t detail = 0;
        // its place in the queue (dispatch keeps it within an entity)
        uint32_t sequence = 0;
    };

    void warnOnce(std::set<std::string>& warned, const std::string& key, const std::string& message) {
        if (warned.insert(key).second)
            Log::warn("%s", message.c_str());
    }

    // the rotation about `up` that turns `forward` towards `direction`, at most maxDegrees
    Quaternion turnTowards(const Quaternion& current, const Vector3& up, const Vector3& forwardAxis, const Vector3& direction,
                           float maxDegrees) {
        const Vector3 forward = current * forwardAxis;
        const Vector3 f = (forward - up * forward.dotProduct(up));
        const Vector3 d = (direction - up * direction.dotProduct(up));
        if (f.length() < 1e-6f || d.length() < 1e-6f)
            return current;
        const Vector3 fn = f.normalized(), dn = d.normalized();
        float angle = std::atan2(fn.crossProduct(dn).dotProduct(up), std::clamp(fn.dotProduct(dn), -1.0f, 1.0f));
        const float maxRadians = maxDegrees * PI / 180.0f;
        angle = std::clamp(angle, -maxRadians, maxRadians);
        const float half = angle * 0.5f;
        const Quaternion turn(std::cos(half), up.x * std::sin(half), up.y * std::sin(half), up.z * std::sin(half));
        return turn * current;
    }

}

// ---------------------------------------------------------------- runtime state

struct NavigationSystem::Runtime {
    struct Surface {
        Entity entity = NULL_ENTITY;
        std::unique_ptr<nav::NavMesh> mesh;
        std::string loadedPath;
        bool loaded = false;
        std::string loadError;
        nav::NavFrame frame;
        // the running bake: its tiles, the tiles it removes, what it collected
        std::unique_ptr<nav::NavBake> bake;
        NavBakeMode bakeMode = NavBakeMode::DIRTY;
        std::vector<nav::NavTileCoord> bakeRemoved;
        bool bakeReplacesAll = false;
        nav::NavCollectStats bakeStats;
        std::chrono::steady_clock::time_point bakeStarted;
        std::unique_ptr<NavBakeResult> lastResult;
        int dirtyTiles = -1;
        // T4 R25: a bake or updateTiles waiting for a Terrain World's tiles to load; processBakes
        // collects again until they are in
        bool collectPending = false;
        bool pendingUpdate = false;
        NavBakeMode pendingMode = NavBakeMode::DIRTY;
        AABB pendingBounds;
        // what it keeps of its Terrain Worlds (held tiles, its Follow region)
        nav::NavWorldContext world;
        // Follow Terrain World Focus set by a script (single-threaded web follows only then)
        bool followScripted = false;
        // S75 R17: each tile's last build in this session, ms by (y, x); cleared on a load
        std::map<std::pair<int, int>, double> tileMs;
        // A bake that landed in play while its carved tiles still build (spec S74 R15): the new
        // mesh of a full bake (staging, in service once complete) or the live mesh's queued
        // builds, and the result reported when they are done
        std::unique_ptr<nav::NavMesh> staging;
        std::unique_ptr<NavBakeResult> pendingResult;
        // the crowd of its agents and non-carving obstacles, made for one Detour mesh (generation)
        std::unique_ptr<nav::NavCrowd> crowd;
        uint64_t crowdGeneration = 0;
        int crowdCapacity = 0;
        bool crowdGrow = false;
        // ---- S76 queries: the crowd ran out of query filters once (one warning per crowd)
        bool warnedFilterFallback = false;

        // the mesh that holds the carving obstacles: the staging one while it builds
        nav::NavMesh* carvingMesh() const { return staging ? staging.get() : mesh.get(); }
    };

    struct Agent {
        Entity entity = NULL_ENTITY;
        Entity surface = NULL_ENTITY;
        bool onGrid = false;
        int crowdIndex = -1;
        nav::NavCrowdAgentParams params;
        bool placed = false;
        float planeZ = 0.0f;
        // the poses of its last two fixed ticks (Transform driver interpolation) and what was
        // written last (a Transform moved since by someone else is followed)
        Vector3 previousPosition, currentPosition;
        Quaternion previousRotation, currentRotation;
        Vector3 writtenPosition;
        Quaternion writtenRotation;
        bool hasPose = false;
        // destination and its events
        bool requested = false;
        Vector3 destination;
        bool arrived = false;
        bool failed = false;
        bool wasPending = false;
        bool warnedOffMesh = false;
        // what dtCrowd's corridor held at the last fixed tick (spec S74 R6, R8)
        nav::NavCrowdPath crowdPath = nav::NavCrowdPath::Complete;
        int corridorPolys = 0;
        // its own traversal of an off-mesh link (nav space)
        bool onLink = false;
        bool linkByDetour = false;
        bool linkWaiting = false;
        Vector3 linkFrom, linkStart, linkEnd;
        float linkTravelled = 0.0f;
        Entity link = NULL_ENTITY;
        // grid movement
        std::vector<nav::GridCell> gridCells;
        size_t gridNext = 0;
        bool gridPending = false;
        float gridWait = 0.0f;
        Vector3 gridVelocity;
        uint64_t gridRevision = 0;
        nav::GridCell gridGoal;
        // ---- S76 queries: its own area costs (0: the project's), runtime only
        float areaCosts[nav::AREA_COUNT] = {};

        // ---- S76 agents: the stuck watchdog's anchor (R25) and a script's velocity for the next
        // fixed tick (world, R22)
        Vector3 stuckAnchor;
        bool stuckAnchored = false;
        bool velocityOverride = false;
        Vector3 overrideVelocity;
    };

    // what an obstacle's cut was made from (spec S74 R13): a re-cut once it moved past the
    // threshold, turned (a box) or changed shape
    struct Cut {
        uint32_t id = 0;
        Vector3 position;
        float yaw = 0.0f;
        NavObstacleShape shape = NavObstacleShape::BOX;
        Vector3 center, size, scale;
        float radius = 0.0f;
        float height = 0.0f;
    };

    struct Obstacle {
        Entity entity = NULL_ENTITY;
        // the crowd slot it has in each surface's crowd
        std::map<Entity, int> crowdSlots;
        // its cut in each carving surface's mesh (an id of the mesh's registry)
        std::map<Entity, Cut> carves;
        Vector3 lastPosition;
        // S76 R30: from its transform, per fixed tick
        Vector3 velocity;
        // stationary: within the move threshold of `anchor` for stationaryTime seconds
        Vector3 anchor;
        float stationaryTime = 0.0f;
        bool hasLast = false;
    };

    // an auto-updating link on one surface (spec S74 R10): the connections last applied
    struct LinkTrack {
        uint64_t generation = 0;
        std::vector<nav::NavLinkInput> applied;
        // the connections that failed to apply (a static tile left), not tried again
        std::vector<nav::NavLinkInput> refused;
    };

    struct Grid {
        nav::GridReservations reservations;
        nav::GridSolverPool pool;
        // the agent standing in each cell (0: none)
        std::vector<uint32_t> occupancy;
        uint64_t mapRevision = 0;
        std::string loadedPath;
        bool loaded = false;
        // the source's content hash at the last automatic rebuild (0: none yet)
        uint64_t sourceHash = 0;
    };

    struct GridRequest {
        Entity agent;
        Entity grid;
        nav::GridRequest request;
    };

    std::map<Entity, Surface> surfaces;
    std::map<Entity, Agent> agents;
    std::map<Entity, Obstacle> obstacles;
    std::map<Entity, Grid> grids;
    std::vector<GridRequest> gridRequests;
    std::vector<Event> events;
    std::set<std::string> warned;
    uint64_t settingsVersion = 0;
    std::vector<nav::NavLinkEntry> linkEntries;
    std::vector<int> detourLinks;
    std::map<std::pair<Entity, Entity>, LinkTrack> links;
    bool inFixedUpdate = false;
    // scratch of the fixed tick, reused so that a steady tick allocates nothing (spec S74 R19):
    // the agents and obstacles in entity order (rebuilt when such components come or go), each
    // crowd slot's agent, a grid agent's lookahead, a link's connections
    std::vector<Entity> agentOrder;
    std::vector<Entity> obstacleOrder;
    bool orderDirty = true;
    std::vector<Entity> crowdOwners;
    std::vector<int> lookahead;
    std::vector<nav::NavLinkInput> connections;
    std::vector<float> linkCosts;
    // ---- S76 agents: crowd agents steered by a velocity request this tick (no path), and the
    // events being dispatched (the two buffers swap, R18)
    std::vector<int> velocityRequests;
    std::vector<Event> dispatching;

    // the fixed tick's steps (spec D2)
    void syncSurfaces(NavigationSystem& system, Scene* scene);
    bool ensureCrowd(Scene* scene, Surface& surface);
    Entity pickSurface(NavigationSystem& system, Scene* scene, Entity entity, const NavMeshAgentComponent& component, const Vector3& position);
    void syncAgents(NavigationSystem& system, Scene* scene);
    void syncObstacles(NavigationSystem& system, Scene* scene, float dt);
    void syncLinks(Scene* scene);
    void solveGrids(NavigationSystem& system, Scene* scene, uint32_t tick);
    int updateCarving(NavigationSystem& system, Scene* scene, double ceilingMs);
    void stepCrowds(Scene* scene, float dt);
    void writeBack(NavigationSystem& system, Scene* scene, float dt, uint32_t tick);
    void moveGridAgent(NavigationSystem& system, Scene* scene, Agent& agent, NavMeshAgentComponent& component, float dt, uint32_t tick);
    void dispatch(Scene* scene);
    const std::vector<Entity>& sortedAgents(Scene* scene);
    // S76 step 1b: the agents whose path an area change touches ask again (R15)
    void replanAreaChanges(NavigationSystem& system, Scene* scene);
    std::vector<int> replanned;
    // ---- S76 queries: an agent whose area mask and costs found no free crowd filter
    void warnFilterFallback(Scene* scene, Surface& surface, Entity entity, int crowdIndex);
    // ---- S76 agents
    // why the agent's destination has no Complete path now: one search on its surface (S75's
    // classification), else over the surfaces of its agent type
    nav::PathFailure classifyFailure(NavigationSystem& system, Scene* scene, Entity entity, const Agent& agent);
    // queues onPathFailed with its reason, which lastPathFailure keeps
    void failPath(Entity entity, NavMeshAgentComponent& component, nav::PathFailure reason);
    // the stuck watchdog (R25), after the agent's state of this tick is known; scale: the surface's
    // units per metre
    void watchStuck(NavigationSystem& system, Entity entity, Agent& agent, NavMeshAgentComponent& component, float dt, float scale);
    static void stopWatchingStuck(Agent& agent, NavMeshAgentComponent& component);
    const std::vector<Entity>& sortedObstacles(Scene* scene);

    // a new mesh (or none) for the surface: its crowd goes, its agents are placed again
    void releaseCrowd(Entity entity, Surface& surface);
    // Puts `next` in service for the surface: it takes the obstacles of the mesh it replaces,
    // and, outside a frame budget (a load, an editor bake), cuts them at once
    void replaceMesh(Entity entity, Surface& surface, std::unique_ptr<nav::NavMesh> next, bool landAtOnce);
};

NavigationSystem::NavigationSystem(Scene* scene): SubSystem(scene) {
    signature.set(scene->getComponentId<Transform>());
    declareHookType(scene->getComponentId<NavMeshSurfaceComponent>());
    declareHookType(scene->getComponentId<NavMeshAgentComponent>());
    declareHookType(scene->getComponentId<NavMeshObstacleComponent>());
    declareHookType(scene->getComponentId<NavGridComponent>());
}

NavigationSystem::~NavigationSystem() = default;

NavigationSystem::Runtime& NavigationSystem::rt() {
    if (!runtime)
        runtime = std::make_unique<Runtime>();
    return *runtime;
}

bool NavigationSystem::hasNavigationComponents() const {
    return scene->getComponentArray<NavMeshSurfaceComponent>()->size() > 0 ||
           scene->getComponentArray<NavMeshAgentComponent>()->size() > 0 ||
           scene->getComponentArray<NavMeshObstacleComponent>()->size() > 0 ||
           scene->getComponentArray<NavGridComponent>()->size() > 0;
}

void NavigationSystem::Runtime::releaseCrowd(Entity entity, Surface& surface) {
    surface.crowd.reset();
    surface.crowdGeneration = 0;
    for (auto& agent : agents) {
        if (agent.second.surface == entity && !agent.second.onGrid) {
            agent.second.placed = false;
            agent.second.crowdIndex = -1;
            agent.second.onLink = false;
        }
    }
    for (auto& obstacle : obstacles)
        obstacle.second.crowdSlots.erase(entity);
}

void NavigationSystem::Runtime::replaceMesh(Entity entity, Surface& surface, std::unique_ptr<nav::NavMesh> next, bool landAtOnce) {
    // a runtime bake still building is overtaken (its result: cancelled)
    if (surface.pendingResult) {
        surface.pendingResult->ok = false;
        surface.pendingResult->cancelled = true;
        surface.pendingResult->error = "cancelled";
        surface.lastResult = std::move(surface.pendingResult);
    }
    // the cuts carry over: same ids, cut again on the new tile cache (spec S74 R12)
    if (next && surface.carvingMesh())
        next->adoptObstacles(*surface.carvingMesh());
    surface.staging.reset();
    if (next && landAtOnce && next->isCarving()) {
        nav::NavCarveBudget budget;
        budget.maxTileBuilds = std::numeric_limits<int>::max();
        budget.ceilingMs = 0.0;
        bool upToDate = false;
        int built = 0;
        next->updateCarving(budget, upToDate, built);
    }
    surface.mesh = std::move(next);
    releaseCrowd(entity, surface);
}

void NavigationSystem::load() {
}

void NavigationSystem::destroy() {
    // S76: script volumes end with the system (Stop)
    areas.reset();
    if (!runtime)
        return;
    for (auto& entry : runtime->surfaces) {
        if (entry.second.bake)
            entry.second.bake->cancel();
    }
    runtime.reset();
}

void NavigationSystem::draw() {
}

void NavigationSystem::setKeepBakeData(bool keep) {
    if (keep == keepBakeData)
        return;
    keepBakeData = keep;
    // navmeshes read without (or with) their tile records read their assets again
    if (!runtime)
        return;
    for (auto& entry : runtime->surfaces) {
        if (!entry.second.bake && !entry.second.loadedPath.empty())
            entry.second.loaded = false;
    }
}

void NavigationSystem::setBakeInBackground(bool background) {
    bakeInBackground = background;
}

void NavigationSystem::onComponentAdded(Entity entity, ComponentId componentId) {
    (void)entity;
    (void)componentId;
    if (runtime)
        runtime->orderDirty = true;
}

void NavigationSystem::onComponentRemoved(Entity entity, ComponentId componentId) {
    if (!runtime)
        return;
    Runtime& r = *runtime;
    r.orderDirty = true;
    if (componentId == scene->getComponentId<NavMeshSurfaceComponent>()) {
        auto found = r.surfaces.find(entity);
        if (found != r.surfaces.end()) {
            if (found->second.bake)
                found->second.bake->cancel();
            // agents on it pick a surface again
            for (auto& agent : r.agents) {
                if (agent.second.surface == entity) {
                    agent.second.surface = NULL_ENTITY;
                    agent.second.crowdIndex = -1;
                    agent.second.placed = false;
                }
            }
            for (auto& obstacle : r.obstacles) {
                obstacle.second.crowdSlots.erase(entity);
                obstacle.second.carves.erase(entity);
            }
            r.surfaces.erase(found);
        }
    } else if (componentId == scene->getComponentId<NavMeshAgentComponent>()) {
        auto found = r.agents.find(entity);
        if (found != r.agents.end()) {
            Runtime::Agent& agent = found->second;
            auto surface = r.surfaces.find(agent.surface);
            if (surface != r.surfaces.end() && surface->second.crowd && agent.crowdIndex >= 0)
                surface->second.crowd->removeAgent(agent.crowdIndex);
            auto grid = r.grids.find(agent.surface);
            if (grid != r.grids.end())
                grid->second.reservations.release((uint32_t)entity);
            r.agents.erase(found);
        }
    } else if (componentId == scene->getComponentId<NavMeshObstacleComponent>()) {
        auto found = r.obstacles.find(entity);
        if (found != r.obstacles.end()) {
            for (auto& slot : found->second.crowdSlots) {
                auto surface = r.surfaces.find(slot.first);
                if (surface != r.surfaces.end() && surface->second.crowd)
                    surface->second.crowd->removeAgent(slot.second);
            }
            for (auto& carve : found->second.carves) {
                auto surface = r.surfaces.find(carve.first);
                if (surface != r.surfaces.end() && surface->second.carvingMesh())
                    surface->second.carvingMesh()->removeObstacle(carve.second.id);
            }
            r.obstacles.erase(found);
        }
    } else if (componentId == scene->getComponentId<NavGridComponent>()) {
        r.grids.erase(entity);
        for (auto& agent : r.agents) {
            if (agent.second.surface == entity) {
                agent.second.surface = NULL_ENTITY;
                agent.second.onGrid = false;
                agent.second.placed = false;
            }
        }
    }
}

// ---------------------------------------------------------------- surfaces and navmesh data

namespace {

    NavMeshSurfaceComponent* surfaceComponent(Scene* scene, Entity entity) {
        return scene->findComponent<NavMeshSurfaceComponent>(entity);
    }

    // Max Carving Obstacles, in its range (spec S74 R17)
    int maxCarvingObstaclesOf(const NavMeshSurfaceComponent* component) {
        return std::clamp(component ? component->maxCarvingObstacles : 128, 1, MAX_CARVING_OBSTACLES);
    }

    nav::NavMeshCreateOptions loadOptions(const NavMeshSurfaceComponent* component) {
        nav::NavMeshCreateOptions options;
        options.maxObstacles = maxCarvingObstaclesOf(component);
        return options;
    }

    bool readAsset(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) {
        Data data;
        if (data.open(path.c_str()) != FileErrors::FILEDATA_OK) {
            error = "cannot read '" + path + "'";
            return false;
        }
        const unsigned char* begin = data.getMemPtr();
        bytes.assign(begin, begin + data.length());
        return true;
    }

}

const nav::NavMesh* NavigationSystem::getNavMesh(Entity surface) {
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component)
        return nullptr;
    Runtime::Surface& state = rt().surfaces[surface];
    state.entity = surface;
    if (!state.loaded || state.loadedPath != component->navMeshData.path) {
        std::string error;
        reloadNavMesh(surface, error);
    }
    return state.mesh && state.mesh->isValid() ? state.mesh.get() : nullptr;
}

bool NavigationSystem::reloadNavMesh(Entity surface, std::string& error) {
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component) {
        error = "the GameObject has no NavMeshSurface";
        return false;
    }
    Runtime::Surface& state = rt().surfaces[surface];
    state.entity = surface;
    state.loaded = true;
    state.loadedPath = component->navMeshData.path;
    state.loadError.clear();
    state.dirtyTiles = -1;
    state.tileMs.clear();
    Runtime& r = *runtime;
    if (component->navMeshData.path.empty()) {
        r.replaceMesh(surface, state, nullptr, true);
        return true;
    }
    std::vector<uint8_t> bytes;
    nav::NavMeshData data;
    if (!readAsset(component->navMeshData.path, bytes, error) || !nav::NavMeshFile::read(bytes.data(), bytes.size(), data, error)) {
        state.loadError = error;
        r.replaceMesh(surface, state, nullptr, true);
        Log::error("NavMeshSurface '%s': %s; it reports Not baked", scene->getEntityName(surface).c_str(), error.c_str());
        return false;
    }
    auto mesh = std::make_unique<nav::NavMesh>();
    if (!mesh->create(std::move(data), keepBakeData, error, loadOptions(component))) {
        state.loadError = error;
        r.replaceMesh(surface, state, nullptr, true);
        Log::error("NavMeshSurface '%s': %s; it reports Not baked", scene->getEntityName(surface).c_str(), error.c_str());
        return false;
    }
    // a load builds at once, its obstacles' cuts included (spec S74 R12, R15)
    r.replaceMesh(surface, state, std::move(mesh), true);
    onAreaMeshReplaced(surface);
    return true;
}

void NavigationSystem::adoptNavMeshAsset(Entity surface) {
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component || !runtime)
        return;
    auto found = runtime->surfaces.find(surface);
    if (found == runtime->surfaces.end() || !found->second.mesh)
        return;
    found->second.loaded = true;
    found->second.loadedPath = component->navMeshData.path;
    found->second.loadError.clear();
}

bool NavigationSystem::setNavMeshData(Entity surface, nav::NavMeshData data, std::string& error) {
    if (!surfaceComponent(scene, surface)) {
        error = "the GameObject has no NavMeshSurface";
        return false;
    }
    Runtime::Surface& state = rt().surfaces[surface];
    state.entity = surface;
    auto mesh = std::make_unique<nav::NavMesh>();
    if (!mesh->create(std::move(data), keepBakeData, error, loadOptions(surfaceComponent(scene, surface))))
        return false;
    runtime->replaceMesh(surface, state, std::move(mesh), true);
    state.loaded = true;
    state.loadedPath = surfaceComponent(scene, surface)->navMeshData.path;
    state.loadError.clear();
    state.dirtyTiles = -1;
    state.tileMs.clear();
    onAreaMeshReplaced(surface);
    return true;
}

std::vector<uint8_t> NavigationSystem::getNavMeshFile(Entity surface) {
    if (!getNavMesh(surface))
        return {};
    const nav::NavMesh& mesh = *rt().surfaces[surface].mesh;
    if (!mesh.getData())
        return {};
    return nav::NavMeshFile::write(*mesh.getData());
}

NavSurfaceStatus NavigationSystem::getSurfaceStatus(Entity surface) {
    NavSurfaceStatus status;
    const nav::NavMesh* mesh = getNavMesh(surface);
    if (!surfaceComponent(scene, surface))
        return status;
    Runtime::Surface& state = rt().surfaces[surface];
    status.loadError = state.loadError;
    if (mesh) {
        status.tiles = mesh->getTileCount();
        status.polys = mesh->getPolyCount();
        status.bytes = mesh->getMemoryBytes();
        status.carving = mesh->isCarving();
        status.state = state.dirtyTiles > 0 ? NavBakeState::DIRTY : NavBakeState::BAKED;
    }
    status.dirtyTiles = state.dirtyTiles;
    if (state.bake) {
        status.state = NavBakeState::BAKING;
        status.progress = state.bake->getProgress();
    } else if (state.pendingResult) {
        status.state = NavBakeState::BAKING;
        status.progress = 1.0f;
    } else if (state.collectPending) {
        status.state = NavBakeState::BAKING;
    }
    if (state.crowd) {
        status.crowdAgents = state.crowd->getAgentCount();
        status.crowdCapacity = state.crowd->getCapacity();
        status.crowdFilters = state.crowd->getFilterCount();
        status.crowdFilterOverflow = state.crowd->getFilterOverflowCount();
    }
    if (const nav::NavMesh* building = state.carvingMesh())
        status.queuedBuilds = building->getQueuedBuilds();
    return status;
}

int NavigationSystem::countDirtyTiles(Entity surface, std::string* error) {
    const InputReport report = inspectInputs(surface);
    if (error && report.dirtyTiles < 0)
        *error = report.error;
    return report.dirtyTiles;
}

NavigationSystem::InputReport NavigationSystem::inspectInputs(Entity surface, const nav::NavCollectOptions& options, bool keepInput) {
    InputReport report;
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component) {
        report.error = "the GameObject has no NavMeshSurface";
        report.errorCode = nav::NavBakeError::NoSurface;
        return report;
    }
    std::shared_ptr<nav::NavBakeInput> input = nav::NavBakeCollector::collect(scene, surface, report.error, nullptr, options, &report.errorCode);
    Runtime::Surface& state = rt().surfaces[surface];
    const nav::NavMesh* mesh = getNavMesh(surface);
    if (!input) {
        state.dirtyTiles = -1;
        return report;
    }
    report.tilesWide = input->tilesWide();
    report.tilesHigh = input->tilesHigh();
    report.tileSize = input->config.tileSize;
    report.nonEmptyTiles = (int)input->nonEmptyTiles.size();
    report.cellSize = input->config.cellSize;
    report.agentRadius = input->config.agentRadius;
    // a tile is dirty when its input hash differs from the baked one, or it is baked and now empty
    std::map<std::pair<int, int>, uint64_t> baked;
    bool configChanged = true;
    if (mesh) {
        configChanged = mesh->getHeader().config.hash() != input->config.hash();
        if (const nav::NavMeshData* data = mesh->getData()) {
            for (const nav::NavTileBlob& blob : data->tiles)
                baked[{blob.y, blob.x}] = blob.hash;
        } else {
            // a game's mesh keeps no records: read the hashes back from the asset
            std::vector<uint8_t> bytes;
            nav::NavMeshData file;
            std::string ignored;
            if (readAsset(component->navMeshData.path, bytes, ignored) && nav::NavMeshFile::read(bytes.data(), bytes.size(), file, ignored)) {
                for (const nav::NavTileBlob& blob : file.tiles)
                    baked[{blob.y, blob.x}] = blob.hash;
            }
        }
    }
    std::set<std::pair<int, int>> seen;
    for (uint32_t index : input->nonEmptyTiles) {
        const nav::NavTileCoord coord = input->tileCoord(index);
        seen.insert({coord.y, coord.x});
        auto found = baked.find({coord.y, coord.x});
        if (!mesh || configChanged || found == baked.end() || found->second != input->tileHashes[index])
            report.dirty.push_back(coord);
    }
    if (mesh) {
        for (const auto& entry : baked) {
            if (!seen.count(entry.first))
                report.dirty.push_back(nav::NavTileCoord{entry.first.second, entry.first.first});
        }
    }
    std::sort(report.dirty.begin(), report.dirty.end());
    report.dirty.erase(std::unique(report.dirty.begin(), report.dirty.end()), report.dirty.end());
    report.dirtyTiles = (int)report.dirty.size();
    state.dirtyTiles = report.dirtyTiles;
    if (keepInput)
        report.input = std::move(input);
    return report;
}

namespace {

    // a bake that could not start: its code, and (when the surface exists and no bake runs) the
    // surface's last result, so the report and the findings see it (S75 R16)
    bool refuseBake(std::unique_ptr<NavBakeResult>* last, nav::NavBakeError why, const std::string& error, nav::NavBakeError* code,
                    nav::NavCollectStats* stats = nullptr) {
        if (code)
            *code = why;
        if (last) {
            *last = std::make_unique<NavBakeResult>();
            (*last)->error = error;
            (*last)->errorCode = why;
            (*last)->hint = nav::bakeErrorHint(why);
            if (stats) {
                (*last)->sources = std::move(*stats);
                (*last)->warnings = (*last)->sources.warnings;
            }
        }
        return false;
    }

}

bool NavigationSystem::bake(Entity surface, NavBakeMode mode, std::string& error, nav::NavBakeError* code) {
    if (code)
        *code = nav::NavBakeError::None;
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component) {
        error = "the GameObject has no NavMeshSurface";
        return refuseBake(nullptr, nav::NavBakeError::NoSurface, error, code);
    }
    Runtime::Surface& state = rt().surfaces[surface];
    state.entity = surface;
    if (!nav::isNavMeshAvailable()) {
        error = "navmesh support is not in this build (JASPERENGINE_NAVIGATION is off)";
        Log::error("Navigation: %s", error.c_str());
        return refuseBake(&state.lastResult, nav::NavBakeError::Unavailable, error, code);
    }
    getNavMesh(surface);
    if (state.bake || state.pendingResult) {
        error = "a bake of this surface is running";
        return refuseBake(nullptr, nav::NavBakeError::Busy, error, code);
    }
    if (mode == NavBakeMode::CLEAR) {
        state.collectPending = false;
        state.world = nav::NavWorldContext();
        runtime->replaceMesh(surface, state, nullptr, true);
        state.loaded = true;
        state.loadedPath = component->navMeshData.path;
        state.dirtyTiles = -1;
        state.tileMs.clear();
        state.lastResult = std::make_unique<NavBakeResult>();
        state.lastResult->ok = true;
        return true;
    }

    JE_PROFILE_SCOPE("Nav.Bake");
    nav::NavCollectStats stats;
    nav::NavBakeError collectError = nav::NavBakeError::None;
    std::shared_ptr<nav::NavBakeInput> input = nav::NavBakeCollector::collect(scene, surface, error, &stats, {}, &collectError, &state.world);
    state.collectPending = false;
    if (!input) {
        if (stats.pendingTiles == 0)
            return refuseBake(&state.lastResult, collectError, error, code, &stats);
        // T4 R25: started, waiting for its tiles
        state.collectPending = true;
        state.pendingUpdate = false;
        state.pendingMode = mode;
        error.clear();
        return true;
    }

    // Dirty: the tiles whose hashes changed (a different configuration rebuilds all); Full: all
    std::vector<uint32_t> tiles;
    std::vector<nav::NavTileCoord> removed;
    bool replaceAll = mode == NavBakeMode::FULL || !state.mesh || !state.mesh->getData() ||
                      state.mesh->getHeader().config.hash() != input->config.hash();
    if (!replaceAll && state.mesh->getHeader().linkAreaCosts != input->linkAreaCosts)
        replaceAll = true;
    if (replaceAll) {
        tiles = input->nonEmptyTiles;
    } else {
        std::map<std::pair<int, int>, uint64_t> baked;
        for (const nav::NavTileBlob& blob : state.mesh->getData()->tiles)
            baked[{blob.y, blob.x}] = blob.hash;
        std::set<std::pair<int, int>> seen;
        for (uint32_t index : input->nonEmptyTiles) {
            const nav::NavTileCoord coord = input->tileCoord(index);
            seen.insert({coord.y, coord.x});
            auto found = baked.find({coord.y, coord.x});
            if (found == baked.end() || found->second != input->tileHashes[index])
                tiles.push_back(index);
        }
        for (const auto& entry : baked) {
            if (!seen.count(entry.first))
                removed.push_back(nav::NavTileCoord{entry.first.second, entry.first.first});
        }
    }
    nav::NavBakeOptions options;
    options.lane = bakeInBackground ? jobs::Lane::Background : jobs::Lane::Normal;
    state.bake = std::make_unique<nav::NavBake>(input, tiles, options);
    state.bakeMode = mode;
    state.bakeRemoved = std::move(removed);
    state.bakeReplacesAll = replaceAll;
    state.bakeStats = std::move(stats);
    state.bakeStarted = std::chrono::steady_clock::now();
    return true;
}

bool NavigationSystem::updateTiles(Entity surface, const AABB& worldBounds, std::string& error, nav::NavBakeError* code) {
    if (code)
        *code = nav::NavBakeError::None;
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component) {
        error = "the GameObject has no NavMeshSurface";
        return refuseBake(nullptr, nav::NavBakeError::NoSurface, error, code);
    }
    Runtime::Surface& state = rt().surfaces[surface];
    state.entity = surface;
    getNavMesh(surface);
    if (state.bake || state.pendingResult) {
        error = "a bake of this surface is running";
        return refuseBake(nullptr, nav::NavBakeError::Busy, error, code);
    }
    // without the tile records (a game's mesh) the asset is read again with them
    if (state.mesh && !state.mesh->getData()) {
        const bool keep = keepBakeData;
        keepBakeData = true;
        reloadNavMesh(surface, error);
        keepBakeData = keep;
    }
    nav::NavCollectStats stats;
    nav::NavBakeError collectError = nav::NavBakeError::None;
    std::shared_ptr<nav::NavBakeInput> input = nav::NavBakeCollector::collect(scene, surface, error, &stats, {}, &collectError, &state.world);
    state.collectPending = false;
    if (!input) {
        if (stats.pendingTiles == 0)
            return refuseBake(&state.lastResult, collectError, error, code, &stats);
        // T4 R25: started, waiting for its tiles
        state.collectPending = true;
        state.pendingUpdate = true;
        state.pendingBounds = worldBounds;
        error.clear();
        return true;
    }
    if (!state.mesh || !state.mesh->getData() || state.mesh->getHeader().config.hash() != input->config.hash())
        return bake(surface, NavBakeMode::FULL, error, code);

    // the tiles whose bounds (with their border) meet the box, in nav space
    const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, surface);
    Vector3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (int c = 0; c < 8; c++) {
        const Vector3 corner((c & 1) ? worldBounds.getMaximum().x : worldBounds.getMinimum().x,
                             (c & 2) ? worldBounds.getMaximum().y : worldBounds.getMinimum().y,
                             (c & 4) ? worldBounds.getMaximum().z : worldBounds.getMinimum().z);
        const Vector3 nav = frame.toNav(corner);
        lo.makeFloor(nav);
        hi.makeCeil(nav);
    }
    const float border = input->config.borderWorldSize();
    std::vector<uint32_t> tiles;
    std::vector<nav::NavTileCoord> removed;
    for (int index = 0; index < input->tileCount(); index++) {
        const nav::NavTileCoord coord = input->tileCoord((uint32_t)index);
        float tmin[3], tmax[3];
        input->tileBounds(coord.x, coord.y, tmin, tmax);
        if (tmax[0] + border < lo.x || tmin[0] - border > hi.x || tmax[2] + border < lo.z || tmin[2] - border > hi.z)
            continue;
        if (input->tileHashes[(size_t)index] != 0)
            tiles.push_back((uint32_t)index);
        else
            removed.push_back(coord);
    }
    // baked tiles the box meets outside the grid of what is there now lost all their input (a
    // Terrain World's tile that left a Follow region, T4 R25)
    for (const nav::NavTileBlob& blob : state.mesh->getData()->tiles) {
        if (blob.x >= input->minTileX && blob.x <= input->maxTileX && blob.y >= input->minTileY && blob.y <= input->maxTileY)
            continue;
        float tmin[3], tmax[3];
        input->tileBounds(blob.x, blob.y, tmin, tmax);
        if (tmax[0] + border < lo.x || tmin[0] - border > hi.x || tmax[2] + border < lo.z || tmin[2] - border > hi.z)
            continue;
        removed.push_back(nav::NavTileCoord{blob.x, blob.y});
    }
    nav::NavBakeOptions options;
    options.lane = bakeInBackground ? jobs::Lane::Background : jobs::Lane::Normal;
    state.bake = std::make_unique<nav::NavBake>(input, tiles, options);
    state.bakeMode = NavBakeMode::DIRTY;
    state.bakeRemoved = std::move(removed);
    state.bakeReplacesAll = false;
    state.bakeStats = std::move(stats);
    state.bakeStarted = std::chrono::steady_clock::now();
    return true;
}

NavBakeResult NavigationSystem::bakeNow(Entity surface, NavBakeMode mode) {
    NavBakeResult result;
    std::string error;
    nav::NavBakeError code = nav::NavBakeError::None;
    if (!bake(surface, mode, error, &code)) {
        result.error = error;
        result.errorCode = code;
        result.hint = nav::bakeErrorHint(code);
        if (code != nav::NavBakeError::Busy && runtime && runtime->surfaces[surface].lastResult)
            result = *runtime->surfaces[surface].lastResult;
        // bake() logs only a build without navmesh support
        result.logged = code == nav::NavBakeError::Unavailable;
        return result;
    }
    Runtime::Surface& state = rt().surfaces[surface];
#if JASPERENGINE_TERRAIN_WORLD
    // T4 R25: a Terrain World's tiles load on the streamer's jobs, which its pump polls
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (state.collectPending && std::chrono::steady_clock::now() < until) {
        if (jobs::hasSystem() && jobs::system().isSingleThreaded())
            jobs::system().pump(4.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (std::shared_ptr<TerrainWorldSystem> worlds = scene->findSystem<TerrainWorldSystem>())
            worlds->pump(Engine::getRealtimeSinceStartup());
        processBakes(0.0);
    }
#endif
    if (state.collectPending) {
        cancelBake(surface);
        result.error = "the Terrain World's tiles did not load";
        return result;
    }
    if (state.bake) {
        while (state.bake->isTimeSliced() && !state.bake->isDone())
            state.bake->pump(1000.0);
        state.bake->wait();
    }
    processBakes(0.0);
    // the report as it landed: its island fields fill on the first getLastBakeResult (R8)
    if (state.lastResult)
        result = *state.lastResult;
    return result;
}

bool NavigationSystem::cancelBake(Entity surface) {
    if (!runtime)
        return false;
    auto found = runtime->surfaces.find(surface);
    if (found == runtime->surfaces.end() || (!found->second.bake && !found->second.collectPending))
        return false;
    if (found->second.collectPending) {
        found->second.collectPending = false;
        found->second.world.held.clear();
        found->second.world.hasTarget = false;
        found->second.lastResult = std::make_unique<NavBakeResult>();
        found->second.lastResult->cancelled = true;
        found->second.lastResult->error = "cancelled";
        return true;
    }
    found->second.bake->cancel();
    return true;
}

bool NavigationSystem::isBaking(Entity surface) const {
    if (!runtime)
        return false;
    auto found = runtime->surfaces.find(surface);
    // a bake that landed in play is baking until its carved tiles are built (spec S74 R15)
    return found != runtime->surfaces.end() && (found->second.bake || found->second.pendingResult || found->second.collectPending);
}

bool NavigationSystem::isAnyBaking() const {
    if (!runtime)
        return false;
    for (const auto& entry : runtime->surfaces) {
        if (entry.second.bake || entry.second.pendingResult || entry.second.collectPending)
            return true;
    }
    return false;
}

const NavBakeResult* NavigationSystem::getLastBakeResult(Entity surface) {
    if (!runtime)
        return nullptr;
    auto found = runtime->surfaces.find(surface);
    if (found == runtime->surfaces.end() || !found->second.lastResult)
        return nullptr;
    NavBakeResult& result = *found->second.lastResult;
    // the island fields on first read, never inside the landing (R8, R16)
    if (result.ok && result.islandCount < 0 && found->second.mesh && found->second.mesh->isValid()) {
        const nav::NavCoverage coverage = getCoverage(surface);
        result.walkableArea = coverage.walkableArea;
        result.islandCount = coverage.islandCount;
        result.islands = getIslands(surface);
        std::stable_sort(result.islands.begin(), result.islands.end(), [](const nav::NavIsland& a, const nav::NavIsland& b) { return a.area > b.area; });
        if (result.islands.size() > 16)
            result.islands.resize(16);
    }
    return &result;
}

void NavigationSystem::processBakes(double budgetMs) {
    if (!runtime)
        return;
    Runtime& r = *runtime;
    for (auto& entry : r.surfaces) {
        Runtime::Surface& state = entry.second;
        if (state.collectPending && !state.bake) {
            // T4 R25: collect again; it waits on while tiles are still loading
            std::string error;
            const bool started = state.pendingUpdate ? updateTiles(entry.first, state.pendingBounds, error)
                                                     : bake(entry.first, state.pendingMode, error);
            if (!started) {
                state.world.hasTarget = false;
                state.lastResult = std::make_unique<NavBakeResult>();
                state.lastResult->error = error;
                Log::error("NavMeshSurface '%s' bake failed: %s", scene->getEntityName(entry.first).c_str(), error.c_str());
                continue;
            }
        }
        if (!state.bake)
            continue;
        if (state.bake->isTimeSliced() && !state.bake->isDone() && budgetMs > 0.0) {
            const auto sliceStart = std::chrono::steady_clock::now();
            state.bake->pump(budgetMs);
            maxBakeSliceMs = std::max(maxBakeSliceMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sliceStart).count());
            for (const auto& stage : state.bake->getStageMaxMs())
                bakeStageMaxMs[stage.first] = std::max(bakeStageMaxMs[stage.first], stage.second);
            if (state.bake->getSlowestStepMs() > slowestBakeStepMs) {
                slowestBakeStepMs = state.bake->getSlowestStepMs();
                slowestBakeStep = state.bake->getSlowestStep();
            }
        }
        if (!state.bake->isDone())
            continue;

        std::unique_ptr<nav::NavBake> bake = std::move(state.bake);
        auto result = std::make_unique<NavBakeResult>();
        result->warnings = state.bakeStats.warnings;
        result->sources = std::move(state.bakeStats);
        state.bakeStats = nav::NavCollectStats();
        result->tilesTotal = bake->getTilesTotal();
        result->milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.bakeStarted).count();
        auto failWith = [&](nav::NavBakeError code) {
            result->errorCode = code;
            result->hint = nav::bakeErrorHint(code);
        };
        if (bake->isCancelled()) {
            // the previous navmesh stays, tiles and hashes alike (spec R4)
            result->cancelled = true;
            result->error = "cancelled";
            failWith(nav::NavBakeError::Cancelled);
            state.lastResult = std::move(result);
            continue;
        }

        // the tiles land in tile-index order (spec R40a); Recast's warnings go with them, as
        // "tile (x, y): message", equal lines merged (spec S74 R4)
        std::vector<nav::NavTileBlob> blobs;
        std::vector<nav::NavTileCoord> coords;
        std::vector<std::string> recastLines;
        std::vector<int> recastCounts;
        bool failed = false;
        for (nav::NavTileBuildResult& tile : bake->getResults()) {
            for (const std::string& warning : tile.warnings) {
                const std::string line = "tile (" + std::to_string(tile.coord.x) + ", " + std::to_string(tile.coord.y) + "): " + warning;
                auto found = std::find(recastLines.begin(), recastLines.end(), line);
                if (found == recastLines.end()) {
                    recastLines.push_back(line);
                    recastCounts.push_back(1);
                } else {
                    recastCounts[(size_t)(found - recastLines.begin())]++;
                }
            }
            if (!tile.ok) {
                result->error = tile.error;
                failed = true;
                break;
            }
            coords.push_back(tile.coord);
            result->tilesBuilt++;
            result->polys += tile.polyCount;
            nav::NavTileReport report;
            report.x = tile.coord.x;
            report.y = tile.coord.y;
            report.polys = tile.polyCount;
            report.milliseconds = tile.milliseconds;
            for (nav::NavTileBlob& blob : tile.blobs) {
                report.bytes += blob.data.size();
                blobs.push_back(std::move(blob));
            }
            result->tiles.push_back(report);
        }
        for (size_t i = 0; i < recastLines.size() && i < MAX_BAKE_WARNINGS; i++)
            result->warnings.push_back(recastCounts[i] > 1 ? recastLines[i] + " (" + std::to_string(recastCounts[i]) + " times)" : recastLines[i]);
        if (recastLines.size() > MAX_BAKE_WARNINGS)
            result->warnings.push_back("... and " + std::to_string(recastLines.size() - MAX_BAKE_WARNINGS) + " more");
        if (failed) {
            failWith(nav::NavBakeError::TileFailed);
            result->tiles.clear();
            Log::error("NavMeshSurface '%s' bake failed: %s", scene->getEntityName(entry.first).c_str(), result->error.c_str());
            result->logged = true;
            state.lastResult = std::move(result);
            continue;
        }
        for (const nav::NavTileCoord& coord : state.bakeRemoved)
            coords.push_back(coord);

        const std::shared_ptr<const nav::NavBakeInput>& input = bake->getInput();
        const NavMeshSurfaceComponent* component = surfaceComponent(scene, entry.first);
        // in play, carved tiles build within the carving budget (spec S74 R15); edit-mode bakes
        // build at once, as no frame budget applies there
        const bool defer = r.inFixedUpdate && input->config.carving;
        std::string error;
        bool ok = false;
        bool staged = false;
        const bool newMesh = state.bakeReplacesAll || !state.mesh || !state.mesh->getData();
        if (newMesh) {
            nav::NavMeshData data;
            data.header.agent = nav::getSettings().agentTypeOrDefault(component ? component->agentType : 0);
            data.header.areaTableHash = nav::hashAreaTable(nav::getSettings());
            data.header.config = input->config;
            data.header.maxTiles = std::max({1, input->tileCount(), input->reserveTiles});
            data.header.linkAreaCosts = input->linkAreaCosts;
            // informational in the file: a load takes the surface's own (spec S74 R17)
            data.header.maxObstacles = maxCarvingObstaclesOf(component);
            data.tiles = std::move(blobs);
            auto mesh = std::make_unique<nav::NavMesh>();
            nav::NavMeshCreateOptions options;
            options.deferCarvedBuilds = defer;
            options.maxObstacles = maxCarvingObstaclesOf(component);
            // a baked mesh keeps its records: the editor saves them, a game's updateTiles follows
            ok = mesh->create(std::move(data), true, error, options);
            if (ok && defer) {
                // the current mesh serves until this one is built; this one cuts the obstacles
                // from now on, so its tiles build with their cuts
                if (state.mesh)
                    mesh->adoptObstacles(*state.mesh);
                state.staging = std::move(mesh);
                staged = true;
            } else if (ok) {
                r.replaceMesh(entry.first, state, std::move(mesh), true);
            }
        } else {
            const uint64_t generation = state.mesh->getGeneration();
            state.mesh->setDeferCarvedBuilds(defer);
            ok = state.mesh->replaceTiles(coords, std::move(blobs), error);
            // the pool grew: a new Detour mesh inside the same NavMesh (spec S74 R9)
            if (state.mesh->getGeneration() != generation)
                r.releaseCrowd(entry.first, state);
            staged = ok && defer && !state.mesh->isComplete();
        }
        if (!ok) {
            result->error = error;
            failWith(nav::NavBakeError::NavMeshFailed);
            result->tiles.clear();
            Log::error("NavMeshSurface '%s' bake failed: %s", scene->getEntityName(entry.first).c_str(), error.c_str());
            result->logged = true;
            state.lastResult = std::move(result);
            continue;
        }
        // the tiles' build times persist per surface (R17): a full bake replaces them all, an
        // incremental one its own and drops the removed tiles
        if (newMesh)
            state.tileMs.clear();
        for (const nav::NavTileCoord& coord : state.bakeRemoved)
            state.tileMs.erase({coord.y, coord.x});
        for (const nav::NavTileReport& tile : result->tiles)
            state.tileMs[{tile.y, tile.x}] = tile.milliseconds;
        result->ok = true;
        state.dirtyTiles = 0;
        state.loaded = true;
        if (component)
            state.loadedPath = component->navMeshData.path;
        if (staged) {
            // reported once the carved tiles are built (updateCarving), which puts a staged mesh
            // into service and gives it the overrides then
            state.pendingResult = std::move(result);
            continue;
        }
        // S76 R14: a full bake's new navmesh gets the overrides before anything queries it
        if (newMesh)
            onAreaMeshReplaced(entry.first);
        if (state.mesh)
            result->polys = state.mesh->getPolyCount();
        state.lastResult = std::move(result);
        r.events.push_back(Event{entry.first, EventType::BakeCompleted});
    }
    // outside the fixed tick (the editor, a script's wait) the events fire now
    if (!r.inFixedUpdate)
        r.dispatch(scene);
}

// ---------------------------------------------------------------- Terrain Worlds (T4 R25)

void NavigationSystem::setFollowTerrainWorldFocus(Entity surface, bool follow) {
    NavMeshSurfaceComponent* component = surfaceComponent(scene, surface);
    if (!component)
        return;
    component->followTerrainWorldFocus = follow;
    rt().surfaces[surface].followScripted = follow;
}

const nav::NavWorldContext* NavigationSystem::getTerrainWorldContext(Entity surface) const {
    if (!runtime)
        return nullptr;
    auto found = runtime->surfaces.find(surface);
    return found != runtime->surfaces.end() ? &found->second.world : nullptr;
}

void NavigationSystem::followTerrainWorlds() {
#if JASPERENGINE_TERRAIN_WORLD
    auto array = scene->getComponentArray<NavMeshSurfaceComponent>();
    for (size_t i = 0; i < array->size(); i++) {
        if (!array->getComponentFromIndex(i).followTerrainWorldFocus)
            continue;
        const Entity surface = array->getEntity(i);
        Runtime::Surface& state = rt().surfaces[surface];
        state.entity = surface;
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        // a single-threaded web build bakes on the main thread (S19 R23): only a script's choice follows
        if (!state.followScripted)
            continue;
#endif
        nav::followTerrainWorldFocus(*this, scene, surface, state.world);
    }
#endif
}

// ---------------------------------------------------------------- queries

namespace {

    struct SurfaceQuery {
        Entity entity = NULL_ENTITY;
        const nav::NavMesh* mesh = nullptr;
        nav::NavFrame frame;
        Vector3 halfExtents;
    };

    bool activeSurface(Scene* scene, Entity entity, const NavMeshSurfaceComponent& component) {
        return component.enabled && scene->isEntityActiveInHierarchy(entity);
    }

}

namespace {

    // what a query needs of a surface: its mesh, frame and the search box of its agent type;
    // why not (S75 R3 steps 1-2: not an enabled, active surface, or not baked)
    bool makeQuery(NavigationSystem& system, Scene* scene, Entity entity, SurfaceQuery& out, nav::PathFailure* why = nullptr) {
        const NavMeshSurfaceComponent* component = scene->findComponent<NavMeshSurfaceComponent>(entity);
        if (!component || !activeSurface(scene, entity, *component)) {
            if (why)
                *why = nav::PathFailure::NoSurface;
            return false;
        }
        const nav::NavMesh* mesh = system.getNavMesh(entity);
        if (!mesh) {
            if (why)
                *why = nav::PathFailure::NotBaked;
            return false;
        }
        out.entity = entity;
        out.mesh = mesh;
        out.frame = nav::NavBakeCollector::frameOf(scene, entity);
        const nav::NavBuildConfig& config = mesh->getHeader().config;
        const float radius = std::max(config.agentRadius, config.cellSize) * 2.0f;
        const float height = config.plane == nav::NavPlane::XY ? config.cellSize * 2.0f : std::max(config.agentHeight, config.cellHeight * 4.0f);
        out.halfExtents = Vector3(radius, height, radius);
        return true;
    }

}

namespace {

    std::vector<Entity> surfacesOf(Scene* scene, int agentType) {
        std::vector<Entity> entities;
        auto surfaces = scene->getComponentArray<NavMeshSurfaceComponent>();
        for (size_t i = 0; i < surfaces->size(); i++) {
            const NavMeshSurfaceComponent& component = surfaces->getComponentFromIndex(i);
            if (component.agentType == agentType)
                entities.push_back(surfaces->getEntity(i));
        }
        std::sort(entities.begin(), entities.end());
        return entities;
    }

    nav::NavHit hitToWorld(const nav::NavHit& hit, const nav::NavFrame& frame, float planeZ) {
        nav::NavHit out = hit;
        out.position = frame.toWorld(hit.position, planeZ);
        out.normal = frame.directionToWorld(hit.normal);
        return out;
    }

}

namespace {

    // a path that never reached a navmesh: from the requested start to the requested end
    nav::NavPath unanswered(nav::PathFailure failure, const Vector3& from, const Vector3& to) {
        nav::NavPath path;
        path.failure = failure;
        path.start = path.closestPoint = from;
        path.end = to;
        path.gap = from.distance(to);
        return path;
    }

    // R5: the lower the better among non-Complete answers
    int failureRank(nav::PathFailure failure) {
        switch (failure) {
            case nav::PathFailure::None: return 0;
            case nav::PathFailure::OutOfNodes: return 1;
            case nav::PathFailure::BlockedByArea: return 2;
            case nav::PathFailure::Disconnected: return 3;
            case nav::PathFailure::EndFiltered: return 4;
            case nav::PathFailure::EndOffMesh: return 5;
            case nav::PathFailure::StartFiltered: return 6;
            case nav::PathFailure::StartOffMesh: return 7;
            case nav::PathFailure::NotBaked: return 8;
            case nav::PathFailure::NoSurface: return 9;
        }
        return 9;
    }

    // whether `a` answers better than `b` (equal ranks: the smaller gap; else the earlier surface)
    bool betterAnswer(const nav::NavPath& a, const nav::NavPath& b) {
        const int ra = failureRank(a.failure), rb = failureRank(b.failure);
        if (ra != rb)
            return ra < rb;
        return a.gap < b.gap;
    }

}

nav::NavPath NavigationSystem::calculatePathOn(Entity surface, const Vector3& from, const Vector3& to, uint16_t areaMask) {
    nav::QueryFilter filter;
    filter.areaMask = areaMask;
    return calculatePathOn(surface, from, to, filter);
}

nav::NavPath NavigationSystem::calculatePathOn(Entity surface, const Vector3& from, const Vector3& to, const nav::QueryFilter& filter,
                                          const nav::PathOptions& options) {
    SurfaceQuery q;
    nav::PathFailure why = nav::PathFailure::NoSurface;
    if (!makeQuery(*this, scene, surface, q, &why))
        return unanswered(why, from, to);
    JE_PROFILE_SCOPE("Nav.Query");
    pathQueryCount++;
    nav::NavPath path = q.mesh->findPath(q.frame.toNav(from), q.frame.toNav(to), nav::NavFilter::fromQuery(filter), q.halfExtents, options);
    const float planeZ = q.frame.planeZOf(from);
    path.length = 0.0f;
    for (size_t i = 0; i < path.corners.size(); i++) {
        path.corners[i] = q.frame.toWorld(path.corners[i], planeZ);
        if (i > 0)
            path.length += path.corners[i - 1].distance(path.corners[i]);
    }
    // the S75 fields in the world (snap distances and the gap are lengths: the frame keeps them)
    path.surface = surface;
    path.start = path.startSnapDistance >= 0.0f ? q.frame.toWorld(path.start, planeZ) : from;
    path.end = path.endSnapDistance >= 0.0f ? q.frame.toWorld(path.end, q.frame.planeZOf(to)) : to;
    path.closestPoint = path.corners.empty() ? path.start : path.corners.back();
    if (path.status != nav::PathStatus::Complete)
        path.gap = path.closestPoint.distance(path.end);
    return path;
}

bool NavigationSystem::samplePositionOn(Entity surface, const Vector3& point, float maxDistance, nav::NavHit& out, uint16_t areaMask) {
    SurfaceQuery q;
    out = nav::NavHit();
    if (!makeQuery(*this, scene, surface, q))
        return false;
    const nav::NavHit hit = q.mesh->samplePosition(q.frame.toNav(point), maxDistance, nav::NavFilter::fromSettings(areaMask));
    if (!hit.hit)
        return false;
    out = hitToWorld(hit, q.frame, q.frame.planeZOf(point));
    return true;
}

bool NavigationSystem::raycastOn(Entity surface, const Vector3& from, const Vector3& to, nav::NavHit& out, uint16_t areaMask) {
    nav::QueryFilter filter;
    filter.areaMask = areaMask;
    return raycastOn(surface, from, to, out, filter);
}

bool NavigationSystem::raycastOn(Entity surface, const Vector3& from, const Vector3& to, nav::NavHit& out, const nav::QueryFilter& filter) {
    SurfaceQuery q;
    out = nav::NavHit();
    if (!makeQuery(*this, scene, surface, q))
        return false;
    const nav::NavHit hit = q.mesh->raycast(q.frame.toNav(from), q.frame.toNav(to), nav::NavFilter::fromQuery(filter), q.halfExtents);
    out = hitToWorld(hit, q.frame, q.frame.planeZOf(from));
    return hit.hit;
}

bool NavigationSystem::findClosestEdgeOn(Entity surface, const Vector3& point, nav::NavHit& out, uint16_t areaMask) {
    nav::QueryFilter filter;
    filter.areaMask = areaMask;
    return findClosestEdgeOn(surface, point, out, filter);
}

bool NavigationSystem::findClosestEdgeOn(Entity surface, const Vector3& point, nav::NavHit& out, const nav::QueryFilter& filter, float maxDistance) {
    SurfaceQuery q;
    out = nav::NavHit();
    if (!makeQuery(*this, scene, surface, q))
        return false;
    const nav::NavHit hit = q.mesh->findClosestEdge(q.frame.toNav(point), nav::NavFilter::fromQuery(filter), q.halfExtents, maxDistance);
    // on the mesh without a wall within maxDistance: the distance says how far it looked
    if (hit.hit || hit.distance > 0.0f)
        out = hitToWorld(hit, q.frame, q.frame.planeZOf(point));
    return hit.hit;
}

nav::NavPath NavigationSystem::calculatePath(const Vector3& from, const Vector3& to, const nav::QueryFilter& filter, const nav::PathOptions& options) {
    // the first Complete answer (entity order), else the best ranked one (R5)
    nav::NavPath best = unanswered(nav::PathFailure::NoSurface, from, to);
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        nav::NavPath path = calculatePathOn(surface, from, to, filter, options);
        if (path.status == nav::PathStatus::Complete)
            return path;
        if (betterAnswer(path, best))
            best = std::move(path);
    }
    return best;
}

bool NavigationSystem::samplePosition(const Vector3& point, float maxDistance, nav::NavHit& out, const nav::QueryFilter& filter) {
    out = nav::NavHit();
    bool found = false;
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        nav::NavHit hit;
        if (samplePositionOn(surface, point, maxDistance, hit, filter.areaMask) && (!found || hit.distance < out.distance)) {
            out = hit;
            found = true;
        }
    }
    return found;
}

bool NavigationSystem::raycast(const Vector3& from, const Vector3& to, nav::NavHit& out, const nav::QueryFilter& filter) {
    out = nav::NavHit();
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        nav::NavHit start;
        // the surface the ray starts on answers
        if (!samplePositionOn(surface, from, 1.0f, start, filter.areaMask))
            continue;
        return raycastOn(surface, from, to, out, filter);
    }
    out.hit = true;
    out.position = from;
    return true;
}

bool NavigationSystem::findClosestEdge(const Vector3& point, nav::NavHit& out, const nav::QueryFilter& filter, float maxDistance) {
    out = nav::NavHit();
    bool found = false;
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        nav::NavHit hit;
        const bool wall = findClosestEdgeOn(surface, point, hit, filter, maxDistance);
        if (wall && (!found || hit.distance < out.distance)) {
            out = hit;
            found = true;
        } else if (!wall && !found && hit.distance > 0.0f) {
            out = hit;
        }
    }
    return found;
}

bool NavigationSystem::isReachable(const Vector3& from, const Vector3& to, const nav::QueryFilter& filter, nav::PathFailure* why) {
    nav::PathFailure best = nav::PathFailure::NoSurface;
    const nav::NavFilter navFilter = nav::NavFilter::fromSettings(filter.areaMask);
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        SurfaceQuery q;
        nav::PathFailure failure = nav::PathFailure::NoSurface;
        if (makeQuery(*this, scene, surface, q, &failure)) {
            JE_PROFILE_SCOPE("Nav.Query");
            pathQueryCount++;
            if (q.mesh->isReachable(q.frame.toNav(from), q.frame.toNav(to), navFilter, q.halfExtents, &failure)) {
                if (why)
                    *why = nav::PathFailure::None;
                return true;
            }
        }
        if (failureRank(failure) < failureRank(best))
            best = failure;
    }
    if (why)
        *why = best;
    return false;
}

// ---- S76 queries

namespace {

    // Random points need the surface's mesh and frame (makeQuery), the stream to draw from, and the
    // island to stay on (S75's labels; -1: any)
    bool randomPointWith(NavigationSystem& system, Scene* scene, Entity surface, nav::NavHit& out, const nav::QueryFilter& filter,
                         const nav::RandomPointQuery& query, nav::NavRandom& stream) {
        SurfaceQuery q;
        out = nav::NavHit();
        if (!makeQuery(system, scene, surface, q))
            return false;
        const nav::NavFilter navFilter = nav::NavFilter::fromQuery(filter);
        int island = -1;
        if (query.sameIsland) {
            // an explicit island use: locate labels a stale navmesh first (S75 R8)
            const nav::NavLocation under = q.mesh->locate(q.frame.toNav(query.islandOf), navFilter, q.halfExtents, 0.0f);
            if (!under.onMesh || under.island < 0)
                return false;
            island = under.island;
        }
        nav::NavHit hit;
        float planeZ = 0.0f;
        bool found = false;
        if (query.around && query.radius > 0.0f) {
            planeZ = q.frame.planeZOf(query.center);
            found = q.mesh->findRandomPointAround(q.frame.toNav(query.center), query.radius, navFilter, q.halfExtents, stream, island, hit);
        } else {
            found = q.mesh->findRandomPoint(navFilter, stream, island, hit);
        }
        if (!found)
            return false;
        out = hitToWorld(hit, q.frame, planeZ);
        return true;
    }

}

bool NavigationSystem::randomPointOn(Entity surface, nav::NavHit& out, const nav::QueryFilter& filter, const nav::RandomPointQuery& query) {
    if (query.seeded) {
        nav::NavRandom stream(query.seed);
        return randomPointWith(*this, scene, surface, out, filter, query, stream);
    }
    return randomPointWith(*this, scene, surface, out, filter, query, randomStream);
}

bool NavigationSystem::randomPoint(nav::NavHit& out, const nav::QueryFilter& filter, const nav::RandomPointQuery& query) {
    out = nav::NavHit();
    nav::NavRandom seeded(query.seed);
    nav::NavRandom& stream = query.seeded ? seeded : randomStream;
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        if (randomPointWith(*this, scene, surface, out, filter, query, stream))
            return true;
    }
    return false;
}

void NavigationSystem::setRandomSeed(uint64_t seed) {
    randomStream = nav::NavRandom(seed);
    randomSeed = seed;
}

uint64_t NavigationSystem::getRandomSeed() const {
    return randomSeed;
}

bool NavigationSystem::moveAlongSurfaceOn(Entity surface, const Vector3& from, const Vector3& to, nav::NavHit& out, const nav::QueryFilter& filter) {
    SurfaceQuery q;
    out = nav::NavHit();
    if (!makeQuery(*this, scene, surface, q))
        return false;
    nav::NavHit hit;
    if (!q.mesh->moveAlongSurface(q.frame.toNav(from), q.frame.toNav(to), nav::NavFilter::fromQuery(filter), q.halfExtents, hit))
        return false;
    out = hitToWorld(hit, q.frame, q.frame.planeZOf(from));
    return true;
}

bool NavigationSystem::moveAlongSurface(const Vector3& from, const Vector3& to, nav::NavHit& out, const nav::QueryFilter& filter) {
    out = nav::NavHit();
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        if (moveAlongSurfaceOn(surface, from, to, out, filter))
            return true;
    }
    return false;
}

bool NavigationSystem::getDebugGeometry(Entity surface, const std::function<bool(const AABB& worldBounds)>& visible, size_t maxTriangles,
                                        bool detailMesh, nav::NavDebugGeometry& out, uint32_t extras) {
    out = nav::NavDebugGeometry();
    SurfaceQuery q;
    if (!makeQuery(*this, scene, surface, q))
        return false;
    const nav::NavFrame frame = q.frame;
    auto worldBox = [&](const float* bmin, const float* bmax) {
        AABB box;
        for (int c = 0; c < 8; c++) {
            const Vector3 corner((c & 1) ? bmax[0] : bmin[0], (c & 2) ? bmax[1] : bmin[1], (c & 4) ? bmax[2] : bmin[2]);
            box.merge(frame.toWorld(corner));
        }
        return box;
    };
    q.mesh->getDebugGeometry([&](const float* bmin, const float* bmax) { return !visible || visible(worldBox(bmin, bmax)); },
                             maxTriangles, detailMesh, out, extras);
    auto toWorld = [&](std::vector<float>& points) {
        for (size_t i = 0; i + 2 < points.size(); i += 3) {
            const Vector3 w = frame.toWorld(Vector3(points[i], points[i + 1], points[i + 2]));
            points[i] = w.x;
            points[i + 1] = w.y;
            points[i + 2] = w.z;
        }
    };
    toWorld(out.triangles);
    toWorld(out.boundaryEdges);
    toWorld(out.polygonEdges);
    // a tile's box: its 8 corners in the world (a rotated surface's tiles are not axis-aligned)
    std::vector<float> corners;
    corners.reserve(out.tileBounds.size() / 6 * 24);
    for (size_t i = 0; i + 5 < out.tileBounds.size(); i += 6) {
        const float* bmin = &out.tileBounds[i];
        const float* bmax = &out.tileBounds[i + 3];
        for (int c = 0; c < 8; c++) {
            const Vector3 w = frame.toWorld(Vector3((c & 1) ? bmax[0] : bmin[0], (c & 2) ? bmax[1] : bmin[1], (c & 4) ? bmax[2] : bmin[2]));
            corners.push_back(w.x);
            corners.push_back(w.y);
            corners.push_back(w.z);
        }
    }
    out.tileBounds = std::move(corners);
    for (nav::NavDebugGeometry::Link& link : out.links) {
        const Vector3 s = frame.toWorld(Vector3(link.start[0], link.start[1], link.start[2]));
        const Vector3 e = frame.toWorld(Vector3(link.end[0], link.end[1], link.end[2]));
        link.start[0] = s.x; link.start[1] = s.y; link.start[2] = s.z;
        link.end[0] = e.x; link.end[1] = e.y; link.end[2] = e.z;
    }
    return true;
}

// ---------------------------------------------------------------- S75 diagnostics

namespace {

    // nav units^2 per m^2 (a 2D surface is in scene points)
    float areaScale(Scene* scene, Entity surface) {
        const NavMeshSurfaceComponent* component = scene->findComponent<NavMeshSurfaceComponent>(surface);
        const float scale = component ? nav::NavBakeCollector::unitScaleOf(scene, *component) : 1.0f;
        return scale * scale;
    }

    // a nav-space box as a world AABB (its 8 corners: a rotated surface's box is not axis-aligned)
    void worldBounds(const nav::NavFrame& frame, const Vector3& bmin, const Vector3& bmax, Vector3& outMin, Vector3& outMax) {
        AABB box;
        for (int c = 0; c < 8; c++)
            box.merge(frame.toWorld(Vector3((c & 1) ? bmax.x : bmin.x, (c & 2) ? bmax.y : bmin.y, (c & 4) ? bmax.z : bmin.z)));
        outMin = box.getMinimum();
        outMax = box.getMaximum();
    }

    std::string navName(Scene* scene, Entity entity) {
        return "'" + scene->getEntityName(entity) + "'";
    }

}

Vector3 NavigationSystem::getSearchExtents(Entity surface) {
    SurfaceQuery q;
    return makeQuery(*this, scene, surface, q) ? q.halfExtents : Vector3();
}

nav::NavLocation NavigationSystem::locateOn(Entity surface, const Vector3& point, uint16_t areaMask, float maxDistance) {
    nav::NavLocation location;
    SurfaceQuery q;
    if (!makeQuery(*this, scene, surface, q))
        return location;
    location = q.mesh->locate(q.frame.toNav(point), nav::NavFilter::fromSettings(areaMask), q.halfExtents, maxDistance);
    if (location.found)
        location.position = q.frame.toWorld(location.position, q.frame.planeZOf(point));
    location.surface = surface;
    return location;
}

nav::NavLocation NavigationSystem::locate(const Vector3& point, const nav::QueryFilter& filter, float maxDistance) {
    nav::NavLocation best;
    for (Entity surface : surfacesOf(scene, filter.agentType)) {
        const nav::NavLocation location = locateOn(surface, point, filter.areaMask, maxDistance);
        if (!location.found)
            continue;
        // the on-mesh one with the smallest snap, else the closest found
        const bool better = !best.found || (location.onMesh && !best.onMesh) ||
                            (location.onMesh == best.onMesh && location.snapDistance < best.snapDistance);
        if (better)
            best = location;
    }
    return best;
}

std::vector<nav::NavIsland> NavigationSystem::getIslands(Entity surface) {
    std::vector<nav::NavIsland> islands;
    SurfaceQuery q;
    if (!makeQuery(*this, scene, surface, q))
        return islands;
    const float scale = areaScale(scene, surface);
    islands = q.mesh->getIslands();
    for (nav::NavIsland& island : islands) {
        island.area /= scale;
        worldBounds(q.frame, island.boundsMin, island.boundsMax, island.boundsMin, island.boundsMax);
    }
    return islands;
}

nav::NavCoverage NavigationSystem::getCoverage(Entity surface) {
    nav::NavCoverage coverage;
    SurfaceQuery q;
    if (!makeQuery(*this, scene, surface, q))
        return coverage;
    const float scale = areaScale(scene, surface);
    const std::vector<nav::NavIsland>& islands = q.mesh->getIslands();
    coverage.walkableArea = q.mesh->getWalkableArea() / scale;
    coverage.islandCount = (int)islands.size();
    for (const nav::NavIsland& island : islands)
        coverage.largestIslandArea = std::max(coverage.largestIslandArea, island.area / scale);
    std::vector<nav::NavTileInfo> tiles;
    q.mesh->getTileInfos(tiles);
    std::set<std::pair<int, int>> nonEmpty;
    for (const nav::NavTileInfo& tile : tiles) {
        if (tile.polys > 0)
            nonEmpty.insert({tile.y, tile.x});
    }
    const float tileSize = q.mesh->getHeader().config.tileWorldSize();
    coverage.tilesArea = (float)nonEmpty.size() * tileSize * tileSize / scale;
    coverage.fraction = coverage.tilesArea > 0.0f ? coverage.walkableArea / coverage.tilesArea : 0.0f;
    return coverage;
}

std::vector<NavigationSystem::LinkStatus> NavigationSystem::getLinkStatus() {
    std::vector<LinkStatus> out;
    std::vector<Entity> links;
    auto array = scene->getComponentArray<NavMeshLinkComponent>();
    for (size_t i = 0; i < array->size(); i++) {
        const Entity entity = array->getEntity(i);
        if (array->getComponentFromIndex(i).enabled && scene->isEntityActiveInHierarchy(entity))
            links.push_back(entity);
    }
    if (links.empty())
        return out;
    std::sort(links.begin(), links.end());
    // every baked surface's connections, once
    std::vector<std::pair<Entity, std::vector<nav::NavLinkState>>> states;
    auto surfaces = scene->getComponentArray<NavMeshSurfaceComponent>();
    std::vector<Entity> surfaceEntities;
    for (size_t i = 0; i < surfaces->size(); i++)
        surfaceEntities.push_back(surfaces->getEntity(i));
    std::sort(surfaceEntities.begin(), surfaceEntities.end());
    for (Entity surface : surfaceEntities) {
        SurfaceQuery q;
        if (!makeQuery(*this, scene, surface, q))
            continue;
        states.emplace_back(surface, std::vector<nav::NavLinkState>());
        q.mesh->getLinkStates(states.back().second);
    }
    for (Entity link : links) {
        bool baked = false;
        for (const auto& entry : states) {
            LinkStatus status;
            status.link = link;
            status.surface = entry.first;
            status.connected = true;
            for (const nav::NavLinkState& state : entry.second) {
                if (state.userId != (uint32_t)link)
                    continue;
                if (status.connections == 0) {
                    status.islandStart = state.startIsland;
                    status.islandEnd = state.endIsland;
                }
                status.connections++;
                status.connected = status.connected && state.startConnected && state.endConnected;
            }
            if (status.connections == 0)
                continue;
            baked = true;
            out.push_back(status);
        }
        if (!baked) {
            LinkStatus status;
            status.link = link;
            out.push_back(status);
        }
    }
    return out;
}

std::vector<nav::NavTileReport> NavigationSystem::getTileReports(Entity surface) {
    std::vector<nav::NavTileReport> reports;
    SurfaceQuery q;
    if (!makeQuery(*this, scene, surface, q))
        return reports;
    const Runtime::Surface& state = rt().surfaces[surface];
    std::vector<nav::NavTileInfo> tiles;
    q.mesh->getTileInfos(tiles);
    reports.reserve(tiles.size());
    for (const nav::NavTileInfo& tile : tiles) {
        nav::NavTileReport report;
        report.x = tile.x;
        report.y = tile.y;
        report.layer = tile.layer;
        report.polys = tile.polys;
        report.bytes = tile.bytes;
        auto found = state.tileMs.find({tile.y, tile.x});
        report.milliseconds = found != state.tileMs.end() ? found->second : -1.0;
        reports.push_back(report);
    }
    return reports;
}

std::vector<nav::NavFinding> NavigationSystem::getFindings(const nav::NavFindingOptions& options) {
    std::vector<nav::NavFinding> findings;
    const nav::NavigationSettings& settings = nav::getSettings();
    auto add = [&](const char* code, nav::FindingSeverity severity, Entity entity, std::string message,
                   std::vector<std::pair<std::string, double>> details = {}) {
        nav::NavFinding finding;
        finding.code = code;
        finding.severity = severity;
        finding.entity = entity;
        finding.message = std::move(message);
        finding.details = std::move(details);
        findings.push_back(std::move(finding));
    };

    auto surfaceArray = scene->getComponentArray<NavMeshSurfaceComponent>();
    auto agentArray = scene->getComponentArray<NavMeshAgentComponent>();
    std::vector<Entity> surfaceEntities, agentEntities;
    for (size_t i = 0; i < surfaceArray->size(); i++)
        surfaceEntities.push_back(surfaceArray->getEntity(i));
    for (size_t i = 0; i < agentArray->size(); i++)
        agentEntities.push_back(agentArray->getEntity(i));
    std::sort(surfaceEntities.begin(), surfaceEntities.end());
    std::sort(agentEntities.begin(), agentEntities.end());
    std::set<int> usedTypes;

    // ---- surfaces: baked, readable, current, last bake
    for (Entity entity : surfaceEntities) {
        const NavMeshSurfaceComponent& surface = scene->getComponent<NavMeshSurfaceComponent>(entity);
        usedTypes.insert(surface.agentType);
        const std::string name = navName(scene, entity);
        if (!settings.findAgentType(surface.agentType))
            add("agent_type_missing", nav::FindingSeverity::Error, entity,
                "NavMesh Surface " + name + " uses agent type " + std::to_string(surface.agentType) +
                    ", which the project does not define: it bakes for '" + settings.agentTypeOrDefault(surface.agentType).name +
                    "' instead (pick an Agent Type, or add it in Window > AI > Navigation > Agents)",
                {{"agent_type", (double)surface.agentType}});
        if (!surface.enabled)
            continue;
        const nav::NavMesh* mesh = getNavMesh(entity);
        const Runtime::Surface& state = rt().surfaces[entity];
        if (!state.loadError.empty()) {
            add("navmesh_unreadable", nav::FindingSeverity::Error, entity,
                "NavMesh Surface " + name + ": its navmesh '" + surface.navMeshData.path + "' cannot be read (" + state.loadError +
                    "); bake it again");
        } else if (!mesh) {
            // S19's text (test_checks.py)
            add("not_baked", nav::FindingSeverity::Warning, entity,
                "NavMesh Surface " + name + " is not baked: its agents find no navmesh in the build (Bake, or bake_navigation)");
        } else if (options.stale) {
            const int dirty = options.dirtyTilesOf ? options.dirtyTilesOf(entity) : countDirtyTiles(entity);
            if (dirty > 0)
                add("stale_bake", nav::FindingSeverity::Warning, entity,
                    "NavMesh Surface " + name + " is out of date: " + std::to_string(dirty) +
                        " tile(s) changed since its bake (Bake, or bake_navigation)",
                    {{"dirty_tiles", (double)dirty}});
        }
        const NavBakeResult* last = state.lastResult.get();
        if (last && !last->ok && !last->cancelled)
            add("bake_failed", nav::FindingSeverity::Error, entity,
                "NavMesh Surface " + name + ": its last bake failed (" + std::string(bakeErrorName(last->errorCode)) + ": " + last->error +
                    "). " + last->hint,
                {{"error_code", (double)last->errorCode}});
    }

    // ---- links: every end on a polygon
    const std::vector<LinkStatus> links = getLinkStatus();
    for (const LinkStatus& link : links) {
        if (link.surface == NULL_ENTITY || link.connected)
            continue;
        add("link_unconnected", nav::FindingSeverity::Warning, link.link,
            "NavMesh Link " + navName(scene, link.link) + " has an end on no polygon of NavMesh Surface " + navName(scene, link.surface) +
                ": agents cannot use it (move its ends onto the navmesh, or widen its search with a smaller Voxel Size, then bake)",
            {{"island_start", (double)link.islandStart}, {"island_end", (double)link.islandEnd}, {"connections", (double)link.connections}});
    }

    // ---- agents: on a surface of their type, or on a grid
    std::vector<Entity> grids;
    auto gridArray = scene->getComponentArray<NavGridComponent>();
    for (size_t i = 0; i < gridArray->size(); i++) {
        const Entity grid = gridArray->getEntity(i);
        if (gridArray->getComponentFromIndex(i).enabled && scene->isEntityActiveInHierarchy(grid))
            grids.push_back(grid);
    }
    std::sort(grids.begin(), grids.end());
    // (surface, island) pairs agents stand on, and each surface's crowd masks
    std::set<std::pair<Entity, int>> occupied;
    std::map<Entity, std::set<uint16_t>> crowdMasks;
    for (Entity entity : agentEntities) {
        const NavMeshAgentComponent& agent = scene->getComponent<NavMeshAgentComponent>(entity);
        usedTypes.insert(agent.agentType);
        const std::string name = navName(scene, entity);
        if (!settings.findAgentType(agent.agentType))
            add("agent_type_missing", nav::FindingSeverity::Error, entity,
                "NavMesh Agent " + name + " uses agent type " + std::to_string(agent.agentType) +
                    ", which the project does not define: it walks the first type's navmesh (pick an Agent Type, or add it in "
                    "Window > AI > Navigation > Agents)",
                {{"agent_type", (double)agent.agentType}});
        const Transform* transform = scene->findComponent<Transform>(entity);
        if (!agent.enabled || !transform || !scene->isEntityActiveInHierarchy(entity))
            continue;
        const uint16_t mask = (uint16_t)(agent.areaMask & nav::ALL_AREAS);
        const Vector3 position = transform->worldPosition;
        // its surfaces: the one it names, else those of its type
        std::vector<Entity> candidates;
        bool onGrid = false;
        if (agent.surface != NULL_ENTITY) {
            if (scene->findComponent<NavGridComponent>(agent.surface))
                onGrid = true;
            else if (scene->findComponent<NavMeshSurfaceComponent>(agent.surface))
                candidates.push_back(agent.surface);
        } else {
            for (Entity surface : surfacesOf(scene, agent.agentType)) {
                const NavMeshSurfaceComponent& component = scene->getComponent<NavMeshSurfaceComponent>(surface);
                if (activeSurface(scene, surface, component))
                    candidates.push_back(surface);
            }
            if (candidates.empty()) {
                for (Entity grid : grids)
                    onGrid = onGrid || gridContains(grid, position);
            }
        }
        if (onGrid)
            continue;
        if (candidates.empty()) {
            add("agent_no_surface", nav::FindingSeverity::Warning, entity,
                "NavMesh Agent " + name + " has no NavMesh Surface of agent type '" + settings.agentTypeOrDefault(agent.agentType).name +
                    "' and no NavGrid holds it: it does not move (add a NavMesh Surface of its type and bake, or a NavGrid under it)");
            continue;
        }
        // where its feet are on each candidate (the closest answers)
        nav::NavLocation best;
        for (Entity surface : candidates) {
            const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, surface);
            const Vector3 feet = position - frame.up() * (agent.baseOffset * nav::NavBakeCollector::unitScaleOf(scene, scene->getComponent<NavMeshSurfaceComponent>(surface)));
            const nav::NavLocation location = locateOn(surface, feet, mask);
            if (location.found && (!best.found || (location.onMesh && !best.onMesh) ||
                                   (location.onMesh == best.onMesh && location.snapDistance < best.snapDistance)))
                best = location;
        }
        // in play its crowd says it (isOnNavMesh); in edit its feet do
        bool onMesh = best.onMesh;
        Entity crowdSurface = best.onMesh ? best.surface : NULL_ENTITY;
        if (runtime) {
            auto found = runtime->agents.find(entity);
            if (found != runtime->agents.end() && found->second.placed && !found->second.onGrid) {
                onMesh = agent.isOnNavMesh;
                crowdSurface = found->second.surface;
            }
        }
        if (best.found && best.island >= 0)
            occupied.insert({best.surface, best.island});
        if (crowdSurface != NULL_ENTITY)
            crowdMasks[crowdSurface].insert(mask);
        if (!onMesh)
            add("agent_off_mesh", nav::FindingSeverity::Warning, entity,
                "NavMesh Agent " + name + " is not on the navmesh: it does not move (move it onto the surface, warp it, or bake the "
                    "surface under it)",
                {{"snap_distance", best.found ? (double)best.snapDistance : -1.0}});
    }
    for (const auto& entry : crowdMasks) {
        if (entry.second.size() > 16)
            add("crowd_filter_overflow", nav::FindingSeverity::Warning, entry.first,
                "The agents on NavMesh Surface " + navName(scene, entry.first) + " use " + std::to_string(entry.second.size()) +
                    " different Area Masks; a crowd holds 16, the others walk every area (use fewer distinct masks)",
                {{"masks", (double)entry.second.size()}});
    }

    // ---- small islands: no agent on them, no link reaching them, not the largest
    for (Entity entity : surfaceEntities) {
        const NavMeshSurfaceComponent& surface = scene->getComponent<NavMeshSurfaceComponent>(entity);
        if (!surface.enabled || options.maxSmallIslands == 0)
            continue;
        SurfaceQuery q;
        if (!makeQuery(*this, scene, entity, q))
            continue;
        const std::vector<nav::NavIsland>& islands = q.mesh->getIslands();
        if (islands.size() < 2)
            continue;
        const float scale = areaScale(scene, entity);
        const float walkable = q.mesh->getWalkableArea();
        int largest = 0;
        for (const nav::NavIsland& island : islands) {
            if (island.area > islands[(size_t)largest].area)
                largest = island.id;
        }
        std::set<int> linked;
        for (const LinkStatus& link : links) {
            if (link.surface == entity) {
                linked.insert(link.islandStart);
                linked.insert(link.islandEnd);
            }
        }
        std::vector<const nav::NavIsland*> small;
        for (const nav::NavIsland& island : islands) {
            if (island.id != largest && island.area < 0.05f * walkable && !linked.count(island.id) && !occupied.count({entity, island.id}))
                small.push_back(&island);
        }
        std::stable_sort(small.begin(), small.end(), [](const nav::NavIsland* a, const nav::NavIsland* b) { return a->area > b->area; });
        if (small.size() > options.maxSmallIslands)
            small.resize(options.maxSmallIslands);
        for (const nav::NavIsland* island : small) {
            char area[32];
            std::snprintf(area, sizeof(area), "%.1f", island->area / scale);
            add("small_island", nav::FindingSeverity::Info, entity,
                "NavMesh Surface " + navName(scene, entity) + " has a small island (#" + std::to_string(island->id) + ", " + area +
                    " m\xC2\xB2) no agent stands on and no link reaches: agents cannot get there (raise Minimum Region Area to drop "
                    "it, or connect it with a NavMesh Link)",
                {{"island", (double)island->id}, {"area_m2", (double)(island->area / scale)}});
        }
    }

    // ---- obstacles that ask to carve a surface that cannot
    auto obstacleArray = scene->getComponentArray<NavMeshObstacleComponent>();
    std::vector<Entity> obstacleEntities;
    for (size_t i = 0; i < obstacleArray->size(); i++)
        obstacleEntities.push_back(obstacleArray->getEntity(i));
    std::sort(obstacleEntities.begin(), obstacleEntities.end());
    for (Entity entity : obstacleEntities) {
        const NavMeshObstacleComponent& obstacle = scene->getComponent<NavMeshObstacleComponent>(entity);
        if (!obstacle.enabled || !obstacle.carve || !scene->isEntityActiveInHierarchy(entity))
            continue;
        for (Entity surface : surfaceEntities) {
            const nav::NavMesh* mesh = scene->getComponent<NavMeshSurfaceComponent>(surface).enabled ? getNavMesh(surface) : nullptr;
            if (!mesh || mesh->isCarving())
                continue;
            add("obstacle_carve_ignored", nav::FindingSeverity::Warning, entity,
                "NavMesh Obstacle " + navName(scene, entity) + " carves, but NavMesh Surface " + navName(scene, surface) +
                    " has no Runtime Carving: it is avoided instead (turn on Runtime Carving and bake, or turn off Carve)");
            break;
        }
    }

    // ---- agent types nothing uses (a scene with navigation only)
    if (!surfaceEntities.empty() || !agentEntities.empty()) {
        for (const nav::AgentTypeSettings& type : settings.agentTypes) {
            if (!usedTypes.count(type.id))
                add("agent_type_unused", nav::FindingSeverity::Info, NULL_ENTITY,
                    "Agent type '" + type.name + "' is used by no NavMesh Surface or NavMesh Agent (remove it in Window > AI > Navigation > "
                        "Agents if it is not needed)",
                    {{"agent_type", (double)type.id}});
        }
    }

    std::stable_sort(findings.begin(), findings.end(), [](const nav::NavFinding& a, const nav::NavFinding& b) {
        if (a.severity != b.severity) return a.severity > b.severity;
        if (a.entity != b.entity) return a.entity < b.entity;
        return a.code < b.code;
    });
    return findings;
}

// ---------------------------------------------------------------- grids

namespace {

    // a grid's frame: its GameObject's position and rotation; cells along local X and Z (XZ) or X and Y
    nav::NavFrame gridFrame(Scene* scene, Entity grid) {
        nav::NavFrame frame;
        if (const Transform* transform = scene->findComponent<Transform>(grid)) {
            frame.origin = transform->worldPosition;
            frame.rotation = transform->worldRotation;
        }
        if (const NavGridComponent* component = scene->findComponent<NavGridComponent>(grid))
            frame.plane = component->plane;
        return frame;
    }

    // grid-local 2D <-> world
    Vector2 gridLocal(const nav::NavFrame& frame, const Vector3& world) {
        const Vector3 nav = frame.toNav(world);
        return Vector2(nav.x, nav.z);
    }

    Vector3 gridWorld(const nav::NavFrame& frame, const Vector2& local, float height, float planeZ) {
        return frame.toWorld(Vector3(local.x, frame.plane == nav::NavPlane::XY ? 0.0f : height, local.y), planeZ);
    }

}

nav::NavGridMap* NavigationSystem::getGridMap(Entity grid) {
    NavGridComponent* component = scene->findComponent<NavGridComponent>(grid);
    if (!component)
        return nullptr;
    Runtime::Grid& state = rt().grids[grid];
    if (!state.loaded || state.loadedPath != component->gridData.path || !component->map) {
        // the asset's cells; a grid without one (or a map the editor made) keeps what it has
        bool read = false;
        if (!component->gridData.path.empty() && (!state.loaded || state.loadedPath != component->gridData.path)) {
            auto map = std::make_shared<nav::NavGridMap>();
            std::vector<uint8_t> bytes;
            std::string error;
            if (readAsset(component->gridData.path, bytes, error) && map->read(bytes.data(), bytes.size(), error)) {
                component->map = map;
                component->mapDirty = false;
                read = true;
            } else {
                Log::error("NavGrid '%s': %s", scene->getEntityName(grid).c_str(), error.c_str());
            }
        }
        if (!read && !component->map) {
            component->map = std::make_shared<nav::NavGridMap>();
            component->map->reset(std::max(1, component->width), std::max(1, component->height), nav::AREA_WALKABLE);
        }
        state.loaded = true;
        state.loadedPath = component->gridData.path;
    }
    nav::NavGridMap& map = *component->map;
    // the component's shape is the truth: a resize keeps what fits
    if (map.getWidth() != component->width || map.getHeight() != component->height) {
        nav::NavGridMap resized;
        resized.reset(std::max(1, component->width), std::max(1, component->height), nav::AREA_WALKABLE);
        resized.setLayout(map.getLayout(), map.getNeighbourMode() == 4 ? 4 : 8);
        resized.setHasHeights(map.hasHeights());
        for (int y = 0; y < std::min(map.getHeight(), resized.getHeight()); y++) {
            for (int x = 0; x < std::min(map.getWidth(), resized.getWidth()); x++) {
                const nav::GridCell cell{x, y};
                resized.setArea(cell, map.getArea(cell));
                resized.setOverride(cell, map.getOverride(cell));
                if (map.hasHeights())
                    resized.setHeight(cell, map.getHeight(cell));
            }
        }
        map = std::move(resized);
        component->mapDirty = true;
    }
    if (map.getLayout() != component->layout || (component->layout == nav::GridLayout::Square && map.getNeighbourMode() != component->neighbours))
        map.setLayout(component->layout, component->neighbours);
    if (map.getCellSize() != component->cellSize)
        map.setCellSize(component->cellSize);
    if (map.getMaxSlope() != component->maxSlope || map.getMaxStep() != component->maxStep)
        map.setSlopeLimits(component->maxSlope, component->maxStep);
    if (state.reservations.getCellCount() != map.getCellCount()) {
        state.reservations.reset(map.getCellCount());
        state.occupancy.assign((size_t)map.getCellCount(), 0);
    }
    return &map;
}

bool NavigationSystem::gridContains(Entity grid, const Vector3& world) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return false;
    return map->contains(map->cellAt(gridLocal(gridFrame(scene, grid), world)));
}

bool NavigationSystem::getGridReservedCells(Entity grid, std::vector<int>& cells) {
    cells.clear();
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return false;
    const nav::GridReservations& reservations = rt().grids[grid].reservations;
    for (int cell = 0; cell < reservations.getCellCount(); cell++) {
        if (reservations.holder(cell, fixedTick) != 0)
            cells.push_back(cell);
    }
    return true;
}

nav::GridCell NavigationSystem::gridWorldToCell(Entity grid, const Vector3& world) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return nav::GridCell{-1, -1};
    return map->cellAt(gridLocal(gridFrame(scene, grid), world));
}

Vector3 NavigationSystem::gridCellToWorld(Entity grid, nav::GridCell cell) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return Vector3();
    const nav::NavFrame frame = gridFrame(scene, grid);
    return gridWorld(frame, map->cellCenter(cell), map->contains(cell) ? map->getHeight(cell) : 0.0f, 0.0f);
}

Vector3 NavigationSystem::gridLocalToWorld(Entity grid, const Vector2& local, float height) {
    if (!scene->findComponent<NavGridComponent>(grid))
        return Vector3();
    return gridWorld(gridFrame(scene, grid), local, height, 0.0f);
}

nav::GridPath NavigationSystem::findGridPath(Entity grid, nav::GridCell from, nav::GridCell to, const nav::GridQuery& query) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return nav::GridPath();
    JE_PROFILE_SCOPE("Nav.GridSolve");
    const nav::NavFilter filter = nav::NavFilter::fromSettings(query.areaMask);
    Runtime::Grid& state = rt().grids[grid];
    std::unique_ptr<nav::GridSolver> solver = state.pool.lease();
    nav::GridPath path = solver->solve(*map, from, to, query, filter.areaCosts);
    state.pool.giveBack(std::move(solver));
    return path;
}

std::vector<Vector3> NavigationSystem::gridPathToWorld(Entity grid, const nav::GridPath& path) {
    std::vector<Vector3> points;
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return points;
    const nav::NavFrame frame = gridFrame(scene, grid);
    for (const Vector2& point : path.points) {
        const nav::GridCell cell = map->cellAt(point);
        points.push_back(gridWorld(frame, point, map->contains(cell) ? map->getHeight(cell) : 0.0f, 0.0f));
    }
    return points;
}

bool NavigationSystem::setGridCellArea(Entity grid, nav::GridCell cell, uint8_t area) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map || !map->setArea(cell, area))
        return false;
    scene->getComponent<NavGridComponent>(grid).mapDirty = true;
    return true;
}

int NavigationSystem::fillGridRect(Entity grid, nav::GridCell a, nav::GridCell b, uint8_t area) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map)
        return 0;
    const int changed = map->fillRect(a, b, area);
    if (changed > 0)
        scene->getComponent<NavGridComponent>(grid).mapDirty = true;
    return changed;
}

int NavigationSystem::stampGridObstacle(Entity grid, const AABB& worldBounds, uint8_t area) {
    nav::NavGridMap* map = getGridMap(grid);
    if (!map || worldBounds.isNull() || area >= nav::AREA_COUNT)
        return 0;
    const nav::NavFrame frame = gridFrame(scene, grid);
    // the box's footprint in grid space, then every cell whose centre is inside it
    Vector2 lo(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
    Vector2 hi(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());
    for (int c = 0; c < 8; c++) {
        const Vector3 corner((c & 1) ? worldBounds.getMaximum().x : worldBounds.getMinimum().x,
                             (c & 2) ? worldBounds.getMaximum().y : worldBounds.getMinimum().y,
                             (c & 4) ? worldBounds.getMaximum().z : worldBounds.getMinimum().z);
        const Vector2 local = gridLocal(frame, corner);
        lo = Vector2(std::min(lo.x, local.x), std::min(lo.y, local.y));
        hi = Vector2(std::max(hi.x, local.x), std::max(hi.y, local.y));
    }
    int changed = 0;
    for (int y = 0; y < map->getHeight(); y++) {
        for (int x = 0; x < map->getWidth(); x++) {
            const nav::GridCell cell{x, y};
            const Vector2 center = map->cellCenter(cell);
            if (center.x >= lo.x && center.x <= hi.x && center.y >= lo.y && center.y <= hi.y && map->getArea(cell) != area) {
                map->setArea(cell, area);
                changed++;
            }
        }
    }
    if (changed > 0)
        scene->getComponent<NavGridComponent>(grid).mapDirty = true;
    return changed;
}

namespace {

    // what a grid's rebuild reads from its source, hashed (spec R36: Auto Rebuild)
    uint64_t gridSourceHash(Scene* scene, const NavGridComponent& component, Entity grid) {
        const Entity source = component.sourceEntity == NULL_ENTITY ? grid : component.sourceEntity;
        nav::NavHasher hasher;
        hasher.i32((int32_t)component.source);
        hasher.i32(component.width);
        hasher.i32(component.height);
        hasher.f32(component.cellSize);
        hasher.i32((int32_t)component.layout);
        hasher.i32(component.emptyCellArea);
        hasher.boolean(component.collidersBlock);
        for (const NavGridTileArea& row : component.tileAreas) {
            hasher.string(row.rect);
            hasher.i32(row.area);
        }
        if (const Transform* transform = scene->findComponent<Transform>(source)) {
            hasher.floats(&transform->worldPosition.x, 3);
            hasher.f32(transform->worldRotation.w);
            hasher.f32(transform->worldRotation.x);
            hasher.f32(transform->worldRotation.y);
            hasher.f32(transform->worldRotation.z);
        }
        if (const Transform* transform = scene->findComponent<Transform>(grid)) {
            hasher.floats(&transform->worldPosition.x, 3);
            hasher.f32(transform->worldRotation.w);
        }
        if (component.source == NavGridSource::TILEMAP) {
            if (const TilemapComponent* tilemap = scene->findComponent<TilemapComponent>(source)) {
                hasher.u32(tilemap->numTiles);
                for (unsigned int t = 0; t < tilemap->numTiles; t++) {
                    const TileData& tile = tilemap->tiles[t];
                    hasher.string(tile.name);
                    hasher.i32(tile.rectId);
                    hasher.f32(tile.position.x);
                    hasher.f32(tile.position.y);
                    hasher.f32(tile.width);
                    hasher.f32(tile.height);
                }
                for (unsigned int r = 0; r < tilemap->numTilesRect; r++)
                    hasher.string(tilemap->tilesRect[r].name);
            } else if (const TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(source)) {
                hasher.string(layer->tileset.path);
                if (tilemapvalues::isValuesLayer(*layer)) {
                    // S106 R7: a Values layer's areas come from its table and its bounds (R4)
                    hasher.string(layer->tileRules.path);
                    hasher.u64(layer->valueTable.isSet() ? 0 : TileRulesPool::revision());
                    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, source);
                    hasher.u32(bounds.bounded ? 1u : 0u);
                    hasher.i32(bounds.cells.minX);
                    hasher.i32(bounds.cells.minY);
                    hasher.i32(bounds.cells.maxX);
                    hasher.i32(bounds.cells.maxY);
                }
                hasher.u64(layer->cells.read().getRevision());
                for (const ChunkCoord& coord : layer->cells.read().sortedChunks()) {
                    hasher.i32(coord.x);
                    hasher.i32(coord.y);
                    hasher.u64(layer->cells.read().chunk(coord)->revision);
                }
            }
        } else if (component.source == NavGridSource::TERRAIN) {
            if (const TerrainComponent* terrain = scene->findComponent<TerrainComponent>(source)) {
                hasher.f32(terrain->terrainSize);
                hasher.f32(terrain->maxHeight);
                hasher.string(terrain->heightMap.getPath());
                hasher.string(terrain->heightMap.getId());
            }
        }
        return hasher.value();
    }

}

void NavigationSystem::updateGridSources() {
    auto grids = scene->getComponentArray<NavGridComponent>();
    for (size_t i = 0; i < grids->size(); i++) {
        NavGridComponent& component = grids->getComponentFromIndex(i);
        const Entity entity = grids->getEntity(i);
        if (!component.enabled || !component.autoRebuild || component.source == NavGridSource::NONE)
            continue;
        const uint64_t hash = gridSourceHash(scene, component, entity);
        Runtime::Grid& state = rt().grids[entity];
        if (state.sourceHash == hash)
            continue;
        // the first look only records it when the cells came from an asset (they are the rebuild)
        const bool first = state.sourceHash == 0;
        state.sourceHash = hash;
        if (first && !component.gridData.path.empty())
            continue;
        std::string error;
        if (!rebuildGrid(entity, error))
            Log::warn("NavGrid '%s': %s", scene->getEntityName(entity).c_str(), error.c_str());
    }
}

bool NavigationSystem::rebuildGrid(Entity grid, std::string& error) {
    NavGridComponent* component = scene->findComponent<NavGridComponent>(grid);
    nav::NavGridMap* map = getGridMap(grid);
    if (!component || !map) {
        error = "the GameObject has no NavGrid";
        return false;
    }
    const Entity source = component->sourceEntity == NULL_ENTITY ? grid : component->sourceEntity;
    const nav::NavFrame frame = gridFrame(scene, grid);
    // painted cells (the override bit) keep their area (spec R36)
    auto assign = [&](nav::GridCell cell, uint8_t area) {
        if (!map->getOverride(cell))
            map->setArea(cell, area);
    };
    if (component->source == NavGridSource::TILEMAP) {
        const TilemapComponent* tilemap = scene->findComponent<TilemapComponent>(source);
        const TilemapLayerComponent* tileLayer = scene->findComponent<TilemapLayerComponent>(source);
        const Transform* tilemapTransform = scene->findComponent<Transform>(source);
        if ((!tilemap && !tileLayer) || !tilemapTransform) {
            error = "the grid's source has no Tilemap";
            return false;
        }
        std::map<std::string, uint8_t> areas;
        for (const NavGridTileArea& row : component->tileAreas)
            areas[row.rect] = (uint8_t)std::clamp(row.area, 0, nav::AREA_COUNT - 1);
        if (tileLayer && tilemapvalues::isValuesLayer(*tileLayer)) {
            // a Values layer (S106 R7): a value's nav_area; a solid value without one is not
            // walkable; any other cell (empty, outside the layer's bounds: R4) the default area
            const TileValueTableRef table = tilemapvalues::tableOf(*tileLayer);
            if (!table.known()) {
                error = "the Values layer's Tile Rules '" + tileLayer->tileRules.path + "' did not load, so its values' areas are unknown";
                return false;
            }
            uint8_t areaOf[256];
            for (int v = 0; v < 256; v++) areaOf[v] = (uint8_t)nav::AREA_WALKABLE;
            for (const TileValueDef& def : *table.values) {
                if (def.value < MIN_TILE_VALUE || def.value > MAX_TILE_VALUE) continue;
                if (def.navArea >= 0)
                    areaOf[def.value] = (uint8_t)std::clamp(def.navArea, 0, nav::AREA_COUNT - 1);
                else if (def.collision == TileValueCollision::Solid)
                    areaOf[def.value] = (uint8_t)nav::AREA_NOT_WALKABLE;
            }
            const TileGridSpec spec = scene->getSystem<TilemapSystem>()->layerSpec(source, *tileLayer);
            const TileCells& cells = tileLayer->cells.read();
            const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, source);
            const Matrix4 inverse = tilemapTransform->modelMatrix.inverse();
            for (int y = 0; y < map->getHeight(); y++) {
                for (int x = 0; x < map->getWidth(); x++) {
                    const nav::GridCell cell{x, y};
                    const Vector3 local = inverse * gridWorld(frame, map->cellCenter(cell), 0.0f, 0.0f);
                    const float xyz[3] = {local.x, local.y, local.z};
                    // the logical cell (values are not drawn: no tile shift)
                    const CellCoord at = tilegrid::localToCell(spec, tilegrid::localToPlane(spec, xyz));
                    const uint8_t value = (bounds.bounded && !bounds.cells.contains(at)) ? (uint8_t)0 : cells.getTerrainValue(at);
                    assign(cell, value == 0 ? (uint8_t)nav::AREA_WALKABLE : areaOf[value]);
                }
            }
        } else if (tileLayer) {
            // a Tilemap Layer (S50 R51): a tile's nav_area wins, else the name table, else walkable
            std::shared_ptr<const TilesetRuntime> tileset = tileLayer->tileset.empty() ? nullptr : TilesetPool::get(tileLayer->tileset.path);
            const TileGridSpec spec = scene->getSystem<TilemapSystem>()->layerSpec(source, *tileLayer);
            const TileCells& cells = tileLayer->cells.read();
            const Matrix4 inverse = tilemapTransform->modelMatrix.inverse();
            // the tile drawn over the cell centre (the layer's tileAnchor and dual grid shift)
            const TilePoint shift = tilegrid::tileShift(spec, tileLayer->tileAnchor.x, tileLayer->tileAnchor.y, tileLayer->dualGrid);
            for (int y = 0; y < map->getHeight(); y++) {
                for (int x = 0; x < map->getWidth(); x++) {
                    const nav::GridCell cell{x, y};
                    const Vector3 local = inverse * gridWorld(frame, map->cellCenter(cell), 0.0f, 0.0f);
                    const float xyz[3] = {local.x, local.y, local.z};
                    const int32_t tile = cells.getTile(tilegrid::shownCellAt(spec, tilegrid::localToPlane(spec, xyz), shift));
                    uint8_t area = (uint8_t)std::clamp(component->emptyCellArea, 0, nav::AREA_COUNT - 1);
                    if (tile != NO_TILE) {
                        area = nav::AREA_WALKABLE;
                        const TileDef* def = tileset ? tileset->data->findTile(tile) : nullptr;
                        if (def && def->navArea >= 0) {
                            area = (uint8_t)std::clamp(def->navArea, 0, nav::AREA_COUNT - 1);
                        } else if (def) {
                            auto mapped = areas.find(tileset->data->tileName(*def));
                            if (mapped != areas.end())
                                area = mapped->second;
                        }
                    }
                    assign(cell, area);
                }
            }
        } else
        for (int y = 0; y < map->getHeight(); y++) {
            for (int x = 0; x < map->getWidth(); x++) {
                const nav::GridCell cell{x, y};
                const Vector3 world = gridWorld(frame, map->cellCenter(cell), 0.0f, 0.0f);
                const Vector3 local = tilemapTransform->modelMatrix.inverse() * world;
                // the topmost (last drawn) tile holding the cell's centre gives its area
                int found = -1;
                for (unsigned int t = 0; t < tilemap->numTiles; t++) {
                    const TileData& tile = tilemap->tiles[t];
                    if (local.x >= tile.position.x && local.x < tile.position.x + tile.width && local.y >= tile.position.y &&
                        local.y < tile.position.y + tile.height)
                        found = (int)t;
                }
                uint8_t area = (uint8_t)std::clamp(component->emptyCellArea, 0, nav::AREA_COUNT - 1);
                if (found >= 0) {
                    const TileData& tile = tilemap->tiles[(unsigned int)found];
                    std::string rect = tile.name;
                    if (tile.rectId >= 0 && (unsigned int)tile.rectId < tilemap->numTilesRect)
                        rect = tilemap->tilesRect[(unsigned int)tile.rectId].name;
                    auto mapped = areas.find(rect);
                    area = mapped != areas.end() ? mapped->second : nav::AREA_WALKABLE;
                }
                assign(cell, area);
            }
        }
#ifdef JASPERENGINE_PHYSICS_2D
        if (component->collidersBlock) {
            // static Collider2D footprints block the cells whose centre they hold
            auto bodies = scene->getComponentArray<Rigidbody2DComponent>();
            for (size_t i = 0; i < bodies->size(); i++) {
                const Rigidbody2DComponent& body = bodies->getComponentFromIndex(i);
                const Entity entity = bodies->getEntity(i);
                const Transform* transform = scene->findComponent<Transform>(entity);
                if (!body.enabled || body.type != BodyType::STATIC || !transform || !scene->isEntityActiveInHierarchy(entity))
                    continue;
                for (size_t c = 0; c < body.colliders.size(); c++) {
                    const Collider2D& collider = body.colliders[c];
                    if (collider.sensor)
                        continue;
                    AABB bounds;
                    auto add = [&](const Vector2& p) {
                        bounds.merge(transform->modelMatrix * Vector3(p.x, p.y, 0.0f));
                    };
                    const float r = collider.radius;
                    if (collider.type == Collider2DType::CIRCLE) {
                        add(collider.pointA - Vector2(r, r));
                        add(collider.pointA + Vector2(r, r));
                    } else if (collider.type == Collider2DType::POLYGON && collider.points.size() >= 3) {
                        for (size_t v = 0; v < collider.points.size(); v++) add(collider.points[v]);
                    } else if (collider.type == Collider2DType::CHAIN) {
                        for (size_t v = 0; v < collider.points.size(); v++) add(collider.points[v]);
                    } else {
                        add(collider.pointA - Vector2(r, r));
                        add(collider.pointB + Vector2(r, r));
                        add(collider.pointA + Vector2(r, r));
                        add(collider.pointB - Vector2(r, r));
                    }
                    if (bounds.isNull())
                        continue;
                    bounds = AABB(Vector3(bounds.getMinimum().x, bounds.getMinimum().y, -1e6f), Vector3(bounds.getMaximum().x, bounds.getMaximum().y, 1e6f));
                    for (int y = 0; y < map->getHeight(); y++) {
                        for (int x = 0; x < map->getWidth(); x++) {
                            const nav::GridCell cell{x, y};
                            const Vector3 world = gridWorld(frame, map->cellCenter(cell), 0.0f, 0.0f);
                            if (world.x >= bounds.getMinimum().x && world.x <= bounds.getMaximum().x && world.y >= bounds.getMinimum().y &&
                                world.y <= bounds.getMaximum().y)
                                assign(cell, nav::AREA_NOT_WALKABLE);
                        }
                    }
                }
            }
        }
#endif
    } else if (component->source == NavGridSource::TERRAIN) {
        TerrainComponent* terrain = scene->findComponent<TerrainComponent>(source);
        const Transform* terrainTransform = scene->findComponent<Transform>(source);
        if (!terrain || !terrainTransform) {
            error = "the grid's source has no Terrain";
            return false;
        }
        map->setHasHeights(true);
        const Matrix4 toLocal = terrainTransform->modelMatrix.inverse();
        const float half = terrain->terrainSize * 0.5f;
        for (int y = 0; y < map->getHeight(); y++) {
            for (int x = 0; x < map->getWidth(); x++) {
                const nav::GridCell cell{x, y};
                const Vector3 world = gridWorld(frame, map->cellCenter(cell), 0.0f, 0.0f);
                const Vector3 local = toLocal * world;
                if (std::fabs(local.x) > half || std::fabs(local.z) > half) {
                    assign(cell, nav::AREA_NOT_WALKABLE);
                    continue;
                }
                // heights at the cell centre (spec risk table: hex cells too)
                const terraincore::SurfaceSample sample = querySurface(*terrain, local.x, local.z);
                const Vector3 surfaceWorld = terrainTransform->modelMatrix * Vector3(local.x, sample.height, local.z);
                map->setHeight(cell, frame.toNav(surfaceWorld).y);
                if (!map->getOverride(cell)) {
                    // T3 R23: over a hole, Not Walkable unless a person says otherwise
                    if (sample.hole)
                        map->setArea(cell, nav::AREA_NOT_WALKABLE);
                    else if (map->getArea(cell) == nav::AREA_NOT_WALKABLE)
                        map->setArea(cell, nav::AREA_WALKABLE);
                }
            }
        }
    } else {
        error = "the grid has no source (Source: None)";
        return false;
    }
    component->mapDirty = true;
    return true;
}

// ---------------------------------------------------------------- agents

namespace {

    float unitScaleOfSurface(Scene* scene, Entity surface) {
        const NavMeshSurfaceComponent* component = scene->findComponent<NavMeshSurfaceComponent>(surface);
        return component ? nav::NavBakeCollector::unitScaleOf(scene, *component) : 1.0f;
    }

    // the agent's crowd parameters (its lengths and speeds in metres, scaled to the surface's units)
    // with its own area costs
    nav::NavCrowdAgentParams agentParams(const NavMeshAgentComponent& agent, float scale, const float (&areaCosts)[nav::AREA_COUNT]) {
        nav::NavCrowdAgentParams params;
        params.radius = std::max(agent.radius, 1e-3f) * scale;
        params.height = std::max(agent.height, 1e-3f) * scale;
        params.maxSpeed = std::max(agent.speed, 0.0f) * scale;
        params.maxAcceleration = std::max(agent.acceleration, 0.0f) * scale;
        params.quality = agent.obstacleAvoidance;
        params.priority = (uint8_t)std::clamp(agent.avoidancePriority, 0, 99);
        params.areaMask = (uint16_t)(agent.areaMask & nav::ALL_AREAS);
        std::memcpy(params.areaCosts, areaCosts, sizeof(params.areaCosts));
        return params;
    }

    bool sameParams(const nav::NavCrowdAgentParams& a, const nav::NavCrowdAgentParams& b) {
        return a.radius == b.radius && a.height == b.height && a.maxSpeed == b.maxSpeed && a.maxAcceleration == b.maxAcceleration &&
               a.quality == b.quality && a.priority == b.priority && a.areaMask == b.areaMask && a.obstacle == b.obstacle &&
               std::memcmp(a.areaCosts, b.areaCosts, sizeof(a.areaCosts)) == 0;
    }

}

namespace {

    // ---- S76 agents: a destination snapped to the mesh within twice the agent's height (S19 R12;
    // setDestination and calculatePath)
    Vector3 snapDestination(NavigationSystem& system, Scene* scene, Entity surface, bool onGrid, const NavMeshAgentComponent& agent,
                            const Vector3& target) {
        if (onGrid)
            return target;
        nav::NavHit hit;
        const float reach = 2.0f * std::max(agent.height, 1e-3f) * (surface != NULL_ENTITY ? unitScaleOfSurface(scene, surface) : 1.0f);
        const uint16_t mask = (uint16_t)(agent.areaMask & nav::ALL_AREAS);
        const bool found = surface != NULL_ENTITY ? system.samplePositionOn(surface, target, reach, hit, mask)
                                                  : system.samplePosition(target, reach, hit, nav::QueryFilter{agent.agentType, mask});
        return found ? hit.position : target;
    }

}

Entity NavigationSystem::getAgentSurface(Entity agent) {
    if (!runtime)
        return NULL_ENTITY;
    auto found = runtime->agents.find(agent);
    return found != runtime->agents.end() ? found->second.surface : NULL_ENTITY;
}

// ---- S76 queries: an agent's own area costs

void NavigationSystem::setAgentAreaCost(Entity agent, int area, float cost) {
    if (area < 0 || area >= nav::AREA_COUNT || !scene->findComponent<NavMeshAgentComponent>(agent))
        return;
    Runtime::Agent& state = rt().agents[agent];
    state.entity = agent;
    // the next fixed tick hands the crowd the agent's new filter (syncAgents)
    state.areaCosts[area] = nav::clampAreaCost(cost);
}

float NavigationSystem::getAgentAreaCost(Entity agent, int area) const {
    if (area < 0 || area >= nav::AREA_COUNT)
        return 0.0f;
    if (runtime) {
        auto found = runtime->agents.find(agent);
        if (found != runtime->agents.end() && found->second.areaCosts[area] > 0.0f)
            return found->second.areaCosts[area];
    }
    return nav::getSettings().areas[(size_t)area].cost;
}

void NavigationSystem::resetAgentAreaCost(Entity agent, int area) {
    if (area < 0 || area >= nav::AREA_COUNT || !runtime)
        return;
    auto found = runtime->agents.find(agent);
    if (found != runtime->agents.end())
        found->second.areaCosts[area] = 0.0f;
}

nav::QueryFilter NavigationSystem::getAgentQueryFilter(Entity agent) const {
    nav::QueryFilter filter;
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(agent);
    if (!component)
        return filter;
    filter.agentType = component->agentType;
    filter.areaMask = (uint16_t)(component->areaMask & nav::ALL_AREAS);
    if (runtime) {
        auto found = runtime->agents.find(agent);
        if (found != runtime->agents.end()) {
            for (int area = 0; area < nav::AREA_COUNT; area++) {
                if (found->second.areaCosts[area] > 0.0f)
                    filter.setAreaCost(area, found->second.areaCosts[area]);
            }
        }
    }
    return filter;
}

bool NavigationSystem::setDestination(Entity entity, const Vector3& target) {
    NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!agent)
        return false;
    Runtime::Agent& state = rt().agents[entity];
    state.entity = entity;
    const Vector3 snapped = snapDestination(*this, scene, state.surface, state.onGrid, *agent, target);
    agent->destination = snapped;
    agent->hasPath = true;
    agent->pathPending = true;
    state.destination = snapped;
    state.requested = true;
    state.arrived = false;
    state.failed = false;
    state.wasPending = true;
    state.gridPending = false;
    state.gridCells.clear();
    state.stuckAnchored = false;
    agent->stuckTime = 0.0f;
    if (state.placed && !state.onGrid && state.crowdIndex >= 0) {
        auto surface = runtime->surfaces.find(state.surface);
        if (surface != runtime->surfaces.end() && surface->second.crowd) {
            const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, state.surface);
            if (!surface->second.crowd->requestMoveTarget(state.crowdIndex, frame.toNav(snapped))) {
                agent->pathPending = false;
                agent->pathStatus = nav::PathStatus::Invalid;
                state.failed = true;
                runtime->failPath(entity, *agent, nav::PathFailure::EndOffMesh);
                return false;
            }
        }
    }
    return true;
}

void NavigationSystem::resetPath(Entity entity) {
    NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!agent || !runtime)
        return;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end())
        return;
    Runtime::Agent& state = found->second;
    state.requested = false;
    state.gridCells.clear();
    state.gridPending = false;
    agent->hasPath = false;
    agent->pathPending = false;
    agent->remainingDistance = 0.0f;
    agent->lastPathFailure = nav::PathFailure::None;
    agent->stuckTime = 0.0f;
    state.stuckAnchored = false;
    if (state.placed && state.crowdIndex >= 0) {
        auto surface = runtime->surfaces.find(state.surface);
        if (surface != runtime->surfaces.end() && surface->second.crowd)
            surface->second.crowd->resetMoveTarget(state.crowdIndex);
    }
    auto grid = runtime->grids.find(state.surface);
    if (grid != runtime->grids.end())
        grid->second.reservations.release((uint32_t)entity);
}

bool NavigationSystem::warp(Entity entity, const Vector3& position) {
    NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(entity);
    Transform* transform = scene->findComponent<Transform>(entity);
    if (!agent || !transform)
        return false;
    Runtime::Agent& state = rt().agents[entity];
    state.entity = entity;
    state.onLink = false;
    state.linkWaiting = false;
    agent->isOnOffMeshLink = false;
    PhysicsSystem* physics = scene->getSystem<PhysicsSystem>().get();
    if (state.onGrid || state.surface == NULL_ENTITY || !state.placed) {
        physics->writeTransformWorldPose(entity, position, transform->worldRotation);
        state.writtenPosition = transform->worldPosition;
        state.previousPosition = state.currentPosition = transform->worldPosition;
        if (state.onGrid && state.requested) {
            state.gridCells.clear();
            state.gridPending = false;
        }
        return true;
    }
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd)
        return false;
    const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, state.surface);
    const float scale = unitScaleOfSurface(scene, state.surface);
    const Vector3 up = frame.up();
    const bool ok = surface->second.crowd->teleport(state.crowdIndex, frame.toNav(position - up * (agent->baseOffset * scale)));
    agent->isOnNavMesh = ok;
    const Vector3 placed = frame.toWorld(surface->second.crowd->getPosition(state.crowdIndex), state.planeZ) + up * (agent->baseOffset * scale);
    physics->writeTransformWorldPose(entity, ok ? placed : position, transform->worldRotation);
    state.previousPosition = state.currentPosition = state.writtenPosition = transform->worldPosition;
    return ok;
}

void NavigationSystem::move(Entity entity, const Vector3& offset) {
    NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(entity);
    Transform* transform = scene->findComponent<Transform>(entity);
    if (!agent || !transform || !runtime)
        return;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.onGrid)
        return;
    Runtime::Agent& state = found->second;
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd)
        return;
    const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, state.surface);
    nav::NavCrowd& crowd = *surface->second.crowd;
    crowd.movePosition(state.crowdIndex, crowd.getPosition(state.crowdIndex) + frame.directionToNav(offset));
    if (agent->updatePosition && agent->driver == NavAgentDriver::TRANSFORM) {
        const float scale = unitScaleOfSurface(scene, state.surface);
        const Vector3 world = frame.toWorld(crowd.getPosition(state.crowdIndex), state.planeZ) + frame.up() * (agent->baseOffset * scale);
        scene->getSystem<PhysicsSystem>()->writeTransformWorldPose(entity, world, transform->worldRotation);
        state.previousPosition = state.currentPosition = state.writtenPosition = transform->worldPosition;
    }
}

void NavigationSystem::resetAgents() {
    if (!runtime)
        return;
    Runtime& r = *runtime;
    for (auto& entry : r.agents) {
        Runtime::Agent& agent = entry.second;
        if (agent.placed && !agent.onGrid && agent.crowdIndex >= 0) {
            auto surface = r.surfaces.find(agent.surface);
            if (surface != r.surfaces.end() && surface->second.crowd)
                surface->second.crowd->removeAgent(agent.crowdIndex);
        }
        auto grid = r.grids.find(agent.surface);
        if (grid != r.grids.end()) {
            grid->second.reservations.release((uint32_t)entry.first);
            for (uint32_t& holder : grid->second.occupancy) {
                if (holder == (uint32_t)entry.first)
                    holder = 0;
            }
        }
        if (NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entry.first)) {
            // what the agent's runtime state was before anything placed it
            const NavMeshAgentComponent fresh;
            component->destination = fresh.destination;
            component->hasPath = fresh.hasPath;
            component->isStopped = fresh.isStopped;
            component->pathPending = fresh.pathPending;
            component->pathStatus = fresh.pathStatus;
            component->remainingDistance = fresh.remainingDistance;
            component->velocity = fresh.velocity;
            component->desiredVelocity = fresh.desiredVelocity;
            component->nextPosition = fresh.nextPosition;
            component->isOnNavMesh = fresh.isOnNavMesh;
            component->isOnOffMeshLink = fresh.isOnOffMeshLink;
            component->stuckTime = fresh.stuckTime;
            component->lastPathFailure = fresh.lastPathFailure;
        }
    }
    r.agents.clear();
    r.gridRequests.clear();
    r.events.clear();
    r.orderDirty = true;
}

void NavigationSystem::completeOffMeshLink(Entity entity) {
    NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!agent || !runtime)
        return;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.onLink)
        return;
    Runtime::Agent& state = found->second;
    auto surface = runtime->surfaces.find(state.surface);
    if (surface != runtime->surfaces.end() && surface->second.crowd)
        surface->second.crowd->completeOffMeshLink(state.crowdIndex, state.linkEnd);
    state.onLink = false;
    state.linkWaiting = false;
    agent->isOnOffMeshLink = false;
    runtime->events.push_back(Event{entity, EventType::LinkEnd});
}

bool NavigationSystem::getCurrentOffMeshLink(Entity entity, Vector3& start, Vector3& end, Entity& link) {
    if (!runtime)
        return false;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.onLink)
        return false;
    const Runtime::Agent& state = found->second;
    const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, state.surface);
    start = frame.toWorld(state.linkStart, state.planeZ);
    end = frame.toWorld(state.linkEnd, state.planeZ);
    link = state.link;
    return true;
}

bool NavigationSystem::getAgentPath(Entity entity, std::vector<Vector3>& corners) {
    corners.clear();
    if (!runtime)
        return false;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed)
        return false;
    const Runtime::Agent& state = found->second;
    if (state.onGrid) {
        nav::NavGridMap* map = getGridMap(state.surface);
        if (!map)
            return false;
        const nav::NavFrame frame = gridFrame(scene, state.surface);
        for (size_t i = state.gridNext; i < state.gridCells.size(); i++)
            corners.push_back(gridWorld(frame, map->cellCenter(state.gridCells[i]), map->getHeight(state.gridCells[i]), state.planeZ));
        return true;
    }
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd)
        return false;
    const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, state.surface);
    std::vector<Vector3> nav;
    surface->second.crowd->getCorners(state.crowdIndex, nav);
    for (const Vector3& corner : nav)
        corners.push_back(frame.toWorld(corner, state.planeZ));
    return true;
}

// ---- S76 agents (R19-R24)

namespace {

    // a path's world corners and lengths from nav space (calculatePathOn's conversion)
    void agentPathToWorld(nav::NavPath& path, const nav::NavFrame& frame, float planeZ) {
        path.length = 0.0f;
        for (size_t i = 0; i < path.corners.size(); i++) {
            path.corners[i] = frame.toWorld(path.corners[i], planeZ);
            if (i > 0)
                path.length += path.corners[i - 1].distance(path.corners[i]);
        }
        if (!path.corners.empty()) {
            path.start = path.corners.front();
            path.end = path.closestPoint = path.corners.back();
        }
    }

}

nav::NavPath NavigationSystem::calculateAgentPath(Entity entity, const Vector3& target) {
    nav::NavPath path;
    path.start = path.end = path.closestPoint = target;
    NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return path;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.surface == NULL_ENTITY)
        return path;
    const Runtime::Agent& state = found->second;
    const Vector3 snapped = snapDestination(*this, scene, state.surface, state.onGrid, *component, target);
    if (state.onGrid) {
        // a grid answers with its cells' centres (no corridor: setPath refuses it)
        nav::NavGridMap* map = getGridMap(state.surface);
        if (!map)
            return path;
        nav::GridQuery query;
        query.areaMask = (uint16_t)(component->areaMask & nav::ALL_AREAS);
        query.allowPartial = true;
        const nav::GridPath grid = findGridPath(state.surface, gridWorldToCell(state.surface, state.currentPosition),
                                           gridWorldToCell(state.surface, snapped), query);
        path.status = grid.status;
        path.failure = grid.failure;
        path.surface = state.surface;
        path.corners = gridPathToWorld(state.surface, grid);
        for (size_t i = 1; i < path.corners.size(); i++)
            path.length += path.corners[i - 1].distance(path.corners[i]);
        if (!path.corners.empty()) {
            path.start = path.corners.front();
            path.closestPoint = path.corners.back();
        }
        path.end = snapped;
        path.gap = path.closestPoint.distance(snapped);
        return path;
    }
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd || state.crowdIndex < 0)
        return path;
    const Vector3 from = surface->second.frame.toWorld(surface->second.crowd->getPosition(state.crowdIndex), state.planeZ);
    return calculatePathOn(state.surface, from, snapped, getAgentQueryFilter(entity));
}

bool NavigationSystem::setAgentPath(Entity entity, const nav::NavPath& path) {
    NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component)
        return false;
    bool accepted = false;
    Runtime::Agent* state = nullptr;
    if (runtime) {
        auto found = runtime->agents.find(entity);
        state = found != runtime->agents.end() ? &found->second : nullptr;
    }
    if (state && state->placed && !state->onGrid && !state->onLink && state->crowdIndex >= 0 && path.status != nav::PathStatus::Invalid &&
        path.surface == state->surface && !path.polys.empty() && !path.corners.empty()) {
        auto surface = runtime->surfaces.find(state->surface);
        if (surface != runtime->surfaces.end() && surface->second.crowd)
            accepted = surface->second.crowd->setCorridor(state->crowdIndex, path.polys, surface->second.frame.toNav(path.corners.back()));
    }
    // refused: the agent has no path (Unity)
    if (!accepted) {
        resetPath(entity);
        return false;
    }
    state->destination = component->destination = path.corners.back();
    state->requested = true;
    state->arrived = false;
    state->failed = path.status != nav::PathStatus::Complete;
    state->wasPending = false;
    state->stuckAnchored = false;
    component->hasPath = true;
    component->pathPending = false;
    component->pathStatus = path.status;
    component->stuckTime = 0.0f;
    component->lastPathFailure = path.status == nav::PathStatus::Complete ? nav::PathFailure::None : path.failure;
    return true;
}

nav::NavPath NavigationSystem::getAgentCorridorPath(Entity entity) {
    nav::NavPath path;
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return path;
    path.failure = component->lastPathFailure;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || !component->hasPath || component->pathPending)
        return path;
    const Runtime::Agent& state = found->second;
    if (state.onGrid) {
        getAgentPath(entity, path.corners);
        path.corners.insert(path.corners.begin(), state.currentPosition);
        for (size_t i = 1; i < path.corners.size(); i++)
            path.length += path.corners[i - 1].distance(path.corners[i]);
    } else {
        auto surface = runtime->surfaces.find(state.surface);
        if (surface == runtime->surfaces.end() || !surface->second.crowd || state.crowdIndex < 0)
            return path;
        surface->second.crowd->getCorridorPath(state.crowdIndex, path);
        agentPathToWorld(path, surface->second.frame, state.planeZ);
    }
    if (path.corners.empty())
        return path;
    path.status = component->pathStatus;
    path.failure = component->pathStatus == nav::PathStatus::Complete ? nav::PathFailure::None : component->lastPathFailure;
    path.surface = state.surface;
    path.start = path.corners.front();
    path.closestPoint = path.corners.back();
    path.end = component->destination;
    path.gap = path.status == nav::PathStatus::Complete ? 0.0f : path.closestPoint.distance(path.end);
    return path;
}

Vector3 NavigationSystem::getSteeringTarget(Entity entity) {
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return component ? component->nextPosition : Vector3();
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed)
        return component->nextPosition;
    const Runtime::Agent& state = found->second;
    if (state.onGrid) {
        std::vector<Vector3> corners;
        getAgentPath(entity, corners);
        return corners.empty() ? state.currentPosition : corners.front();
    }
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd || state.crowdIndex < 0)
        return component->nextPosition;
    return surface->second.frame.toWorld(surface->second.crowd->getSteeringTarget(state.crowdIndex), state.planeZ);
}

bool NavigationSystem::isAgentPathStale(Entity entity) {
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime || !component->hasPath || component->pathPending)
        return false;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.onGrid || found->second.crowdIndex < 0)
        return false;
    auto surface = runtime->surfaces.find(found->second.surface);
    return surface != runtime->surfaces.end() && surface->second.crowd && !surface->second.crowd->isCorridorValid(found->second.crowdIndex);
}

void NavigationSystem::setAgentNextPosition(Entity entity, const Vector3& position) {
    NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.onLink)
        return;
    Runtime::Agent& state = found->second;
    if (state.onGrid) {
        state.currentPosition = component->nextPosition = position;
        return;
    }
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd || state.crowdIndex < 0)
        return;
    const nav::NavFrame& frame = surface->second.frame;
    const Vector3 offset = frame.up() * (component->baseOffset * unitScaleOfSurface(scene, state.surface));
    nav::NavCrowd& crowd = *surface->second.crowd;
    crowd.movePosition(state.crowdIndex, frame.toNav(position - offset));
    component->nextPosition = frame.toWorld(crowd.getPosition(state.crowdIndex), state.planeZ) + offset;
}

void NavigationSystem::setAgentVelocity(Entity entity, const Vector3& velocity) {
    if (!scene->findComponent<NavMeshAgentComponent>(entity) || !runtime)
        return;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed)
        return;
    found->second.velocityOverride = true;
    found->second.overrideVelocity = velocity;
}

namespace {

    // where a placed navmesh agent stands on its surface (world), false when it is on none
    bool agentQueryStart(Scene* scene, const NavMeshAgentComponent* component, Entity surface, bool onGrid, const Vector3& nextPosition,
                         Vector3& out) {
        if (!component || surface == NULL_ENTITY || onGrid)
            return false;
        const nav::NavFrame frame = nav::NavBakeCollector::frameOf(scene, surface);
        out = nextPosition - frame.up() * (component->baseOffset * unitScaleOfSurface(scene, surface));
        return true;
    }

}

bool NavigationSystem::agentRaycast(Entity entity, const Vector3& target, nav::NavHit& out) {
    out = nav::NavHit();
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return false;
    auto found = runtime->agents.find(entity);
    Vector3 from;
    if (found == runtime->agents.end() || !found->second.placed ||
        !agentQueryStart(scene, component, found->second.surface, found->second.onGrid, component->nextPosition, from))
        return false;
    return raycastOn(found->second.surface, from, target, out, getAgentQueryFilter(entity));
}

bool NavigationSystem::agentFindClosestEdge(Entity entity, nav::NavHit& out) {
    out = nav::NavHit();
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime)
        return false;
    auto found = runtime->agents.find(entity);
    Vector3 from;
    if (found == runtime->agents.end() || !found->second.placed ||
        !agentQueryStart(scene, component, found->second.surface, found->second.onGrid, component->nextPosition, from))
        return false;
    return findClosestEdgeOn(found->second.surface, from, out, getAgentQueryFilter(entity));
}

bool NavigationSystem::samplePathPosition(Entity entity, uint16_t areaMask, float maxDistance, nav::NavHit& out) {
    out = nav::NavHit();
    const NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entity);
    if (!component || !runtime || !component->hasPath || component->pathPending)
        return false;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.onGrid || found->second.crowdIndex < 0)
        return false;
    const Runtime::Agent& state = found->second;
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd)
        return false;
    // the corridor with a corner at each area change: each stretch is in one area
    nav::NavPath path;
    surface->second.crowd->getCorridorPath(state.crowdIndex, path, true);
    if (path.corners.empty())
        return false;
    const nav::NavFrame& frame = surface->second.frame;
    const float limit = std::max(0.0f, maxDistance);
    float travelled = 0.0f;
    for (size_t i = 0; i + 1 < path.corners.size(); i++) {
        const uint8_t area = path.cornerAreas[i];
        if (!(areaMask & (1u << area))) {
            out.position = frame.toWorld(path.corners[i], state.planeZ);
            out.area = area;
            out.distance = travelled;
            out.hit = true;
            return true;
        }
        const float length = path.corners[i].distance(path.corners[i + 1]);
        if (travelled + length >= limit) {
            const float t = length > 0.0f ? (limit - travelled) / length : 0.0f;
            out.position = frame.toWorld(path.corners[i].lerp(path.corners[i + 1], t), state.planeZ);
            out.area = area;
            out.distance = limit;
            return false;
        }
        travelled += length;
    }
    out.position = frame.toWorld(path.corners.back(), state.planeZ);
    out.area = path.cornerAreas.back();
    out.distance = travelled;
    return false;
}

bool NavigationSystem::getNextOffMeshLink(Entity entity, Vector3& start, Vector3& end, Entity& link) {
    link = NULL_ENTITY;
    if (!runtime)
        return false;
    auto found = runtime->agents.find(entity);
    if (found == runtime->agents.end() || !found->second.placed || found->second.onGrid || found->second.crowdIndex < 0)
        return false;
    const Runtime::Agent& state = found->second;
    auto surface = runtime->surfaces.find(state.surface);
    if (surface == runtime->surfaces.end() || !surface->second.crowd)
        return false;
    Vector3 a, b;
    uint32_t userId = 0;
    if (!surface->second.crowd->getNextOffMeshLink(state.crowdIndex, a, b, userId))
        return false;
    start = surface->second.frame.toWorld(a, state.planeZ);
    end = surface->second.frame.toWorld(b, state.planeZ);
    link = (Entity)userId;
    return true;
}

int NavigationSystem::getCrowdCount() const {
    if (!runtime)
        return 0;
    int count = 0;
    for (const auto& entry : runtime->surfaces) {
        if (entry.second.crowd)
            count++;
    }
    return count;
}

int NavigationSystem::getAgentCount() const {
    return runtime ? (int)runtime->agents.size() : 0;
}

size_t NavigationSystem::getMemoryBytes() const {
    if (!runtime)
        return 0;
    size_t bytes = sizeof(Runtime);
    for (const auto& entry : runtime->surfaces) {
        if (entry.second.mesh)
            bytes += entry.second.mesh->getMemoryBytes();
        if (entry.second.staging)
            bytes += entry.second.staging->getMemoryBytes();
        if (entry.second.crowd)
            bytes += entry.second.crowd->getMemoryBytes();
    }
    for (const auto& entry : runtime->grids)
        bytes += entry.second.pool.scratchBytes() + entry.second.occupancy.capacity() * sizeof(uint32_t);
    bytes += runtime->agents.size() * sizeof(Runtime::Agent);
    return bytes;
}

// ---------------------------------------------------------------- the fixed tick

namespace {

    // the entities of a component array in ascending order: the same order every run (spec R40c)
    template <typename T>
    void sortedEntities(Scene* scene, std::vector<Entity>& out) {
        out.clear();
        auto array = scene->getComponentArray<T>();
        out.reserve(array->size());
        for (size_t i = 0; i < array->size(); i++)
            out.push_back(array->getEntity(i));
        std::sort(out.begin(), out.end());
    }

}

const std::vector<Entity>& NavigationSystem::Runtime::sortedAgents(Scene* scene) {
    // rebuilt when navigation components come or go, not every tick (spec S74 R19)
    if (orderDirty || agentOrder.size() != scene->getComponentArray<NavMeshAgentComponent>()->size() ||
        obstacleOrder.size() != scene->getComponentArray<NavMeshObstacleComponent>()->size()) {
        sortedEntities<NavMeshAgentComponent>(scene, agentOrder);
        sortedEntities<NavMeshObstacleComponent>(scene, obstacleOrder);
        orderDirty = false;
    }
    return agentOrder;
}

const std::vector<Entity>& NavigationSystem::Runtime::sortedObstacles(Scene* scene) {
    sortedAgents(scene);
    return obstacleOrder;
}

// ---- S76 agents: failure reasons (R27) and the stuck watchdog (R25)

nav::PathFailure NavigationSystem::Runtime::classifyFailure(NavigationSystem& system, Scene* scene, Entity entity, const Agent& agent) {
    Vector3 from = agent.currentPosition;
    if (!agent.placed) {
        const Transform* transform = scene->findComponent<Transform>(entity);
        from = transform ? transform->worldPosition : from;
    }
    auto surface = surfaces.find(agent.surface);
    if (agent.placed && surface != surfaces.end() && surface->second.crowd && agent.crowdIndex >= 0)
        from = surface->second.frame.toWorld(surface->second.crowd->getPosition(agent.crowdIndex), agent.planeZ);
    const nav::QueryFilter filter = system.getAgentQueryFilter(entity);
    // a failure's one search is not a script's: getPathQueryCount (S74 R6) leaves it out
    const uint64_t queries = system.pathQueryCount;
    nav::PathFailure failure = nav::PathFailure::None;
    if (agent.surface != NULL_ENTITY && scene->findComponent<NavMeshSurfaceComponent>(agent.surface))
        failure = system.calculatePathOn(agent.surface, from, agent.destination, filter).failure;
    else
        failure = system.calculatePath(from, agent.destination, filter).failure;
    system.pathQueryCount = queries;
    return failure;
}

void NavigationSystem::Runtime::failPath(Entity entity, NavMeshAgentComponent& component, nav::PathFailure reason) {
    component.lastPathFailure = reason;
    Event event{entity, EventType::PathFailed};
    event.detail = (uint8_t)reason;
    events.push_back(event);
}

void NavigationSystem::Runtime::stopWatchingStuck(Agent& agent, NavMeshAgentComponent& component) {
    component.stuckTime = 0.0f;
    agent.stuckAnchored = false;
}

void NavigationSystem::Runtime::watchStuck(NavigationSystem& system, Entity entity, Agent& agent, NavMeshAgentComponent& component, float dt,
                                           float scale) {
    // walking a path it has: placed, not waiting for it, not held, not on a link, not arriving
    const bool walking = agent.placed && agent.requested && !agent.arrived && component.hasPath && !component.pathPending &&
                         !component.isStopped && !agent.onLink && component.isOnNavMesh &&
                         component.remainingDistance > (component.stoppingDistance + component.radius) * scale;
    if (!walking) {
        stopWatchingStuck(agent, component);
        return;
    }
    const Vector3 position = component.nextPosition;
    const float timeout = std::max(component.stuckTimeout, 1e-3f);
    const float reach = std::max(component.stuckSpeedRatio, 0.0f) * std::max(component.speed, 0.0f) * timeout * scale;
    // progress moves the anchor; back-and-forth jitter within reach counts as stuck
    if (!agent.stuckAnchored || position.distance(agent.stuckAnchor) > reach) {
        agent.stuckAnchor = position;
        agent.stuckAnchored = true;
        component.stuckTime = 0.0f;
        return;
    }
    component.stuckTime += dt;
    if (component.stuckTime < timeout)
        return;
    events.push_back(Event{entity, EventType::Stuck});
    component.stuckTime = 0.0f;
    agent.stuckAnchor = position;
    if (component.repathWhenStuck)
        system.setDestination(entity, agent.destination);
}

void NavigationSystem::Runtime::syncSurfaces(NavigationSystem& system, Scene* scene) {
    auto array = scene->getComponentArray<NavMeshSurfaceComponent>();
    for (size_t i = 0; i < array->size(); i++) {
        const Entity entity = array->getEntity(i);
        Surface& surface = surfaces[entity];
        surface.entity = entity;
        surface.frame = nav::NavBakeCollector::frameOf(scene, entity);
        system.getNavMesh(entity);
        // a new Detour mesh needs a new crowd, its agents placed again: told by the mesh's
        // generation, as a mesh made again inside the same NavMesh may get the same address (spec S74 R9)
        const bool valid = surface.mesh && surface.mesh->isValid();
        if (surface.crowd && (!valid || surface.crowdGeneration != surface.mesh->getGeneration()))
            releaseCrowd(entity, surface);
        // a mesh that went away (Clear) leaves its agents unplaced
        if (!valid) {
            for (auto& agent : agents) {
                if (agent.second.surface == entity && !agent.second.onGrid) {
                    agent.second.surface = NULL_ENTITY;
                    agent.second.placed = false;
                    agent.second.crowdIndex = -1;
                }
            }
        }
    }
}

bool NavigationSystem::Runtime::ensureCrowd(Scene* scene, Surface& surface) {
    if (!surface.mesh || !surface.mesh->isValid())
        return false;
    if (surface.crowd && !surface.crowdGrow && surface.crowdGeneration == surface.mesh->getGeneration())
        return true;
    const nav::NavigationSettings& settings = nav::getSettings();
    int capacity = std::max(settings.crowdMaxAgents, surface.crowdCapacity);
    if (surface.crowdGrow) {
        capacity = std::max(capacity, surface.crowdCapacity * 2);
        Log::warn("Navigation: the crowd of '%s' is full (%d agents); it grows to %d (Project Settings > Navigation > Crowd Max Agents)",
                  scene->getEntityName(surface.entity).c_str(), surface.crowdCapacity, capacity);
    }
    // the largest radius among its agents and obstacles sizes the crowd's grid and placement box
    const float scale = unitScaleOfSurface(scene, surface.entity);
    float maxRadius = surface.mesh->getHeader().config.agentRadius;
    for (const auto& entry : agents) {
        if (entry.second.surface == surface.entity)
            maxRadius = std::max(maxRadius, entry.second.params.radius);
    }
    auto obstacleArray = scene->getComponentArray<NavMeshObstacleComponent>();
    for (size_t i = 0; i < obstacleArray->size(); i++) {
        const NavMeshObstacleComponent& obstacle = obstacleArray->getComponentFromIndex(i);
        maxRadius = std::max(maxRadius, (obstacle.shape == NavObstacleShape::BOX ? 0.5f * std::sqrt(obstacle.size.x * obstacle.size.x + obstacle.size.z * obstacle.size.z)
                                                                                 : obstacle.radius) * scale);
    }
    auto crowd = std::make_unique<nav::NavCrowd>();
    if (!crowd->init(*surface.mesh, capacity, maxRadius))
        return false;
    surface.crowd = std::move(crowd);
    surface.warnedFilterFallback = false;
    surface.crowdGeneration = surface.mesh->getGeneration();
    surface.crowdCapacity = capacity;
    surface.crowdGrow = false;
    for (auto& entry : agents) {
        if (entry.second.surface == surface.entity && !entry.second.onGrid) {
            entry.second.placed = false;
            entry.second.crowdIndex = -1;
            entry.second.onLink = false;
        }
    }
    for (auto& obstacle : obstacles)
        obstacle.second.crowdSlots.erase(surface.entity);
    return true;
}

Entity NavigationSystem::Runtime::pickSurface(NavigationSystem& system, Scene* scene, Entity entity, const NavMeshAgentComponent& component,
                                              const Vector3& position) {
    if (component.surface != NULL_ENTITY) {
        if (scene->findComponent<NavMeshSurfaceComponent>(component.surface) || scene->findComponent<NavGridComponent>(component.surface))
            return component.surface;
        warnOnce(warned, "surface-ref-" + std::to_string(entity),
                 "NavMeshAgent '" + scene->getEntityName(entity) + "': its Surface has no NavMeshSurface or NavGrid");
        return NULL_ENTITY;
    }
    // the surface of its agent type nearest under it, else the NavGrid holding it
    Entity best = NULL_ENTITY;
    float bestDistance = std::numeric_limits<float>::max();
    for (Entity surface : surfacesOf(scene, component.agentType)) {
        nav::NavHit hit;
        const float reach = 2.0f * std::max(component.height, 1e-3f) * unitScaleOfSurface(scene, surface);
        // a 2D surface holds the agents on (or near) its plane only: its queries drop the depth
        const nav::NavFrame surfaceFrame = nav::NavBakeCollector::frameOf(scene, surface);
        if (surfaceFrame.plane == nav::NavPlane::XY && std::fabs(position.z - surfaceFrame.origin.z) > reach)
            continue;
        if (system.samplePositionOn(surface, position, reach, hit, (uint16_t)(component.areaMask & nav::ALL_AREAS)) && hit.distance < bestDistance) {
            best = surface;
            bestDistance = hit.distance;
        }
    }
    if (best != NULL_ENTITY)
        return best;
    std::vector<Entity> gridEntities;
    auto gridArray = scene->getComponentArray<NavGridComponent>();
    for (size_t i = 0; i < gridArray->size(); i++)
        gridEntities.push_back(gridArray->getEntity(i));
    std::sort(gridEntities.begin(), gridEntities.end());
    for (Entity grid : gridEntities) {
        const NavGridComponent& gridComponent = scene->getComponent<NavGridComponent>(grid);
        if (gridComponent.enabled && scene->isEntityActiveInHierarchy(grid) && system.gridContains(grid, position))
            return grid;
    }
    return NULL_ENTITY;
}

void NavigationSystem::Runtime::warnFilterFallback(Scene* scene, Surface& surface, Entity entity, int crowdIndex) {
    if (surface.warnedFilterFallback || !surface.crowd->isFilterFallback(crowdIndex))
        return;
    surface.warnedFilterFallback = true;
    Log::warn("Navigation: the crowd of '%s' has no free query filter (16, one per area mask and costs) for NavMeshAgent '%s': it "
              "uses one with its area mask and other costs, or every area",
              scene->getEntityName(surface.entity).c_str(), scene->getEntityName(entity).c_str());
}

void NavigationSystem::Runtime::syncAgents(NavigationSystem& system, Scene* scene) {
    for (Entity entity : sortedAgents(scene)) {
        NavMeshAgentComponent& component = scene->getComponent<NavMeshAgentComponent>(entity);
        Transform* transform = scene->findComponent<Transform>(entity);
        Agent& agent = agents[entity];
        agent.entity = entity;
        const bool active = component.enabled && transform && scene->isEntityActiveInHierarchy(entity);
        if (!active) {
            if (agent.placed) {
                auto surface = surfaces.find(agent.surface);
                if (surface != surfaces.end() && surface->second.crowd && agent.crowdIndex >= 0)
                    surface->second.crowd->removeAgent(agent.crowdIndex);
                auto grid = grids.find(agent.surface);
                if (grid != grids.end()) {
                    grid->second.reservations.release((uint32_t)entity);
                    for (uint32_t& holder : grid->second.occupancy) {
                        if (holder == (uint32_t)entity)
                            holder = 0;
                    }
                }
            }
            agent.placed = false;
            agent.crowdIndex = -1;
            component.isOnNavMesh = false;
            continue;
        }

        const bool surfaceGone = agent.surface != NULL_ENTITY && !scene->findComponent<NavMeshSurfaceComponent>(agent.surface) &&
                                 !scene->findComponent<NavGridComponent>(agent.surface);
        if (agent.surface == NULL_ENTITY || surfaceGone || (component.surface != NULL_ENTITY && component.surface != agent.surface)) {
            agent.surface = pickSurface(system, scene, entity, component, transform->worldPosition);
            agent.onGrid = agent.surface != NULL_ENTITY && scene->findComponent<NavGridComponent>(agent.surface) != nullptr;
            agent.placed = false;
            agent.crowdIndex = -1;
        }
        if (agent.surface == NULL_ENTITY) {
            component.isOnNavMesh = false;
            if (!agent.warnedOffMesh) {
                agent.warnedOffMesh = true;
                Log::warn("NavMeshAgent '%s' is not on a navmesh or a NavGrid: it does not move", scene->getEntityName(entity).c_str());
            }
            // ---- S76 agents: its destination fails, with why (no surface, not baked, off the mesh)
            if (agent.requested && !agent.failed) {
                agent.failed = true;
                component.pathPending = false;
                component.pathStatus = nav::PathStatus::Invalid;
                failPath(entity, component, classifyFailure(system, scene, entity, agent));
            }
            continue;
        }

        if (agent.onGrid) {
            nav::NavGridMap* map = system.getGridMap(agent.surface);
            if (!map)
                continue;
            Grid& grid = grids[agent.surface];
            const nav::NavFrame frame = gridFrame(scene, agent.surface);
            if (!agent.placed) {
                agent.placed = true;
                agent.planeZ = frame.planeZOf(transform->worldPosition);
                agent.previousPosition = agent.currentPosition = agent.writtenPosition = transform->worldPosition;
                agent.previousRotation = agent.currentRotation = agent.writtenRotation = transform->worldRotation;
                agent.hasPose = true;
                const nav::GridCell cell = map->cellAt(gridLocal(frame, transform->worldPosition));
                component.isOnNavMesh = map->contains(cell) && map->isWalkable(map->index(cell));
                if (component.isOnNavMesh)
                    grid.occupancy[(size_t)map->index(cell)] = (uint32_t)entity;
                else if (!agent.warnedOffMesh) {
                    agent.warnedOffMesh = true;
                    Log::warn("NavMeshAgent '%s' is not on a walkable cell of its NavGrid: it does not move", scene->getEntityName(entity).c_str());
                }
            } else if (component.driver != NavAgentDriver::NONE && component.updatePosition &&
                       transform->worldPosition != agent.writtenPosition) {
                // moved by a body or a script: the agent follows its transform
                agent.currentPosition = agent.writtenPosition = transform->worldPosition;
            }
            // a destination without a path asks the batch for one (spec R19)
            if (agent.requested && !agent.arrived && agent.gridCells.empty() && !agent.gridPending && component.isOnNavMesh) {
                const nav::GridCell start = map->cellAt(gridLocal(frame, agent.currentPosition));
                const nav::GridCell goal = map->cellAt(gridLocal(frame, agent.destination));
                const NavGridComponent& gridComponent = scene->getComponent<NavGridComponent>(agent.surface);
                Runtime::GridRequest request;
                request.agent = entity;
                request.grid = agent.surface;
                request.request.start = start;
                request.request.goal = goal;
                request.request.query.areaMask = (uint16_t)(component.areaMask & nav::ALL_AREAS);
                request.request.query.allowPartial = true;
                request.request.query.movement = gridComponent.movement;
                request.request.query.agent = (uint32_t)entity;
                request.request.query.reservations = &grid.reservations;
                request.request.query.reservationPenalty = std::max(1.0f, gridComponent.reservationPenalty);
                gridRequests.push_back(request);
                agent.gridPending = true;
                agent.gridGoal = goal;
                component.pathPending = true;
            }
            continue;
        }

        auto surfaceIt = surfaces.find(agent.surface);
        if (surfaceIt == surfaces.end())
            continue;
        Surface& surface = surfaceIt->second;
        if (!ensureCrowd(scene, surface)) {
            component.isOnNavMesh = false;
            // ---- S76 agents: its surface has no navmesh
            if (agent.requested && !agent.failed) {
                agent.failed = true;
                component.pathPending = false;
                component.pathStatus = nav::PathStatus::Invalid;
                failPath(entity, component, classifyFailure(system, scene, entity, agent));
            }
            continue;
        }
        const nav::NavFrame& frame = surface.frame;
        const float scale = unitScaleOfSurface(scene, agent.surface);
        const Vector3 offset = frame.up() * (component.baseOffset * scale);
        const nav::NavCrowdAgentParams params = agentParams(component, scale, agent.areaCosts);
        if (params.radius > surface.mesh->getHeader().config.agentRadius * 1.0001f && params.radius > agent.params.radius && agent.placed) {
            // a larger agent than the crowd was sized for: the crowd is made again next tick
            surface.crowdGrow = true;
        }
        if (!agent.placed) {
            const int index = surface.crowd->addAgent(frame.toNav(transform->worldPosition - offset), params);
            if (index < 0) {
                surface.crowdGrow = true;
                continue;
            }
            agent.placed = true;
            agent.crowdIndex = index;
            agent.params = params;
            warnFilterFallback(scene, surface, entity, index);
            agent.planeZ = frame.planeZOf(transform->worldPosition);
            agent.previousPosition = agent.currentPosition = agent.writtenPosition = transform->worldPosition;
            agent.previousRotation = agent.currentRotation = agent.writtenRotation = transform->worldRotation;
            agent.hasPose = true;
            agent.onLink = false;
            component.isOnNavMesh = surface.crowd->isOnMesh(index);
            if (!component.isOnNavMesh && !agent.warnedOffMesh) {
                agent.warnedOffMesh = true;
                Log::warn("NavMeshAgent '%s' is not on the navmesh: it does not move (move it onto the surface, or warp it)",
                          scene->getEntityName(entity).c_str());
            }
            if (agent.requested && !agent.arrived && component.isOnNavMesh &&
                !surface.crowd->requestMoveTarget(index, frame.toNav(agent.destination)) && !agent.failed) {
                // ---- S76 agents: the crowd refused the destination (R27)
                agent.failed = true;
                component.pathPending = false;
                component.pathStatus = nav::PathStatus::Invalid;
                failPath(entity, component, nav::PathFailure::EndOffMesh);
            }
            continue;
        }
        if (!sameParams(params, agent.params)) {
            surface.crowd->setParams(agent.crowdIndex, params);
            agent.params = params;
            warnFilterFallback(scene, surface, entity, agent.crowdIndex);
        }
        if (agent.onLink)
            continue;
        // a body or controller moved it, or a script moved the Transform: the crowd follows
        const bool followsTransform = component.driver == NavAgentDriver::RIGIDBODY || component.driver == NavAgentDriver::CHARACTER_CONTROLLER ||
                                      (component.driver == NavAgentDriver::TRANSFORM && component.updatePosition &&
                                       transform->worldPosition != agent.writtenPosition);
        if (followsTransform && component.isOnNavMesh) {
            surface.crowd->movePosition(agent.crowdIndex, frame.toNav(transform->worldPosition - offset));
            agent.currentPosition = transform->worldPosition;
        }
    }
}

namespace {

    // the yaw of a rotation about the frame's up axis, as Detour's boxes take it (nav space)
    float navYaw(const nav::NavFrame& frame, const Quaternion& rotation) {
        const Vector3 forward = frame.directionToNav(rotation * Vector3(0.0f, 0.0f, 1.0f));
        return std::atan2(forward.x, forward.z);
    }

    float angleBetween(float a, float b) {
        float d = std::fmod(std::fabs(a - b), 2.0f * PI);
        return d > PI ? 2.0f * PI - d : d;
    }

}

void NavigationSystem::Runtime::syncObstacles(NavigationSystem& system, Scene* scene, float dt) {
    for (Entity entity : sortedObstacles(scene)) {
        NavMeshObstacleComponent& component = scene->getComponent<NavMeshObstacleComponent>(entity);
        Transform* transform = scene->findComponent<Transform>(entity);
        Obstacle& obstacle = obstacles[entity];
        obstacle.entity = entity;
        const bool active = component.enabled && transform && scene->isEntityActiveInHierarchy(entity);
        const Vector3 scale = transform ? Vector3(std::fabs(transform->worldScale.x), std::fabs(transform->worldScale.y), std::fabs(transform->worldScale.z))
                                        : Vector3(1.0f);
        const Vector3 position = transform ? transform->modelMatrix * component.center : Vector3();
        const Vector3 velocity = obstacle.hasLast && dt > 0.0f ? (position - obstacle.lastPosition) / dt : Vector3();
        // Unity's carving stationarity: within Move Threshold of where it came to rest, for Time
        // To Stationary (spec S74 R13; sub-threshold jitter stays at rest)
        const float threshold = std::max(component.moveThreshold, 0.0f);
        if (!obstacle.hasLast || position.distance(obstacle.anchor) > threshold) {
            obstacle.anchor = position;
            obstacle.stationaryTime = 0.0f;
        } else {
            obstacle.stationaryTime += dt;
        }
        obstacle.lastPosition = position;
        obstacle.velocity = velocity;
        obstacle.hasLast = true;
        const bool stationary = obstacle.stationaryTime >= component.timeToStationary;

        for (auto& entry : surfaces) {
            Surface& surface = entry.second;
            nav::NavMesh* carving = surface.carvingMesh();
            const bool usable = active && carving && carving->isValid();
            const nav::NavFrame& frame = surface.frame;
            const Vector3 navPosition = frame.toNav(position);
            const bool carve = usable && component.carve && carving->isCarving();
            if (usable && component.carve && !carving->isCarving()) {
                warnOnce(warned, "carve-" + std::to_string(entity) + "-" + std::to_string(entry.first),
                         "NavMeshObstacle '" + scene->getEntityName(entity) + "' carves, but NavMeshSurface '" +
                             scene->getEntityName(entry.first) + "' has no Runtime Carving: it is avoided instead");
            }
            // carving: in the tile cache once stationary (or always), re-cut past the thresholds
            auto cut = obstacle.carves.find(entry.first);
            // a cut of a mesh that is gone, or that did not keep it
            if (cut != obstacle.carves.end() && (!carving || !carving->hasObstacle(cut->second.id))) {
                obstacle.carves.erase(cut);
                cut = obstacle.carves.end();
            }
            const bool wantCarve = carve && (!component.carveOnlyStationary || stationary);
            if (cut != obstacle.carves.end() && !wantCarve) {
                carving->removeObstacle(cut->second.id);
                obstacle.carves.erase(cut);
                cut = obstacle.carves.end();
            }
            if (wantCarve) {
                const float yaw = navYaw(frame, transform->worldRotation);
                bool changed = cut == obstacle.carves.end();
                if (!changed) {
                    const Cut& c = cut->second;
                    changed = position.distance(c.position) > threshold || c.shape != component.shape || c.center != component.center ||
                              c.size != component.size || c.radius != component.radius || c.height != component.height || c.scale != scale;
                    // a box's farthest corner moves r * angle (r: half its XZ diagonal); Detour
                    // turns boxes about the vertical only and has no turn for a cylinder
                    if (!changed && component.shape == NavObstacleShape::BOX) {
                        const float r = 0.5f * std::sqrt(component.size.x * scale.x * component.size.x * scale.x +
                                                         (frame.plane == nav::NavPlane::XY ? component.size.y * scale.y * component.size.y * scale.y
                                                                                      : component.size.z * scale.z * component.size.z * scale.z));
                        changed = r > 0.0f && angleBetween(yaw, c.yaw) > threshold / r;
                    }
                }
                if (changed) {
                    nav::NavObstacleDesc desc;
                    if (component.shape == NavObstacleShape::BOX) {
                        const Vector3 half = component.size * scale * 0.5f;
                        desc.shape = nav::NavObstacleDesc::Shape::Box;
                        desc.position = navPosition;
                        desc.halfExtents = frame.plane == nav::NavPlane::XY ? Vector3(half.x, 1e6f, half.y) : half;
                        desc.yRadians = yaw;
                    } else {
                        const float height = component.height * scale.y;
                        desc.shape = nav::NavObstacleDesc::Shape::Cylinder;
                        desc.position = navPosition - Vector3(0.0f, height * 0.5f, 0.0f);
                        desc.radius = component.radius * std::max(scale.x, scale.z);
                        desc.height = frame.plane == nav::NavPlane::XY ? 1e6f : height;
                    }
                    uint32_t id = 0;
                    if (cut != obstacle.carves.end()) {
                        id = cut->second.id;
                        carving->moveObstacle(id, desc);
                    } else {
                        id = carving->addObstacle(desc);
                        if (!id) {
                            warnOnce(warned, "carve-limit-" + std::to_string(entity) + "-" + std::to_string(entry.first),
                                     "NavMeshSurface '" + scene->getEntityName(entry.first) + "' holds its Max Carving Obstacles (" +
                                         std::to_string(carving->getHeader().maxObstacles) + "): '" + scene->getEntityName(entity) +
                                         "' is avoided instead of carved");
                        }
                    }
                    if (id) {
                        const int layers = carving->countTileLayers(desc);
                        if (layers > MAX_CUT_LAYERS) {
                            warnOnce(warned, "carve-large-" + std::to_string(entity) + "-" + std::to_string(entry.first),
                                     "NavMeshObstacle '" + scene->getEntityName(entity) + "' covers " + std::to_string(layers) +
                                         " tile layers of '" + scene->getEntityName(entry.first) + "' and is cut in " +
                                         std::to_string(MAX_CUT_LAYERS) + ": make it smaller or the tiles larger");
                        }
                        Cut& record = obstacle.carves[entry.first];
                        record.id = id;
                        record.position = position;
                        record.yaw = yaw;
                        record.shape = component.shape;
                        record.center = component.center;
                        record.size = component.size;
                        record.radius = component.radius;
                        record.height = component.height;
                        record.scale = scale;
                    }
                }
            }

            // avoided: a crowd agent where it is not carving now (spec R9)
            const bool avoid = active && surface.mesh && surface.mesh->isValid() && surface.crowd &&
                               obstacle.carves.find(entry.first) == obstacle.carves.end();
            auto slot = obstacle.crowdSlots.find(entry.first);
            if (!avoid) {
                if (slot != obstacle.crowdSlots.end()) {
                    if (surface.crowd)
                        surface.crowd->removeAgent(slot->second);
                    obstacle.crowdSlots.erase(slot);
                }
                continue;
            }
            nav::NavCrowdAgentParams params;
            params.obstacle = true;
            params.radius = (component.shape == NavObstacleShape::BOX ? 0.5f * std::sqrt(component.size.x * scale.x * component.size.x * scale.x +
                                                                                         (frame.plane == nav::NavPlane::XY ? component.size.y * scale.y * component.size.y * scale.y
                                                                                                                       : component.size.z * scale.z * component.size.z * scale.z))
                                                                      : component.radius * std::max(scale.x, scale.z));
            params.height = component.shape == NavObstacleShape::BOX ? component.size.y * scale.y : component.height * scale.y;
            if (slot == obstacle.crowdSlots.end()) {
                const int index = surface.crowd->addAgent(navPosition, params);
                if (index < 0) {
                    surface.crowdGrow = true;
                    continue;
                }
                slot = obstacle.crowdSlots.emplace(entry.first, index).first;
            } else if (!sameParams(params, surface.crowd->getParams(slot->second))) {
                surface.crowd->setParams(slot->second, params);
            }
            surface.crowd->setObstacleState(slot->second, navPosition, frame.directionToNav(velocity));
        }
    }
    (void)system;
}

namespace {

    bool linkMoved(const std::vector<nav::NavLinkInput>& a, const std::vector<nav::NavLinkInput>& b, float tolerance) {
        if (a.size() != b.size())
            return true;
        for (size_t i = 0; i < a.size(); i++) {
            const nav::NavLinkInput& x = a[i];
            const nav::NavLinkInput& y = b[i];
            if (Vector3(x.start[0], x.start[1], x.start[2]).distance(Vector3(y.start[0], y.start[1], y.start[2])) > tolerance ||
                Vector3(x.end[0], x.end[1], x.end[2]).distance(Vector3(y.end[0], y.end[1], y.end[2])) > tolerance ||
                x.bidirectional != y.bidirectional || x.area != y.area || x.polyArea != y.polyArea || x.radius != y.radius)
                return true;
        }
        return false;
    }

}

void NavigationSystem::Runtime::syncLinks(Scene* scene) {
    auto array = scene->getComponentArray<NavMeshLinkComponent>();
    for (size_t i = 0; i < array->size(); i++) {
        // Auto Update Positions (Unity's NavMeshLink.autoUpdate, spec S74 R10); without it a
        // moved link stays where it was baked
        const NavMeshLinkComponent& link = array->getComponentFromIndex(i);
        if (!link.autoUpdatePosition || !link.enabled)
            continue;
        const Entity entity = array->getEntity(i);
        if (!scene->isEntityActiveInHierarchy(entity))
            continue;
        for (auto& entry : surfaces) {
            nav::NavMesh* mesh = entry.second.mesh.get();
            if (!mesh || !mesh->isValid())
                continue;
            LinkTrack& track = links[{entity, entry.first}];
            if (track.generation != mesh->getGeneration()) {
                // what the mesh holds of the link: its baked connections (none: not on this surface)
                track.generation = mesh->getGeneration();
                track.refused.clear();
                mesh->getLinkConnections((uint32_t)entity, track.applied);
            }
            if (track.applied.empty())
                continue;
            const nav::NavMeshHeader& header = mesh->getHeader();
            linkCosts = header.linkAreaCosts;
            connections.clear();
            nav::NavBakeCollector::linkConnections(scene, entity, entry.second.frame, header.config.agentRadius, &linkCosts, connections);
            if (linkCosts.size() > header.linkAreaCosts.size()) {
                // a cost override the bake did not see has no cost area in this mesh
                const int known = nav::FIRST_LINK_COST_AREA + (int)header.linkAreaCosts.size();
                for (nav::NavLinkInput& connection : connections) {
                    if (connection.polyArea >= known)
                        connection.polyArea = connection.area;
                }
                warnOnce(warned, "link-cost-" + std::to_string(entity) + "-" + std::to_string(entry.first),
                         "NavMeshLink '" + scene->getEntityName(entity) + "' has a cost NavMeshSurface '" + scene->getEntityName(entry.first) +
                             "' was not baked with: it uses its area's cost until the surface is rebaked");
            }
            // moved more than half a voxel, or its flags, area, cost or connections changed
            const float tolerance = 0.5f * header.config.cellSize;
            if (!linkMoved(track.applied, connections, tolerance))
                continue;
            if (!track.refused.empty() && !linkMoved(track.refused, connections, tolerance))
                continue;
            // a carving surface rebuilds the touched tiles within the carving budget
            mesh->setDeferCarvedBuilds(true);
            std::string error;
            if (mesh->updateLink((uint32_t)entity, connections, error)) {
                track.applied = connections;
                track.refused.clear();
            } else {
                track.refused = connections;
                warnOnce(warned, "link-tile-" + std::to_string(entity) + "-" + std::to_string(entry.first),
                         "NavMeshLink '" + scene->getEntityName(entity) + "' left its baked tile on NavMeshSurface '" +
                             scene->getEntityName(entry.first) + "': turn on Runtime Carving or rebake");
            }
        }
    }
}

void NavigationSystem::Runtime::solveGrids(NavigationSystem& system, Scene* scene, uint32_t tick) {
    // edited cells send the agents whose path crosses them back to the batch (spec R20)
    for (auto& entry : grids) {
        NavGridComponent* component = scene->findComponent<NavGridComponent>(entry.first);
        if (!component || !component->map)
            continue;
        nav::NavGridMap& map = *component->map;
        if (map.getRevision() == entry.second.mapRevision)
            continue;
        entry.second.mapRevision = map.getRevision();
        const std::vector<int> edited = map.takeEditedCells();
        if (edited.empty())
            continue;
        for (auto& agentEntry : agents) {
            Agent& agent = agentEntry.second;
            if (agent.surface != entry.first || !agent.onGrid || agent.gridCells.empty())
                continue;
            for (size_t i = agent.gridNext; i < agent.gridCells.size(); i++) {
                if (std::binary_search(edited.begin(), edited.end(), map.index(agent.gridCells[i]))) {
                    agent.gridCells.clear();
                    agent.gridNext = 0;
                    break;
                }
            }
        }
    }
    if (gridRequests.empty())
        return;

    // at most maxGridSolvesPerTick a tick, the rest the next one, in request order
    const size_t limit = (size_t)std::max(1, nav::getSettings().maxGridSolvesPerTick);
    std::vector<GridRequest> now(gridRequests.begin(), gridRequests.begin() + (std::ptrdiff_t)std::min(limit, gridRequests.size()));
    gridRequests.erase(gridRequests.begin(), gridRequests.begin() + (std::ptrdiff_t)now.size());
    std::map<Entity, std::vector<size_t>> byGrid;
    for (size_t i = 0; i < now.size(); i++)
        byGrid[now[i].grid].push_back(i);
    std::vector<nav::GridPath> results(now.size());
    for (auto& entry : byGrid) {
        nav::NavGridMap* map = system.getGridMap(entry.first);
        if (!map)
            continue;
        std::vector<nav::GridRequest> requests;
        for (size_t i : entry.second) {
            nav::GridRequest request = now[i].request;
            request.query.tick = tick;
            requests.push_back(request);
        }
        const nav::NavFilter filter = nav::NavFilter::fromSettings(nav::ALL_AREAS);
        std::vector<nav::GridPath> paths;
        JE_PROFILE_SCOPE("Nav.GridSolve");
        solveGridBatch(*map, requests, filter.areaCosts, grids[entry.first].pool, paths);
        for (size_t k = 0; k < entry.second.size(); k++)
            results[entry.second[k]] = std::move(paths[k]);
    }
    for (size_t i = 0; i < now.size(); i++) {
        auto found = agents.find(now[i].agent);
        NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(now[i].agent);
        if (found == agents.end() || !component || !found->second.gridPending)
            continue;
        Agent& agent = found->second;
        agent.gridPending = false;
        component->pathPending = false;
        nav::GridPath& path = results[i];
        component->pathStatus = path.status;
        if (path.status == nav::PathStatus::Invalid || path.cells.empty()) {
            agent.gridCells.clear();
            if (!agent.failed) {
                agent.failed = true;
                failPath(now[i].agent, *component, path.failure);
            }
            continue;
        }
        if (path.status == nav::PathStatus::Partial && !agent.failed) {
            agent.failed = true;
            failPath(now[i].agent, *component, path.failure);
        } else if (path.status == nav::PathStatus::Complete) {
            component->lastPathFailure = nav::PathFailure::None;
        }
        agent.gridCells = std::move(path.cells);
        agent.gridNext = agent.gridCells.size() > 1 ? 1 : 0;
        agent.gridWait = 0.0f;
    }
}

int NavigationSystem::Runtime::updateCarving(NavigationSystem& system, Scene* scene, double ceilingMs) {
    // a count of tile builds per surface and tick, so the tick a cut lands on is the same on
    // every machine (spec S74 R14); the wall-clock ceiling only guards against a slow one
    const int perTick = nav::getSettings().effectiveCarveTilesPerTick();
    int total = 0;
    std::vector<Entity> promoted;
    for (auto& entry : surfaces) {
        Surface& surface = entry.second;
        nav::NavCarveBudget budget;
        budget.maxTileBuilds = perTick;
        budget.ceilingMs = ceilingMs;
        bool upToDate = true;
        int used = 0;
        if (surface.mesh && surface.mesh->isCarving()) {
            int built = 0;
            surface.mesh->updateCarving(budget, upToDate, built);
            used += built;
        }
        // a staged mesh takes what is left, at least one build a tick (spec S74 D2)
        if (surface.staging && surface.staging->isCarving()) {
            budget.maxTileBuilds = std::max(1, perTick - used);
            int built = 0;
            surface.staging->updateCarving(budget, upToDate, built);
            used += built;
        }
        total += used;
        if (!surface.pendingResult)
            continue;
        // the bake is reported once its carved tiles are built: a staged mesh goes into service
        if (surface.staging) {
            if (!surface.staging->isComplete())
                continue;
            surface.mesh = std::move(surface.staging);
            releaseCrowd(entry.first, surface);
            promoted.push_back(entry.first);
        } else if (surface.mesh && !surface.mesh->isComplete()) {
            continue;
        }
        std::unique_ptr<NavBakeResult> result = std::move(surface.pendingResult);
        if (surface.mesh)
            result->polys = surface.mesh->getPolyCount();
        surface.lastResult = std::move(result);
        events.push_back(Event{entry.first, EventType::BakeCompleted});
    }
    // S76 R14: a staged navmesh gets the runtime overrides as it goes into service; after the
    // loop, since the area sync can reset crowds
    for (Entity entity : promoted)
        system.onAreaMeshReplaced(entity);
    (void)scene;
    return total;
}

void NavigationSystem::Runtime::stepCrowds(Scene* scene, float dt) {
    for (auto& entry : surfaces) {
        Surface& surface = entry.second;
        if (!surface.crowd || surface.crowd->getAgentCount() == 0)
            continue;
        nav::NavCrowd& crowd = *surface.crowd;
        const float scale = unitScaleOfSurface(scene, entry.first);
        // each crowd slot's agent (NULL_ENTITY: an obstacle or free)
        std::vector<Entity>& byIndex = crowdOwners;
        byIndex.assign((size_t)crowd.getCapacity(), NULL_ENTITY);
        // the speed each agent may have this step: auto braking (spec R12), isStopped
        for (auto& agentEntry : agents) {
            Agent& agent = agentEntry.second;
            if (agent.surface != entry.first || !agent.placed || agent.onGrid || agent.crowdIndex < 0 ||
                agent.crowdIndex >= crowd.getCapacity())
                continue;
            byIndex[(size_t)agent.crowdIndex] = agentEntry.first;
            NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(agentEntry.first);
            if (!component)
                continue;
            nav::NavCrowdAgentParams params = agent.params;
            if (component->isStopped) {
                params.maxSpeed = 0.0f;
            } else if (component->autoBraking && agent.requested && !agent.arrived && crowd.getTargetState(agent.crowdIndex) == nav::NavCrowdTarget::Valid &&
                       crowd.getPathState(agent.crowdIndex) != nav::NavCrowdPath::Truncated) {
                // (a truncated corridor's end is not where it stops: dtCrowd extends it)
                bool reachedEnd = false;
                float remaining = crowd.getSteeringDistance(agent.crowdIndex, reachedEnd);
                const float accel = std::max(params.maxAcceleration, 1e-4f);
                // braking at half the acceleration (the velocity follows within the acceleration)
                const float brakeDistance = params.maxSpeed * params.maxSpeed / accel;
                if (!reachedEnd && remaining <= brakeDistance)
                    remaining = crowd.getRemainingDistance(agent.crowdIndex, reachedEnd);
                if (reachedEnd) {
                    const float stop = std::max(component->stoppingDistance, MIN_STOPPING_DISTANCE) * scale;
                    const float left = std::max(0.0f, remaining - stop);
                    // decelerate to stop at the stopping distance: v = sqrt(a d) (a constant a / 2), then
                    // the last centimetres closed by an eighth per tick, so the speed at the stop is
                    // under 0.05 m/s and it never passes it
                    const float allowed = std::min(std::sqrt(accel * left), dt > 0.0f ? left / (BRAKE_FINAL_TICKS * dt) : left);
                    // dtCrowd scales the speed down within two radii of the end itself (distance / 2r):
                    // asked for allowed / scale, it moves at `allowed` (else the two slow-downs
                    // compound and it creeps towards the stop without reaching it)
                    const float slowDown = params.radius * 2.0f;
                    const float crowdScale = slowDown > 0.0f ? std::min(1.0f, remaining / slowDown) : 1.0f;
                    params.maxSpeed = std::min(params.maxSpeed, allowed / std::max(crowdScale, 1e-3f));
                }
            }
            if (params.maxSpeed != crowd.getParams(agent.crowdIndex).maxSpeed)
                crowd.setParams(agent.crowdIndex, params);
            // ---- S76 agents: a script's velocity for this tick (root motion, R22): along its path
            // after the step, else steered by the crowd for the tick
            if (agent.velocityOverride) {
                agent.velocityOverride = false;
                const Vector3 velocity = surface.frame.directionToNav(agent.overrideVelocity);
                const nav::NavCrowdTarget target = crowd.getTargetState(agent.crowdIndex);
                if (agent.requested && !agent.arrived && (target == nav::NavCrowdTarget::Valid || target == nav::NavCrowdTarget::Pending)) {
                    crowd.overrideVelocity(agent.crowdIndex, velocity, dt);
                } else if (!agent.onLink) {
                    crowd.requestMoveVelocity(agent.crowdIndex, velocity);
                    velocityRequests.push_back(agent.crowdIndex);
                }
            }
        }

        // links reached take the agents off the crowd's steering (their own traversal)
        linkEntries.clear();
        float lookahead = 0.0f;
        for (size_t index = 0; index < byIndex.size(); index++) {
            if (byIndex[index] != NULL_ENTITY)
                lookahead = std::max(lookahead, crowd.getParams((int)index).maxSpeed * dt);
        }
        crowd.takeOffMeshLinks(lookahead, linkEntries);
        for (const nav::NavLinkEntry& link : linkEntries) {
            const Entity owner = link.agent >= 0 && (size_t)link.agent < byIndex.size() ? byIndex[(size_t)link.agent] : NULL_ENTITY;
            if (owner == NULL_ENTITY)
                continue;
            Agent& agent = agents[owner];
            NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(owner);
            agent.onLink = true;
            agent.linkByDetour = false;
            agent.linkFrom = crowd.getPosition(link.agent);
            agent.linkStart = link.start;
            agent.linkEnd = link.end;
            agent.linkTravelled = 0.0f;
            agent.link = (Entity)link.userId;
            agent.linkWaiting = component && !component->autoTraverseOffMeshLink;
            if (component)
                component->isOnOffMeshLink = true;
            events.push_back(Event{owner, EventType::LinkStart});
        }

        {
            JE_PROFILE_SCOPE("Nav.Crowd");
            crowd.update(dt);
        }
        // ---- S76 agents: a velocity request lasts one tick
        for (int index : velocityRequests)
            crowd.resetMoveTarget(index);
        velocityRequests.clear();

        detourLinks.clear();
        crowd.takeDetourTraversals(detourLinks);
        for (int index : detourLinks) {
            const Entity owner = index >= 0 && (size_t)index < byIndex.size() ? byIndex[(size_t)index] : NULL_ENTITY;
            if (owner == NULL_ENTITY)
                continue;
            Agent& agent = agents[owner];
            agent.onLink = true;
            agent.linkByDetour = true;
            if (NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(owner))
                component->isOnOffMeshLink = true;
            events.push_back(Event{owner, EventType::LinkStart});
        }
    }
}

void NavigationSystem::Runtime::moveGridAgent(NavigationSystem& system, Scene* scene, Agent& agent, NavMeshAgentComponent& component, float dt,
                                              uint32_t tick) {
    nav::NavGridMap* map = system.getGridMap(agent.surface);
    const NavGridComponent* gridComponent = scene->findComponent<NavGridComponent>(agent.surface);
    if (!map || !gridComponent || !component.isOnNavMesh)
        return;
    Grid& grid = grids[agent.surface];
    const nav::NavFrame frame = gridFrame(scene, agent.surface);
    const uint32_t self = (uint32_t)agent.entity;
    const float speed = std::max(component.speed, 0.0f);
    const float accel = std::max(component.acceleration, 1e-4f);
    Vector3 position = agent.currentPosition;
    auto worldOf = [&](nav::GridCell cell) { return gridWorld(frame, map->cellCenter(cell), map->getHeight(cell), agent.planeZ); };

    float remaining = 0.0f;
    Vector3 desired;
    if (agent.requested && !agent.arrived && !agent.gridCells.empty() && agent.gridNext < agent.gridCells.size()) {
        const nav::GridCell target = agent.gridCells[agent.gridNext];
        const int targetIndex = map->index(target);
        const uint32_t holder = grid.occupancy[(size_t)targetIndex];
        // the remaining path, cell centre to cell centre
        Vector3 previous = position;
        for (size_t i = agent.gridNext; i < agent.gridCells.size(); i++) {
            const Vector3 next = worldOf(agent.gridCells[i]);
            remaining += previous.distance(next);
            previous = next;
        }
        if (holder != 0 && holder != self) {
            // another agent holds the cell: wait, then plan around it
            agent.gridWait += dt;
            if (agent.gridWait >= GRID_WAIT_SECONDS && component.autoRepath) {
                agent.gridCells.clear();
                agent.gridNext = 0;
                agent.gridWait = 0.0f;
            }
        } else {
            agent.gridWait = 0.0f;
            grid.occupancy[(size_t)targetIndex] = self;
            const Vector3 goal = worldOf(target);
            Vector3 toGoal = goal - position;
            const float distance = toGoal.length();
            float maxSpeed = component.isStopped ? 0.0f : speed;
            if (component.autoBraking && agent.gridNext + 1 == agent.gridCells.size()) {
                const float stop = std::max(component.stoppingDistance, MIN_STOPPING_DISTANCE);
                maxSpeed = std::min(maxSpeed, std::sqrt(2.0f * accel * std::max(0.0f, remaining - stop)));
            }
            if (distance > 1e-6f)
                desired = toGoal * (std::min(maxSpeed, distance / std::max(dt, 1e-6f)) / distance);
        }
    }
    // the velocity follows the desired one within the acceleration; a script's velocity (S76 R22)
    // is this tick's as given
    if (agent.velocityOverride) {
        agent.velocityOverride = false;
        agent.gridVelocity = agent.overrideVelocity;
    } else {
        Vector3 change = desired - agent.gridVelocity;
        const float maxChange = accel * dt;
        if (change.length() > maxChange)
            change = change * (maxChange / change.length());
        agent.gridVelocity += change;
    }
    position += agent.gridVelocity * dt;

    if (!agent.gridCells.empty() && agent.gridNext < agent.gridCells.size()) {
        const nav::GridCell target = agent.gridCells[agent.gridNext];
        if (position.distance(worldOf(target)) <= std::max(1e-3f, 0.05f * map->getCellSize())) {
            // reached the cell: the one behind is free again
            const nav::GridCell behind = agent.gridCells[agent.gridNext - (agent.gridNext > 0 ? 1 : 0)];
            if (behind != target && grid.occupancy[(size_t)map->index(behind)] == self)
                grid.occupancy[(size_t)map->index(behind)] = 0;
            agent.gridNext++;
        }
        // the cells ahead within the lookahead are reserved until then (spec R18)
        const float step = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : dt;
        const uint32_t lookaheadTicks = (uint32_t)std::max(1.0f, std::ceil(gridComponent->reservationLookahead / std::max(step, 1e-4f)));
        const size_t ahead = (size_t)std::ceil(speed * gridComponent->reservationLookahead / std::max(map->getCellSize(), 1e-4f)) + 1;
        std::vector<int>& cells = lookahead;
        cells.clear();
        for (size_t i = agent.gridNext > 0 ? agent.gridNext - 1 : 0; i < agent.gridCells.size() && cells.size() <= ahead; i++)
            cells.push_back(map->index(agent.gridCells[i]));
        grid.reservations.reserve(self, cells, tick + lookaheadTicks);
    }

    component.remainingDistance = remaining;
    component.velocity = agent.gridVelocity;
    component.desiredVelocity = desired;
    component.nextPosition = position;
    const float stop = std::max(component.stoppingDistance, MIN_STOPPING_DISTANCE);
    if (agent.requested && !agent.arrived && !agent.gridCells.empty() &&
        (agent.gridNext >= agent.gridCells.size() || (agent.gridNext + 1 == agent.gridCells.size() && remaining <= stop)) &&
        component.pathStatus == nav::PathStatus::Complete) {
        agent.arrived = true;
        agent.gridVelocity = Vector3();
        component.velocity = Vector3();
        grid.reservations.release(self);
        events.push_back(Event{agent.entity, EventType::DestinationReached});
    }
    agent.previousPosition = agent.currentPosition;
    agent.currentPosition = position;
}

void NavigationSystem::Runtime::writeBack(NavigationSystem& system, Scene* scene, float dt, uint32_t tick) {
    PhysicsSystem* physics = scene->getSystem<PhysicsSystem>().get();
    for (Entity entity : sortedAgents(scene)) {
        auto found = agents.find(entity);
        if (found == agents.end() || !found->second.placed)
            continue;
        Agent& agent = found->second;
        NavMeshAgentComponent& component = scene->getComponent<NavMeshAgentComponent>(entity);
        Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform)
            continue;
        Vector3 worldVelocity;
        Vector3 up(0.0f, 1.0f, 0.0f);
        Vector3 forwardAxis(0.0f, 0.0f, 1.0f);

        if (agent.onGrid) {
            const nav::NavFrame frame = gridFrame(scene, agent.surface);
            up = frame.up();
            forwardAxis = frame.plane == nav::NavPlane::XY ? Vector3(1.0f, 0.0f, 0.0f) : Vector3(0.0f, 0.0f, 1.0f);
            moveGridAgent(system, scene, agent, component, dt, tick);
            worldVelocity = component.velocity;
            // ---- S76 agents
            if (component.stuckDetection)
                watchStuck(system, entity, agent, component, dt, 1.0f);
            else if (agent.stuckAnchored)
                stopWatchingStuck(agent, component);
        } else {
            auto surfaceIt = surfaces.find(agent.surface);
            if (surfaceIt == surfaces.end() || !surfaceIt->second.crowd)
                continue;
            Surface& surface = surfaceIt->second;
            nav::NavCrowd& crowd = *surface.crowd;
            const nav::NavFrame& frame = surface.frame;
            const float scale = unitScaleOfSurface(scene, agent.surface);
            up = frame.up();
            forwardAxis = frame.plane == nav::NavPlane::XY ? Vector3(1.0f, 0.0f, 0.0f) : Vector3(0.0f, 0.0f, 1.0f);
            const int index = agent.crowdIndex;

            // its own link traversal: linear at its speed, start then end (spec R7)
            if (agent.onLink && !agent.linkByDetour && !agent.linkWaiting) {
                const float speed = std::max(component.speed, 1e-3f) * scale;
                const float first = agent.linkFrom.distance(agent.linkStart);
                const float second = agent.linkStart.distance(agent.linkEnd);
                agent.linkTravelled += speed * dt;
                Vector3 position;
                Vector3 velocity;
                if (agent.linkTravelled < first) {
                    position = agent.linkFrom.lerpUnclamped(agent.linkStart, agent.linkTravelled / std::max(first, 1e-6f));
                    velocity = (agent.linkStart - agent.linkFrom) * (speed / std::max(first, 1e-6f));
                } else if (agent.linkTravelled < first + second) {
                    position = agent.linkStart.lerpUnclamped(agent.linkEnd, (agent.linkTravelled - first) / std::max(second, 1e-6f));
                    velocity = (agent.linkEnd - agent.linkStart) * (speed / std::max(second, 1e-6f));
                } else {
                    position = agent.linkEnd;
                }
                if (agent.linkTravelled >= first + second) {
                    crowd.completeOffMeshLink(index, agent.linkEnd);
                    agent.onLink = false;
                    component.isOnOffMeshLink = false;
                    events.push_back(Event{entity, EventType::LinkEnd});
                } else {
                    crowd.setLinkPosition(index, position, velocity);
                }
            } else if (agent.onLink && agent.linkByDetour && !crowd.isTraversingLink(index)) {
                agent.onLink = false;
                agent.linkByDetour = false;
                component.isOnOffMeshLink = false;
                events.push_back(Event{entity, EventType::LinkEnd});
            }

            // the path's state and its events (spec R12), read from dtCrowd's corridor: no path
            // search runs for an agent (spec S74 R6)
            const nav::NavCrowdTarget target = crowd.getTargetState(index);
            if (agent.requested && !agent.arrived) {
                if (target == nav::NavCrowdTarget::Pending) {
                    // dtCrowd extending a truncated or partial corridor near its end keeps the
                    // path; a replan of an invalid corridor is a repath (spec S74 R8)
                    const bool extension = agent.crowdPath != nav::NavCrowdPath::Complete && agent.corridorPolys < EXTENSION_POLYS;
                    if (!agent.wasPending && !component.autoRepath && !extension) {
                        // a repath without autoRepath: the path is dropped
                        crowd.resetMoveTarget(index);
                        component.hasPath = false;
                        component.pathStatus = nav::PathStatus::Invalid;
                        failPath(entity, component, classifyFailure(system, scene, entity, agent));
                        agent.requested = false;
                    }
                    component.pathPending = agent.requested;
                    agent.wasPending = agent.requested;
                } else if (target == nav::NavCrowdTarget::Valid) {
                    component.pathPending = false;
                    const nav::NavCrowdPath state = crowd.getPathState(index);
                    // a new corridor (a plan that landed, or one dtCrowd's quick search finished
                    // within a step) is read again
                    const bool changed = agent.wasPending || state != agent.crowdPath;
                    agent.crowdPath = state;
                    agent.corridorPolys = crowd.getCorridorSize(index);
                    if (changed) {
                        agent.wasPending = false;
                        // a truncated corridor is the start of a Complete path; Partial: no path
                        // reaches the destination, onPathFailed once per destination
                        component.pathStatus = agent.crowdPath == nav::NavCrowdPath::Partial ? nav::PathStatus::Partial : nav::PathStatus::Complete;
                        if (component.pathStatus != nav::PathStatus::Complete && !agent.failed) {
                            agent.failed = true;
                            failPath(entity, component, classifyFailure(system, scene, entity, agent));
                        } else if (component.pathStatus == nav::PathStatus::Complete) {
                            component.lastPathFailure = nav::PathFailure::None;
                        }
                    }
                } else if (target == nav::NavCrowdTarget::Failed) {
                    component.pathPending = false;
                    component.pathStatus = nav::PathStatus::Invalid;
                    agent.wasPending = false;
                    if (!agent.failed) {
                        agent.failed = true;
                        failPath(entity, component, classifyFailure(system, scene, entity, agent));
                    }
                }
            }

            // arrival: within the stopping distance of the destination, once (spec R12); only a
            // corridor that ends in the destination's polygon arrives (spec S74 R7: the end of a
            // Partial path is not the destination)
            if (agent.requested && !agent.arrived && target == nav::NavCrowdTarget::Valid && !agent.onLink) {
                bool reachedEnd = false;
                // along the crowd's corners, the rest as the crow flies (no corridor walk per tick)
                const float remaining = crowd.getSteeringRemaining(index, reachedEnd);
                component.remainingDistance = remaining;
                const float stop = std::max(component.stoppingDistance, MIN_STOPPING_DISTANCE) * scale;
                if (agent.crowdPath == nav::NavCrowdPath::Complete && reachedEnd &&
                    remaining <= stop + (component.autoBraking ? ARRIVAL_TOLERANCE * scale : 0.0f)) {
                    agent.arrived = true;
                    crowd.resetMoveTarget(index);
                    crowd.setVelocity(index, Vector3());
                    component.remainingDistance = remaining;
                    events.push_back(Event{entity, EventType::DestinationReached});
                }
            }

            component.isOnNavMesh = crowd.isOnMesh(index) || agent.onLink;
            const Vector3 navPosition = crowd.getPosition(index);
            worldVelocity = frame.directionToWorld(crowd.getVelocity(index));
            component.velocity = worldVelocity;
            component.desiredVelocity = frame.directionToWorld(crowd.getDesiredVelocity(index));
            component.nextPosition = frame.toWorld(navPosition, agent.planeZ) + up * (component.baseOffset * scale);
            agent.previousPosition = agent.currentPosition;
            agent.currentPosition = component.nextPosition;
            // ---- S76 agents: the watchdog; turned off, it lets go of its anchor once
            if (component.stuckDetection)
                watchStuck(system, entity, agent, component, dt, scale);
            else if (agent.stuckAnchored)
                stopWatchingStuck(agent, component);
        }

        // the driver moves the GameObject (spec R11)
        if (!component.updatePosition && component.driver == NavAgentDriver::TRANSFORM)
            continue;
        Quaternion rotation = transform->worldRotation;
        if (component.updateRotation && worldVelocity.length() > 1e-3f && component.driver != NavAgentDriver::NONE &&
            component.driver != NavAgentDriver::RIGIDBODY)
            rotation = turnTowards(transform->worldRotation, up, forwardAxis, worldVelocity, component.angularSpeed * dt);
        agent.previousRotation = agent.currentRotation;
        agent.currentRotation = rotation;
        switch (component.driver) {
            case NavAgentDriver::TRANSFORM:
                physics->writeTransformWorldPose(entity, agent.currentPosition, rotation);
                agent.writtenPosition = transform->worldPosition;
                agent.writtenRotation = transform->worldRotation;
                break;
            case NavAgentDriver::RIGIDBODY:
#ifdef JASPERENGINE_PHYSICS_3D
                if (scene->findComponent<RigidbodyComponent>(entity)) {
                    Rigidbody(scene, entity).setLinearVelocity(worldVelocity);
                    break;
                }
#endif
#ifdef JASPERENGINE_PHYSICS_2D
                if (scene->findComponent<Rigidbody2DComponent>(entity)) {
                    Rigidbody2D(scene, entity).setLinearVelocity(Vector2(worldVelocity.x, worldVelocity.y));
                    break;
                }
#endif
                warnOnce(warned, "rigidbody-" + std::to_string(entity),
                         "NavMeshAgent '" + scene->getEntityName(entity) + "' drives a Rigidbody, but has none");
                break;
            case NavAgentDriver::CHARACTER_CONTROLLER:
#ifdef JASPERENGINE_PHYSICS_3D
                if (scene->findComponent<CharacterControllerComponent>(entity)) {
                    CharacterController(scene, entity).simpleMove(worldVelocity);
                    physics->writeTransformWorldPose(entity, transform->worldPosition, rotation);
                    break;
                }
#endif
#ifdef JASPERENGINE_PHYSICS_2D
                if (scene->findComponent<CharacterController2DComponent>(entity)) {
                    CharacterController2D(scene, entity).simpleMove(Vector2(worldVelocity.x, worldVelocity.y));
                    break;
                }
#endif
                warnOnce(warned, "controller-" + std::to_string(entity),
                         "NavMeshAgent '" + scene->getEntityName(entity) + "' drives a CharacterController, but has none");
                break;
            case NavAgentDriver::NONE:
                break;
        }
    }
}

void NavigationSystem::Runtime::dispatch(Scene* scene) {
    if (events.empty())
        return;
    // after the step, in entity order (stable within an entity): a callback may call any
    // navigation API, and the events it causes fire in the next dispatch
    // (the two buffers swap, so a tick allocates nothing)
    std::vector<Event>& batch = dispatching;
    batch.clear();
    batch.swap(events);
    for (size_t i = 0; i < batch.size(); i++)
        batch[i].sequence = (uint32_t)i;
    std::sort(batch.begin(), batch.end(), [](const Event& a, const Event& b) {
        return a.entity != b.entity ? a.entity < b.entity : a.sequence < b.sequence;
    });
    for (const Event& event : batch) {
        if (event.type == EventType::BakeCompleted) {
            if (NavMeshSurfaceComponent* surface = scene->findComponent<NavMeshSurfaceComponent>(event.entity))
                surface->onBakeCompleted.call(NavMeshSurface(scene, event.entity));
            continue;
        }
        NavMeshAgentComponent* agent = scene->findComponent<NavMeshAgentComponent>(event.entity);
        if (!agent)
            continue;
        switch (event.type) {
            case EventType::DestinationReached: agent->onDestinationReached.call(NavMeshAgent(scene, event.entity)); break;
            case EventType::PathFailed: agent->onPathFailed.call(NavMeshAgent(scene, event.entity), (nav::PathFailure)event.detail); break;
            case EventType::LinkStart: agent->onOffMeshLinkStart.call(NavMeshAgent(scene, event.entity)); break;
            case EventType::LinkEnd: agent->onOffMeshLinkEnd.call(NavMeshAgent(scene, event.entity)); break;
            case EventType::BakeCompleted: break;
            case EventType::Stuck: agent->onStuck.call(NavMeshAgent(scene, event.entity)); break;
        }
    }
}

// ---------------------------------------------------------------- S76 areas

nav::NavMesh* NavigationSystem::editableNavMesh(Entity surface) {
    if (!surfaceComponent(scene, surface))
        return nullptr;
    getNavMesh(surface);
    auto found = rt().surfaces.find(surface);
    return found != runtime->surfaces.end() ? found->second.mesh.get() : nullptr;
}

bool NavigationSystem::hasAreaCrowd(Entity surface) const {
    if (!runtime)
        return false;
    auto found = runtime->surfaces.find(surface);
    return found != runtime->surfaces.end() && found->second.crowd && found->second.crowd->getAgentCount() > 0;
}

bool NavigationSystem::isLinkOccupied(Entity link) const {
    if (!runtime)
        return false;
    for (const auto& entry : runtime->agents) {
        if (entry.second.placed && entry.second.onLink && entry.second.link == link)
            return true;
    }
    return false;
}

Vector3 NavigationSystem::getObstacleVelocity(Entity obstacle) const {
    if (!runtime)
        return Vector3();
    auto found = runtime->obstacles.find(obstacle);
    return found != runtime->obstacles.end() ? found->second.velocity : Vector3();
}

bool NavigationSystem::updateLink(Entity link) {
    const NavMeshLinkComponent* component = scene->findComponent<NavMeshLinkComponent>(link);
    if (!component)
        return false;
    bool ok = true;
    std::vector<nav::NavLinkState> states;
    for (Entity surface : surfacesOf(scene, component->agentType)) {
        nav::NavMesh* mesh = editableNavMesh(surface);
        if (!mesh || !mesh->isValid())
            continue;
        // the surfaces whose navmesh holds the link
        mesh->getLinkStates(states);
        if (std::none_of(states.begin(), states.end(), [&](const nav::NavLinkState& state) { return state.userId == (uint32_t)link; }))
            continue;
        std::vector<float> costs = mesh->getHeader().linkAreaCosts;
        const size_t baked = costs.size();
        std::vector<nav::NavLinkInput> connections;
        nav::NavBakeCollector::linkConnections(scene, link, nav::NavBakeCollector::frameOf(scene, surface), mesh->getHeader().config.agentRadius,
                                          &costs, connections);
        // a cost the bake did not see: the area's (a rebake gives it its own)
        for (nav::NavLinkInput& connection : connections) {
            if (connection.polyArea >= nav::FIRST_LINK_COST_AREA + (int)baked)
                connection.polyArea = connection.area;
        }
        std::string error;
        if (!mesh->updateLink((uint32_t)link, connections, error)) {
            Log::warn("NavMeshLink '%s' on NavMeshSurface '%s': %s", scene->getEntityName(link).c_str(),
                      scene->getEntityName(surface).c_str(), error.c_str());
            ok = false;
        }
    }
    return ok;
}

void NavigationSystem::Runtime::replanAreaChanges(NavigationSystem& system, Scene* scene) {
    if (!system.areas)
        return;
    for (auto& entry : system.areas->changed) {
        if (entry.second.empty())
            continue;
        auto found = surfaces.find(entry.first);
        if (found == surfaces.end() || !found->second.crowd) {
            entry.second.clear();
            continue;
        }
        Surface& surface = found->second;
        nav::NavCrowd& crowd = *surface.crowd;
        crowd.replanCrossing(entry.second, replanned);
        entry.second.clear();
        for (auto& agentEntry : agents) {
            Agent& agent = agentEntry.second;
            if (agent.surface != entry.first || agent.onGrid || !agent.placed || agent.crowdIndex < 0 || !agent.requested || agent.arrived)
                continue;
            NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(agentEntry.first);
            if (!component)
                continue;
            if (std::binary_search(replanned.begin(), replanned.end(), agent.crowdIndex)) {
                if (!component->autoRepath) {
                    // a path crossing a changed polygon is dropped without Auto Repath (R15)
                    crowd.resetMoveTarget(agent.crowdIndex);
                    agent.requested = false;
                    component->hasPath = false;
                    component->pathPending = false;
                    component->pathStatus = nav::PathStatus::Invalid;
                    failPath(agentEntry.first, *component, classifyFailure(system, scene, agentEntry.first, agent));
                    continue;
                }
                // its new path's status is taken when it lands, and a failure fires again
                agent.failed = false;
                agent.wasPending = true;
                component->pathPending = true;
                continue;
            }
            // a path that stopped short, or a target that failed, may go through now
            const bool stoppedShort = component->pathStatus == nav::PathStatus::Partial || crowd.getTargetState(agent.crowdIndex) == nav::NavCrowdTarget::Failed;
            if (stoppedShort && component->autoRepath && !agent.onLink && crowd.requestMoveTarget(agent.crowdIndex, surface.frame.toNav(agent.destination))) {
                agent.wasPending = true;
                component->pathPending = true;
            }
        }
    }
}

void NavigationSystem::fixedUpdate(double dt) {
    fixedTick++;
    // nothing to do, nothing allocated (spec R25)
    if (!runtime && !hasNavigationComponents())
        return;
    if (!hasNavigationComponents()) {
        processBakes(0.0);
        return;
    }
    if (paused)
        return;
    JE_PROFILE_SCOPE("Navigation");
    workingTicks++;
    Runtime& r = rt();
    r.inFixedUpdate = true;
    const float step = (float)dt;

    // 1. finished bake tiles land
    processBakes(0.0);
    // surfaces following a Terrain World's focus rebake round it (T4 R25)
    followTerrainWorlds();
    // the project's area costs reach the crowds' filters
    if (r.settingsVersion != nav::getSettingsVersion()) {
        r.settingsVersion = nav::getSettingsVersion();
        for (auto& entry : r.surfaces) {
            if (entry.second.crowd)
                entry.second.crowd->refreshFilters();
        }
    }
    r.syncSurfaces(*this, scene);
    // grids that follow their tilemap or terrain
    updateGridSources();
    // 1b. runtime area volumes and link states (S76 D9); agents whose path they touch ask again
    syncAreaOverrides();
    r.replanAreaChanges(*this, scene);
    // 2. transforms -> agents and obstacles
    r.syncAgents(*this, scene);
    r.syncObstacles(*this, scene, step);
    r.syncLinks(scene);
    // 3. grid paths, a batch
    r.solveGrids(*this, scene, fixedTick);
    // 4. tile caches, budgeted
    carveTileBuilds = r.updateCarving(*this, scene, carveTimeCeilingMs);
    // 5. crowds
    r.stepCrowds(scene, step);
    // 6. drivers
    r.writeBack(*this, scene, step, fixedTick);
    r.inFixedUpdate = false;
    // 7. events
    r.dispatch(scene);
}

void NavigationSystem::update(double dt) {
    (void)dt;
    if (!runtime)
        return;
    // time-sliced bakes (web without threads) within the frame budget (spec R23)
    if (isAnyBaking())
        processBakes(nav::getSettings().webBakeBudgetMs);
    if (paused)
        return;
    // Transform-driven agents are drawn between their last two ticks
    const double alpha = Engine::getInterpolationAlpha();
    PhysicsSystem* physics = scene->getSystem<PhysicsSystem>().get();
    for (auto& entry : runtime->agents) {
        Runtime::Agent& agent = entry.second;
        if (!agent.placed || !agent.hasPose)
            continue;
        NavMeshAgentComponent* component = scene->findComponent<NavMeshAgentComponent>(entry.first);
        Transform* transform = scene->findComponent<Transform>(entry.first);
        if (!component || !transform || component->driver != NavAgentDriver::TRANSFORM || !component->updatePosition)
            continue;
        // a Transform someone else moved since keeps that pose
        if (transform->worldPosition != agent.writtenPosition)
            continue;
        const Vector3 position = agent.previousPosition.lerpUnclamped(agent.currentPosition, (float)alpha);
        const Quaternion rotation = agent.previousRotation == agent.currentRotation ? agent.currentRotation
                                                                                     : Quaternion::slerp((float)alpha, agent.previousRotation, agent.currentRotation);
        physics->writeTransformWorldPose(entry.first, position, rotation);
        agent.writtenPosition = transform->worldPosition;
        agent.writtenRotation = transform->worldRotation;
    }
}
