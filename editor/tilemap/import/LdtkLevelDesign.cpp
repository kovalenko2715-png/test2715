// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The LDtk importer's level-design view (docs/specs/S106-level-design.md R67 to R82, D12): worlds
// and their layouts, levels with their rectangles, depths, backgrounds and fields, each layer
// instance as a Values, Tiles, Rules or Objects layer, entities with typed fields, entity
// definitions, enums, and a note for every source item that is not imported. Parsing stays pure:
// nothing here touches the project.

#include "tilemap/import/LdtkLevelDesign.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <set>
#include <utility>

namespace jasperengine::editor::tilemapimport::detail {

    namespace {

        using nlohmann::json;

        std::string ldColorFromInt(int64_t rgb) {
            char text[8];
            std::snprintf(text, sizeof(text), "#%06x", static_cast<unsigned>(rgb & 0xFFFFFF));
            return text;
        }

        bool ldIsHexColor(const std::string& text) {
            std::string hex = text;
            if (!hex.empty() && hex[0] == '#') hex.erase(0, 1);
            if (hex.size() != 6 && hex.size() != 8) return false;
            return std::all_of(hex.begin(), hex.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
        }

        int64_t ldFloorDiv(int64_t a, int64_t b) {
            return a >= 0 ? a / b : (a - b + 1) / b;
        }

        struct LdFieldTypeInfo {
            bool known = false;
            bool tile = false;
            ImportFieldType type = ImportFieldType::String;
            std::string enumName;
            bool isArray = false;
        };

        // A field's __type: "Int", "Array<Point>", "LocalEnum.Item", "ExternEnum.Item", "Enum(Item)", ...
        LdFieldTypeInfo ldFieldType(std::string text) {
            LdFieldTypeInfo info;
            if (text.size() > 7 && text.rfind("Array<", 0) == 0 && text.back() == '>') {
                info.isArray = true;
                text = text.substr(6, text.size() - 7);
            }
            static const std::pair<const char*, ImportFieldType> kPlain[] = {
                {"Int", ImportFieldType::Int},           {"Float", ImportFieldType::Float},      {"Bool", ImportFieldType::Bool},
                {"String", ImportFieldType::String},     {"Multilines", ImportFieldType::Multilines}, {"Text", ImportFieldType::Multilines},
                {"Color", ImportFieldType::Color},       {"FilePath", ImportFieldType::FilePath}, {"Point", ImportFieldType::Point},
                {"EntityRef", ImportFieldType::EntityRef},
            };
            for (const auto& [name, type] : kPlain) {
                if (text == name) {
                    info.known = true;
                    info.type = type;
                    return info;
                }
            }
            if (text == "Tile") {
                info.known = true;
                info.tile = true;
                return info;
            }
            for (const char* prefix : {"LocalEnum.", "ExternEnum."}) {
                const std::string p = prefix;
                if (text.size() > p.size() && text.rfind(p, 0) == 0) {
                    info.known = true;
                    info.type = ImportFieldType::Enum;
                    info.enumName = text.substr(p.size());
                    return info;
                }
            }
            if (text.size() > 6 && text.rfind("Enum(", 0) == 0 && text.back() == ')') {
                info.known = true;
                info.type = ImportFieldType::Enum;
                info.enumName = text.substr(5, text.size() - 6);
            }
            return info;
        }

        // One value of a field instance; false when it does not have the type's shape. `point`
        // turns LDtk's grid point (cx, cy) into the owner's local position (R46)
        bool ldFieldValue(const json& v, ImportFieldType type, const std::function<void(int64_t, int64_t, double&, double&)>& point, ImportFieldValue& out) {
            if (v.is_null()) {
                out.null = true;
                return true;
            }
            switch (type) {
                case ImportFieldType::Int:
                    if (v.is_number_integer()) {
                        out.i = v.get<int64_t>();
                        return true;
                    }
                    if (v.is_number_float() && std::isfinite(v.get<double>()) && std::floor(v.get<double>()) == v.get<double>() && std::fabs(v.get<double>()) < 9.0e15) {
                        out.i = static_cast<int64_t>(v.get<double>());
                        return true;
                    }
                    return false;
                case ImportFieldType::Float:
                    if (!v.is_number() || !std::isfinite(v.get<double>())) return false;
                    out.f = v.get<double>();
                    return true;
                case ImportFieldType::Bool:
                    if (!v.is_boolean()) return false;
                    out.b = v.get<bool>();
                    return true;
                case ImportFieldType::String:
                case ImportFieldType::Multilines:
                case ImportFieldType::FilePath:
                case ImportFieldType::Enum:
                    if (!v.is_string()) return false;
                    out.s = v.get<std::string>();
                    return true;
                case ImportFieldType::Color:
                    if (!v.is_string() || !ldIsHexColor(v.get_ref<const std::string&>())) return false;
                    out.s = normalizeColor(v.get<std::string>());
                    return true;
                case ImportFieldType::Point: {
                    if (!v.is_object()) return false;
                    const auto cx = v.find("cx");
                    const auto cy = v.find("cy");
                    if (cx == v.end() || cy == v.end() || !cx->is_number_integer() || !cy->is_number_integer()) return false;
                    const int64_t x = cx->get<int64_t>();
                    const int64_t y = cy->get<int64_t>();
                    if (x < -kMaxCoordinate || x > kMaxCoordinate || y < -kMaxCoordinate || y > kMaxCoordinate) return false;
                    point(x, y, out.x, out.y);
                    return true;
                }
                case ImportFieldType::EntityRef: {
                    if (!v.is_object()) return false;
                    const auto iid = v.find("entityIid");
                    if (iid == v.end() || !iid->is_string()) return false;
                    out.s = iid->get<std::string>();
                    return true;
                }
            }
            return false;
        }

        class LdtkDesignReader {
        public:
            LdtkDesignReader(const json& root, const SourceContext& ctx, const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan)
                : root(root), ctx(ctx), tilesetIndices(tilesetIndices), plan(plan) {}

            void run(const std::vector<LdtkWorldSource>& worlds, const std::vector<LdtkLevelSource>& levels) {
                defaultGridSize = boundedInt(root, "defaultGridSize", 16, 1, 65536, ctx, "");
                const json* defs = findKey(root, "defs");
                if (!defs || !defs->is_object()) ctx.fail("defs", "the project has no definitions");
                indexLayerDefs(*defs);
                readEnums(*defs);
                readEntityDefs(*defs);
                if (const json* levelFields = findKey(*defs, "levelFields")) readFieldDefs(*levelFields, "defs.levelFields", "level", plan.levelFieldDefs);

                for (const LdtkWorldSource& world : worlds) readWorld(world);
                for (const LdtkLevelSource& level : levels) readLevel(level);
                placeLevels();
                reportUnresolvedReferences();
                reportUnused(*defs);
            }

        private:
            const json& root;
            const SourceContext& ctx;
            const std::map<int64_t, int>& tilesetIndices;
            ImportPlan& plan;
            int defaultGridSize = 16;

            struct LayerDef {
                const json* def = nullptr;
                std::string path;
                std::string type;
                std::string identifier;
            };
            std::map<int64_t, LayerDef> layerDefs;
            std::vector<int64_t> layerDefOrder;
            std::map<int64_t, int> assets;                          // IntGrid layer def uid -> plan.ruleAssets
            std::map<int64_t, std::map<int64_t, std::string>> groupNames;
            std::set<int64_t> convertedRuleDefs;
            std::map<int64_t, size_t> entityDefIndex;
            std::vector<std::pair<double, double>> levelWorldPositions;   // LDtk's worldX, worldY per plan level

            struct PendingReference {
                std::string owner;
                std::string iid;
            };
            std::vector<PendingReference> references;
            std::set<std::string> objectIds;

            void note(std::string kind, std::string name, std::string reason, int64_t count = 1) {
                plan.notImported.push_back({std::move(kind), std::move(name), std::move(reason), count});
            }

            // ---- definitions

            void indexLayerDefs(const json& defs) {
                const json* list = findKey(defs, "layers");
                if (!list) return;
                if (!list->is_array()) ctx.fail("defs.layers", "expected an array");
                for (size_t i = 0; i < list->size(); i++) {
                    const json& def = (*list)[i];
                    const std::string path = indexPath("defs.layers", i);
                    LayerDef info;
                    info.def = &def;
                    info.path = path;
                    info.type = getString(def, "__type", getString(def, "type", "", ctx, path), ctx, path);
                    info.identifier = getString(def, "identifier", "Layer", ctx, path);
                    const int64_t uid = getInt(def, "uid", 0, ctx, path);
                    if (layerDefs.emplace(uid, info).second) layerDefOrder.push_back(uid);
                }
            }

            static size_t arraySize(const json& o, const char* key) {
                const json* list = findKey(o, key);
                return list && list->is_array() ? list->size() : 0;
            }

            void readEnums(const json& defs) {
                for (const char* key : {"enums", "externalEnums"}) {
                    const json* list = findKey(defs, key);
                    if (!list) continue;
                    const std::string listPath = keyPath("defs", key);
                    if (!list->is_array()) ctx.fail(listPath, "expected an array");
                    for (size_t i = 0; i < list->size(); i++) {
                        const json& e = (*list)[i];
                        const std::string path = indexPath(listPath, i);
                        if (!e.is_object()) ctx.fail(path, "expected an enum definition");
                        ImportEnum out;
                        out.name = getString(e, "identifier", "", ctx, path);
                        out.uid = getInt(e, "uid", 0, ctx, path);
                        out.externalFile = getString(e, "externalRelPath", "", ctx, path);
                        if (!out.externalFile.empty()) out.externalFile = joinMapPath(std::string(), out.externalFile);
                        if (const json* values = findKey(e, "values")) {
                            if (!values->is_array()) ctx.fail(keyPath(path, "values"), "expected an array");
                            for (size_t v = 0; v < values->size(); v++) {
                                const std::string valuePath = indexPath(keyPath(path, "values"), v);
                                ImportEnumValue value;
                                value.name = getString((*values)[v], "id", "", ctx, valuePath);
                                if (findKey((*values)[v], "color")) value.color = ldColorFromInt(getInt((*values)[v], "color", 0, ctx, valuePath));
                                out.values.push_back(std::move(value));
                            }
                        }
                        plan.enums.push_back(std::move(out));
                    }
                }
            }

            ImportTileRect readTileRect(const json& rect, const std::string& path) const {
                ImportTileRect out;
                out.sourceTileset = getInt(rect, "tilesetUid", -1, ctx, path);
                const auto found = tilesetIndices.find(out.sourceTileset);
                out.tileset = found == tilesetIndices.end() ? -1 : found->second;
                out.x = boundedInt(rect, "x", 0, 0, 1 << 24, ctx, path);
                out.y = boundedInt(rect, "y", 0, 0, 1 << 24, ctx, path);
                out.w = boundedInt(rect, "w", 0, 0, 1 << 24, ctx, path);
                out.h = boundedInt(rect, "h", 0, 0, 1 << 24, ctx, path);
                return out;
            }

            std::vector<std::string> readStrings(const json& o, const char* key, const std::string& path) const {
                std::vector<std::string> out;
                const json* list = findKey(o, key);
                if (!list) return out;
                if (!list->is_array()) ctx.fail(keyPath(path, key), "expected an array");
                for (size_t i = 0; i < list->size(); i++) out.push_back(asString((*list)[i], ctx, indexPath(keyPath(path, key), i)));
                return out;
            }

            void readEntityDefs(const json& defs) {
                const json* list = findKey(defs, "entities");
                if (!list) return;
                if (!list->is_array()) ctx.fail("defs.entities", "expected an array");
                for (size_t i = 0; i < list->size(); i++) {
                    const json& e = (*list)[i];
                    const std::string path = indexPath("defs.entities", i);
                    if (!e.is_object()) ctx.fail(path, "expected an entity definition");
                    ImportEntityDef out;
                    out.identifier = getString(e, "identifier", "Entity", ctx, path);
                    out.uid = getInt(e, "uid", 0, ctx, path);
                    out.color = normalizeColor(getString(e, "color", "", ctx, path));
                    out.width = boundedInt(e, "width", 0, 0, 1 << 24, ctx, path);
                    out.height = boundedInt(e, "height", 0, 0, 1 << 24, ctx, path);
                    out.resizableX = getBool(e, "resizableX", false, ctx, path);
                    out.resizableY = getBool(e, "resizableY", false, ctx, path);
                    out.keepAspectRatio = getBool(e, "keepAspectRatio", false, ctx, path);
                    out.pivotX = getDouble(e, "pivotX", 0.0, ctx, path);
                    out.pivotY = 1.0 - getDouble(e, "pivotY", 0.0, ctx, path);
                    if (const json* rect = findKey(e, "tileRect")) {
                        out.hasTile = true;
                        out.tile = readTileRect(*rect, keyPath(path, "tileRect"));
                    }
                    out.maxCount = boundedInt(e, "maxCount", 0, 0, 1 << 30, ctx, path);
                    const std::string scope = getString(e, "limitScope", "PerLevel", ctx, path);
                    out.limitScope = scope == "PerLayer" ? "layer" : scope == "PerWorld" ? "world" : "level";
                    const std::string behavior = getString(e, "limitBehavior", "MoveLastOne", ctx, path);
                    out.limitBehavior = behavior == "DiscardOldOnes" ? "discard_old" : behavior == "PreventAdding" ? "prevent" : "move_last";
                    out.tags = readStrings(e, "tags", path);
                    out.doc = getString(e, "doc", "", ctx, path);
                    if (const json* fields = findKey(e, "fieldDefs")) readFieldDefs(*fields, keyPath(path, "fieldDefs"), out.identifier, out.fields);
                    entityDefIndex[out.uid] = plan.entityDefs.size();
                    plan.entityDefs.push_back(std::move(out));
                }
            }

            void readFieldDefs(const json& list, const std::string& listPath, const std::string& owner, std::vector<ImportFieldDef>& out) {
                if (!list.is_array()) ctx.fail(listPath, "expected an array");
                for (size_t i = 0; i < list.size(); i++) {
                    const json& d = list[i];
                    const std::string path = indexPath(listPath, i);
                    if (!d.is_object()) ctx.fail(path, "expected a field definition");
                    ImportFieldDef def;
                    def.name = getString(d, "identifier", "", ctx, path);
                    const std::string typeText = getString(d, "__type", "", ctx, path);
                    const LdFieldTypeInfo info = ldFieldType(typeText);
                    if (!info.known) {
                        note("field_def", owner + "." + def.name, "its type '" + typeText + "' is not imported");
                        continue;
                    }
                    if (info.tile) {
                        note("field_def", owner + "." + def.name, "Tile fields are not imported");
                        continue;
                    }
                    def.type = info.type;
                    if (def.type == ImportFieldType::String && getString(d, "type", "", ctx, path) == "F_Text") def.type = ImportFieldType::Multilines;
                    def.enumName = info.enumName;
                    def.isArray = info.isArray || getBool(d, "isArray", false, ctx, path);
                    def.canBeNull = getBool(d, "canBeNull", true, ctx, path);
                    if (findKey(d, "min")) {
                        def.hasMin = true;
                        def.min = getDouble(d, "min", 0.0, ctx, path);
                    }
                    if (findKey(d, "max")) {
                        def.hasMax = true;
                        def.max = getDouble(d, "max", 0.0, ctx, path);
                    }
                    def.arrayMin = boundedInt(d, "arrayMinLength", -1, -1, 1 << 30, ctx, path);
                    def.arrayMax = boundedInt(d, "arrayMaxLength", -1, -1, 1 << 30, ctx, path);
                    const std::string mode = getString(d, "editorDisplayMode", "Hidden", ctx, path);
                    if (mode == "ValueOnly" || mode == "NameAndValue" || mode == "ArrayCountWithLabel" || mode == "ArrayCountNoLabel") def.gizmo = "label";
                    else if (mode == "Points" || mode == "PointStar") def.gizmo = "points";
                    else if (mode == "PointPath") def.gizmo = "path";
                    else if (mode == "PointPathLoop") def.gizmo = "loop";
                    else if (mode == "RadiusPx") def.gizmo = "radius";
                    else if (mode == "RadiusGrid") {
                        def.gizmo = "radius";
                        def.gizmoUnit = "cells";
                    } else if (mode == "RefLinkBetweenPivots" || mode == "RefLinkBetweenCenters") def.gizmo = "link";
                    if (def.type == ImportFieldType::Color && getBool(d, "useForSmartColor", false, ctx, path)) def.gizmo = "tint";
                    const std::string color = getString(d, "editorDisplayColor", "", ctx, path);
                    if (!color.empty()) def.color = normalizeColor(color);
                    def.tooltip = getString(d, "doc", "", ctx, path);
                    def.autoChain = def.type == ImportFieldType::EntityRef && getBool(d, "autoChainRef", false, ctx, path);
                    if (const json* fallback = findKey(d, "defaultOverride"); fallback && !def.isArray) readDefault(*fallback, def);
                    out.push_back(std::move(def));
                }
            }

            // LDtk's defaultOverride: {"id": "V_Int" | "V_Float" | "V_Bool" | "V_String", "params": [value]}
            static void readDefault(const json& fallback, ImportFieldDef& def) {
                if (!fallback.is_object()) return;
                const auto id = fallback.find("id");
                const auto params = fallback.find("params");
                if (id == fallback.end() || !id->is_string() || params == fallback.end() || !params->is_array() || params->empty()) return;
                const std::string& kind = id->get_ref<const std::string&>();
                const json& p = (*params)[0];
                ImportFieldValue& v = def.defaultValue;
                if (kind == "V_Int" && p.is_number_integer()) {
                    if (def.type == ImportFieldType::Int) v.i = p.get<int64_t>();
                    else if (def.type == ImportFieldType::Float) v.f = static_cast<double>(p.get<int64_t>());
                    else if (def.type == ImportFieldType::Color) v.s = ldColorFromInt(p.get<int64_t>());
                    else return;
                } else if (kind == "V_Float" && p.is_number() && std::isfinite(p.get<double>())) {
                    if (def.type == ImportFieldType::Float) v.f = p.get<double>();
                    else return;
                } else if (kind == "V_Bool" && p.is_boolean()) {
                    if (def.type == ImportFieldType::Bool) v.b = p.get<bool>();
                    else return;
                } else if (kind == "V_String" && p.is_string()) {
                    if (def.type == ImportFieldType::String || def.type == ImportFieldType::Multilines || def.type == ImportFieldType::FilePath || def.type == ImportFieldType::Enum) v.s = p.get<std::string>();
                    else return;
                } else {
                    return;
                }
                def.hasDefault = true;
            }

            // ---- worlds and levels

            void readWorld(const LdtkWorldSource& source) {
                const json& w = *source.world;
                ImportWorld world;
                if (source.path.empty()) {
                    world.name = "World";
                    world.sourceId = getString(w, "dummyWorldIid", getString(w, "iid", "", ctx, ""), ctx, "");
                } else {
                    world.name = getString(w, "identifier", "World", ctx, source.path);
                    world.sourceId = getString(w, "iid", "", ctx, source.path);
                }
                const std::string layout = getString(w, "worldLayout", "Free", ctx, source.path);
                if (layout == "GridVania") world.layout = ImportWorldLayout::GridVania;
                else if (layout == "LinearHorizontal") world.layout = ImportWorldLayout::LinearHorizontal;
                else if (layout == "LinearVertical") world.layout = ImportWorldLayout::LinearVertical;
                else if (layout != "Free") plan.warnings.push_back("World '" + world.name + "' has the unknown layout '" + layout + "'; it imports as Free");
                world.gridWidth = boundedInt(w, "worldGridWidth", 0, 0, 1 << 24, ctx, source.path);
                world.gridHeight = boundedInt(w, "worldGridHeight", 0, 0, 1 << 24, ctx, source.path);
                plan.worlds.push_back(std::move(world));
            }

            // R69: Free and GridVania at worldX, -(worldY + pxHei); the linear layouts in level
            // order, the first level's top-left corner at the origin, each next one to its right
            // (LinearHorizontal) or below it (LinearVertical), as LDtk draws them
            void placeLevels() {
                for (ImportWorld& world : plan.worlds) {
                    double run = 0.0;
                    for (int index : world.levels) {
                        ImportLevel& level = plan.levels[static_cast<size_t>(index)];
                        const auto [worldX, worldY] = levelWorldPositions[static_cast<size_t>(index)];
                        switch (world.layout) {
                            case ImportWorldLayout::Free:
                            case ImportWorldLayout::GridVania:
                                level.x = worldX;
                                level.y = -(worldY + level.height);
                                break;
                            case ImportWorldLayout::LinearHorizontal:
                                level.x = run;
                                level.y = -level.height;
                                run += level.width;
                                break;
                            case ImportWorldLayout::LinearVertical:
                                level.x = 0.0;
                                level.y = -(run + level.height);
                                run += level.height;
                                break;
                        }
                    }
                }
            }

            void readLevel(const LdtkLevelSource& source) {
                const json& lv = *source.level;
                const SourceContext& lctx = source.ctx;
                const std::string& path = source.path;
                const std::string name = getString(lv, "identifier", "Level", lctx, path);
                const json* instances = findKey(lv, "layerInstances");
                if (!instances || !instances->is_array()) {
                    note("level", name, "it has no layer instances");
                    return;
                }

                ImportLevel level;
                level.name = name;
                level.sourceId = getString(lv, "iid", "", lctx, path);
                level.world = source.world;
                level.width = getDouble(lv, "pxWid", 0.0, lctx, path);
                level.height = getDouble(lv, "pxHei", 0.0, lctx, path);
                level.depth = boundedInt(lv, "worldDepth", 0, -(1 << 24), 1 << 24, lctx, path);
                readBackground(lv, path, lctx, level);

                const double height = level.height;
                const int grid = defaultGridSize;
                readFieldInstances(findKey(lv, "fieldInstances"), keyPath(path, "fieldInstances"), lctx, level.name,
                                   [grid, height](int64_t cx, int64_t cy, double& x, double& y) {
                                       x = (static_cast<double>(cx) + 0.5) * grid;
                                       y = height - (static_cast<double>(cy) + 0.5) * grid;
                                   },
                                   level.fields);

                // back to front; a Rules layer finds the Values layer it reads once all exist
                std::vector<int64_t> defUids;
                std::vector<int64_t> sources;   // a Rules layer's source layer def uid, else 0
                for (size_t reverse = instances->size(); reverse-- > 0;) {
                    const std::string layerPath = indexPath(keyPath(path, "layerInstances"), reverse);
                    const json& instance = (*instances)[reverse];
                    if (!instance.is_object()) lctx.fail(layerPath, "expected a layer instance");
                    readLayer(instance, layerPath, lctx, level, defUids, sources);
                }
                for (size_t i = 0; i < level.layers.size(); i++) {
                    if (level.layers[i].kind != ImportLayerKind::Rules || sources[i] == 0 || level.layers[i].valueSource >= 0) continue;
                    for (size_t j = 0; j < level.layers.size(); j++) {
                        if (level.layers[j].kind == ImportLayerKind::Values && defUids[j] == sources[i]) level.layers[i].valueSource = static_cast<int>(j);
                    }
                }

                const int index = static_cast<int>(plan.levels.size());
                if (source.world >= 0 && source.world < static_cast<int>(plan.worlds.size())) plan.worlds[static_cast<size_t>(source.world)].levels.push_back(index);
                levelWorldPositions.emplace_back(getDouble(lv, "worldX", 0.0, lctx, path), getDouble(lv, "worldY", 0.0, lctx, path));
                plan.levels.push_back(std::move(level));
            }

            void readBackground(const json& lv, const std::string& path, const SourceContext& lctx, ImportLevel& level) {
                ImportLevelBackground& bg = level.background;
                std::string color = getString(lv, "__bgColor", "", lctx, path);
                if (color.empty()) color = getString(lv, "bgColor", "", lctx, path);
                if (color.empty()) color = getString(root, "defaultLevelBgColor", "", ctx, "");
                if (!color.empty()) bg.color = normalizeColor(color);
                const std::string image = getString(lv, "bgRelPath", "", lctx, path);
                if (image.empty()) return;
                bg.image = joinMapPath(std::string(), image);
                const std::string mode = getString(lv, "bgPos", "Unscaled", lctx, path);
                bg.mode = mode == "Contain" ? "contain" : mode == "Cover" ? "cover" : mode == "CoverDirty" ? "cover_dirty" : mode == "Repeat" ? "repeat" : "unscaled";
                bg.pivotX = getDouble(lv, "bgPivotX", 0.5, lctx, path);
                bg.pivotY = 1.0 - getDouble(lv, "bgPivotY", 0.5, lctx, path);
                const json* pos = findKey(lv, "__bgPos");
                if (!pos) return;
                const std::string posPath = keyPath(path, "__bgPos");
                const auto numbers = [&](const char* key, size_t count, double* out) {
                    const json* list = findKey(*pos, key);
                    if (!list) return;
                    if (!list->is_array() || list->size() != count) lctx.fail(keyPath(posPath, key), "expected " + std::to_string(count) + " numbers");
                    for (size_t i = 0; i < count; i++) out[i] = asDouble((*list)[i], lctx, keyPath(posPath, key));
                };
                double topLeft[2] = {0.0, 0.0};
                double scale[2] = {1.0, 1.0};
                double crop[4] = {0.0, 0.0, 0.0, 0.0};
                numbers("topLeftPx", 2, topLeft);
                numbers("scale", 2, scale);
                numbers("cropRect", 4, crop);
                bg.x = topLeft[0];
                bg.y = -topLeft[1];
                bg.scaleX = scale[0];
                bg.scaleY = scale[1];
                bg.cropX = crop[0];
                bg.cropY = crop[1];
                bg.cropWidth = crop[2];
                bg.cropHeight = crop[3];
            }

            void readFieldInstances(const json* list, const std::string& path, const SourceContext& lctx, const std::string& owner,
                                    const std::function<void(int64_t, int64_t, double&, double&)>& point, std::vector<ImportField>& out) {
                if (!list) return;
                if (!list->is_array()) lctx.fail(path, "expected an array of field instances");
                for (size_t i = 0; i < list->size(); i++) {
                    const json& fi = (*list)[i];
                    const std::string fieldPath = indexPath(path, i);
                    if (!fi.is_object()) lctx.fail(fieldPath, "expected a field instance");
                    ImportField field;
                    field.name = getString(fi, "__identifier", "", lctx, fieldPath);
                    const std::string typeText = getString(fi, "__type", "", lctx, fieldPath);
                    const std::string where = owner + "." + field.name;
                    const LdFieldTypeInfo info = ldFieldType(typeText);
                    if (!info.known) {
                        note("field", where, "its type '" + typeText + "' is not imported");
                        continue;
                    }
                    if (info.tile) {
                        note("field", where, "Tile fields are not imported");
                        continue;
                    }
                    field.type = info.type;
                    field.enumName = info.enumName;
                    field.isArray = info.isArray;
                    const auto valueIt = fi.find("__value");
                    const json null;
                    const json& value = valueIt == fi.end() ? null : *valueIt;
                    bool ok = true;
                    if (field.isArray) {
                        if (value.is_array()) {
                            for (const json& item : value) {
                                ImportFieldValue v;
                                ok = ok && ldFieldValue(item, field.type, point, v);
                                field.values.push_back(std::move(v));
                            }
                        } else if (!value.is_null()) {
                            ok = false;
                        }
                    } else {
                        ImportFieldValue v;
                        ok = ldFieldValue(value, field.type, point, v);
                        field.values.push_back(std::move(v));
                    }
                    if (!ok) {
                        note("field", where, "its value does not convert to " + typeText);
                        continue;
                    }
                    if (field.type == ImportFieldType::EntityRef) {
                        for (const ImportFieldValue& v : field.values) {
                            if (!v.null) references.push_back({where, v.s});
                        }
                    }
                    out.push_back(std::move(field));
                }
            }

            // ---- layers

            int tilesetOf(const json& instance, const std::string& path, const SourceContext& lctx) const {
                const json* overrideUid = findKey(instance, "overrideTilesetUid");
                const json* uid = overrideUid ? overrideUid : findKey(instance, "__tilesetDefUid");
                if (!uid) return -1;
                const auto found = tilesetIndices.find(asInt(*uid, lctx, keyPath(path, "__tilesetDefUid")));
                return found == tilesetIndices.end() ? -1 : found->second;
            }

            const LayerDef* layerDef(int64_t uid) const {
                const auto found = layerDefs.find(uid);
                return found == layerDefs.end() ? nullptr : &found->second;
            }

            void readLayer(const json& instance, const std::string& path, const SourceContext& lctx, ImportLevel& level, std::vector<int64_t>& defUids, std::vector<int64_t>& sources) {
                const std::string name = getString(instance, "__identifier", "", lctx, path);
                const std::string type = getString(instance, "__type", "", lctx, path);
                const std::string where = level.name + "/" + name;
                const int64_t defUid = getInt(instance, "layerDefUid", 0, lctx, path);
                const LayerDef* def = layerDef(defUid);

                ImportLevelLayer base;
                base.name = name;
                base.sourceId = getString(instance, "iid", "", lctx, path);
                base.gridSize = boundedInt(instance, "__gridSize", defaultGridSize, 1, 65536, lctx, path);
                base.width = boundedInt(instance, "__cWid", 0, 0, 1 << 24, lctx, path);
                base.height = boundedInt(instance, "__cHei", 0, 0, 1 << 24, lctx, path);
                base.offsetX = getDouble(instance, "__pxTotalOffsetX", 0.0, lctx, path);
                base.offsetY = -getDouble(instance, "__pxTotalOffsetY", 0.0, lctx, path);
                base.visible = getBool(instance, "visible", true, lctx, path);
                base.opacity = static_cast<float>(std::clamp(getDouble(instance, "__opacity", 1.0, lctx, path), 0.0, 1.0));
                if (def && (getDouble(*def->def, "parallaxFactorX", 0.0, ctx, def->path) != 0.0 || getDouble(*def->def, "parallaxFactorY", 0.0, ctx, def->path) != 0.0)) {
                    note("parallax", where, "parallax is not imported: the layer scrolls with the level");
                }

                const auto push = [&](ImportLevelLayer layer, int64_t source) {
                    level.layers.push_back(std::move(layer));
                    defUids.push_back(defUid);
                    sources.push_back(source);
                };

                if (type == "Entities") {
                    ImportLevelLayer layer = base;
                    layer.kind = ImportLayerKind::Objects;
                    readEntities(instance, path, lctx, level.name, layer);
                    push(std::move(layer), 0);
                } else if (type == "Tiles") {
                    ImportLevelLayer layer = base;
                    layer.kind = ImportLayerKind::Tiles;
                    layer.tileset = tilesetOf(instance, path, lctx);
                    readGridTiles(instance, path, lctx, where, layer);
                    push(std::move(layer), 0);
                } else if (type == "IntGrid") {
                    if (!def) {
                        note("layer", where, "its layer definition is missing from the project");
                        return;
                    }
                    ImportLevelLayer values = base;
                    values.kind = ImportLayerKind::Values;
                    values.ruleAsset = assetFor(defUid);
                    readValues(instance, path, lctx, where, values);
                    push(std::move(values), 0);
                    if (arraySize(*def->def, "autoRuleGroups") > 0 || arraySize(instance, "autoLayerTiles") > 0) {
                        ImportLevelLayer art = base;
                        art.kind = ImportLayerKind::Rules;
                        art.name = name + " Tiles";
                        art.sourceId = base.sourceId + ":rules";
                        art.ruleAsset = level.layers.back().ruleAsset;
                        art.valueSource = static_cast<int>(level.layers.size()) - 1;
                        readArt(instance, path, lctx, where, defUid, *def, art);
                        push(std::move(art), defUid);
                    }
                } else if (type == "AutoLayer") {
                    ImportLevelLayer art = base;
                    art.kind = ImportLayerKind::Rules;
                    int64_t source = 0;
                    if (def) {
                        source = getInt(*def->def, "autoSourceLayerDefUid", 0, ctx, def->path);
                        const LayerDef* sourceDef = layerDef(source);
                        if (sourceDef && sourceDef->type == "IntGrid") art.ruleAsset = assetFor(source);
                        else source = 0;
                        readArt(instance, path, lctx, where, defUid, *def, art);
                    } else {
                        readAutoTiles(instance, path, lctx, where, art);
                    }
                    push(std::move(art), source);
                } else {
                    note("layer", where, "its type '" + type + "' is not imported");
                }
            }

            void readArt(const json& instance, const std::string& path, const SourceContext& lctx, const std::string& where, int64_t defUid, const LayerDef& def, ImportLevelLayer& art) {
                art.tileset = tilesetOf(instance, path, lctx);
                if (art.ruleAsset >= 0 && arraySize(*def.def, "autoRuleGroups") > 0) art.ruleLayer = def.identifier;
                art.seed = static_cast<uint32_t>(getInt(instance, "seed", 0, lctx, path) & 0xFFFFFFFF);
                if (const json* optional = findKey(instance, "optionalRules")) {
                    if (!optional->is_array()) lctx.fail(keyPath(path, "optionalRules"), "expected an array");
                    const auto names = groupNames.find(defUid);
                    for (size_t i = 0; i < optional->size(); i++) {
                        const int64_t group = asInt((*optional)[i], lctx, indexPath(keyPath(path, "optionalRules"), i));
                        if (names == groupNames.end()) continue;
                        const auto name = names->second.find(group);
                        if (name != names->second.end() && std::find(art.enabledGroups.begin(), art.enabledGroups.end(), name->second) == art.enabledGroups.end()) {
                            art.enabledGroups.push_back(name->second);
                        }
                    }
                }
                readAutoTiles(instance, path, lctx, where, art);
            }

            // A tile instance: false (and counted by the caller) when its src is no tile of the layer's tileset
            struct LdTile {
                int64_t px = 0;
                int64_t py = 0;
                int64_t id = -1;
                uint32_t flags = 0;
                uint8_t alpha = 255;
                int64_t coord = -1;    // LDtk's d[1] of an auto-layer tile: the cell its rule matched
            };

            bool readTile(const json& tile, const std::string& path, const SourceContext& lctx, int tileset, LdTile& out) const {
                if (!tile.is_object()) lctx.fail(path, "expected a tile");
                const auto point = [&](const char* key, int64_t& x, int64_t& y) {
                    const json* p = findKey(tile, key);
                    if (!p || !p->is_array() || p->size() != 2) lctx.fail(keyPath(path, key), "expected [x, y]");
                    x = asInt((*p)[0], lctx, keyPath(path, key));
                    y = asInt((*p)[1], lctx, keyPath(path, key));
                    if (x < -kMaxCoordinate || x > kMaxCoordinate || y < -kMaxCoordinate || y > kMaxCoordinate) lctx.fail(keyPath(path, key), "is out of range");
                };
                int64_t sx = 0, sy = 0;
                point("px", out.px, out.py);
                point("src", sx, sy);
                if (tileset < 0) return false;
                out.id = ldtkTileId(plan.tilesets[static_cast<size_t>(tileset)].data, sx, sy);
                if (out.id < 0) return false;
                const int64_t flip = getInt(tile, "f", 0, lctx, path);
                if (flip & 1) out.flags |= TILE_FLIP_X;
                if (flip & 2) out.flags |= TILE_FLIP_Y;
                out.alpha = static_cast<uint8_t>(std::lround(std::clamp(getDouble(tile, "a", 1.0, lctx, path), 0.0, 1.0) * 255.0));
                if (const json* d = findKey(tile, "d"); d && d->is_array() && d->size() >= 2) out.coord = asInt((*d)[1], lctx, keyPath(path, "d"));
                return true;
            }

            // R72: a cell's first tile, when on the grid and opaque, is the cell; every other tile
            // is baked with its offset and alpha, in the file's order. Nothing snaps
            void readGridTiles(const json& instance, const std::string& path, const SourceContext& lctx, const std::string& where, ImportLevelLayer& layer) {
                const json* tiles = findKey(instance, "gridTiles");
                if (!tiles) return;
                if (!tiles->is_array()) lctx.fail(keyPath(path, "gridTiles"), "expected an array");
                const int g = layer.gridSize;
                std::set<std::pair<int64_t, int64_t>> seen;
                int64_t outside = 0;
                for (size_t i = 0; i < tiles->size(); i++) {
                    LdTile t;
                    if (!readTile((*tiles)[i], indexPath(keyPath(path, "gridTiles"), i), lctx, layer.tileset, t)) {
                        outside++;
                        continue;
                    }
                    const int64_t cx = ldFloorDiv(t.px, g);
                    const int64_t cy = ldFloorDiv(t.py, g);
                    const bool first = seen.insert({cx, cy}).second;
                    const bool onGrid = t.px == cx * g && t.py == cy * g;
                    const uint32_t value = makeCellValue(static_cast<int32_t>(t.id), t.flags);
                    if (first && onGrid && t.alpha == 255) {
                        layer.cells.push_back(ImportCell{static_cast<int32_t>(cx), static_cast<int32_t>(-1 - cy), value, 0});
                    } else {
                        layer.baked.push_back({static_cast<int32_t>(cx), static_cast<int32_t>(-1 - cy), value, static_cast<int32_t>(t.px - cx * g), static_cast<int32_t>(-(t.py - cy * g)), t.alpha});
                    }
                }
                std::sort(layer.cells.begin(), layer.cells.end(), [](const ImportCell& a, const ImportCell& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
                if (outside > 0) note("tile", where, "their src is no tile of the layer's tileset", outside);
            }

            // An auto-layer's tiles, all baked, anchored at the cell their rule matched (LDtk's d)
            void readAutoTiles(const json& instance, const std::string& path, const SourceContext& lctx, const std::string& where, ImportLevelLayer& layer) {
                const json* tiles = findKey(instance, "autoLayerTiles");
                if (!tiles) return;
                if (!tiles->is_array()) lctx.fail(keyPath(path, "autoLayerTiles"), "expected an array");
                const int g = layer.gridSize;
                const int64_t cells = static_cast<int64_t>(layer.width) * layer.height;
                int64_t outside = 0;
                int64_t far = 0;
                for (size_t i = 0; i < tiles->size(); i++) {
                    LdTile t;
                    if (!readTile((*tiles)[i], indexPath(keyPath(path, "autoLayerTiles"), i), lctx, layer.tileset, t)) {
                        outside++;
                        continue;
                    }
                    int64_t cx = ldFloorDiv(t.px, g);
                    int64_t cy = ldFloorDiv(t.py, g);
                    if (t.coord >= 0 && t.coord < cells && layer.width > 0) {
                        cx = t.coord % layer.width;
                        cy = t.coord / layer.width;
                    }
                    const int64_t offsetX = t.px - cx * g;
                    const int64_t offsetY = -(t.py - cy * g);
                    // the entries store 16-bit offsets (R35)
                    if (offsetX < -32768 || offsetX > 32767 || offsetY < -32768 || offsetY > 32767) {
                        far++;
                        continue;
                    }
                    layer.baked.push_back({static_cast<int32_t>(cx), static_cast<int32_t>(-1 - cy), makeCellValue(static_cast<int32_t>(t.id), t.flags),
                                           static_cast<int32_t>(offsetX), static_cast<int32_t>(offsetY), t.alpha});
                }
                if (outside > 0) note("tile", where, "their src is no tile of the layer's tileset", outside);
                if (far > 0) note("tile", where, "they lie more than 32767 pixels from the cell of their rule", far);
            }

            // R70: values keep their numbers; one the table lacks, or above 254, is reported
            void readValues(const json& instance, const std::string& path, const SourceContext& lctx, const std::string& where, ImportLevelLayer& layer) {
                const json* csv = findKey(instance, "intGridCsv");
                if (!csv) return;
                if (!csv->is_array()) lctx.fail(keyPath(path, "intGridCsv"), "expected an array");
                const int64_t needed = static_cast<int64_t>(layer.width) * layer.height;
                if (csv->empty()) return;
                if (static_cast<int64_t>(csv->size()) != needed) lctx.fail(keyPath(path, "intGridCsv"), "has " + std::to_string(csv->size()) + " cells, the layer needs " + std::to_string(needed));
                std::set<int64_t> known;
                if (layer.ruleAsset >= 0) {
                    for (const ImportValueDef& v : plan.ruleAssets[static_cast<size_t>(layer.ruleAsset)].values) known.insert(v.value);
                }
                int64_t above = 0;
                int64_t unknown = 0;
                for (int row = 0; row < layer.height; row++) {
                    for (int col = 0; col < layer.width; col++) {
                        const size_t index = static_cast<size_t>(row) * static_cast<size_t>(layer.width) + static_cast<size_t>(col);
                        const int64_t value = asInt((*csv)[index], lctx, indexPath(keyPath(path, "intGridCsv"), index));
                        if (value == 0) continue;
                        if (known.count(value) == 0) {
                            if (value > 254) above++;
                            else unknown++;
                            continue;
                        }
                        layer.values.push_back({col, -1 - row, static_cast<uint8_t>(value)});
                    }
                }
                std::sort(layer.values.begin(), layer.values.end(), [](const ImportValueCell& a, const ImportValueCell& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
                if (above > 0) note("value_cell", where, "their value is above 254, the most a Values layer holds", above);
                if (unknown > 0) note("value_cell", where, "their value is not defined by the layer", unknown);
            }

            void readEntities(const json& instance, const std::string& path, const SourceContext& lctx, const std::string& levelName, ImportLevelLayer& layer) {
                const json* entities = findKey(instance, "entityInstances");
                if (!entities) return;
                const std::string listPath = keyPath(path, "entityInstances");
                if (!entities->is_array()) lctx.fail(listPath, "expected an array");
                for (size_t i = 0; i < entities->size(); i++) {
                    const json& e = (*entities)[i];
                    const std::string ePath = indexPath(listPath, i);
                    if (!e.is_object()) lctx.fail(ePath, "expected an entity instance");
                    ImportObject o;
                    o.identifier = getString(e, "__identifier", "Entity", lctx, ePath);
                    o.sourceId = getString(e, "iid", "", lctx, ePath);
                    o.name = o.identifier;
                    const ImportEntityDef* def = nullptr;
                    if (const auto found = entityDefIndex.find(getInt(e, "defUid", 0, lctx, ePath)); found != entityDefIndex.end()) def = &plan.entityDefs[found->second];
                    double px = 0.0, py = 0.0;
                    if (const json* p = findKey(e, "px")) {
                        if (!p->is_array() || p->size() != 2) lctx.fail(keyPath(ePath, "px"), "expected [x, y]");
                        px = asDouble((*p)[0], lctx, keyPath(ePath, "px"));
                        py = asDouble((*p)[1], lctx, keyPath(ePath, "px"));
                    }
                    o.x = px;
                    o.y = -py;
                    o.width = getDouble(e, "width", def ? def->width : 0.0, lctx, ePath);
                    o.height = getDouble(e, "height", def ? def->height : 0.0, lctx, ePath);
                    o.pivotX = def ? def->pivotX : 0.0;
                    o.pivotY = def ? def->pivotY : 1.0;
                    if (const json* pivot = findKey(e, "__pivot")) {
                        if (!pivot->is_array() || pivot->size() != 2) lctx.fail(keyPath(ePath, "__pivot"), "expected [x, y]");
                        o.pivotX = asDouble((*pivot)[0], lctx, keyPath(ePath, "__pivot"));
                        o.pivotY = 1.0 - asDouble((*pivot)[1], lctx, keyPath(ePath, "__pivot"));
                    }
                    o.resizableX = def && def->resizableX;
                    o.resizableY = def && def->resizableY;
                    const std::string color = getString(e, "__smartColor", "", lctx, ePath);
                    o.color = color.empty() ? (def ? def->color : std::string()) : normalizeColor(color);
                    o.tags = readStrings(e, "__tags", ePath);
                    if (const json* tile = findKey(e, "__tile")) {
                        o.hasTile = true;
                        o.tile = readTileRect(*tile, keyPath(ePath, "__tile"));
                    }
                    const int g = layer.gridSize;
                    readFieldInstances(findKey(e, "fieldInstances"), keyPath(ePath, "fieldInstances"), lctx, levelName + "/" + o.identifier,
                                       [g, px, py](int64_t cx, int64_t cy, double& x, double& y) {
                                           x = (static_cast<double>(cx) + 0.5) * g - px;
                                           y = -((static_cast<double>(cy) + 0.5) * g - py);
                                       },
                                       o.fields);
                    if (!o.sourceId.empty()) objectIds.insert(o.sourceId);
                    layer.objects.push_back(std::move(o));
                }
            }

            // ---- rules

            // The Tile Rules asset of an IntGrid layer definition: its values, its own rules and the
            // rules of every auto-layer reading it, made on first use
            int assetFor(int64_t intGridUid) {
                const auto found = assets.find(intGridUid);
                if (found != assets.end()) return found->second;
                const LayerDef* def = layerDef(intGridUid);
                if (!def || def->type != "IntGrid") return -1;
                std::vector<LdtkRuleLayerSource> ruleLayers;
                if (arraySize(*def->def, "autoRuleGroups") > 0) ruleLayers.push_back({def->def, def->path});
                for (int64_t uid : layerDefOrder) {
                    const LayerDef& other = layerDefs.at(uid);
                    if (other.type == "AutoLayer" && arraySize(*other.def, "autoRuleGroups") > 0 && getInt(*other.def, "autoSourceLayerDefUid", 0, ctx, other.path) == intGridUid) {
                        ruleLayers.push_back({other.def, other.path});
                    }
                }
                LdtkConvertedRules converted = convertLdtkRules(*def->def, def->path, ruleLayers, tilesetIndices, plan, ctx);
                for (const LdtkRuleLayerSource& layer : ruleLayers) convertedRuleDefs.insert(getInt(*layer.def, "uid", 0, ctx, layer.path));
                for (auto& [uid, names] : converted.groupNames) groupNames[uid] = std::move(names);
                const int index = static_cast<int>(plan.ruleAssets.size());
                plan.ruleAssets.push_back(std::move(converted.asset));
                assets[intGridUid] = index;
                return index;
            }

            // ---- what is left

            void reportUnresolvedReferences() {
                for (const PendingReference& r : references) {
                    if (objectIds.count(r.iid) == 0) note("reference", r.owner, "it names the entity " + r.iid + ", which is not in the import");
                }
            }

            void reportUnused(const json& defs) {
                if (const json* tilesets = findKey(defs, "tilesets"); tilesets && tilesets->is_array()) {
                    for (size_t i = 0; i < tilesets->size(); i++) {
                        const std::string path = indexPath("defs.tilesets", i);
                        if (tilesetIndices.count(getInt((*tilesets)[i], "uid", 0, ctx, path)) > 0) continue;
                        note("tileset", getString((*tilesets)[i], "identifier", "", ctx, path), "no tile layer uses it");
                    }
                }
                for (int64_t uid : layerDefOrder) {
                    const LayerDef& def = layerDefs.at(uid);
                    if (def.type == "IntGrid" && assets.count(uid) == 0 && arraySize(*def.def, "intGridValues") > 0) {
                        note("value", def.identifier, "no level uses the layer", static_cast<int64_t>(arraySize(*def.def, "intGridValues")));
                    }
                    const size_t groups = arraySize(*def.def, "autoRuleGroups");
                    if (groups == 0 || convertedRuleDefs.count(uid) > 0) continue;
                    int64_t rules = 0;
                    for (const json& group : *findKey(*def.def, "autoRuleGroups")) rules += static_cast<int64_t>(arraySize(group, "rules"));
                    const LayerDef* source = def.type == "AutoLayer" ? layerDef(getInt(*def.def, "autoSourceLayerDefUid", 0, ctx, def.path)) : nullptr;
                    const std::string reason = def.type == "AutoLayer" && (!source || source->type != "IntGrid") ? "the auto-layer has no IntGrid layer to read" : "no level uses the layer";
                    note("rule_group", def.identifier, reason, static_cast<int64_t>(groups));
                    if (rules > 0) note("rule", def.identifier, reason, rules);
                }
            }
        };

    }

    void readLdtkLevelDesign(const json& root, const SourceContext& ctx, const std::vector<LdtkWorldSource>& worlds,
                             const std::vector<LdtkLevelSource>& levels, const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan) {
        LdtkDesignReader reader(root, ctx, tilesetIndices, plan);
        reader.run(worlds, levels);
    }

}
