// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// edit_tilemap's Level ops and get_tilemap's Level overview (docs/specs/S106-level-design.md R65,
// R119, R121, R124, R129). The ops go through the editor's Level edits (editor/tilemap/LevelEdit.h),
// so an agent's Level lands where the Scene view's "+" or a drag would put it; the overview and its
// image are editor/tilemap/LevelOverview.h's.

#include "mcp/tools/TilemapLevelOps.h"

#include "mcp/McpCall.h"
#include "mcp/McpJson.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpValues.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "tilemap/LevelEdit.h"
#include "tilemap/LevelOverview.h"
#include "util/Base64.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace jasperengine::editor::mcp {

// file-local, in a namespace of its own: a unity build merges the MCP tool sources
namespace tilemaplevelops {
namespace {

constexpr const char* kLevelDoc = "jasper://docs/tilemaps";
constexpr int kOverviewMaxSide = 1024;

struct LevelProblem {
    std::string kind;
    std::string field;
    std::string message;
    std::string fix;
};

LevelProblem levelProblem(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix) {
    return LevelProblem{kind, field, message, fix};
}

void failLevel(const CallPtr& call, const LevelProblem& p, const std::string& where = {}) {
    const std::string field = where.empty() ? p.field : where + (p.field.empty() ? std::string() : "." + p.field);
    Json typed = {{"kind", p.kind}, {"message", p.message}, {"fix", p.fix.empty() ? std::string("see ") + kLevelDoc : p.fix}};
    if (!field.empty()) typed["field"] = field;
    call->fail(p.kind + ": " + (field.empty() ? std::string() : field + ": ") + p.message + (p.fix.empty() ? "" : ". Fix: " + p.fix),
               Json{{"error", typed}, {"errors", Json::array({typed})}});
}

bool hasLevelArg(const Json& args, const char* key) {
    return args.is_object() && args.contains(key) && !args[key].is_null();
}

std::string loweredLevel(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string opKindOf(const Json& op) {
    return op.is_object() && op.contains("op") && op["op"].is_string() ? loweredLevel(op["op"].get<std::string>()) : std::string();
}

bool isLevelOp(const std::string& kind) {
    return kind == "add_level" || kind == "move_level" || kind == "resize_level";
}

const char* layoutName(LevelLayout layout) {
    switch (layout) {
        case LevelLayout::Grid: return "grid";
        case LevelLayout::Horizontal: return "horizontal";
        case LevelLayout::Vertical: return "vertical";
        default: return "free";
    }
}

Json boxJson(const levels::LevelBox& box) {
    return Json::array({box.x, box.y, box.width, box.height});
}

// the Levels of the scene by name, for an unknown_level's fix
std::string levelNames(Scene* scene) {
    std::vector<std::string> names;
    auto array = scene->getComponentArray<LevelComponent>();
    for (size_t i = 0; array && i < array->size(); i++) names.push_back(scene->getEntityName(array->getEntity(i)));
    std::sort(names.begin(), names.end());
    if (names.empty()) return "the scene has no Level: make one with an add_level op";
    std::string text = "use one of: ";
    for (size_t i = 0; i < names.size() && i < 12; i++) text += (i ? ", " : "") + ("\"" + names[i] + "\"");
    if (names.size() > 12) text += ", ...";
    return text;
}

struct LevelOpsState {
    Project* project = nullptr;
    SceneProject* sceneProject = nullptr;
    Scene* scene = nullptr;
    Entity callEntity = NULL_ENTITY;
    std::vector<std::string> warnings;
    // the Levels the ops made or changed, in first-touch order
    std::vector<Entity> touched;
    std::set<Entity> created;
};

void touch(LevelOpsState& e, Entity level) {
    if (std::find(e.touched.begin(), e.touched.end(), level) == e.touched.end()) e.touched.push_back(level);
}

// a Level by name, path or id (the op's `level`, else the call's entity when it is one)
bool levelArg(LevelOpsState& e, const Json& op, const char* key, Entity& out, LevelProblem& error) {
    const bool given = hasLevelArg(op, key);
    if (!given && e.callEntity != NULL_ENTITY && e.scene->findComponent<LevelComponent>(e.callEntity)) {
        out = e.callEntity;
        return true;
    }
    if (!given) {
        error = levelProblem("unknown_level", key, std::string("the op names no Level: pass ") + key, levelNames(e.scene));
        return false;
    }
    std::string refError;
    out = McpRefs::resolveEntity(e.sceneProject, op[key], refError);
    if (out == NULL_ENTITY || !e.scene->findComponent<LevelComponent>(out)) {
        error = levelProblem("unknown_level", key, out == NULL_ENTITY ? refError : "\"" + e.scene->getEntityName(out) + "\" is no Level", levelNames(e.scene));
        return false;
    }
    return true;
}

// `cell_size`: the unit of size, at and by (world units without it)
bool unitArg(const Json& op, Vector2& unit, LevelProblem& error) {
    unit = Vector2(1.0f, 1.0f);
    if (!hasLevelArg(op, "cell_size")) return true;
    if (!McpValues::parseVector2(op["cell_size"], unit) || !(unit.x > 0.0f) || !(unit.y > 0.0f)) {
        error = levelProblem("invalid_value", "cell_size", "cell_size is [width, height] > 0 in world units", "pass two positive numbers, or leave it out for world units");
        return false;
    }
    return true;
}

bool vectorArg(const Json& op, const char* key, Vector2 unit, Vector2& out, LevelProblem& error, bool positive) {
    if (!McpValues::parseVector2(op[key], out) || !std::isfinite(out.x) || !std::isfinite(out.y) || (positive && (out.x <= 0.0f || out.y <= 0.0f))) {
        error = levelProblem("invalid_value", key, std::string(key) + " is [x, y]" + (positive ? " > 0" : ""), "pass two numbers (cells with cell_size, else world units)");
        return false;
    }
    out = Vector2(out.x * unit.x, out.y * unit.y);
    return true;
}

// R124: an overlap is a warning, or with `strict` the op's failure
bool overlapCheck(LevelOpsState& e, const Json& op, const leveledit::LevelPlan& plan, LevelProblem& error) {
    if (!plan.overlaps) return true;
    const std::string message = "\"" + plan.name + "\" would overlap another Level at depth " + std::to_string(plan.box.depth);
    if (hasLevelArg(op, "strict") && op["strict"].is_boolean() && op["strict"].get<bool>()) {
        error = levelProblem("level_overlap", "", message, "choose another at, or place it beside a Level; get_tilemap on the Level World shows the free sides");
        return false;
    }
    e.warnings.push_back("level_overlap: " + message + " (strict: true refuses it)");
    return true;
}

bool addLevelOp(LevelOpsState& e, const Json& op, LevelProblem& error) {
    Vector2 unit;
    if (!unitArg(op, unit, error)) return false;
    leveledit::NewLevel level;
    if (hasLevelArg(op, "name")) {
        if (!op["name"].is_string() || op["name"].get<std::string>().empty()) {
            error = levelProblem("invalid_value", "name", "name is a non-empty string", "pass a name, or leave it out for \"Level <n>\"");
            return false;
        }
        level.name = op["name"].get<std::string>();
    }
    if (!hasLevelArg(op, "size")) {
        error = levelProblem("invalid_value", "size", "add_level needs size", "pass size [width, height] in world units, or in cells with cell_size");
        return false;
    }
    if (!vectorArg(op, "size", unit, level.size, error, true)) return false;
    if (hasLevelArg(op, "depth")) {
        if (!op["depth"].is_number_integer()) {
            error = levelProblem("invalid_value", "depth", "depth is an integer", "pass a whole number (default 0)");
            return false;
        }
        level.depth = op["depth"].get<int32_t>();
    }
    if (hasLevelArg(op, "color")) {
        Vector4 color(0.0f, 0.0f, 0.0f, 1.0f);
        if (!McpValues::parseVector4(op["color"], color)) {
            error = levelProblem("invalid_value", "color", "color is [r, g, b, a] (0 to 1) or \"#rrggbb\"", "pass a colour, or leave it out for the least used one");
            return false;
        }
        level.color = color;
    }
    // where it goes: beside a Level (under that Level's parent), else under a Level World or the root
    Entity parent = NULL_ENTITY;
    if (hasLevelArg(op, "beside")) {
        const Json& beside = op["beside"];
        if (!beside.is_object()) {
            error = levelProblem("invalid_value", "beside", "beside is {level, side}", "pass {\"level\": \"Room 1\", \"side\": \"e\"}");
            return false;
        }
        LevelProblem inner;
        if (!levelArg(e, beside, "level", level.beside, inner)) {
            error = inner;
            error.field = "beside." + inner.field;
            return false;
        }
        const std::string side = hasLevelArg(beside, "side") && beside["side"].is_string() ? loweredLevel(beside["side"].get<std::string>()) : std::string();
        if (!levels::sideFromName(side, level.side) || level.side == levels::LevelSide::Overlap) {
            error = levelProblem("invalid_value", "beside.side", "side " + (side.empty() ? std::string("is missing") : "\"" + side + "\" is unknown"),
                                 "use n, e, s or w, a corner ne, nw, se or sw, or above or below");
            return false;
        }
        if (hasLevelArg(op, "at")) {
            error = levelProblem("invalid_value", "at", "add_level takes at or beside, not both", "drop at: beside places it");
            return false;
        }
    } else {
        Entity world = NULL_ENTITY;
        if (hasLevelArg(op, "world")) {
            std::string refError;
            world = McpRefs::resolveEntity(e.sceneProject, op["world"], refError);
            if (world == NULL_ENTITY || !e.scene->findComponent<LevelWorldComponent>(world)) {
                error = levelProblem("unknown_level", "world", world == NULL_ENTITY ? refError : "\"" + e.scene->getEntityName(world) + "\" is no Level World",
                                     "name a Level World, or leave world out for the scene's root");
                return false;
            }
        } else if (e.callEntity != NULL_ENTITY) {
            if (e.scene->findComponent<LevelWorldComponent>(e.callEntity)) {
                world = e.callEntity;
            } else if (e.scene->findComponent<LevelComponent>(e.callEntity)) {
                world = levels::parentOf(e.scene, e.callEntity);
            }
        }
        parent = world;
        const levels::LayoutSettings layout = levels::layoutOf(e.scene, parent);
        if (hasLevelArg(op, "at")) {
            if (!vectorArg(op, "at", unit, level.at, error, false)) return false;
        } else if (layout.layout == LevelLayout::Horizontal) {
            // a linear World takes it after its last Level
            level.at = Vector2(1e9f, 0.0f);
        } else if (layout.layout == LevelLayout::Vertical) {
            level.at = Vector2(0.0f, -1e9f);
        } else {
            error = levelProblem("invalid_value", "at", "add_level needs at or beside here (a Free or Grid layout)",
                                 "pass at [x, y] (its bottom-left corner in the Level World's space) or beside {level, side}");
            return false;
        }
    }
    const leveledit::LevelPlan plan = leveledit::planLevel(e.project, e.sceneProject->id, parent, level);
    if (!plan.error.empty()) {
        error = levelProblem("invalid_value", hasLevelArg(op, "beside") ? "beside.side" : "", plan.error, "pick a side or place the layout takes (jasper://docs/tilemaps, Levels)");
        return false;
    }
    if (!overlapCheck(e, op, plan, error)) return false;
    const leveledit::LevelPlan made = leveledit::createLevel(e.project, e.sceneProject->id, parent, level);
    if (!made.error.empty() || made.entity == NULL_ENTITY) {
        error = levelProblem("invalid_value", "", made.error.empty() ? "the Level could not be created" : made.error, "check the scene, then try again");
        return false;
    }
    touch(e, made.entity);
    e.created.insert(made.entity);
    return true;
}

// move_level and resize_level: a Level's rectangle by its Level World's rule
bool rectLevelOp(LevelOpsState& e, const Json& op, bool resize, LevelProblem& error) {
    Vector2 unit;
    if (!unitArg(op, unit, error)) return false;
    Entity level = NULL_ENTITY;
    if (!levelArg(e, op, "level", level, error)) return false;
    const levels::LevelBox current = levels::localBox(e.scene, level);
    Vector2 corner(current.x, current.y), size(current.width, current.height);
    if (resize) {
        if (!hasLevelArg(op, "size")) {
            error = levelProblem("invalid_value", "size", "resize_level needs size", "pass size [width, height] (cells with cell_size, else world units)");
            return false;
        }
        if (!vectorArg(op, "size", unit, size, error, true)) return false;
        if (hasLevelArg(op, "at") && !vectorArg(op, "at", unit, corner, error, false)) return false;
    } else if (hasLevelArg(op, "at")) {
        if (!vectorArg(op, "at", unit, corner, error, false)) return false;
    } else if (hasLevelArg(op, "by")) {
        Vector2 by;
        if (!vectorArg(op, "by", unit, by, error, false)) return false;
        corner = Vector2(corner.x + by.x, corner.y + by.y);
    } else {
        error = levelProblem("invalid_value", "at", "move_level needs at or by", "pass at [x, y] (the new bottom-left corner) or by [dx, dy]");
        return false;
    }
    const leveledit::LevelPlan plan = leveledit::planLevelRect(e.project, e.sceneProject->id, level, corner, size);
    if (!plan.error.empty()) {
        error = levelProblem("invalid_value", "", plan.error, "see jasper://docs/tilemaps, Levels");
        return false;
    }
    if (!overlapCheck(e, op, plan, error)) return false;
    const std::vector<levels::LevelBox> before = levels::localBoxes(e.scene, plan.levels);
    const leveledit::LevelPlan done = leveledit::setLevelRect(e.project, e.sceneProject->id, level, corner, size);
    if (!done.error.empty()) {
        error = levelProblem("invalid_value", "", done.error, "open the Prefab to restructure it, or move another Level");
        return false;
    }
    touch(e, level);
    // the Levels the layout rule moved with it (Horizontal, Vertical)
    for (size_t k = 0; k < plan.levels.size() && k < before.size(); k++) {
        if (plan.levels[k] != level && levels::localBox(e.scene, plan.levels[k]) != before[k]) touch(e, plan.levels[k]);
    }
    return true;
}

Json levelJson(SceneProject* sceneProject, const leveloverview::LevelSummary& level, bool created) {
    Scene* scene = sceneProject->scene;
    Json neighbours = Json::array();
    for (const levels::LevelNeighbourOf& neighbour : level.neighbours) {
        Json item = {{"level", scene->getEntityName(neighbour.level)}, {"side", levels::sideName(neighbour.side)}};
        if (neighbour.side == levels::LevelSide::North || neighbour.side == levels::LevelSide::East || neighbour.side == levels::LevelSide::South ||
                neighbour.side == levels::LevelSide::West) {
            item["span"] = Json::array({neighbour.from, neighbour.to});
        }
        neighbours.push_back(item);
    }
    Json out = {{"entity", McpRefs::entityJson(sceneProject, level.entity)},
                {"name", level.name},
                {"rect", boxJson(level.box)},
                {"depth", level.box.depth},
                {"index", level.index},
                {"neighbours", neighbours},
                {"grids", level.content.grids},
                {"layers", level.content.layers},
                {"objects", level.content.objects}};
    if (created) out["created"] = true;
    return out;
}

Json worldJson(SceneProject* sceneProject, const leveloverview::Overview& overview) {
    if (overview.world == NULL_ENTITY) return nullptr;
    Json world = McpRefs::entityJson(sceneProject, overview.world);
    world["layout"] = layoutName(overview.layout.layout);
    if (overview.layout.layout == LevelLayout::Grid) world["cell_size"] = Json::array({overview.layout.cellSize.x, overview.layout.cellSize.y});
    if (overview.layout.layout == LevelLayout::Horizontal || overview.layout.layout == LevelLayout::Vertical) world["spacing"] = overview.layout.spacing;
    world["position"] = Json::array({overview.origin.x, overview.origin.y});
    return world;
}

// R121's image of an overview: PNG bytes and where its top-left corner is in the World's space
bool overviewPicture(Scene* scene, const leveloverview::Overview& overview, ToolImage& out, Json& info) {
    double pixelsPerUnit = 0.0;
    const pixelart::PixelImage image = leveloverview::overviewImage(scene, overview, leveloverview::tilesetColors(), kOverviewMaxSide, pixelsPerUnit);
    if (image.empty()) return false;
    const std::string png = image.encodePng();
    out = ToolImage{Base64::encode(reinterpret_cast<const unsigned char*>(png.data()), png.size()), "image/png"};
    float minX = overview.levels.front().box.x, maxY = overview.levels.front().box.top();
    for (const leveloverview::LevelSummary& level : overview.levels) {
        minX = std::min(minX, level.box.x);
        maxY = std::max(maxY, level.box.top());
    }
    info = {{"width", image.width()}, {"height", image.height()}, {"pixels_per_unit", pixelsPerUnit}, {"top_left", Json::array({minX, maxY})}};
    return true;
}

std::string overviewText(Scene* scene, const leveloverview::Overview& overview) {
    std::ostringstream text;
    if (overview.world != NULL_ENTITY) {
        text << "Level World \"" << scene->getEntityName(overview.world) << "\" (" << layoutName(overview.layout.layout) << "): ";
    }
    text << overview.levels.size() << " Level" << (overview.levels.size() == 1 ? "" : "s") << ".";
    for (const leveloverview::LevelSummary& level : overview.levels) {
        text << " " << level.name << " [" << level.box.x << ", " << level.box.y << ", " << level.box.width << ", " << level.box.height << "] depth "
             << level.box.depth;
        if (!level.neighbours.empty()) {
            text << ", next to";
            for (size_t i = 0; i < level.neighbours.size(); i++) {
                text << (i ? "," : "") << " " << levels::sideName(level.neighbours[i].side) << " " << scene->getEntityName(level.neighbours[i].level);
            }
        }
        text << ";";
    }
    return text.str();
}

void rollBackTo(CommandHistory* history, size_t mark) {
    while (history->position() > mark && history->canUndo() && history->undo()) {}
    // a refused or previewed call leaves no step behind, not even one to redo
    history->freeRedo();
}

} // namespace

bool editLevels(const CallPtr& call) {
    const Json& args = call->args();
    if (!hasLevelArg(args, "ops") || !args["ops"].is_array()) return false;
    size_t levelOps = 0;
    for (const Json& op : args["ops"]) levelOps += isLevelOp(opKindOf(op)) ? 1 : 0;
    if (levelOps == 0) return false;
    if (levelOps != args["ops"].size()) {
        failLevel(call, levelProblem("invalid_value", "ops", "add_level, move_level and resize_level run in a call of their own",
                                     "split the call: the Level ops first, then edit_tilemap {create: {parent: <Level>}, ...} for a Level's content"));
        return true;
    }
    for (const char* key : {"create", "tileset", "texture", "layer", "layout", "cell_size", "rects", "replace_rects", "origin"}) {
        if (hasLevelArg(args, key)) {
            failLevel(call, levelProblem("invalid_value", key, std::string(key) + " applies to a Grid, not to the Level ops",
                                         "drop it; give a Level content in a later call: edit_tilemap {create: {parent: <Level>}, ...}"));
            return true;
        }
    }
    Project* project = call->ctx().project();
    std::string refError;
    SceneProject* sceneProject = McpRefs::resolveScene(project, args.contains("scene") ? args["scene"] : Json(), refError);
    if (!sceneProject || !sceneProject->scene) {
        failLevel(call, levelProblem("invalid_value", "scene", refError.empty() ? "no scene" : refError, "pass an open scene"));
        return true;
    }
    if (sceneProject->playState != ScenePlayState::STOPPED) {
        failLevel(call, levelProblem("play_mode", "scene", "Scene " + std::to_string(sceneProject->id) + " is playing", "stop play mode first"));
        return true;
    }
    LevelOpsState e;
    e.project = project;
    e.sceneProject = sceneProject;
    e.scene = sceneProject->scene;
    if (hasLevelArg(args, "entity")) {
        e.callEntity = McpRefs::resolveEntity(sceneProject, args["entity"], refError);
        if (e.callEntity == NULL_ENTITY) {
            failLevel(call, levelProblem("unknown_level", "entity", refError, levelNames(e.scene)));
            return true;
        }
    }
    const bool preview = hasLevelArg(args, "preview") && args["preview"].is_boolean() && args["preview"].get<bool>();
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    const size_t mark = history->mark();
    std::string stepName;
    for (size_t i = 0; i < args["ops"].size(); i++) {
        const Json& op = args["ops"][i];
        const std::string kind = opKindOf(op);
        LevelProblem error;
        bool ok = false;
        if (kind == "add_level") ok = addLevelOp(e, op, error);
        else if (kind == "move_level") ok = rectLevelOp(e, op, false, error);
        else ok = rectLevelOp(e, op, true, error);
        if (!ok) {
            rollBackTo(history, mark);
            McpValues::refreshTransforms(sceneProject);
            failLevel(call, error, "ops[" + std::to_string(i) + "]");
            return true;
        }
        const std::string name = kind == "add_level" ? "Create Level" : kind == "move_level" ? "Move Level" : "Resize Level";
        stepName = stepName.empty() || stepName == name ? name : "Edit Levels";
    }
    McpValues::refreshTransforms(sceneProject);

    // the touched Levels as they stand now, with their neighbours and counts
    Json levelsJson = Json::array();
    leveloverview::Overview picture;
    for (Entity level : e.touched) {
        if (!e.scene->isEntityCreated(level)) continue;
        const leveloverview::Overview one = leveloverview::overviewOf(e.scene, level);
        if (one.levels.empty()) continue;
        levelsJson.push_back(levelJson(sceneProject, one.levels.front(), e.created.count(level) > 0));
    }
    // the image: the World (or the root's Levels) of the last Level touched
    ToolResult reply;
    Json imageInfo;
    const bool wantImage = hasLevelArg(args, "image") && args["image"].is_boolean() && args["image"].get<bool>();
    if (wantImage && !e.touched.empty()) {
        const Entity last = e.touched.back();
        const Entity world = levels::worldOf(e.scene, last);
        picture = leveloverview::overviewOf(e.scene, world != NULL_ENTITY ? world : last);
        ToolImage image;
        if (overviewPicture(e.scene, picture, image, imageInfo)) reply.images.push_back(std::move(image));
    }

    if (preview) {
        rollBackTo(history, mark);
        McpValues::refreshTransforms(sceneProject);
    } else {
        history->groupSince(mark, stepName);
    }
    Json result = {{"kind", "levels"}, {"levels", levelsJson}, {"warnings", e.warnings}, {"preview", preview}};
    if (!imageInfo.is_null()) result["image"] = imageInfo;
    if (preview) {
        result["next"] = "A preview: nothing was written. Call again without preview to apply it.";
    } else if (!e.created.empty()) {
        const std::string name = e.scene->getEntityName(*e.created.begin());
        result["next"] = "Give \"" + name + "\" content: edit_tilemap {create: {parent: \"" + name + "\"}, tileset: ...}; "
                         "get_tilemap on its Level World lists every Level's neighbours.";
    }
    reply.text = std::string(preview ? "Preview only (nothing written). " : "") + std::to_string(levelOps) + " Level op" + (levelOps == 1 ? "" : "s") + ", " +
                 std::to_string(levelsJson.size()) + " Level" + (levelsJson.size() == 1 ? "" : "s") + " made or changed" +
                 (preview ? "." : " (one undo step).") + (e.warnings.empty() ? "" : " " + e.warnings.front());
    reply.structured = result;
    call->reply(std::move(reply));
    return true;
}

bool getLevels(const CallPtr& call) {
    const Json& args = call->args();
    if (!hasLevelArg(args, "entity")) return false;
    Project* project = call->ctx().project();
    std::string refError;
    SceneProject* sceneProject = McpRefs::resolveScene(project, args.contains("scene") ? args["scene"] : Json(), refError);
    if (!sceneProject || !sceneProject->scene) return false;
    Scene* scene = sceneProject->scene;
    const Entity entity = McpRefs::resolveEntity(sceneProject, args["entity"], refError);
    if (entity == NULL_ENTITY) return false;
    if (scene->findComponent<GridComponent>(entity) || scene->findComponent<TilemapLayerComponent>(entity)) return false;
    if (!scene->findComponent<LevelComponent>(entity) && !scene->findComponent<LevelWorldComponent>(entity)) return false;
    if (sceneProject->playState == ScenePlayState::STOPPED) McpValues::refreshTransforms(sceneProject);
    const leveloverview::Overview overview = leveloverview::overviewOf(scene, entity);
    Json levelsJson = Json::array();
    std::vector<std::string> warnings;
    for (const leveloverview::LevelSummary& level : overview.levels) {
        levelsJson.push_back(levelJson(sceneProject, level, false));
        for (const levels::LevelNeighbourOf& neighbour : level.neighbours) {
            if (neighbour.side == levels::LevelSide::Overlap && level.entity < neighbour.level) {
                warnings.push_back("level_overlap: \"" + level.name + "\" and \"" + scene->getEntityName(neighbour.level) + "\" overlap at depth " +
                                   std::to_string(level.box.depth));
            }
        }
    }
    Json result = {{"kind", "levels"}, {"world", worldJson(sceneProject, overview)}, {"levels", levelsJson}, {"warnings", warnings}};
    ToolResult reply;
    reply.text = overviewText(scene, overview);
    const bool wantImage = hasLevelArg(args, "image") && args["image"].is_boolean() && args["image"].get<bool>();
    if (wantImage) {
        ToolImage image;
        Json info;
        if (overviewPicture(scene, overview, image, info)) {
            reply.images.push_back(std::move(image));
            result["image"] = info;
        } else {
            result["warnings"].push_back("image: the Levels have no area to draw");
        }
    }
    reply.structured = result;
    call->reply(std::move(reply));
    return true;
}

} // namespace tilemaplevelops

} // namespace jasperengine::editor::mcp
