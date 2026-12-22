// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// edit_decals (docs/specs/scene-rendering-controls.md R45, group rendering_fx): the runtime decals
// of the running game (RuntimeDecals, Lua Decals.spawn): spawn one at a point or where a ray
// lands, remove or clear them, and list the live ones. Play only; get_render_stats' decals block
// counts the pool.

#include "McpTools.h"
#include "PlayViewCommon.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"

#include "Project.h"
#include "Scene.h"
#include "render/RuntimeDecals.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::mcp {

namespace {

using namespace schema;

// how far edit_decals' ray looks for a surface
constexpr float DECAL_RAY_DISTANCE = 10000.0f;

Json decalJson(const RuntimeDecalInfo& decal){
    return Json{{"handle", decal.handle}, {"material", decal.material}, {"point", McpValues::toJson(decal.point)},
                {"normal", McpValues::toJson(decal.normal)}, {"size", McpValues::toJson(decal.size)},
                {"age", McpValues::number(decal.age)}, {"lifetime", McpValues::number(decal.lifetime)},
                {"permanent", decal.permanent}, {"vertices", decal.vertices}};
}

bool readDecalNumber(const Json& spawn, const char* key, float& out, std::string& error){
    if (!spawn.contains(key))
        return true;
    if (!spawn[key].is_number()){
        error = std::string("spawn.") + key + " must be a number.";
        return false;
    }
    out = spawn[key].get<float>();
    return true;
}

// spawn's fields into a DecalSpawn; a ray is cast into the scene for the point and the normal
bool readDecalSpawn(Scene* scene, const Json& spawn, DecalSpawn& out, std::string& error){
    if (!spawn.is_object() || !spawn.contains("material") || !spawn["material"].is_string() || spawn["material"].get<std::string>().empty()){
        error = "spawn needs material: a .material on a mesh of the running scene, or a texture path (e.g. \"Decals/hole.png\").";
        return false;
    }
    out.material = spawn["material"].get<std::string>();
    if (!spawn.contains("size")){
        error = "spawn needs size: a number (a square as deep as wide) or [width, height, depth].";
        return false;
    }
    if (spawn["size"].is_number()){
        const float side = spawn["size"].get<float>();
        out.size = Vector3(side, side, side);
    }else if (!McpValues::parseVector3(spawn["size"], out.size)){
        error = "spawn.size must be a number or [width, height, depth].";
        return false;
    }
    if (!readDecalNumber(spawn, "rotation", out.rotation, error) || !readDecalNumber(spawn, "lifetime", out.lifetime, error) ||
            !readDecalNumber(spawn, "fade", out.fade, error))
        return false;
    if (spawn.contains("permanent")){
        if (!spawn["permanent"].is_boolean()){
            error = "spawn.permanent must be true or false.";
            return false;
        }
        out.permanent = spawn["permanent"].get<bool>();
    }
    if (spawn.contains("ray")){
        const Json& ray = spawn["ray"];
        Vector3 origin, direction;
        if (!ray.is_object() || !ray.contains("origin") || !ray.contains("direction") || !McpValues::parseVector3(ray["origin"], origin) ||
                !McpValues::parseVector3(ray["direction"], direction)){
            error = "spawn.ray is {origin: [x,y,z], direction: [x,y,z]}.";
            return false;
        }
        if (!RuntimeDecals::raycast(scene, origin, direction, DECAL_RAY_DISTANCE, out.point, out.normal)){
            error = "spawn.ray hit no collider and no Terrain: aim it at a surface, or give point and normal.";
            return false;
        }
        return true;
    }
    if (!spawn.contains("point") || !McpValues::parseVector3(spawn["point"], out.point)){
        error = "spawn needs point [x,y,z] (and normal, default up), or ray {origin, direction}.";
        return false;
    }
    if (spawn.contains("normal") && !McpValues::parseVector3(spawn["normal"], out.normal)){
        error = "spawn.normal must be [x,y,z].";
        return false;
    }
    return true;
}

void editDecalsTool(const CallPtr& call){
    const Json& args = call->args();
    Project* project = call->ctx().project();
    std::string error;
    SceneProject* sp = w3::resolveRuntimeScene(project, args.contains("scene") ? args["scene"] : Json(), error);
    if (!sp || !sp->scene){
        // play_mode only when no game runs: a scene the running game does not play is the ref's fault
        std::string playError;
        if (sp)
            error = "Scene " + std::to_string(sp->id) + " has no running scene yet; wait a frame (wait) and call again.";
        if (w3::resolveRuntimeScene(project, Json(), playError))
            call->fail(error);
        else
            call->fail("play_mode: " + playError + " Runtime decals live in the running game only; a decal in the saved scene is a "
                       "Decal Projector (create_entity decal_projector).");
        return;
    }
    Scene* scene = sp->scene;

    // the arguments are checked before anything changes: a bad one leaves the decals as they were.
    // A spawn the pool or the surfaces refuse is known only once tried, after the clear and removals
    std::vector<uint32_t> toRemove;
    if (args.contains("remove")){
        if (!args["remove"].is_array()){
            call->fail("remove is a list of decal handles (integers from a spawn or the list).");
            return;
        }
        for (const Json& handle : args["remove"]){
            if (!handle.is_number_unsigned()){
                call->fail("remove takes decal handles (positive integers), got " + handle.dump() + ".");
                return;
            }
            toRemove.push_back(handle.get<uint32_t>());
        }
    }
    DecalSpawn spawn;
    const bool spawning = args.contains("spawn");
    if (spawning && !readDecalSpawn(scene, args["spawn"], spawn, error)){
        call->fail(error);
        return;
    }

    Json data = Json::object();
    std::string text;
    if (args.value("clear", false)){
        const size_t cleared = RuntimeDecals::count(scene);
        RuntimeDecals::clear(scene);
        data["cleared"] = cleared;
        text += "Cleared " + std::to_string(cleared) + " decal(s). ";
    }
    if (!toRemove.empty()){
        Json removed = Json::array(), missing = Json::array();
        for (uint32_t handle : toRemove)
            (RuntimeDecals::remove(scene, handle) ? removed : missing).push_back(handle);
        data["removed"] = removed;
        text += "Removed " + std::to_string(removed.size()) + " decal(s). ";
        if (!missing.empty()){
            data["not_found"] = missing;
            text += "Not alive: " + missing.dump() + ". ";
        }
    }
    if (spawning){
        std::string why;
        const uint32_t handle = RuntimeDecals::spawn(scene, spawn, &why);
        std::string refused;
        if (handle == 0){
            refused = "No decal: " + why + ".";
        }else{
            // the clip job's result now, so the list below has the decal's vertices (or its drop)
            RuntimeDecals::finishPending(scene);
            if (!RuntimeDecals::isAlive(handle))
                refused = "The decal was dropped once clipped: no surface in its box faced it, or it covered more than " +
                          std::to_string(RuntimeDecals::MAX_VERTICES) + " vertices (read_console has which). Make it smaller or aim at a surface.";
        }
        // a refused spawn after a clear or removals that already ran: those are reported with it
        if (!refused.empty() && !data.contains("cleared") && !data.contains("removed")){
            call->fail(refused);
            return;
        }
        if (!refused.empty()){
            data["spawn_error"] = refused;
            text += refused + " ";
        }else{
            data["spawned"] = handle;
            text += "Spawned decal " + std::to_string(handle) + " at " + McpValues::toJson(spawn.point).dump() + ". ";
        }
    }

    Json decals = Json::array();
    for (const RuntimeDecalInfo& decal : RuntimeDecals::list(scene))
        decals.push_back(decalJson(decal));
    const uint32_t max = RuntimeDecals::maxDecals();
    data["scene_id"] = sp->id;
    data["count"] = decals.size();
    data["max"] = max;
    data["decals"] = decals;
    text += std::to_string(decals.size()) + " of " + std::to_string(max) + " runtime decal(s) live in \"" + sp->name + "\".";
    if (decals.size() >= max)
        data["next"] = "The pool is full: the next spawn recycles the oldest non-permanent decal. Raise decals.max_decals "
                       "(set_project_settings) or give the decals a lifetime.";
    call->ok(text, data);
}

} // namespace

void registerDecalTools(McpRegistry& registry){
    ToolDef tool;
    tool.name = "edit_decals";
    tool.title = "Edit Runtime Decals";
    tool.description =
        "Spawn, remove or clear the running game's runtime decals (Lua Decals.spawn) and list the live ones; with no "
        "operation it only lists. Play only. spawn.ray casts colliders and Terrain for the point and normal. A decal kept "
        "in the scene is a Decal Projector (create_entity decal_projector).";
    tool.inputSchema = object({
        {"scene", sceneRef()},
        {"spawn", object({
            {"material", string("a .material on a mesh of the scene, or a texture path")},
            {"point", vec3("")},
            {"normal", vec3("default up")},
            {"ray", object({{"origin", vec3("")}, {"direction", vec3("")}}, {"origin", "direction"})},
            {"size", any("number, or [width, height, depth]")},
            {"rotation", number("degrees about the normal")},
            {"lifetime", number("seconds; 0 until recycled")},
            {"fade", number("")},
            {"permanent", boolean("")}
        }, {"material", "size"})},
        {"remove", array(integer(""), "handles")},
        {"clear", boolean("")}
    });
    tool.group = "rendering_fx";
    tool.handler = editDecalsTool;
    registry.addTool(std::move(tool));
}

} // namespace jasperengine::editor::mcp
