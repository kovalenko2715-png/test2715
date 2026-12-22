// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// query_physics (docs/specs/S96-physics-gaps.md REQ-17): the running game's physics world asked
// what Lua's Physics / Physics2D queries ask (ray, sphere, box, capsule and point casts,
// overlaps and checks) with the same options, and the shapes and hits drawn for a few seconds
// in the Game view's physics debug lines. docs/specs/spatial-queries.md R25 adds mode verify (an
// overlap compared with PhysicsQueryReference's body-by-body sweep) and dimension drawn
// (MeshRaycast's bounds overlaps: what is drawn, trees included, in edit mode too).
#include "McpTools.h"
#include "PlayViewCommon.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"

#include "Configs.h"
#include "Project.h"
#include "Scene.h"
#include "component/TerrainWorldComponent.h"
#include "picking/MeshRaycast.h"
#include "physics/PhysicsDebugLines.h"
#include "physics/PhysicsQueries2D.h"
#include "physics/PhysicsQueries3D.h"
#include "physics/PhysicsQueryReference.h"
#include "physics/PhysicsSurfaces.h"
#include "physics/AttachedColliders.h"
#include "physics/PhysicsVolumes.h"
#include "physics/LaunchSolver.h"
#include "component/LaunchPadComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "terrain/FoliageTypes.h"
#include "terrainworld/TerrainWorldTrees.h"
#include "registry/PhysicsLayers.h"
#include "registry/TagManager.h"
#include "subsystem/PhysicsSystem.h"
#include "util/Angle.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::mcp {

namespace {

// how long draw: true shows a query (wall time)
constexpr float QUERY_DRAW_SECONDS = 3.0f;
const Vector4 QUERY_SHAPE_COLOR(0.2f, 0.85f, 1.0f, 1.0f);
const Vector4 QUERY_HIT_COLOR(1.0f, 0.35f, 0.1f, 1.0f);

using QueryLines = std::vector<std::pair<Vector3, Vector3>>;

struct QueryArgs {
    bool is2D = false;
    std::string shape;
    std::string mode;
    Vector3 origin;
    Vector3 direction;
    float maxDistance = 0.0f;
    float radius = 0.0f;
    Vector3 halfExtents;
    Vector2 size;
    float angle = 0.0f;
    Quaternion rotation = Quaternion::IDENTITY;
    Vector3 pointA, pointB;
    bool hasPoints = false;
};

// [x, y] or [x, y, z] (2D takes the first two)
bool readQueryVector(const Json& args, const char* key, bool is2D, Vector3& out, std::string& error) {
    if (!args.contains(key)) {
        error = std::string(key) + " is required for this shape and mode.";
        return false;
    }
    const Json& value = args[key];
    const size_t want = is2D ? 2 : 3;
    if (!value.is_array() || value.size() < want || value.size() > 3) {
        error = std::string(key) + (is2D ? " must be [x, y] (points)." : " must be [x, y, z].");
        return false;
    }
    float v[3] = {0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < want; i++) {
        if (!value[i].is_number()) {
            error = std::string(key) + " must hold numbers.";
            return false;
        }
        v[i] = value[i].get<float>();
    }
    out = Vector3(v[0], v[1], v[2]);
    return true;
}

bool readQueryNumber(const Json& args, const char* key, float& out, std::string& error) {
    if (!args.contains(key) || !args[key].is_number()) {
        error = std::string(key) + " is required for this shape and mode (a number).";
        return false;
    }
    out = args[key].get<float>();
    return true;
}

// a layer mask: a number, "everything" / "nothing", or layer names and numbers
bool readQueryLayerMask(const Json& value, uint32_t& mask, std::string& error) {
    if (value.is_number_integer()) {
        mask = (uint32_t)value.get<long long>();
        return true;
    }
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        if (text == "everything") { mask = LAYER_MASK_EVERYTHING; return true; }
        if (text == "nothing") { mask = LAYER_MASK_NOTHING; return true; }
    }
    if (value.is_array()) {
        mask = 0;
        for (const Json& item : value) {
            int layer = -1;
            if (item.is_number_integer()) layer = item.get<int>();
            else if (item.is_string()) layer = TagManager::nameToLayer(item.get<std::string>());
            if (layer < 0 || layer >= MAX_LAYERS) {
                error = "layer_mask: unknown layer " + item.dump() + " (Project Settings > Tags and Layers).";
                return false;
            }
            mask |= 1u << layer;
        }
        return true;
    }
    error = "layer_mask: a number, \"everything\", \"nothing\" or a list of layer names or numbers.";
    return false;
}

// ---- the drawn shapes (world space; 2D in points at z 0)

void queryCircleLines(QueryLines& lines, const Vector3& center, const Vector3& axisA, const Vector3& axisB, float radius) {
    constexpr int SEGMENTS = 24;
    constexpr float TURN = 6.28318530717958647692f;
    for (int i = 0; i < SEGMENTS; i++) {
        const float a0 = TURN * (float)i / SEGMENTS;
        const float a1 = TURN * (float)(i + 1) / SEGMENTS;
        lines.push_back({center + (axisA * std::cos(a0) + axisB * std::sin(a0)) * radius,
                         center + (axisA * std::cos(a1) + axisB * std::sin(a1)) * radius});
    }
}

void querySphereLines(QueryLines& lines, const Vector3& center, float radius, bool is2D) {
    queryCircleLines(lines, center, Vector3(1, 0, 0), Vector3(0, 1, 0), radius);
    if (!is2D) {
        queryCircleLines(lines, center, Vector3(1, 0, 0), Vector3(0, 0, 1), radius);
        queryCircleLines(lines, center, Vector3(0, 1, 0), Vector3(0, 0, 1), radius);
    }
}

void queryBoxLines(QueryLines& lines, const Vector3& center, const Vector3& halfExtents, const Quaternion& rotation, bool is2D) {
    Vector3 corners[8];
    for (int i = 0; i < 8; i++) {
        const Vector3 local((i & 1) ? halfExtents.x : -halfExtents.x, (i & 2) ? halfExtents.y : -halfExtents.y,
                            (i & 4) ? halfExtents.z : -halfExtents.z);
        corners[i] = center + rotation * local;
    }
    const int edges3D[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const int edges2D[4][2] = {{0, 1}, {2, 3}, {0, 2}, {1, 3}};
    if (is2D) {
        for (const auto& edge : edges2D) lines.push_back({corners[edge[0]], corners[edge[1]]});
    } else {
        for (const auto& edge : edges3D) lines.push_back({corners[edge[0]], corners[edge[1]]});
    }
}

void queryCapsuleLines(QueryLines& lines, const Vector3& a, const Vector3& b, float radius, bool is2D) {
    querySphereLines(lines, a, radius, is2D);
    querySphereLines(lines, b, radius, is2D);
    Vector3 axis = b - a;
    if (axis.length() <= 0.0f) return;
    axis = axis.normalized();
    Vector3 side = is2D ? Vector3(-axis.y, axis.x, 0.0f) : axis.crossProduct(std::fabs(axis.y) < 0.9f ? Vector3(0, 1, 0) : Vector3(1, 0, 0)).normalized();
    lines.push_back({a + side * radius, b + side * radius});
    lines.push_back({a - side * radius, b - side * radius});
    if (!is2D) {
        const Vector3 other = axis.crossProduct(side).normalized();
        lines.push_back({a + other * radius, b + other * radius});
        lines.push_back({a - other * radius, b - other * radius});
    }
}

// the query's shape placed at `offset` from its start
void shapeLines(QueryLines& lines, const QueryArgs& q, const Vector3& offset, float pointsToMeter) {
    if (q.shape == "sphere") {
        querySphereLines(lines, q.origin + offset, q.radius, q.is2D);
    } else if (q.shape == "box") {
        if (q.is2D) {
            const Vector3 half = q.hasPoints ? Vector3(std::fabs(q.pointB.x - q.pointA.x) * 0.5f, std::fabs(q.pointB.y - q.pointA.y) * 0.5f, 0.0f)
                                             : Vector3(q.size.x * 0.5f, q.size.y * 0.5f, 0.0f);
            const Vector3 center = q.hasPoints ? (q.pointA + q.pointB) * 0.5f : q.origin;
            queryBoxLines(lines, center + offset, half, Quaternion(0.0f, 0.0f, q.angle), true);
        } else {
            queryBoxLines(lines, q.origin + offset, q.halfExtents, q.rotation, false);
        }
    } else if (q.shape == "capsule") {
        if (q.is2D) {
            const bool vertical = q.size.y >= q.size.x;
            const float radius = 0.5f * (vertical ? q.size.x : q.size.y);
            const float half = std::max(0.0f, 0.5f * (vertical ? q.size.y : q.size.x) - radius);
            const Quaternion turn(0.0f, 0.0f, q.angle);
            const Vector3 axis = turn * (vertical ? Vector3(0, half, 0) : Vector3(half, 0, 0));
            queryCapsuleLines(lines, q.origin + offset - axis, q.origin + offset + axis, radius, true);
        } else {
            queryCapsuleLines(lines, q.pointA + offset, q.pointB + offset, q.radius, false);
        }
    } else {
        PhysicsDebugLines::crossMark(q.origin + offset, 0.1f * pointsToMeter, [&](const Vector3& a, const Vector3& b) { lines.push_back({a, b}); });
    }
}

// dimension drawn: MeshRaycast's bounds overlap of what is drawn (no colliders, edit mode too)
void queryDrawnTool(const CallPtr& call, Project* project) {
    const Json& args = call->args();
    const std::string shape = args.value("shape", std::string("ray"));
    if (args.value("mode", std::string("cast")) != "overlap" || (shape != "sphere" && shape != "box")) {
        call->fail("dimension drawn answers mode overlap with shape sphere or box (bounds); for a ray against what is drawn use raycast_meshes.");
        return;
    }
    std::string error;
    const bool playing = project->getPlaySessionSceneId() != NULL_PROJECT_SCENE;
    const Json sceneArg = args.contains("scene") ? args["scene"] : Json();
    SceneProject* sp = playing ? w3::resolveRuntimeScene(project, sceneArg, error) : McpRefs::resolveScene(project, sceneArg, error);
    if (!sp) {
        call->fail(error);
        return;
    }
    if (!sp->scene) {
        call->fail(McpRefs::notOpenError(project, *sp));
        return;
    }
    Scene* scene = sp->scene;
    Vector3 origin, halfExtents;
    float radius = 0.0f;
    Quaternion rotation = Quaternion::IDENTITY;
    if (!readQueryVector(args, "origin", false, origin, error) ||
        (shape == "sphere" && !readQueryNumber(args, "radius", radius, error)) ||
        (shape == "box" && !readQueryVector(args, "half_extents", false, halfExtents, error))) {
        call->fail(error);
        return;
    }
    if (shape == "box" && args.contains("rotation") && !McpValues::parseQuaternion(args["rotation"], rotation, &error)) {
        call->fail("rotation: " + error);
        return;
    }
    MeshRaycastOptions options = MeshRaycast::overlapOptions();
    options.current = true;
    uint32_t layerMask = LAYER_MASK_DEFAULT_RAYCAST;
    if (args.contains("layer_mask") && !readQueryLayerMask(args["layer_mask"], layerMask, error)) {
        call->fail(error);
        return;
    }
    if (args.contains("ignore")) {
        for (const Json& ref : args["ignore"]) {
            const Entity entity = playing ? w3::resolveLiveEntity(project, sp, ref, error) : McpRefs::resolveEntity(sp, ref, error);
            if (entity == NULL_ENTITY) {
                call->fail("ignore: " + error);
                return;
            }
            options.ignore.push_back(entity);
        }
    }
    std::vector<MeshOverlapHit> drawn;
    if (shape == "box") MeshRaycast::overlapBox(scene, origin, halfExtents, rotation, drawn, layerMask, options);
    else MeshRaycast::overlapSphere(scene, origin, radius, drawn, layerMask, options);
    Json list = Json::array();
    for (const MeshOverlapHit& hit : drawn) {
        Json item = {{"entity", hit.entity}, {"name", McpRefs::entityPath(sp, hit.entity)}, {"kind", pickKindName(hit.kind)}};
        if (hit.instance >= 0) item["instance"] = hit.instance;
        if (hit.kind == PickKind::TREE || hit.kind == PickKind::DETAIL) {
            // the entity is the Terrain; a tree as raycast_meshes and edit_terrain name it
            item["prototype"] = hit.prototype;
            if (hit.kind == PickKind::TREE) {
                item["tree_id"] = scene->findComponent<TerrainWorldComponent>(hit.entity)
                    ? terrainWorldTreeId(terraincore::TileCoord::fromKey(terraincore::treeIdRegion(hit.foliageId)), terraincore::treeIdRecord(hit.foliageId))
                    : hit.foliageId;
            }
        }
        list.push_back(item);
    }
    Json data = {{"dimension", "drawn"}, {"shape", shape}, {"mode", "overlap"}, {"hits", list}};
    if (list.empty()) {
        call->ok("Nothing drawn overlaps.", data);
        return;
    }
    // the hits in the text too: a client that shows the model only the text still names them
    std::string text = std::to_string(list.size()) + " drawn object(s) overlap:";
    const size_t shown = std::min<size_t>(list.size(), 20);
    for (size_t i = 0; i < shown; i++) {
        const Json& item = list[i];
        text += (i ? ", " : " ") + item["name"].get<std::string>();
        if (item.contains("tree_id")) text += " tree " + std::to_string(item["tree_id"].get<long long>());
        else if (item["kind"] != "mesh") text += " " + item["kind"].get<std::string>();
    }
    if (shown < list.size()) text += ", ...";
    call->ok(text + ".", data);
}

// docs/specs/physics-gameplay-volumes.md R25: the hit's physics material (path, "(script)", null)
// and the part that gave it (a Mesh Collider's submesh slot, a terrain layer)
void addHitMaterial(Json& entry, Project* project, Scene* scene, const RayReturn& hit, bool is2D) {
    const PhysicsMaterial material = is2D ? PhysicsSurfaces::materialOf2D(scene, hit.body, (int)hit.colliderIndex)
                                          : PhysicsSurfaces::materialOf3D(scene, hit.body, (int)hit.colliderIndex, hit.part);
    const std::string described = PhysicsSurfaces::describe(material);
    // project-relative, as every asset path over MCP
    entry["physics_material"] = described.empty() ? Json(nullptr)
                              : Json(material.getPath().empty() ? described : McpValues::assetPathToJson(project, described));
#ifdef JASPERENGINE_PHYSICS_3D
    if (!is2D && hit.part >= 0) {
        const RigidbodyComponent* body = scene->findComponent<RigidbodyComponent>(hit.body);
        if (body && hit.colliderIndex < AttachedColliders::colliderCount(*body)) {
            const Collider3DType type = AttachedColliders::colliderAt(*body, hit.colliderIndex).type;
            entry[type == Collider3DType::HEIGHTFIELD ? "terrain_layer" : "submesh"] = hit.part;
        }
    }
#endif
}

// The scene's bodies made for an Edit mode query (D7: as a Play's start does) and released after
// (as Stop does), so the answer is the one Play would give; nothing when the bodies exist
class EditTimeBodies {
public:
    explicit EditTimeBodies(PhysicsSystem* physics) : physics(physics) {
        if (physics && physics->isEditTime()) {
            made = true;
            physics->setEditTime(false);
            physics->loadBodies(true);
        }
    }
    ~EditTimeBodies() {
        if (made) {
            physics->restartWorlds();
            physics->setEditTime(true);
        }
    }
    EditTimeBodies(const EditTimeBodies&) = delete;
    EditTimeBodies& operator=(const EditTimeBodies&) = delete;
private:
    PhysicsSystem* physics = nullptr;
    bool made = false;
};

// mode trajectory (R31): solve a launch and sweep its arc, in Play or Edit mode
void queryTrajectoryTool(const CallPtr& call, Project* project) {
    const Json& args = call->args();
    std::string error;
    const bool playing = project->getPlaySessionSceneId() != NULL_PROJECT_SCENE;
    const Json sceneArg = args.contains("scene") ? args["scene"] : Json();
    SceneProject* sp = playing ? w3::resolveRuntimeScene(project, sceneArg, error) : McpRefs::resolveScene(project, sceneArg, error);
    if (!sp) {
        call->fail(error);
        return;
    }
    if (!sp->scene) {
        call->fail(McpRefs::notOpenError(project, *sp));
        return;
    }
    Scene* scene = sp->scene;
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    const bool is2D = args.contains("dimension") ? args["dimension"].get<std::string>() == "2d" : sp->sceneType != SceneType::SCENE_3D;
#ifndef JASPERENGINE_PHYSICS_2D
    if (is2D) { call->fail("This editor is built without 2D physics."); return; }
#endif
#ifndef JASPERENGINE_PHYSICS_3D
    if (!is2D) { call->fail("This editor is built without 3D physics."); return; }
#endif
    auto resolve = [&](const Json& ref) {
        return playing ? w3::resolveLiveEntity(project, sp, ref, error) : McpRefs::resolveEntity(sp, ref, error);
    };

    // a Launch Pad: its own target, mode, speed and flight time, from where it stands
    Vector3 from, to, gravity;
    LaunchSolveOptions launch;
    Entity pad = NULL_ENTITY;
    if (args.contains("entity")) {
        pad = resolve(args["entity"]);
        if (pad == NULL_ENTITY) {
            call->fail("entity: " + error);
            return;
        }
        VolumePose pose;
        const bool placed = PhysicsVolumes::worldPose(scene, pad, pose);
        if (const LaunchPadComponent* component = scene->findComponent<LaunchPadComponent>(pad); component && !is2D && placed) {
            PhysicsVolumes::targetPoint3D(scene, pad, *component, to);
            launch = PhysicsVolumes::padOptions(component->mode, component->flightTime, component->speed);
            from = pose.position;
        } else if (const LaunchPad2DComponent* component2D = scene->findComponent<LaunchPad2DComponent>(pad); component2D && is2D && placed) {
            PhysicsVolumes::targetPoint2D(scene, pad, *component2D, to);
            launch = PhysicsVolumes::padOptions(component2D->mode, component2D->flightTime, component2D->speed);
            from = Vector3(pose.position.x, pose.position.y, 0.0f);
        } else {
            call->fail(std::string("entity: ") + McpRefs::entityPath(sp, pad) + " has no " + (is2D ? "Launch Pad 2D" : "Launch Pad") +
                       " (add_component " + (is2D ? "LaunchPad2D" : "LaunchPad") + "), or pass origin and to instead.");
            return;
        }
    } else {
        if (!readQueryVector(args, "origin", is2D, from, error)) {
            call->fail(error + " Trajectory: origin and to (with speed + arc or flight_time), or entity (a Launch Pad).");
            return;
        }
        {
            if (!readQueryVector(args, "to", is2D, to, error)) {
                call->fail(error + " Trajectory: to with speed + arc or flight_time.");
                return;
            }
            const bool hasTime = args.contains("flight_time");
            const bool hasSpeed = args.contains("speed");
            if (hasTime == hasSpeed) {
                call->fail("Give flight_time (always reaches) or speed with arc low|high, one of them.");
                return;
            }
            if (!args[hasTime ? "flight_time" : "speed"].is_number()) {
                call->fail(std::string(hasTime ? "flight_time" : "speed") + " must be a number (seconds or units per second).");
                return;
            }
            if (hasTime) {
                launch.mode = LaunchMode::FIXED_FLIGHT_TIME;
                launch.flightTime = args["flight_time"].get<float>();
            } else {
                launch.speed = args["speed"].get<float>();
                launch.mode = args.value("arc", std::string("low")) == "high" ? LaunchMode::FIXED_SPEED_HIGH_ARC : LaunchMode::FIXED_SPEED_LOW_ARC;
            }
        }
    }
    LaunchBodyIntegration integration = is2D ? PhysicsVolumes::bodyIntegration2D(scene, NULL_ENTITY, gravity)
                                             : PhysicsVolumes::bodyIntegration3D(scene, NULL_ENTITY, gravity);
    // a default Rigidbody's damping and Jolt's collision steps: what a thrown crate does
    integration.apply(launch);
    if (const char* why = LaunchSolver::invalidOptions(launch)) {
        call->fail(std::string(why) + ".");
        return;
    }
    const LaunchSolution solution = LaunchSolver::solve(from, to, gravity, launch);

    QueryOptions options;
    // a trajectory looks past triggers unless asked (the pad it starts in is one)
    options.triggers = QueryTriggerInteraction::IGNORE;
    std::vector<Entity> ignore;
    if (args.contains("layer_mask") && !readQueryLayerMask(args["layer_mask"], options.layerMask, error)) {
        call->fail(error);
        return;
    }
    const std::string triggers = args.value("triggers", std::string("ignore"));
    options.triggers = triggers == "use_global" ? QueryTriggerInteraction::USE_GLOBAL
                     : triggers == "collide" ? QueryTriggerInteraction::COLLIDE : QueryTriggerInteraction::IGNORE;
    const float radius = std::max(0.0f, args.value("radius", 0.0f));
    TrajectoryOptions trajectory;
    integration.apply(trajectory);
    // swept a little past its landing
    trajectory.maxTime = solution.flightTime * 1.5f + 0.5f;

    std::vector<Vector3> points;
    float hitTime = 0.0f;
    RayReturn hit = Ray::NO_HIT;
    Json hitJson = nullptr;
    {
        // Edit mode: the bodies Play would have, for this query only
        EditTimeBodies bodies(physics.get());
        if (args.contains("ignore")) {
            for (const Json& ref : args["ignore"]) {
                const Entity entity = resolve(ref);
                if (entity == NULL_ENTITY) {
                    call->fail("ignore: " + error);
                    return;
                }
                ignore.push_back(entity);
            }
        }
        if (pad != NULL_ENTITY) ignore.push_back(pad);
        options.ignore = ignore.empty() ? nullptr : &ignore;
#ifdef JASPERENGINE_PHYSICS_2D
        if (is2D) {
            physics->prepareQueries2D();
            hit = PhysicsQueries2D::predictTrajectory(scene, Vector2(from.x, from.y), Vector2(solution.velocity.x, solution.velocity.y),
                                                      Vector2(gravity.x, gravity.y), radius, trajectory, points, hitTime, options);
        }
#endif
#ifdef JASPERENGINE_PHYSICS_3D
        if (!is2D) {
            hit = PhysicsQueries3D::predictTrajectory(scene, from, solution.velocity, gravity, radius, trajectory, points, hitTime, options);
        }
#endif
        if (hit.hit) {
            // resolved while the bodies are there
            hitJson = {{"entity", hit.body}, {"name", McpRefs::entityPath(sp, hit.body)}, {"collider", (int)hit.colliderIndex},
                       {"point", McpValues::toJson(hit.point)}, {"normal", McpValues::toJson(hit.normal)}, {"time", McpValues::number(hitTime)}};
            addHitMaterial(hitJson, project, scene, hit, is2D);
        }
    }

    auto vec = [&](const Vector3& v) { return is2D ? Json::array({McpValues::number(v.x), McpValues::number(v.y)}) : McpValues::toJson(v); };
    Json data = {{"dimension", is2D ? "2d" : "3d"}, {"mode", "trajectory"}, {"reachable", solution.reachable},
                 {"velocity", vec(solution.velocity)}, {"flight_time", McpValues::number(solution.flightTime)},
                 {"min_speed", McpValues::number(solution.minSpeed)}, {"apex", vec(solution.apex)}, {"from", vec(from)}};
    data["to"] = vec(to);
    // at most 32 points: the agent reads the shape, the Scene view draws every one
    Json list = Json::array();
    const size_t stride = std::max<size_t>(1, (points.size() + 31) / 32);
    for (size_t i = 0; i < points.size(); i += stride) list.push_back(vec(points[i]));
    if (!points.empty() && (points.size() - 1) % stride != 0) list.push_back(vec(points.back()));
    data["points"] = list;
    data["point_count"] = points.size();
    std::string text;
    if (hit.hit) {
        data["hit"] = hitJson;
        text = "The arc hits " + McpRefs::entityPath(sp, hit.body) + " after " + std::to_string(hitTime) + " s.";
    } else {
        data["hit"] = nullptr;
        text = "The arc hits nothing in " + std::to_string(trajectory.maxTime) + " s.";
    }
    if (!solution.reachable) {
        data["next"] = "Out of reach at speed " + std::to_string(launch.speed) + ": raise speed to at least min_speed (" +
                       std::to_string(solution.minSpeed) + "), or use flight_time, which always reaches.";
        text = "Unreachable: needs speed >= " + std::to_string(solution.minSpeed) + ". " + text;
    }
    if (args.value("draw", false) && playing && points.size() > 1) {
        QueryLines lines;
        for (size_t i = 0; i + 1 < points.size(); i++) lines.push_back({points[i], points[i + 1]});
        physics->addTimedDebugLines(lines, QUERY_SHAPE_COLOR, QUERY_DRAW_SECONDS);
        data["drawn_lines"] = lines.size();
    }
    call->ok(text, data);
}

void queryPhysicsTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    if (project && args.value("dimension", std::string()) == "drawn") {
        queryDrawnTool(call, project);
        return;
    }
    if (project && args.value("mode", std::string()) == "trajectory") {
        queryTrajectoryTool(call, project);
        return;
    }
    // every mode but trajectory casts or overlaps a shape (no default)
    if (!args.contains("shape")) {
        call->fail("shape is required: ray, sphere, box, capsule or point (mode trajectory takes none).");
        return;
    }
    if (!project || project->getPlaySessionSceneId() == NULL_PROJECT_SCENE) {
        call->fail("query_physics reads the running physics world: start Play first (play).");
        return;
    }
    std::string error;
    SceneProject* sp = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sp || !sp->scene) {
        call->fail(error.empty() ? "query_physics reads the running physics world: start Play first (play)." : error);
        return;
    }
    Scene* scene = sp->scene;
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();

    QueryArgs q;
    q.is2D = args.contains("dimension") ? args["dimension"].get<std::string>() == "2d" : sp->sceneType != SceneType::SCENE_3D;
    q.shape = args.value("shape", std::string("ray"));
    q.mode = args.value("mode", std::string("cast"));
    const bool cast = q.mode == "cast" || q.mode == "cast_all";
    // verify: the overlap, and PhysicsQueryReference's sweep of every body compared with it
    const bool verify = q.mode == "verify";
    if (q.shape == "ray" && !cast) {
        call->fail("A ray only casts: mode cast or cast_all (an overlap needs sphere, box, capsule or point).");
        return;
    }
    if (q.shape == "point" && cast) {
        call->fail("A point does not move: mode overlap or check (cast a ray or a sphere instead).");
        return;
    }
#ifndef JASPERENGINE_PHYSICS_2D
    if (q.is2D) { call->fail("This editor is built without 2D physics."); return; }
#endif
#ifndef JASPERENGINE_PHYSICS_3D
    if (!q.is2D) { call->fail("This editor is built without 3D physics."); return; }
#endif

    QueryOptions options;
    std::vector<Entity> ignore;
    if (args.contains("layer_mask") && !readQueryLayerMask(args["layer_mask"], options.layerMask, error)) {
        call->fail(error);
        return;
    }
    if (args.contains("ignore")) {
        for (const Json& ref : args["ignore"]) {
            const Entity entity = w3::resolveLiveEntity(project, sp, ref, error);
            if (entity == NULL_ENTITY) {
                call->fail("ignore: " + error);
                return;
            }
            ignore.push_back(entity);
        }
        options.ignore = ignore.empty() ? nullptr : &ignore;
    }
    const std::string triggers = args.value("triggers", std::string("use_global"));
    options.triggers = triggers == "ignore" ? QueryTriggerInteraction::IGNORE
                     : triggers == "collide" ? QueryTriggerInteraction::COLLIDE : QueryTriggerInteraction::USE_GLOBAL;
    if (args.value("hit_from_inside", false)) {
        options.hitFromInside = true;
        options.startInColliders = true;
    }

    // the shape's arguments
    const bool needsOrigin = !(q.shape == "capsule" && !q.is2D) && !(q.shape == "box" && q.is2D && args.contains("point_a"));
    if (needsOrigin && !readQueryVector(args, "origin", q.is2D, q.origin, error)) {
        call->fail(error);
        return;
    }
    if (cast) {
        if (!readQueryVector(args, "direction", q.is2D, q.direction, error) || !readQueryNumber(args, "max_distance", q.maxDistance, error)) {
            call->fail(error);
            return;
        }
    }
    if (q.shape == "sphere" || (q.shape == "capsule" && !q.is2D)) {
        if (!readQueryNumber(args, "radius", q.radius, error)) {
            call->fail(error);
            return;
        }
    }
    if (q.shape == "box" && !q.is2D) {
        if (!readQueryVector(args, "half_extents", false, q.halfExtents, error)) {
            call->fail(error);
            return;
        }
        if (args.contains("rotation") && !McpValues::parseQuaternion(args["rotation"], q.rotation, &error)) {
            call->fail("rotation: " + error);
            return;
        }
    }
    if ((q.shape == "box" || q.shape == "capsule") && q.is2D) {
        if (q.shape == "box" && args.contains("point_a")) {
            if (cast) {
                call->fail("point_a and point_b make an overlap area: mode overlap or check (a cast takes origin and size).");
                return;
            }
            if (!readQueryVector(args, "point_a", true, q.pointA, error) || !readQueryVector(args, "point_b", true, q.pointB, error)) {
                call->fail(error);
                return;
            }
            q.hasPoints = true;
        } else {
            Vector3 size;
            if (!readQueryVector(args, "size", true, size, error)) {
                call->fail(error);
                return;
            }
            q.size = Vector2(size.x, size.y);
        }
        q.angle = args.value("angle", 0.0f);
    }
    if (q.shape == "capsule" && !q.is2D) {
        if (!readQueryVector(args, "point_a", false, q.pointA, error) || !readQueryVector(args, "point_b", false, q.pointB, error)) {
            call->fail(error);
            return;
        }
        q.origin = (q.pointA + q.pointB) * 0.5f;
    }

    // the arguments the queries refuse, named as the tool's
    const char* why = nullptr;
    if (q.is2D) {
#ifdef JASPERENGINE_PHYSICS_2D
        if (cast) why = PhysicsQueries2D::invalidDirection(Vector2(q.direction.x, q.direction.y), q.maxDistance);
        if (!why && q.shape == "sphere") why = PhysicsQueries2D::invalidRadius(q.radius);
        if (!why && (q.shape == "box" || q.shape == "capsule") && !q.hasPoints) why = PhysicsQueries2D::invalidSize(q.size);
        if (!why && q.hasPoints) why = PhysicsQueries2D::invalidSize(Vector2(std::fabs(q.pointB.x - q.pointA.x), std::fabs(q.pointB.y - q.pointA.y)));
#endif
    } else {
#ifdef JASPERENGINE_PHYSICS_3D
        if (cast) why = PhysicsQueries3D::invalidDirection(q.direction, q.maxDistance);
        if (!why && (q.shape == "sphere" || q.shape == "capsule")) why = PhysicsQueries3D::invalidRadius(q.radius);
        if (!why && q.shape == "box") why = PhysicsQueries3D::invalidHalfExtents(q.halfExtents);
#endif
    }
    if (why) {
        // "direction must be ...", "maxDistance must be ..." in the tool's words
        std::string text = why;
        for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
                 {"maxDistance", "max_distance"}, {"distance must", "max_distance must"}, {"halfExtents", "half_extents"}}) {
            const size_t at = text.find(from);
            if (at != std::string::npos) text.replace(at, from.size(), to);
        }
        call->fail(text + ".");
        return;
    }

    // run it
    std::vector<RayReturn> hits;
    std::vector<std::pair<Entity, int>> colliders;
    bool any = false;
    [[maybe_unused]] const Vector2 origin2(q.origin.x, q.origin.y), direction2(q.direction.x, q.direction.y);
    [[maybe_unused]] const Vector2 size2 = q.size;
    [[maybe_unused]] const CapsuleDirection2D capsuleDirection = q.size.y >= q.size.x ? CapsuleDirection2D::VERTICAL : CapsuleDirection2D::HORIZONTAL;
    if (cast) {
        const bool all = q.mode == "cast_all";
        if (q.is2D) {
#ifdef JASPERENGINE_PHYSICS_2D
            if (q.shape == "ray") {
                if (all) hits = Physics2D::raycastAll(scene, origin2, direction2, q.maxDistance, options);
                else hits.push_back(Physics2D::raycast(scene, origin2, direction2, q.maxDistance, options));
            } else if (q.shape == "sphere") {
                if (all) PhysicsQueries2D::circleCastAll(scene, origin2, q.radius, direction2, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries2D::circleCast(scene, origin2, q.radius, direction2, q.maxDistance, options));
            } else if (q.shape == "box") {
                if (all) PhysicsQueries2D::boxCastAll(scene, origin2, size2, q.angle, direction2, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries2D::boxCast(scene, origin2, size2, q.angle, direction2, q.maxDistance, options));
            } else {
                if (all) PhysicsQueries2D::capsuleCastAll(scene, origin2, size2, capsuleDirection, q.angle, direction2, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries2D::capsuleCast(scene, origin2, size2, capsuleDirection, q.angle, direction2, q.maxDistance, options));
            }
#endif
        } else {
#ifdef JASPERENGINE_PHYSICS_3D
            if (q.shape == "ray") {
                if (all) hits = Physics::raycastAll(scene, q.origin, q.direction, q.maxDistance, options);
                else hits.push_back(Physics::raycast(scene, q.origin, q.direction, q.maxDistance, options));
            } else if (q.shape == "sphere") {
                if (all) PhysicsQueries3D::sphereCastAll(scene, q.origin, q.radius, q.direction, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries3D::sphereCast(scene, q.origin, q.radius, q.direction, q.maxDistance, options));
            } else if (q.shape == "box") {
                if (all) PhysicsQueries3D::boxCastAll(scene, q.origin, q.halfExtents, q.direction, q.rotation, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries3D::boxCast(scene, q.origin, q.halfExtents, q.direction, q.rotation, q.maxDistance, options));
            } else {
                if (all) PhysicsQueries3D::capsuleCastAll(scene, q.pointA, q.pointB, q.radius, q.direction, q.maxDistance, hits, options);
                else hits.push_back(PhysicsQueries3D::capsuleCast(scene, q.pointA, q.pointB, q.radius, q.direction, q.maxDistance, options));
            }
#endif
        }
        hits.erase(std::remove_if(hits.begin(), hits.end(), [](const RayReturn& hit) { return !hit.hit; }), hits.end());
        any = !hits.empty();
    } else {
        // overlap and check share the overlap: a check is whether it found any
        if (q.is2D) {
#ifdef JASPERENGINE_PHYSICS_2D
            std::vector<ColliderRef2D> found;
            if (q.shape == "sphere") PhysicsQueries2D::overlapCircleAll(scene, origin2, q.radius, found, options);
            else if (q.shape == "box" && q.hasPoints) PhysicsQueries2D::overlapAreaAll(scene, Vector2(q.pointA.x, q.pointA.y), Vector2(q.pointB.x, q.pointB.y), found, options);
            else if (q.shape == "box") PhysicsQueries2D::overlapBoxAll(scene, origin2, size2, q.angle, found, options);
            else if (q.shape == "capsule") PhysicsQueries2D::overlapCapsuleAll(scene, origin2, size2, capsuleDirection, q.angle, found, options);
            else PhysicsQueries2D::overlapPointAll(scene, origin2, found, options);
            for (const ColliderRef2D& collider : found) colliders.push_back({collider.entity, collider.index});
#endif
        } else {
#ifdef JASPERENGINE_PHYSICS_3D
            std::vector<ColliderRef> found;
            if (q.shape == "sphere") PhysicsQueries3D::overlapSphere(scene, q.origin, q.radius, found, options);
            else if (q.shape == "box") PhysicsQueries3D::overlapBox(scene, q.origin, q.halfExtents, q.rotation, found, options);
            else if (q.shape == "capsule") PhysicsQueries3D::overlapCapsule(scene, q.pointA, q.pointB, q.radius, found, options);
            else PhysicsQueries3D::overlapPoint(scene, q.origin, found, options);
            for (const ColliderRef& collider : found) colliders.push_back({collider.entity, collider.index});
#endif
        }
        any = !colliders.empty();
    }

    Json verified;
    if (verify) {
        physics::QueryShape shape;
        if (q.is2D) {
            if (q.shape == "sphere") shape = physics::QueryShape::circle2D(origin2, q.radius);
            else if (q.shape == "box" && q.hasPoints) shape = physics::QueryShape::area2D(Vector2(q.pointA.x, q.pointA.y), Vector2(q.pointB.x, q.pointB.y));
            else if (q.shape == "box") shape = physics::QueryShape::box2D(origin2, size2, q.angle);
            else if (q.shape == "capsule") shape = physics::QueryShape::capsule2D(origin2, size2, capsuleDirection, q.angle);
            else shape = physics::QueryShape::point2D(origin2);
        } else {
            if (q.shape == "sphere") shape = physics::QueryShape::sphere(q.origin, q.radius);
            else if (q.shape == "box") shape = physics::QueryShape::box(q.origin, q.halfExtents, q.rotation);
            else if (q.shape == "capsule") shape = physics::QueryShape::capsule(q.pointA, q.pointB, q.radius);
            else shape = physics::QueryShape::point(q.origin);
        }
        std::vector<physics::QueryCollider> found, reference;
        for (const auto& [entity, index] : colliders) found.push_back({entity, index});
        physics::referenceOverlap(scene, shape, options, reference);
        const physics::ReferenceDiff diff = physics::compare(found, reference);
        auto named = [&](const std::vector<physics::QueryCollider>& items) {
            Json out = Json::array();
            for (const physics::QueryCollider& item : items) {
                out.push_back({{"entity", item.entity}, {"name", McpRefs::entityPath(sp, item.entity)}, {"collider", item.index}});
            }
            return out;
        };
        verified = {{"reference_count", diff.referenceCount}, {"missing", named(diff.missing)}, {"extra", named(diff.extra)}, {"ok", diff.ok()}};
    }

    // draw: the shape at its start (and, cast, at its end or first hit), the hits
    size_t drawn = 0;
    if (args.value("draw", false) && physics) {
        const float pointsToMeter = q.is2D ? physics->getPointsToMeterScale2D() : 1.0f;
        QueryLines shapeLinesOut, hitLines;
        if (q.shape != "ray") shapeLines(shapeLinesOut, q, Vector3::ZERO, pointsToMeter);
        if (cast) {
            const Vector3 direction = q.direction.normalized();
            const float reach = any ? hits.front().distance : q.maxDistance;
            shapeLinesOut.push_back({q.origin, q.origin + direction * reach});
            if (q.shape != "ray") shapeLines(shapeLinesOut, q, direction * reach, pointsToMeter);
            for (const RayReturn& hit : hits) {
                PhysicsDebugLines::crossMark(hit.point, 0.1f * pointsToMeter, [&](const Vector3& a, const Vector3& b) { hitLines.push_back({a, b}); });
                hitLines.push_back({hit.point, hit.point + hit.normal * (0.5f * pointsToMeter)});
            }
        }
        physics->addTimedDebugLines(shapeLinesOut, QUERY_SHAPE_COLOR, QUERY_DRAW_SECONDS);
        physics->addTimedDebugLines(hitLines, QUERY_HIT_COLOR, QUERY_DRAW_SECONDS);
        drawn = shapeLinesOut.size() + hitLines.size();
    }

    Json data = {{"dimension", q.is2D ? "2d" : "3d"}, {"shape", q.shape}, {"mode", q.mode}};
    std::string text;
    if (q.mode == "check") {
        data["hit"] = any;
        text = any ? "Something is there." : "Nothing is there.";
    } else if (cast) {
        Json list = Json::array();
        for (const RayReturn& hit : hits) {
            // a collider attached from a child GameObject names the child (S96 REQ-18), its body the ancestor
            Entity owner = hit.body;
            int index = (int)hit.colliderIndex;
#ifdef JASPERENGINE_PHYSICS_2D
            if (q.is2D) {
                const ColliderRef2D ref(scene, hit.body, index);
                owner = ref.entity;
                index = ref.index;
            }
#endif
#ifdef JASPERENGINE_PHYSICS_3D
            if (!q.is2D) {
                const ColliderRef ref(scene, hit.body, index);
                owner = ref.entity;
                index = ref.index;
            }
#endif
            Json entry = {{"entity", owner}, {"name", McpRefs::entityPath(sp, owner)}, {"collider", index},
                          {"point", McpValues::toJson(hit.point)}, {"normal", McpValues::toJson(hit.normal)},
                          {"distance", McpValues::number(hit.distance)}};
            if (owner != hit.body) entry["body"] = McpRefs::entityPath(sp, hit.body);
            addHitMaterial(entry, project, scene, hit, q.is2D);
            list.push_back(entry);
        }
        data["hits"] = list;
        text = list.empty() ? std::string("No hit.")
                            : std::to_string(list.size()) + " hit(s), nearest " + list[0]["name"].get<std::string>() + " at " +
                                  std::to_string(hits.front().distance) + ".";
    } else {
        Json list = Json::array();
        for (const auto& [entity, index] : colliders) {
            list.push_back({{"entity", entity}, {"name", McpRefs::entityPath(sp, entity)}, {"collider", index}});
        }
        data["hits"] = list;
        text = list.empty() ? std::string("Nothing overlaps.") : std::to_string(list.size()) + " collider(s) overlap.";
    }
    if (verify) {
        data["verify"] = verified;
        text += verified["ok"].get<bool>() ? " The brute-force sweep agrees."
                                           : " The brute-force sweep differs: " + std::to_string(verified["missing"].size()) + " missing, " +
                                                 std::to_string(verified["extra"].size()) + " extra.";
    }
    if (drawn > 0) data["drawn_lines"] = drawn;
    call->ok(text, data);
}

} // namespace

void registerPhysicsQueryTools(McpRegistry& registry) {
    using namespace schema;
    // [x, y] in 2D, [x, y, z] in 3D (the handler checks the length)
    const Json vector = array(Json{{"type", "number"}}, "");
    ToolDef tool;
    tool.name = "query_physics";
    tool.title = "Query Physics";
    tool.description =
        "The running game's colliders (Play only): ray/sphere/box/capsule/point cast, cast_all, overlap or check; verify "
        "compares an overlap with a brute-force sweep. 2D in points. drawn: mesh/tree bounds, edit mode too. trajectory: "
        "a launch arc (to + speed or flight_time, or a Launch Pad entity), edit mode too.";
    tool.inputSchema = object({
        {"scene", sceneRef()},
        {"dimension", stringEnum("", {"2d", "3d", "drawn"})},
        {"shape", stringEnum("", {"ray", "sphere", "box", "capsule", "point"})},
        {"mode", withDefault(stringEnum("", {"cast", "cast_all", "overlap", "check", "verify", "trajectory"}), "cast")},
        {"origin", vector},
        {"direction", vector},
        {"max_distance", number("")},
        {"radius", number("")},
        {"half_extents", vec3("")},
        {"size", vec2("")},
        {"angle", number("")},
        {"rotation", quat()},
        {"point_a", vector},
        {"point_b", vector},
        {"layer_mask", any("")},
        {"ignore", entities()},
        {"triggers", stringEnum("", {"use_global", "ignore", "collide"})},
        {"hit_from_inside", boolean("")},
        {"draw", boolean("")},
        {"to", vector},
        {"speed", number("")},
        {"arc", stringEnum("", {"low", "high"})},
        {"flight_time", number("")},
        {"entity", entityRef()}
    });
    tool.group = "physics";
    tool.annotations.readOnly = true;
    tool.annotations.idempotent = true;
    tool.handler = queryPhysicsTool;
    registry.addTool(std::move(tool));
}

}
