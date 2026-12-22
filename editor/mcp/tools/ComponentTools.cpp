// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// W1: the Inspector: get_entity, components (add, remove, reset, copy/paste values),
// set_properties (every property type), set_transform, list_component_types
#include "animation/ClipBinding.h"
#include "animation/SpringBones.h"
#include "component/SpringBonesComponent.h"
#include "command/type/PropertyCmd.h"
#include "preset/Preset.h"
#include "pixelart/PixelPerfectEditor.h"
#include "McpTools.h"
#include "MeshColorTools.h"
#include "component/RectTransformComponent.h"
#include "component/TrailRendererComponent.h"
#include "component/ModelComponent.h"
#include "component/SpriteComponent.h"
#include "component/Transform.h"
#include "component/AudioSourceComponent.h"
#include "object/sound/AudioSourceSlots.h"
#include "component/UIDocumentComponent.h"
#include "component/ParticleSystemComponent.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpRefs.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"
#include "reflect/Reflect.h"

#include "FogProfileAssets.h"
#include "Out.h"
#include "Project.h"
#include "Stream.h"
#include "animation/PlayerModelLayout.h"
#include "command/type/ClipSceneActions.h"
#include "animation/AnimationClipIO.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/AudioSourceSlotCmd.h"
#include "audio/SourceEffectEdit.h"
#include "command/type/ComponentValuesCmd.h"
#include "command/type/CreateClipCmd.h"
#include "command/type/MeshChangeCmd.h"
#include "asset/MeshAssetFiles.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/ObjectTransformCmd.h"
#include "command/type/RemoveComponentCmd.h"
#include "component/CameraFollowComponent.h"
#include "component/FogComponent.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/MeshComponent.h"
#include "component/ObjectLayerComponent.h"
#include "render/FogResolve.h"
#include "pixelart/PaletteMaterial.h"
#include "pixelart/PaletteSwapChecks.h"
#include "registry/TagManager.h"
#include "subsystem/UISystem.h"
#include "subsystem/MeshSystem.h"
#include "tilemap/import/LevelImportApply.h"
#include "util/EntityClipboard.h"
#include "util/FileUtils.h"
#include "util/Util.h"
#include "util/Prefab.h"
#include "util/ScriptOverrideNames.h"
#include "window/InspectorWindow.h"
#include "window/dialog/ComponentAddDialog.h"

#include <optional>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>

namespace jasperengine::editor::mcp {

namespace {

// An Animation Player entry's clips[N].wrap: Custom in Catalog (one byte), named like an enum
bool isPlayerWrap(ComponentType type, const std::string& name) {
    return type == ComponentType::AnimationPlayerComponent && name.compare(0, 6, "clips[") == 0 && name.size() > 6 &&
           name.compare(name.size() - 6, 6, "].wrap") == 0;
}

Json playerWrapNames() {
    Json names = Json::array();
    for (ClipWrapMode wrap : {ClipWrapMode::Default, ClipWrapMode::Once, ClipWrapMode::Loop, ClipWrapMode::PingPong, ClipWrapMode::ClampForever}) {
        names.push_back(anim::wrapName(wrap));
    }
    return names;
}

using namespace schema;

// S106 R80: a property a linked map owns is refused (locked_linked) until the import is unlinked
bool refuseMapOwned(const CallPtr& call, Project* project, SceneProject* scene, const std::vector<Entity>& entities, ComponentType component,
                    const std::string& property) {
    for (Entity entity : entities) {
        if (!tilemapimport::fileOwned(project, scene, entity, component, property)) continue;
        const std::string field = McpRefs::componentName(component) + "." + property;
        const std::string message = tilemapimport::lockedLinkedMessage(field);
        call->fail(message, Json{{"errors", Json::array({Json{{"kind", "locked_linked"}, {"field", field}, {"message", message},
                                                              {"fix", "edit the source map, or set the import root's mapimport.linked to false"}}})}});
        return true;
    }
    return false;
}

constexpr size_t ELIDE_CHARS = 400;

SceneProject* sceneArg(const CallPtr& call) {
    std::string error;
    const Json& args = call->args();
    SceneProject* scene = McpRefs::resolveScene(call->ctx().project(), args.contains("scene") ? args["scene"] : Json(), error);
    if (!scene) {
        call->fail(error);
        return nullptr;
    }
    if (!scene->scene) {
        call->fail(McpRefs::notOpenError(call->ctx().project(), *scene));
        return nullptr;
    }
    return scene;
}

Json componentsArgSchema(const std::string& description) {
    Json schema = {{"type", {"string", "array"}}, {"items", {{"type", "string"}}}};
    if (!description.empty()) schema["description"] = description;
    return schema;
}

bool wildcardMatch(const std::string& pattern, const std::string& text) {
    size_t p = 0, t = 0, star = std::string::npos, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            p++;
            t++;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') p++;
    return p == pattern.size();
}

bool componentListArg(const Json& value, std::vector<ComponentType>& out, std::string& error) {
    out.clear();
    Json list = value.is_array() ? value : Json::array({value});
    if (list.empty()) {
        error = "component is empty.";
        return false;
    }
    for (const Json& item : list) {
        ComponentType type;
        if (!McpRefs::resolveComponent(item, type, error)) return false;
        if (std::find(out.begin(), out.end(), type) == out.end()) out.push_back(type);
    }
    return true;
}

// Elides long strings in YAML-derived values (mesh buffers, embedded textures)
void elideLongStrings(Json& value) {
    if (value.is_string() && value.get<std::string>().size() > 2000) {
        value = "<" + std::to_string(value.get<std::string>().size()) + " chars elided>";
    } else if (value.is_array() || value.is_object()) {
        for (auto& item : value) elideLongStrings(item);
    }
}

std::string layerName(int layer) {
    const std::string name = TagManager::layerToName(layer);
    return name.empty() ? "Layer " + std::to_string(layer) : name;
}

// ------------------------------------------------------------------ get_entity

void getEntityTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    if (args.value("runtime", false)) scene = McpRefs::runtimeScene(project, scene);
    std::string error;
    const Entity entity = McpRefs::resolveEntity(scene, args.contains("entity") ? args["entity"] : Json(), error);
    if (entity == NULL_ENTITY) {
        call->fail(error);
        return;
    }
    Scene* registry = scene->scene;
    // #610: the values the scene holds (its layout at the project canvas), not the Game view's
    std::optional<UISystem::StoredLayout> storedLayout;
    if (scene->playState == ScenePlayState::STOPPED) storedLayout.emplace(registry->findSystem<UISystem>().get());
    if (scene->playState == ScenePlayState::STOPPED) McpValues::refreshTransforms(scene);
    const std::string detail = args.value("detail", std::string("values"));
    if (detail != "summary" && detail != "values" && detail != "full" && detail != "yaml") {
        call->fail("detail must be summary, values, full or yaml.");
        return;
    }

    std::vector<ComponentType> filter;
    if (args.contains("components") && !args["components"].is_null()) {
        if (!componentListArg(args["components"], filter, error)) {
            call->fail(error);
            return;
        }
    }
    std::vector<std::string> propertyGlobs;
    if (args.contains("properties") && args["properties"].is_array()) {
        for (const Json& item : args["properties"]) {
            if (item.is_string()) propertyGlobs.push_back(item.get<std::string>());
        }
    }

    Json data = McpRefs::entityJson(scene, entity);
    data["scene_id"] = scene->id;
    data["active"] = registry->isEntityActive(entity);
    data["active_in_hierarchy"] = registry->isEntityActiveInHierarchy(entity);
    data["tag"] = registry->getEntityTag(entity);
    data["layer"] = registry->getEntityLayer(entity);
    data["layer_name"] = layerName(registry->getEntityLayer(entity));
    // the canvas a UI element's sizes and positions are laid out in: the project canvas outside
    // Play (what the scene saves), whatever size the Game view shows it at
    if (registry->findComponent<RectTransformComponent>(entity)) data["layout_canvas"] = McpValues::layoutCanvas(registry);
    Transform* transform = registry->findComponent<Transform>(entity);
    data["parent"] = McpValues::entityToJson(scene, transform ? transform->parent : NULL_ENTITY);
    {
        Json children = Json::array();
        size_t count = 0;
        auto transforms = registry->getComponentArray<Transform>();
        const size_t size = transforms ? transforms->size() : 0;
        for (size_t i = 0; transform && i < size; i++) {
            if (transforms->getComponentFromIndex(i).parent != entity) continue;
            const Entity child = transforms->getEntity(i);
            if (count++ < 50) children.push_back(Json{{"id", child}, {"name", registry->getEntityName(child)}});
        }
        data["children"] = children;
        data["child_count"] = count;
    }
    const std::vector<Entity> selected = project->getSelectedEntities(scene->id);
    data["selected"] = std::find(selected.begin(), selected.end(), entity) != selected.end();
    if (scene->mainCamera == entity) data["main_camera"] = true;
    if (transform) {
        data["world"] = {
            {"position", McpValues::toJson(transform->worldPosition)},
            {"rotation", McpValues::toJson(transform->worldRotation)},
            {"scale", McpValues::toJson(transform->worldScale)}
        };
    }
    // the size of what it draws (an imported model's, to choose its scale): its meshes and its children's
    if (Json bounds = McpValues::meshBoundsJson(registry, entity); !bounds.is_null()) data["bounds"] = std::move(bounds);
    // a Text Mesh's box in text units and metres (S107 D3)
    if (Json size = McpValues::textMeshSizeJson(registry, entity); !size.is_null()) data.update(size);
    // a model whose meshes are being built again (a new import of its file reloads it on a later
    // frame) has no bounds, or old ones, until get_model_info's loading is false
    if (McpValues::isModelLoading(project, scene->id, entity)) {
        data["loading"] = true;
        data["next"] = {{"tool", "get_model_info"}, {"arguments", {{"entity", entity}}},
                        {"note", "its meshes are being built again: read again once get_model_info's loading is false"}};
    }

    // prefab instance membership and overrides
    Prefab::ObjectOverrides overrides;
    bool hasOverrides = false;
    {
        PrefabObjectRef ref;
        if (project->findPrefabObject(scene->id, entity, ref) && ref.instance) {
            Json prefab = {
                {"path", FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(ref.path))},
                {"instance_root", McpRefs::entityJson(scene, ref.instance->rootEntity)},
                {"is_root", ref.isRoot}
            };
            hasOverrides = project->getPrefabEditOverrides(scene->id, entity, overrides);
            if (hasOverrides && !overrides.empty()) {
                Json props = Json::object();
                for (const auto& [type, names] : overrides.properties) {
                    props[McpRefs::componentName(type)] = Json(std::vector<std::string>(names.begin(), names.end()));
                }
                Json state = Json::array();
                if (overrides.state & PrefabObjectOverrides::StateName) state.push_back("name");
                if (overrides.state & PrefabObjectOverrides::StateActive) state.push_back("active");
                if (overrides.state & PrefabObjectOverrides::StateTag) state.push_back("tag");
                if (overrides.state & PrefabObjectOverrides::StateLayer) state.push_back("layer");
                Json added = Json::array();
                for (ComponentType type : overrides.addedComponents) added.push_back(McpRefs::componentName(type));
                Json removed = Json::array();
                for (ComponentType type : overrides.removedComponents) removed.push_back(McpRefs::componentName(type));
                prefab["overrides"] = {{"properties", props}, {"state", state}, {"added_components", added}, {"removed_components", removed}};
            }
            data["prefab"] = prefab;
        } else if (project->isEditingPrefabAsset(scene->id, entity)) {
            data["prefab"] = {{"editing_asset", true}};
        }
    }

    Json components = Json::object();
    std::string text = data["path"].get<std::string>() + " [" + std::to_string(entity) + "]" +
                       (data["active"].get<bool>() ? "" : " (inactive)") + " components:";
    size_t elided = 0;
    // a mesh's submesh array is fixed-size: only the used submeshes are its properties
    unsigned int usedSubmeshes = 0;
    // (a Sprite's first submesh exists before its first update sets the count)
    if (MeshComponent* mesh = registry->findComponent<MeshComponent>(entity)) {
        usedSubmeshes = std::max(mesh->numSubmeshes, registry->findComponent<SpriteComponent>(entity) ? 1u : 0u);
    }
    auto unusedSubmesh = [usedSubmeshes](ComponentType type, const std::string& name) {
        if (type != ComponentType::MeshComponent || name.compare(0, 10, "submeshes[") != 0) return false;
        return std::strtoul(name.c_str() + 10, nullptr, 10) >= usedSubmeshes;
    };
    // the GUIDs of the asset fields read ("<Component>.<property>" -> GUID, S04)
    Json assetGuids = Json::object();
    // a Pixel Perfect Camera's layout values at the Game view's size outside Play (S41 R23)
    pixelart::refreshEditLayout(*project, scene->scene, entity, scene->playState != ScenePlayState::STOPPED);
    for (ComponentType type : Catalog::findComponents(registry, entity)) {
        if (!filter.empty() && std::find(filter.begin(), filter.end(), type) == filter.end()) continue;
        const std::string name = McpRefs::componentName(type);
        text += " " + name;
        if (detail == "summary") {
            components[name] = Json::object();
            continue;
        }
        if (detail == "yaml") {
            Json yaml = McpValues::yamlToJson(EntityClipboard::encodeComponent(registry, entity, type));
            elideLongStrings(yaml);
            components[name] = yaml;
            continue;
        }
        McpValues::ReadContext ctx;
        ctx.project = project;
        ctx.scene = scene;
        ctx.entity = entity;
        ctx.component = type;
        std::set<std::string> overridden;
        auto overrideIt = overrides.properties.find(type);
        if (hasOverrides && overrideIt != overrides.properties.end()) {
            // listed names: a script property overridden by its class name shows on its index
            for (const std::string& name : overrideIt->second) overridden.insert(ScriptOverrideNames::indexName(registry, entity, type, name));
        }
        Json props = Json::object();
        for (const auto& [propName, property] : Catalog::findEntityProperties(registry, entity, type)) {
            bool explicitlyAsked = false;
            if (!propertyGlobs.empty()) {
                bool match = false;
                for (const std::string& glob : propertyGlobs) {
                    if (wildcardMatch(glob, propName)) {
                        match = true;
                        explicitlyAsked = glob.find_first_of("*?") == std::string::npos;
                        break;
                    }
                }
                if (!match) continue;
            }
            if (!property.ref && property.type != PropertyType::Custom) continue;
            if (unusedSubmesh(type, propName)) continue;
            Json value = McpValues::readProperty(ctx, propName, property);
            std::string guid;
            if (property.ref && property.type == PropertyType::Asset) {
                guid = static_cast<AssetRef*>(property.ref)->guid.str();
            } else if (property.ref && property.type == PropertyType::Texture) {
                guid = static_cast<Texture*>(property.ref)->getPathGuid(0).str();
            } else if (property.ref && property.type == PropertyType::Shader) {
                guid = Stream::shaderRefGuids(*static_cast<ShaderRef*>(property.ref));
            }
            if (!guid.empty()) assetGuids[name + "." + propName] = guid;
            if (detail == "values") {
                if (property.type == PropertyType::Custom && !explicitlyAsked && value.dump().size() > ELIDE_CHARS) {
                    props[propName] = Json{{"$elided", std::to_string(value.is_array() ? value.size() : value.dump().size()) +
                                                       (value.is_array() ? " items" : " chars") +
                                                       "; pass properties: [\"" + propName + "\"] to read it"}};
                    elided++;
                } else {
                    props[propName] = value;
                }
                continue;
            }
            Json entry = {{"type", McpValues::propertyTypeName(property.type)}, {"value", value}};
            if (!guid.empty()) entry["guid"] = guid;
            if (property.def && property.type != PropertyType::Custom) {
                entry["default"] = McpValues::readProperty(ctx, propName, property, true);
            }
            if (property.type == PropertyType::Enum) {
                if (const McpValues::EnumOptions* options = McpValues::enumOptions(type, propName)) {
                    entry["options"] = McpValues::enumNames(*options);
                }
            } else if (property.type == PropertyType::Ease) {
                entry["options"] = McpValues::enumNames(McpValues::easeOptions());
            } else if (isPlayerWrap(type, propName)) {
                entry["type"] = "enum";
                entry["default"] = "default";
                entry["options"] = playerWrapNames();
            }
            if (overridden.count(propName) || overridden.count(PrefabObjectOverrides::WHOLE_COMPONENT)) entry["overridden"] = true;
            // what its reflection table says of it: label, unit, ranges, tooltip, read-only, asset kind, group (S08 R25)
            if (const reflect::ComponentDesc* desc = reflect::find(type)) {
                if (const reflect::FieldDesc* field = reflect::findField(*desc, propName)) entry.update(reflect::fieldMetadata(*field));
            }
            props[propName] = entry;
        }
        // explicitly asked names that are not Catalog properties: the component encoding's keys
        for (const std::string& glob : propertyGlobs) {
            if (glob.find_first_of("*?") != std::string::npos || props.contains(glob)) continue;
            bool found = false;
            Json value = McpValues::readYamlProperty(ctx, glob, found);
            if (found) props[glob] = detail == "full" ? Json{{"type", "custom"}, {"value", value}} : value;
        }
        components[name] = props;
    }
    data["components"] = components;
    // V1 R124: per submesh, what has vertex colors and what is painted (edit mode only: the facade reads the edited scene)
    auto wanted = [&filter](ComponentType type) { return filter.empty() || std::find(filter.begin(), filter.end(), type) != filter.end(); };
    if (detail != "summary" && scene->playState == ScenePlayState::STOPPED &&
        (wanted(ComponentType::MeshComponent) || wanted(ComponentType::ModelComponent) || wanted(ComponentType::VertexColorsComponent))) {
        if (Json colors = vertexColorTargetsJson(project, scene->id, entity); !colors.is_null()) data["vertex_colors"] = colors;
    }
    // several Audio Sources (S97 REQ-28): its own, then its slots, each addressed by its entity
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::AudioSourceComponent) != filter.end()) {
        const std::vector<Entity> slots = AudioSourceSlots::getSlots(registry, entity);
        if (!slots.empty()) {
            Json sources = Json::array();
            if (registry->findComponent<AudioSourceComponent>(entity)) sources.push_back(Json{{"entity", entity}, {"slot", 0}});
            for (Entity slot : slots) {
                sources.push_back(Json{{"entity", slot}, {"slot", registry->getComponent<AudioSourceComponent>(slot).slot}});
            }
            data["audio_sources"] = sources;
            text += ". audio_sources: " + sources.dump();
        }
    }
    // a fluid's runtime state (read only; FluidStats, the matching preset)
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::FluidSimulationComponent) != filter.end()) {
        const Json fluid = McpValues::fluidStatsToJson(registry, entity);
        if (!fluid.is_null()) {
            data["fluid_stats"] = fluid;
            text += ". fluid_stats: " + fluid.dump();
        }
    }
    if (!assetGuids.empty()) data["asset_guids"] = assetGuids;
    // a thick line's ribbon and a trail's stored points as the renderer has them (read only;
    // in Play the trail's points move every frame)
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::LineRendererComponent) != filter.end()) {
        if (const LineRendererComponent* lines = registry->findComponent<LineRendererComponent>(entity)) {
            Json ribbon = Json::object();
            if (lines->widthMultiplier > 0.0f) {
                ribbon["vertices"] = lines->ribbon.vertices.size();
                ribbon["indices"] = lines->ribbon.indices.size();
                ribbon["length"] = McpValues::number(lines->ribbon.length);
                ribbon["loaded"] = lines->loaded && lines->loadedRibbon;
            } else {
                ribbon["hairline"] = true;
                ribbon["segments"] = (lines->mode == LineRendererMode::Polyline) ? lines->polylineSegments.size() : lines->lines.size();
            }
            data["ribbon"] = ribbon;
            text += ". ribbon: " + ribbon.dump();
        }
    }
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::TrailRendererComponent) != filter.end()) {
        if (const TrailRendererComponent* trail = registry->findComponent<TrailRendererComponent>(entity)) {
            Json stats = Json::object();
            stats["points"] = trail->points.size();
            stats["vertices"] = trail->ribbon.vertices.size();
            stats["length"] = McpValues::number(trail->ribbon.length);
            data["trail"] = stats;
            text += ". trail: " + stats.dump();
        }
    }
    // a Video Player's playback (read only; in Play)
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::VideoPlayerComponent) != filter.end()) {
        const Json video = McpValues::videoStatusToJson(registry, entity);
        if (!video.is_null()) {
            data["video"] = video;
            text += ". video: " + video.dump();
        }
    }
    // the Canvas Groups over a UI element (inherited alpha, interactable, click-through)
    const Json groupState = McpValues::canvasGroupStateToJson(registry, entity);
    if (!groupState.is_null()) {
        data["canvas_group_state"] = groupState;
        text += ". canvas_group_state: " + groupState.dump();
    }
    // a Button: where the keyboard, the d-pad and a TV remote move from it (its navigation)
    const Json selectable = McpValues::selectableToJson(registry, entity, false);
    if (!selectable.is_null()) {
        data["selectable"] = selectable;
        text += ". selectable: " + selectable.dump();
    }
    // what its draws read of the scene (phase 3) in their current variants, and the cost
    const Json sceneInputs = McpValues::entitySceneInputsToJson(registry, entity);
    if (!sceneInputs.empty()) {
        uint32_t reads = 0;
        bool error = false;
        for (const Json& entry : sceneInputs) {
            for (const char* key : {"reads", "extra_pass_reads"}) {
                if (!entry.contains(key)) continue;
                for (const Json& name : entry[key]) reads |= name == "scenedepth" ? ShaderRequire_SceneDepth : ShaderRequire_SceneColor;
            }
            error = error || entry.contains("error");
        }
        data["scene_inputs"] = sceneInputs;
        data["scene_inputs_cost"] = Catalog::getSceneInputsCost(reads);
        text += ". Reads the scene " + Catalog::getSceneInputsLabel(reads) + " (" + Catalog::getSceneInputsCost(reads, true) + ")" +
                (error ? "; ERROR: a reader draws in the opaque queue (scene_inputs[].error, .fix)" : "");
    }
    // Palette Swap (S43 R41): per submesh with a palette binding, the row names sprite.palette and
    // shaderParams.paletteRow take ("" is row 0, the source's own colours) and the active row; and
    // R15's warning when its texture is lossy (the swap needs the exact colours)
    if (filter.empty() || std::find(filter.begin(), filter.end(), ComponentType::MeshComponent) != filter.end()) {
        if (const MeshComponent* mesh = registry->findComponent<MeshComponent>(entity)) {
            Json paletteRows = Json::array();
            Json paletteWarnings = Json::array();
            for (unsigned int s = 0; s < usedSubmeshes && s < (unsigned int)mesh->submeshes.stored(); s++) {
                const Material& material = mesh->submeshes[s].material;
                if (jasperengine::pixelart::findPaletteBinding(material)) {
                    paletteRows.push_back({{"submesh", s}, {"rows", jasperengine::pixelart::paletteRowNames(material)},
                                           {"row", jasperengine::pixelart::getPaletteRow(material)}});
                }
                const std::string lossy = jasperengine::editor::pixelart::paletteSwapLossyTexture(*project, material);
                if (!lossy.empty()) {
                    paletteWarnings.push_back({{"kind", "palette_swap_lossy_texture"}, {"submesh", s}, {"message", lossy},
                                               {"fix", "set_texture_import_settings {settings: {quality: \"none\", mipmaps: false}} on the "
                                                       "texture, and Nearest filters (min_filter, mag_filter) on the material's texture"}});
                }
            }
            if (!paletteRows.empty()) {
                data["palette_rows"] = paletteRows;
                text += ". palette_rows: " + paletteRows.dump();
            }
            if (!paletteWarnings.empty()) {
                data["warnings"] = paletteWarnings;
                for (const Json& warning : paletteWarnings) text += ". Warning: " + warning["message"].get<std::string>();
            }
        }
    }
    if (elided) data["note"] = std::to_string(elided) + " large custom value(s) elided; name them in properties to read them.";
    // S106 R119, R121: agents read a Grid or a Level World here and then placed objects or rooms at
    // world positions they computed, off the cells and over other Levels; edit_tilemap's ops do it
    if (registry->findComponent<LevelComponent>(entity) || registry->findComponent<LevelWorldComponent>(entity)) {
        data["next"] = "Before adding or moving a Level, get_tilemap on its Level World lists each Level's rect and neighbours; "
                       "edit_tilemap's add_level, move_level and resize_level change them (jasper://docs/tilemaps).";
    } else if (registry->findComponent<GridComponent>(entity) || registry->findComponent<ObjectLayerComponent>(entity)) {
        data["next"] = "Objects go on its cells with edit_tilemap's place op, never at world positions (jasper://docs/tilemaps).";
    }
    call->ok(text, data);
}

// ------------------------------------------------------------------ set_properties

Json readBack(Project* project, SceneProject* scene, Entity entity, const std::vector<McpValues::Change>& changes) {
    Json out = Json::object();
    for (const McpValues::Change& change : changes) {
        McpValues::ReadContext ctx;
        ctx.project = project;
        ctx.scene = scene;
        ctx.entity = entity;
        ctx.component = change.component;
        const std::string component = McpRefs::componentName(change.component);
        if (!out.contains(component)) out[component] = Json::object();
        const PropertyData property = Catalog::findProperty(scene->scene, entity, change.component, change.property);
        Json value;
        if (property.ref || property.type == PropertyType::Custom) {
            value = McpValues::readProperty(ctx, change.property, property);
        } else {
            bool found = false;
            value = McpValues::readYamlProperty(ctx, change.property, found);
        }
        if (value.dump().size() > 4 * ELIDE_CHARS) value = Json{{"$elided", "read it with get_entity"}};
        out[component][change.property] = value;
    }
    return out;
}

// Camera Follow obstacle avoidance (indicators-camera-avoidance-stick-response R21): a call that
// leaves Avoid Obstacles on with a Min Distance the offset never reaches, or with no layer to hit,
// is refused with the fix; "" otherwise. The values the call sets count, the others are the component's
std::string followAvoidanceError(SceneProject* scene, const std::vector<Entity>& entities, const std::vector<McpValues::Change>& changes) {
    bool touched = false;
    for (const McpValues::Change& change : changes) {
        if (change.component == ComponentType::CameraFollowComponent &&
            (change.property == "avoidObstacles" || change.property == "obstacleMinDistance" || change.property == "offset" ||
             change.property == "lookAtOffset" || change.property == "obstacleLayers"))
            touched = true;
    }
    if (!touched) return {};
    for (Entity entity : entities) {
        const CameraFollowComponent* follow = scene->scene->findComponent<CameraFollowComponent>(entity);
        if (!follow) continue;
        bool avoid = follow->avoidObstacles;
        Vector3 lookAtOffset = follow->lookAtOffset;
        float minDistance = follow->obstacleMinDistance;
        Vector3 offset = follow->offset;
        uint32_t layers = follow->obstacleLayers;
        for (const McpValues::Change& change : changes) {
            if (change.component != ComponentType::CameraFollowComponent || change.op != "set") continue;
            const Json& v = change.value;
            if (change.property == "avoidObstacles" && v.is_boolean()) avoid = v.get<bool>();
            else if (change.property == "obstacleMinDistance" && v.is_number()) minDistance = v.get<float>();
            else if (change.property == "obstacleLayers" && v.is_number_integer()) layers = (uint32_t)v.get<long long>();
            else if ((change.property == "offset" || change.property == "lookAtOffset") && v.is_array() && v.size() == 3 &&
                     v[0].is_number() && v[1].is_number() && v[2].is_number())
                (change.property == "offset" ? offset : lookAtOffset) = Vector3(v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
        }
        if (!avoid) continue;
        // the cast runs from the pivot (target + lookAtOffset) to the camera (target + offset)
        const float length = (offset - lookAtOffset).length();
        char text[320];
        if (length > 0.0f && minDistance >= length) {
            std::snprintf(text, sizeof(text),
                          "obstacleMinDistance %g is not below the pivot distance %g (offset - lookAtOffset): the camera could never be "
                          "pulled in. Lower obstacleMinDistance below %g (or lengthen offset).", minDistance, length, length);
            return text;
        }
        if (layers == 0)
            return "obstacleLayers is 0 (Nothing): no obstacle could block the camera. Set the layers walls are on (1 = Default) "
                   "or turn avoidObstacles off.";
    }
    return {};
}

// A Fog look field its profile sets: a write would not show beneath the profile, so it is refused
// with both ways to change it (docs/specs/S101-vapor.md R43); "" when every change writes normally.
// A call that links or unlinks the profile itself writes against what it links.
std::string profileSetFogFieldError(Project* project, SceneProject* scene, const std::vector<Entity>& entities,
                                    const std::vector<McpValues::Change>& changes) {
    const auto rootName = [](const std::string& property) { return property.substr(0, property.find_first_of(".[")); };
    for (const McpValues::Change& change : changes) {
        if (change.component == ComponentType::FogComponent && rootName(change.property) == "profile") return {};
    }
    for (Entity entity : entities) {
        const FogComponent* fog = scene->scene->findComponent<FogComponent>(entity);
        if (!fog) continue;
        std::string fields;
        Json example = Json::object();
        for (const McpValues::Change& change : changes) {
            FogField field;
            if (change.component != ComponentType::FogComponent || !FogFields::find(rootName(change.property), field) ||
                !FogScene::isFieldSetByProfile(*fog, field))
                continue;
            fields += (fields.empty() ? "" : ", ") + rootName(change.property);
            example[rootName(change.property)] = change.op == "set" ? change.value : Json(nullptr);
        }
        if (fields.empty()) continue;
        const std::string key = FogScene::profileKey(*fog);
        const std::string path = fogprofiles::projectPathOfKey(*project, key);
        const size_t users = fogprofiles::profileUsers(*project, key).count();
        return "The Fog of \"" + McpRefs::entityPath(scene, entity) + "\" takes " + fields + " from its profile " + path + " (used by " +
               std::to_string(users) + " Fog(s) or Fog Zone(s)), so set_properties would not show. For every user: edit_fog_profile "
               "{path: \"" + path + "\", set: " + example.dump() + "}. For this scene only: edit_fog_profile {path: <a new .fogprofile>, "
               "from: {profile: \"" + path + "\"}, set: " + example.dump() + "}, then apply_atmosphere_preset {entity: " +
               std::to_string(entity) + ", preset: <that path>}. Nothing changed.";
    }
    return {};
}

// The .material file each submesh of `entities` is linked to: the scene's link table, or the name a
// prefab instance's material takes from its prefab (McpValues::buildPropertyCommand reads both)
std::map<std::pair<Entity, unsigned int>, std::string> linkedSubmeshes(Project* project, SceneProject* scene,
                                                                       const std::vector<Entity>& entities) {
    std::map<std::pair<Entity, unsigned int>, std::string> links;
    for (Entity entity : entities) {
        const MeshComponent* mesh = scene->scene->findComponent<MeshComponent>(entity);
        if (!mesh) continue;
        for (unsigned int i = 0; i < mesh->numSubmeshes; i++) {
            std::string file = project->getMaterialFilePath(scene->id, entity, i);
            if (file.empty() && Util::isMaterialFile(mesh->submeshes[i].material.name.path)) file = mesh->submeshes[i].material.name.path;
            if (!file.empty()) links[{entity, i}] = file;
        }
    }
    return links;
}

void setPropertiesTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    std::vector<McpValues::Change> changes;
    if (args.contains("changes")) {
        if (!McpValues::parseChanges(args["changes"], changes, error)) {
            call->fail(error);
            return;
        }
    }
    if (args.contains("values")) {
        std::vector<McpValues::Change> more;
        if (!McpValues::parseChanges(args["values"], more, error)) {
            call->fail(error);
            return;
        }
        changes.insert(changes.end(), more.begin(), more.end());
    }
    if (changes.empty()) {
        call->fail("Pass changes: [{component, property, value}] or values: {component: {property: value}}.");
        return;
    }
    // aliases renamed (with a warning), read-only fields and values outside a hard range refused (S08 R26)
    std::vector<std::string> warnings;
    if (!McpValues::checkReflectedChanges(changes, warnings, error)) {
        call->fail(error);
        return;
    }
    for (const McpValues::Change& change : changes) {
        if (refuseMapOwned(call, project, scene, entities, change.component, change.property)) return;
    }
    error = followAvoidanceError(scene, entities, changes);
    if (error.empty()) error = profileSetFogFieldError(project, scene, entities, changes);
    if (!error.empty()) {
        call->fail(error);
        return;
    }
    // #610: values are read and written in the layout the scene holds (the project canvas), as get_entity reads them
    std::optional<UISystem::StoredLayout> storedLayout;
    if (scene->playState == ScenePlayState::STOPPED && scene->scene) storedLayout.emplace(scene->scene->findSystem<UISystem>().get());
    const bool meshChanges = std::any_of(changes.begin(), changes.end(),
                                         [](const McpValues::Change& c) { return c.component == ComponentType::MeshComponent; });
    const auto linkedBefore = meshChanges ? linkedSubmeshes(project, scene, entities)
                                          : std::map<std::pair<Entity, unsigned int>, std::string>();
    auto* multi = new MultiPropertyCmd();
    if (!McpValues::appendChangeCommands(project, scene, entities, changes, *multi, error)) {
        delete multi;
        // the call is one undo step: a refused value refuses all of them (#1005)
        call->fail("Nothing was changed: " + error);
        return;
    }
    const uint32_t sceneId = scene->id;
    // S105 R77: a bake input of a baked light, or a contributor, changed by this edit
    const lightingtools::BakeBaseline bake = lightingtools::bakeBaseline(project, sceneId);
    if (!runSceneCommand(sceneId, multi, error)) {
        call->fail(error);
        return;
    }
    SceneProject* current = project->getScene(sceneId);
    // a value written into a linked material makes it the GameObject's own copy (#568): said, with
    // the way that keeps the link
    std::string unlinked;
    if (!linkedBefore.empty()) {
        // (a material set to null is an unlink asked for)
        std::set<std::string> unlinkAsked;
        for (const McpValues::Change& change : changes) {
            if (change.component == ComponentType::MeshComponent && change.value.is_null()) unlinkAsked.insert(change.property);
        }
        const auto linkedAfter = linkedSubmeshes(project, current, entities);
        for (const auto& [key, file] : linkedBefore) {
            if (linkedAfter.count(key) || unlinkAsked.count("submeshes[" + std::to_string(key.second) + "].material")) continue;
            unlinked += (unlinked.empty() ? "" : ", ") + std::string("submeshes[") + std::to_string(key.second) + "] of \"" +
                        McpRefs::entityPath(current, key.first) + "\" (" + file + ")";
        }
    }
    Json data = {{"scene_id", sceneId}, {"entities", Json::array()}};
    for (Entity entity : entities) data["entities"].push_back(McpRefs::entityJson(current, entity));
    data["values"] = readBack(project, current, entities[0], changes);
    // a model made of parts draws its parts' meshes, not the empty one of its own GameObject
    if (std::any_of(changes.begin(), changes.end(), [](const McpValues::Change& c) { return c.component == ComponentType::MeshComponent; })) {
        for (Entity entity : entities) {
            const MeshComponent* mesh = current->scene->findComponent<MeshComponent>(entity);
            const std::vector<Entity> parts = current->scene->getSystem<MeshSystem>()->getModelParts(entity);
            if (!mesh || mesh->numSubmeshes > 0 || parts.empty()) continue;
            std::string refs;
            for (Entity part : parts) refs += (refs.empty() ? "" : ", ") + McpRefs::entityPath(current, part);
            warnings.push_back("\"" + McpRefs::entityPath(current, entity) + "\" draws " + std::to_string(parts.size()) +
                               " part(s) (" + refs + "): set the mesh on them, or use the Model API in Lua");
        }
    }
    // Removed Parts (#1061): an entry no node of the file matches is kept (a later file may have it), and said
    if (std::any_of(changes.begin(), changes.end(), [](const McpValues::Change& c) {
            return c.component == ComponentType::ModelComponent && c.property == "removedParts"; })) {
        for (Entity entity : entities) {
            const ModelComponent* model = current->scene->findComponent<ModelComponent>(entity);
            if (!model || !model->gltfModel) continue;
            const std::vector<std::string> unmatched = MeshSystem::resolveRemovedParts(*model->gltfModel, model->removedParts).unmatched;
            if (unmatched.empty()) continue;
            std::string list;
            for (const std::string& path : unmatched) list += (list.empty() ? "\"" : ", \"") + path + "\"";
            warnings.push_back("\"" + McpRefs::entityPath(current, entity) + "\": no node of " + model->filename.str() + " matches " +
                               list + " (kept: it leaves the node out once the file has it); get_model_info's mesh_nodes[].path "
                               "names the nodes");
        }
    }
    // S92 R18: a screen document draws in the scene's shared target, so its own count does nothing
    const bool screenMsaa = std::any_of(changes.begin(), changes.end(), [&](const McpValues::Change& c) {
        if (c.component != ComponentType::UIDocumentComponent || c.property != "msaaSamples") return false;
        return std::any_of(entities.begin(), entities.end(), [&](Entity entity) {
            const UIDocumentComponent* document = current->scene->findComponent<UIDocumentComponent>(entity);
            return document && document->renderMode == UIDocumentRenderMode::SCREEN;
        });
    });
    if (screenMsaa)
        data["next"] = "msaaSamples applies to Texture-mode documents only; a screen document's MSAA is the scene's: "
                       "set_scene_settings {html_ui_msaa_samples}.";
    if (!unlinked.empty()) {
        const std::string next = "Unlinked " + unlinked + ": a value written into a linked material makes it the "
                                 "GameObject's own copy (undo relinks). To change a colour or a shader parameter on this "
                                 "object only and keep the link: set_shader_uniform {name, value, submesh, override: true}.";
        data["next"] = data.contains("next") ? data["next"].get<std::string>() + " " + next : next;
    }
    // #1066: a 2D scene's camera made perspective keeps its sorting order while its depth test is off
    if (std::any_of(changes.begin(), changes.end(), [](const McpValues::Change& c) {
            return c.component == ComponentType::CameraComponent && c.property == "type"; })) {
        for (Entity entity : entities) {
            const std::string next = depthTest2DNext(current, entity);
            if (next.empty()) continue;
            data["next"] = data.contains("next") ? data["next"].get<std::string>() + " " + next : next;
            break;
        }
    }
    const std::string bakeNext = lightingtools::bakeNext(project, sceneId, bake);
    if (!bakeNext.empty())
        data["next"] = data.contains("next") ? data["next"].get<std::string>() + " " + bakeNext : bakeNext;
    std::string warningText;
    if (!warnings.empty()) {
        data["warnings"] = warnings;
        for (const std::string& warning : warnings) warningText += " Warning: " + warning + ".";
    }
    call->ok("Set " + std::to_string(changes.size()) + " propert" + (changes.size() == 1 ? "y" : "ies") + " on " +
             std::to_string(entities.size()) + " GameObject(s) (one undo step). New values: " + data["values"].dump() + warningText, data);
}

// ------------------------------------------------------------------ get_inspector_layout

// The rows the Inspector drew for the selection (S08 R28), read two frames after the call so a
// selection made just before it is drawn
void getInspectorLayoutTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    InspectorWindow* inspector = call->ctx().inspectorWindow();
    if (!inspector || !inspector->isOpen()) {
        call->fail("The Inspector is closed: focus_window {\"window\": \"inspector\"} opens it.");
        return;
    }
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    const uint32_t sceneId = scene->id;
    std::vector<Entity> asked;
    if ((args.contains("entity") && !args["entity"].is_null()) || (args.contains("entities") && !args["entities"].is_null())) {
        std::string error;
        if (!McpRefs::resolveEntityArgs(scene, args, asked, error)) {
            call->fail(error);
            return;
        }
        std::vector<Entity> selected = project->getSelectedEntities(sceneId);
        std::vector<Entity> wanted = asked;
        std::sort(selected.begin(), selected.end());
        std::sort(wanted.begin(), wanted.end());
        wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
        if (selected != wanted) {
            call->fail("get_inspector_layout reads what the Inspector draws for the selection: select_entities those "
                       "GameObjects first.");
            return;
        }
    }
    call->afterFrames(2, [call, inspector, sceneId]() {
        Project* project = call->ctx().project();
        const InspectorLayout& layout = inspector->getLastLayout();
        if (layout.frame < 0 || layout.frame + 3 < ImGui::GetFrameCount()) {
            call->fail("The Inspector was not drawn on the last frames (a hidden tab?): focus_window {\"window\": \"inspector\"}.");
            return;
        }
        if (layout.sceneId != sceneId) {
            call->fail("The Inspector shows scene " + std::to_string(layout.sceneId) + ", not " + std::to_string(sceneId) +
                       ": select_scene first.");
            return;
        }
        SceneProject* scene = project->getScene(sceneId);
        Json entities = Json::array();
        for (Entity entity : layout.entities) entities.push_back(McpRefs::entityJson(scene, entity));
        Json rows = Json::array();
        std::string text = std::to_string(layout.rows.size()) + " row(s) for " + std::to_string(layout.entities.size()) + " GameObject(s):";
        std::string lastComponent;
        for (const InspectorLayoutRow& row : layout.rows) {
            const std::string component = McpRefs::componentName(row.component);
            rows.push_back({
                {"component", component},
                {"path", row.path},
                {"label", row.label},
                {"kind", row.kind},
                {"group", row.group},
                {"mixed", row.mixed},
                {"read_only", row.readOnly},
                {"visible", row.visible}
            });
            if (!row.visible) continue;
            if (component != lastComponent) {
                text += "\n" + component + ":";
                lastComponent = component;
            }
            text += " " + row.label + (row.mixed ? " (mixed)" : "") + (row.readOnly ? " (read-only)" : "") + ",";
        }
        if (!text.empty() && text.back() == ',') text.pop_back();
        call->ok(text, Json{{"scene_id", sceneId}, {"entities", entities}, {"rows", rows}});
    });
}

// ------------------------------------------------------------------ set_transform

void setTransformTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    const std::string space = args.value("space", std::string("local"));
    if (space != "local" && space != "world") {
        call->fail("space must be local or world.");
        return;
    }
    // #610: a UI element is moved in the layout the scene holds (the project canvas), as get_entity reads it
    std::optional<UISystem::StoredLayout> storedLayout;
    if (scene->playState == ScenePlayState::STOPPED && scene->scene) storedLayout.emplace(scene->scene->findSystem<UISystem>().get());
    const bool relative = args.value("relative", false);
    if (!args.contains("position") && !args.contains("rotation") && !args.contains("scale")) {
        call->fail("Pass position, rotation and/or scale.");
        return;
    }
    for (const char* key : {"position", "rotation", "scale"}) {
        if (args.contains(key) && refuseMapOwned(call, project, scene, entities, ComponentType::Transform, key)) return;
    }
    Scene* registry = scene->scene;
    const uint32_t sceneId = scene->id;
    if (space == "world" && scene->playState == ScenePlayState::STOPPED) McpValues::refreshTransforms(scene);
    auto* multi = new MultiPropertyCmd();
    for (Entity entity : entities) {
        Transform* transform = registry->findComponent<Transform>(entity);
        if (!transform) {
            delete multi;
            call->fail("\"" + registry->getEntityName(entity) + "\" has no Transform.");
            return;
        }
        const bool world = space == "world";
        Vector3 position = world ? transform->worldPosition : transform->position;
        Quaternion rotation = world ? transform->worldRotation : transform->rotation;
        Vector3 scale = world ? transform->worldScale : transform->scale;
        if (args.contains("position")) {
            Vector3 value = relative ? Vector3::ZERO : position;
            if (!McpValues::parseVector3(args["position"], value)) {
                delete multi;
                call->fail("position must be [x,y,z] (or {x,y,z}).");
                return;
            }
            position = relative ? position + value : value;
        }
        if (args.contains("rotation")) {
            Quaternion value = relative ? Quaternion::IDENTITY : rotation;
            std::string why;
            if (!McpValues::parseQuaternion(args["rotation"], value, &why)) {
                delete multi;
                call->fail("rotation: " + why);
                return;
            }
            rotation = relative ? value * rotation : value;
        }
        if (args.contains("scale")) {
            Vector3 value = relative ? Vector3(1.0f, 1.0f, 1.0f) : scale;
            if (args["scale"].is_number()) {
                const float uniform = args["scale"].get<float>();
                value = Vector3(uniform, uniform, uniform);
            } else if (!McpValues::parseVector3(args["scale"], value)) {
                delete multi;
                call->fail("scale must be [x,y,z] or one number (uniform).");
                return;
            }
            scale = relative ? Vector3(scale.x * value.x, scale.y * value.y, scale.z * value.z) : value;
        }
        if (world && transform->parent != NULL_ENTITY) {
            const Matrix4 worldMatrix = Matrix4::translateMatrix(position) * rotation.getRotationMatrix() * Matrix4::scaleMatrix(scale);
            const Matrix4 local = registry->getComponent<Transform>(transform->parent).modelMatrix.inverse() * worldMatrix;
            multi->addCommand(std::make_unique<ObjectTransformCmd>(project, sceneId, entity, local));
        } else {
            multi->addCommand(std::make_unique<ObjectTransformCmd>(project, sceneId, entity, position, rotation, scale));
        }
    }
    if (!runSceneCommand(sceneId, multi, error)) {
        call->fail(error);
        return;
    }
    SceneProject* current = project->getScene(sceneId);
    Json list = Json::array();
    for (Entity entity : entities) {
        Transform& t = current->scene->getComponent<Transform>(entity);
        Json item = McpRefs::entityJson(current, entity);
        item["local"] = {{"position", McpValues::toJson(t.position)}, {"rotation", McpValues::toJson(t.rotation)}, {"scale", McpValues::toJson(t.scale)}};
        list.push_back(item);
    }
    call->ok("Transform set on " + std::to_string(entities.size()) + " GameObject(s) (one undo step). Local: " +
             list[0]["local"].dump(), Json{{"scene_id", sceneId}, {"entities", list}});
}

// ------------------------------------------------------------------ add / remove / reset

void addComponentTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    // S97 WP-B: Unity's audio filters ("Audio Low Pass Filter") add their effect to the GameObject's
    // Audio Source (REQ-5)
    Json componentArg = args.contains("component") ? args["component"] : Json();
    std::vector<std::string> filterEffects;
    if (componentArg.is_string() || componentArg.is_array()) {
        Json rest = Json::array();
        for (const Json& item : componentArg.is_array() ? componentArg : Json::array({componentArg})) {
            const SourceEffectEdit::FilterAlias* alias = item.is_string() ? SourceEffectEdit::findFilterAlias(item.get<std::string>()) : nullptr;
            if (alias) filterEffects.push_back(alias->effect);
            else rest.push_back(item);
        }
        if (!filterEffects.empty()) componentArg = rest;
    }
    std::vector<ComponentType> types;
    const bool onlyFilters = !filterEffects.empty() && componentArg.empty();
    if (componentArg.is_null() || (!onlyFilters && !componentListArg(componentArg, types, error))) {
        call->fail(args.contains("component") ? error : "Pass component (a name or an array of names).");
        return;
    }
    for (ComponentType type : types) {
        if (!ComponentAddDialog::isListed(type)) {
            call->fail("A " + Catalog::getComponentDisplayName(type) + " (" + McpRefs::componentName(type) +
                       ") cannot be added with Add Component (it is made by the editor, e.g. by create_entity or a prefab).");
            return;
        }
    }
    for (ComponentType type : types) {
        const ComponentType other = Catalog::getConflictingComponent(type);
        if (other != ComponentType::Transform && std::find(types.begin(), types.end(), other) != types.end()) {
            call->fail("A " + Catalog::getComponentDisplayName(type) + " and a " + Catalog::getComponentDisplayName(other) +
                       " cannot share a GameObject: add one of them.");
            return;
        }
        for (Entity entity : entities) {
            const std::string conflict = Catalog::getComponentConflict(scene->scene, entity, type);
            if (!conflict.empty()) {
                call->fail(conflict, Json{{"entity", entity}});
                return;
            }
        }
    }
    // Spring Bones (skeleton-sharing-spring-bones-variations.md R37): its chains from preset and
    // chain_roots (or found by name), checked before anything is added
    // (values: {spring_bones: {preset, chain_roots}}: options of the add, not properties)
    Json values = args.contains("values") ? args["values"] : Json();
    Json springOptions = Json::object();
    if (values.is_object()) {
        for (auto it = values.begin(); it != values.end(); ++it) {
            const reflect::ComponentDesc* desc = reflect::findByKey(it.key());
            if (!desc || desc->type != ComponentType::SpringBonesComponent || !it.value().is_object()) continue;
            for (const char* option : {"preset", "chain_roots"}) {
                if (it.value().contains(option)) springOptions[option] = it.value()[option];
            }
        }
        std::vector<std::string> emptied;
        for (auto it = values.begin(); it != values.end(); ++it) {
            const reflect::ComponentDesc* desc = reflect::findByKey(it.key());
            if (desc && desc->type == ComponentType::SpringBonesComponent && it.value().is_object()) {
                it.value().erase("preset");
                it.value().erase("chain_roots");
                if (it.value().empty()) emptied.push_back(it.key());
            }
        }
        for (const std::string& key : emptied) values.erase(key);
        if (values.empty()) values = Json();
    }
    std::vector<std::pair<Entity, std::vector<SpringBoneChain>>> springChains;
    const bool addsSprings = std::find(types.begin(), types.end(), ComponentType::SpringBonesComponent) != types.end();
    if (!springOptions.empty() && !addsSprings) {
        call->fail("preset and chain_roots are options of adding Spring Bones: add_component {component: \"spring_bones\", values: "
                   "{spring_bones: {preset: \"tail\", chain_roots: [\"Tail1\"]}}}.");
        return;
    }
    if (addsSprings) {
        if (springOptions.contains("preset") && !springOptions["preset"].is_string()) {
            call->fail("values.spring_bones.preset: hair, tail, cloth or antenna, as values: {spring_bones: {preset: \"tail\"}}.");
            return;
        }
        if (springOptions.contains("chain_roots") && (!springOptions["chain_roots"].is_array() ||
                !std::all_of(springOptions["chain_roots"].begin(), springOptions["chain_roots"].end(), [](const Json& j) { return j.is_string(); }))) {
            call->fail("values.spring_bones.chain_roots: bone names, as values: {spring_bones: {chain_roots: [\"Tail1\"]}}.");
            return;
        }
        const std::string preset = springOptions.value("preset", std::string());
        const std::vector<std::string>& presets = anim::springPresetNames();
        if (!preset.empty() && std::find(presets.begin(), presets.end(), preset) == presets.end()) {
            call->fail("values.spring_bones.preset \"" + preset + "\": hair, tail, cloth or antenna.");
            return;
        }
        for (Entity entity : entities) {
            // one that has Spring Bones already changes only when chains are asked for
            if (springOptions.empty() && scene->scene->findComponent<SpringBonesComponent>(entity)) continue;
            std::vector<SpringBoneChain> chains;
            if (const SpringBonesComponent* existing = scene->scene->findComponent<SpringBonesComponent>(entity)) chains = existing->chains;
            std::vector<std::string> roots;
            if (springOptions.contains("chain_roots")) {
                for (const Json& root : springOptions["chain_roots"]) roots.push_back(root.get<std::string>());
            } else {
                for (Entity found : anim::findSpringChainRoots(scene->scene, entity)) roots.push_back(scene->scene->getEntityName(found));
            }
            for (const std::string& root : roots) {
                if (anim::findSpringBone(scene->scene, entity, root) == NULL_ENTITY) {
                    // the bone names that look nearest, to say what was meant
                    std::vector<std::pair<int, std::string>> near;
                    std::vector<Entity> stack = {entity};
                    std::string lower = root;
                    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
                    while (!stack.empty() && near.size() < 4096) {
                        const Entity current = stack.back();
                        stack.pop_back();
                        std::string name = scene->scene->getEntityName(current);
                        std::string key = name;
                        for (char& c : key) c = (char)std::tolower((unsigned char)c);
                        int score = (int)std::max(key.size(), lower.size());
                        if (key.find(lower) != std::string::npos || lower.find(key) != std::string::npos) score = 0;
                        else for (size_t k = 0; k < std::min(key.size(), lower.size()) && key[k] == lower[k]; k++) score--;
                        if (current != entity) near.push_back({score, name});
                        for (Entity child : anim::getChildren(scene->scene, current)) stack.push_back(child);
                    }
                    std::sort(near.begin(), near.end());
                    std::string list;
                    for (size_t k = 0; k < near.size() && k < 5; k++) list += (k ? ", " : "") + near[k].second;
                    call->fail("values.spring_bones.chain_roots: no bone named \"" + root + "\" under \"" + scene->scene->getEntityName(entity) + "\"" +
                               (list.empty() ? std::string(" (it has no GameObjects under it)") : " (nearest: " + list + ")") + "; nothing was added.");
                    return;
                }
                bool known = false;
                for (const SpringBoneChain& chain : chains) known = known || chain.rootBone == root;
                if (!known) chains.push_back(anim::springChainFor(root, preset));
            }
            springChains.push_back({entity, chains});
        }
    }
    std::vector<McpValues::Change> changes;
    if (!values.is_null()) {
        if (!McpValues::parseChanges(values, changes, error)) {
            call->fail("values: " + error);
            return;
        }
    }
    const uint32_t sceneId = scene->id;
    auto* steps = new McpStepsCmd();
    Json added = Json::array();
    Json skipped = Json::array();
    // an Animation Player already there whose models are in the legacy layout (no node
    // hierarchy, so its clips can't bind them): adding it again reloads them (9.R3)
    std::vector<Entity> reloadPlayers;
    // a further Audio Source of a GameObject that has one: a slot (S97 REQ-28), its entity read
    // back after the step ran
    struct SlotAdd { Entity owner; size_t added; AddAudioSourceSlotCmd* cmd = nullptr; };
    auto slotAdds = std::make_shared<std::vector<SlotAdd>>();
    // the adds, to report the default presets they applied
    auto addCmds = std::make_shared<std::vector<AddComponentCmd*>>();
    for (Entity entity : entities) {
        for (ComponentType type : types) {
            if (type == ComponentType::AudioSourceComponent && McpRefs::hasComponent(scene, entity, type)) {
                const std::string refusal = AddAudioSourceSlotCmd::refusal(scene->scene, entity);
                if (!refusal.empty()) {
                    delete steps;
                    call->fail("\"" + scene->scene->getEntityName(entity) + "\": " + refusal, Json{{"entity", entity}});
                    return;
                }
                const size_t index = slotAdds->size();
                slotAdds->push_back({entity, added.size()});
                added.push_back(Json{{"entity", entity}, {"component", McpRefs::componentName(type)}});
                steps->addStep([project, sceneId, entity, slotAdds, index](std::string& why) -> Command* {
                    why = "Could not add a further Audio Source.";
                    auto* cmd = new AddAudioSourceSlotCmd(project, sceneId, entity);
                    (*slotAdds)[index].cmd = cmd;
                    return cmd;
                });
                continue;
            }
            if (McpRefs::hasComponent(scene, entity, type)) {
                if (type == ComponentType::AnimationPlayerComponent &&
                    !PlayerModelLayout::modelsNeedingReload(project, scene->id, entity).empty()) {
                    reloadPlayers.push_back(entity);
                    continue;
                }
                skipped.push_back(Json{{"entity", entity}, {"component", McpRefs::componentName(type)}});
                continue;
            }
            added.push_back(Json{{"entity", entity}, {"component", McpRefs::componentName(type)}});
            steps->addStep([project, sceneId, entity, type, addCmds](std::string& why) -> Command* {
                why = "Could not add " + McpRefs::componentName(type) + ".";
                auto* cmd = new AddComponentCmd(project, sceneId, entity, type);
                // the Preset Manager's default preset (scene-check-presets-build-content R11)
                cmd->setApplyDefaultPresets(true);
                addCmds->push_back(cmd);
                return cmd;
            });
        }
    }
    if (added.empty() && changes.empty() && !reloadPlayers.empty()) {
        delete steps;
        Json reloaded = Json::array();
        std::string text;
        for (Entity entity : reloadPlayers) {
            ClipActionResult result;
            if (!ClipSceneActions::reloadModelsForPlayer(project, sceneId, entity, result, error)) {
                call->fail("add_component: " + error);
                return;
            }
            reloaded.push_back(Json{{"entity", entity}, {"models", result.reloadedModels}});
            text += (text.empty() ? "" : "; ") + result.status;
        }
        call->ok(text + ": the Animation Player and its settings are kept.",
                 Json{{"scene_id", sceneId}, {"added", added}, {"skipped", skipped}, {"reloaded", reloaded}});
        return;
    }
    // with other components or values the reload is part of the same step: the legacy models
    // under each such player reload after the additions (CreateClipCmd's player-root reload, as
    // ClipSceneActions::reloadModelsForPlayer runs it)
    std::vector<std::pair<Entity, std::vector<Entity>>> legacyModels;
    for (Entity entity : reloadPlayers) {
        legacyModels.push_back({entity, PlayerModelLayout::modelsNeedingReload(project, sceneId, entity)});
        steps->addStep([project, sceneId, entity](std::string& why) -> Command* {
            why = "Could not reload the models under the Animation Player in the node hierarchy.";
            auto* reload = new CreateClipCmd(project, sceneId, {}, {});
            reload->setPlayerRoot(entity);
            return reload;
        });
    }
    for (const std::string& effect : filterEffects) {
        for (Entity entity : entities) added.push_back(Json{{"entity", entity}, {"component", "audiosource"}, {"effect", effect}});
        steps->addStep([project, sceneId, entities, effect](std::string& why) -> Command* {
            return SourceEffectEdit::addEffectCommand(project, sceneId, entities, effect, why);
        });
    }
    for (const auto& [entity, chains] : springChains) {
        steps->addStep([project, sceneId, entity = entity, chains = chains](std::string& why) -> Command* {
            why = "Could not set the Spring Bones' chains.";
            return new PropertyCmd<std::vector<SpringBoneChain>>(project, sceneId, entity, ComponentType::SpringBonesComponent, "chains", chains);
        });
    }
    if (added.empty() && changes.empty() && springChains.empty()) {
        delete steps;
        call->fail("Every GameObject has that component already (set its values with set_properties).",
                   Json{{"skipped", skipped}});
        return;
    }
    if (!changes.empty()) {
        steps->addStep([project, sceneId, entities, changes, slotAdds](std::string& why) -> Command* {
            auto* multi = new MultiPropertyCmd();
            // a new slot takes the Audio Source values; the GameObject the others
            std::vector<Entity> audioTargets;
            std::vector<McpValues::Change> audioChanges;
            std::vector<McpValues::Change> otherChanges;
            for (const McpValues::Change& change : changes) {
                (change.component == ComponentType::AudioSourceComponent ? audioChanges : otherChanges).push_back(change);
            }
            for (Entity entity : entities) {
                auto slot = std::find_if(slotAdds->begin(), slotAdds->end(), [entity](const SlotAdd& add) { return add.owner == entity; });
                audioTargets.push_back(slot != slotAdds->end() && slot->cmd ? slot->cmd->getSlotEntity() : entity);
            }
            SceneProject* current = project->getScene(sceneId);
            const bool ok = slotAdds->empty()
                ? McpValues::appendChangeCommands(project, current, entities, changes, *multi, why)
                : (otherChanges.empty() || McpValues::appendChangeCommands(project, current, entities, otherChanges, *multi, why)) &&
                  (audioChanges.empty() || McpValues::appendChangeCommands(project, current, audioTargets, audioChanges, *multi, why));
            if (!ok) {
                delete multi;
                return nullptr;
            }
            return multi;
        });
    }
    if (!runSceneCommand(sceneId, steps, error)) {
        call->fail(error);
        return;
    }
    Json reloaded = Json::array();
    size_t reloadedCount = 0;
    Scene* after = project->getScene(sceneId)->scene;
    for (const auto& [entity, models] : legacyModels) {
        size_t count = 0;
        for (Entity model : models) {
            const ModelComponent* component = after->isEntityCreated(model) ? after->findComponent<ModelComponent>(model) : nullptr;
            if (component && !component->nodesIdMapping.empty()) count++;
        }
        reloaded.push_back(Json{{"entity", entity}, {"models", count}});
        reloadedCount += count;
    }
    Json result{{"scene_id", sceneId}, {"added", added}, {"skipped", skipped}};
    if (!legacyModels.empty()) result["reloaded"] = reloaded;
    if (!springChains.empty()) {
        Json springs = Json::array();
        bool none = false;
        for (const auto& [entity, chains] : springChains) {
            Json list = Json::array();
            for (const SpringBoneChain& chain : chains) {
                std::vector<Entity> bones;
                std::vector<int> parents;
                anim::springChainBones(after, entity, chain, bones, parents);
                list.push_back(Json{{"name", chain.name}, {"root", chain.rootBone}, {"bones", bones.size()}});
            }
            none = none || list.empty();
            springs.push_back(Json{{"entity", entity}, {"chains", list}});
        }
        result["spring_bones"] = springs;
        result["next"] = none
            ? "No bone is named like hair, a tail, an ear, a skirt, a cape, cloth or an antenna: name the chains' first bones in "
              "add_component {component: \"spring_bones\", values: {spring_bones: {chain_roots: [\"Tail1\"], preset: \"tail\"}}}."
            : "Tune a chain with set_properties {springbones: {\"chains[0].damping\": 0.4}} and check it with "
              "sample_animation_pose {simulate_seconds: 3, impulse: [0, 0, 2]}.";
    }
    Json presetsApplied = Json::array();
    for (AddComponentCmd* cmd : *addCmds) {
        for (const std::string& applied : cmd->appliedPresets()) presetsApplied.push_back(applied);
    }
    if (!presetsApplied.empty()) result["presets_applied"] = presetsApplied;
    if (!slotAdds->empty()) {
        std::string ids;
        for (const SlotAdd& add : *slotAdds) {
            const Entity slotEntity = add.cmd ? add.cmd->getSlotEntity() : NULL_ENTITY;
            added[add.added]["audio_source"] = slotEntity;
            added[add.added]["slot"] = add.cmd ? add.cmd->getSlot() : 0;
            ids += (ids.empty() ? "" : ", ") + std::to_string(slotEntity);
        }
        result["added"] = added;
        result["next"] = "Each further Audio Source is its own entity (" + ids + "), hidden in the scene tree: pass that id as entity "
                         "to set_properties, get_entity and remove_component.";
    }
    call->ok("Added " + std::to_string(added.size()) + " component(s)" +
             (presetsApplied.empty() ? "" : ", with " + std::to_string(presetsApplied.size()) + " default preset(s) (Preset Manager)") +
             (skipped.empty() ? "" : ", " + std::to_string(skipped.size()) + " already there") +
             (legacyModels.empty() ? "" : ", reloaded " + std::to_string(reloadedCount) + " model(s) under the Animation Player in the node hierarchy") +
             " (one undo step)." + (result.contains("next") ? " " + result["next"].get<std::string>() : std::string()), result);
}

void removeComponentTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    std::vector<ComponentType> types;
    if (!args.contains("component") || !componentListArg(args["component"], types, error)) {
        call->fail(args.contains("component") ? error : "Pass component (a name or an array of names).");
        return;
    }
    const uint32_t sceneId = scene->id;
    auto* multi = new MultiPropertyCmd();
    Json removed = Json::array();
    for (Entity entity : entities) {
        for (ComponentType type : types) {
            if (!McpRefs::hasComponent(scene, entity, type)) {
                delete multi;
                call->fail("\"" + scene->scene->getEntityName(entity) + "\" has no " + McpRefs::componentName(type) + " component.");
                return;
            }
            // a slot's Audio Source goes with its entity (S97 REQ-28)
            if (type == ComponentType::AudioSourceComponent && AudioSourceSlots::isSlot(scene->scene, entity)) {
                multi->addCommand(std::make_unique<RemoveAudioSourceSlotCmd>(project, sceneId, entity));
            } else {
                multi->addCommand(std::make_unique<RemoveComponentCmd>(project, sceneId, entity, type));
            }
            removed.push_back(Json{{"entity", entity}, {"component", McpRefs::componentName(type)}});
        }
    }
    if (!runSceneCommand(sceneId, multi, error)) {
        call->fail(error);
        return;
    }
    call->ok("Removed " + std::to_string(removed.size()) + " component(s) (one undo step).", Json{{"scene_id", sceneId}, {"removed", removed}});
}

void resetComponentTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    ComponentType type;
    if (!McpRefs::resolveComponent(args.contains("component") ? args["component"] : Json(), type, error)) {
        call->fail(error);
        return;
    }
    const uint32_t sceneId = scene->id;
    std::string reason;
    Command* cmd = ComponentValuesCmd::buildReset(project, sceneId, entities, type, &reason);
    if (!cmd) {
        call->fail("Cannot reset: " + reason + ".");
        return;
    }
    if (!runSceneCommand(sceneId, cmd, error, "The reset did not apply.")) {
        call->fail(error);
        return;
    }
    call->ok("Reset " + McpRefs::componentName(type) + " to its default values on " + std::to_string(entities.size()) +
             " GameObject(s) (one undo step).", Json{{"scene_id", sceneId}, {"component", McpRefs::componentName(type)}});
}

// ------------------------------------------------------------------ copy / paste component

// a list of strings (exclude); false for anything else
bool componentStringList(const Json& value, std::vector<std::string>& out) {
    if (!value.is_array()) return false;
    for (const Json& item : value) {
        if (!item.is_string()) return false;
        out.push_back(item.get<std::string>());
    }
    return true;
}

void copyComponentTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::string error;
    const Entity entity = McpRefs::resolveEntity(scene, args.contains("entity") ? args["entity"] : Json(), error);
    if (entity == NULL_ENTITY) {
        call->fail(error);
        return;
    }
    ComponentType type;
    if (!McpRefs::resolveComponent(args.contains("component") ? args["component"] : Json(), type, error)) {
        call->fail(error);
        return;
    }
    if (!McpRefs::hasComponent(scene, entity, type)) {
        call->fail("\"" + scene->scene->getEntityName(entity) + "\" has no " + McpRefs::componentName(type) + " component.");
        return;
    }
    std::vector<std::string> exclude;
    if (args.contains("exclude") && !componentStringList(args["exclude"], exclude)) {
        call->fail("exclude is a list of property names (list_component_types {component} lists them).");
        return;
    }
    // scene-check-presets-build-content R19: a preset file instead of the clipboard
    if (args.contains("save_preset") && !args["save_preset"].is_null()) {
        if (!args["save_preset"].is_string()) {
            call->fail("save_preset is a path ending with .preset (e.g. \"Presets/Sun.preset\").");
            return;
        }
        Preset preset;
        std::string saved;
        if (!presets::fromComponent(project, scene->id, entity, type, exclude, preset, error) ||
            !presets::save(project, args["save_preset"].get<std::string>(), preset, error, &saved)) {
            call->fail("The preset was not saved: " + error + ".");
            return;
        }
        const std::string guid = project->getAssetDatabase().getAssetGuid(FileUtils::pathFromUtf8(saved)).str();
        call->ok("Saved " + McpRefs::componentName(type) + " of \"" + scene->scene->getEntityName(entity) + "\" as the preset " + saved +
                 " (one project undo step; GameObject references left out). Apply it: paste_component {preset}.",
                 Json{{"preset", {{"path", saved}, {"guid", guid}, {"component", McpRefs::componentName(type)}, {"excluded", exclude}}}});
        return;
    }
    if (!exclude.empty()) {
        call->fail("exclude goes with save_preset (a copy to the clipboard takes every value; paste_component takes exclude).");
        return;
    }
    if (!EntityClipboard::copyComponent(project, scene->id, entity, type)) {
        call->fail("The component could not be copied.");
        return;
    }
    EntityClipboard::finishPendingWrite();
    call->ok("Copied " + McpRefs::componentName(type) + " of \"" + scene->scene->getEntityName(entity) +
             "\" (paste_component pastes its values, or as a new component).",
             Json{{"component", McpRefs::componentName(type)}, {"entity", McpRefs::entityJson(scene, entity)}});
}

void pasteComponentTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::vector<Entity> entities;
    std::string error;
    if (!McpRefs::resolveEntityArgs(scene, args, entities, error)) {
        call->fail(error);
        return;
    }
    std::vector<std::string> exclude;
    if (args.contains("exclude") && !componentStringList(args["exclude"], exclude)) {
        call->fail("exclude is a list of property names (list_component_types {component} lists them).");
        return;
    }
    const bool asNew = args.value("as_new", false);
    // scene-check-presets-build-content R20: a preset instead of the clipboard, one undo step
    if (args.contains("preset") && !args["preset"].is_null()) {
        if (!args["preset"].is_string() || asNew) {
            call->fail(asNew ? "preset applies over the GameObjects' component (add_component first; as_new is for the clipboard)."
                             : "preset is a .preset path (e.g. \"Presets/Sun.preset\").");
            return;
        }
        Preset preset;
        std::string path;
        if (!presets::read(project, args["preset"].get<std::string>(), preset, error, &path)) {
            call->fail("The preset did not read: " + error + ".");
            return;
        }
        Command* command = presets::buildApply(project, scene->id, entities, preset, path, exclude, error);
        if (!command) {
            // R20: a type mismatch names the preset's component and the way out
            std::string fix;
            if (error.find(" preset: \"") != std::string::npos) {
                std::string types;
                for (Entity entity : entities) {
                    for (ComponentType type : Catalog::findComponents(scene->scene, entity)) {
                        const std::string name = McpRefs::componentName(type);
                        if (type != ComponentType::Transform && types.find(name) == std::string::npos) types += (types.empty() ? "" : ", ") + name;
                    }
                }
                fix = " (add_component {component: \"" + McpRefs::componentName(preset.type) + "\"} first, or pick a preset of one of its components" +
                      (types.empty() ? std::string() : ": " + types) + ")";
            }
            call->fail("Cannot apply the preset: " + error + fix + ".");
            return;
        }
        std::vector<YAML::Node> before;
        for (Entity entity : entities) before.push_back(EntityClipboard::encodeComponent(scene->scene, entity, preset.type));
        if (!runSceneCommand(scene->id, command, error, "The preset did not apply.")) {
            call->fail(error);
            return;
        }
        // the properties whose value changed on any GameObject
        Json changed = Json::array();
        if (const reflect::ComponentDesc* desc = reflect::find(preset.type)) {
            for (const reflect::FieldDesc& field : desc->body.fields) {
                for (size_t i = 0; i < entities.size(); i++) {
                    const YAML::Node after = EntityClipboard::encodeComponent(scene->scene, entities[i], preset.type);
                    if (YAML::Dump(after[field.yamlKey]) != YAML::Dump(before[i][field.yamlKey])) {
                        changed.push_back(field.name);
                        break;
                    }
                }
            }
        }
        call->ok("Applied the preset " + path + " (" + McpRefs::componentName(preset.type) + ") on " + std::to_string(entities.size()) +
                 " GameObject(s): " + std::to_string(changed.size()) + " propert" + (changed.size() == 1 ? "y" : "ies") + " changed (one undo step).",
                 Json{{"scene_id", scene->id}, {"component", McpRefs::componentName(preset.type)}, {"preset", path}, {"changed", changed},
                      {"next", "get_entity shows the values; undo reverts the whole apply."}});
        return;
    }
    std::shared_ptr<const ComponentClip> clip = EntityClipboard::readComponent(project);
    if (!clip) {
        call->fail("The clipboard holds no component of this project: copy_component first (or pass preset).");
        return;
    }
    const uint32_t sceneId = scene->id;
    std::string reason;
    Command* cmd = asNew ? ComponentValuesCmd::buildPasteAsNew(project, sceneId, entities, clip, &reason)
                         : ComponentValuesCmd::buildPasteValues(project, sceneId, entities, clip->type, clip, &reason);
    if (cmd && !exclude.empty()) {
        // exclusions on a clipboard paste: those properties keep each GameObject's value
        ComponentValuesCmd* values = dynamic_cast<ComponentValuesCmd*>(cmd);
        std::vector<std::string> keys;
        if (!presets::checkProperties(clip->type, exclude, error) || !values) {
            delete cmd;
            call->fail(values ? error + "." : "exclude does not apply to this paste (a Model, or as_new).");
            return;
        }
        if (const reflect::ComponentDesc* desc = reflect::find(clip->type)) {
            for (const reflect::FieldDesc& field : desc->body.fields) {
                if (std::find(exclude.begin(), exclude.end(), field.name) != exclude.end()) keys.push_back(field.yamlKey);
            }
        }
        values->setKeptKeys(keys);
    }
    if (!cmd) {
        call->fail("Cannot paste the " + McpRefs::componentName(clip->type) + ": " + reason +
                   (asNew ? "." : " (as_new=true adds it as a new component)."));
        return;
    }
    if (!runSceneCommand(sceneId, cmd, error, "The paste did not apply.")) {
        call->fail(error);
        return;
    }
    call->ok("Pasted " + McpRefs::componentName(clip->type) + (asNew ? " as a new component" : " values") + " on " +
             std::to_string(entities.size()) + " GameObject(s) (one undo step).",
             Json{{"scene_id", sceneId}, {"component", McpRefs::componentName(clip->type)}});
}

// ------------------------------------------------------------------ set_mesh_geometry

Json vec3Json(const Vector3& v) {
    return Json::array({v.x, v.y, v.z});
}

void setMeshGeometryTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    SceneProject* scene = sceneArg(call);
    if (!scene) return;
    std::string error;
    const Entity entity = McpRefs::resolveEntity(scene, args.contains("entity") ? args["entity"] : Json(), error);
    if (entity == NULL_ENTITY) {
        call->fail(error);
        return;
    }
    const std::string shape = args.value("shape", "");
    const std::string saveAs = args.value("save_as", "");
    static const std::vector<std::string> shapes = {"plane", "box", "sphere", "cylinder", "capsule", "torus", "wall"};
    if ((!shape.empty() || saveAs.empty()) && std::find(shapes.begin(), shapes.end(), shape) == shapes.end()) {
        call->fail("shape must be one of plane, box, sphere, cylinder, capsule, torus, wall (or pass only save_as to save the current geometry).");
        return;
    }
    Scene* sc = scene->scene;
    if (!sc->findComponent<MeshComponent>(entity)) {
        call->fail("The GameObject has no mesh component.");
        return;
    }
    // Geometry rebuilt from a source on load would throw the primitive away
    const Signature signature = sc->getSignature(entity);
    if (Stream::isModelBackedMesh(entity, sc, signature)) {
        call->fail("The mesh comes from a model file (rebuilt from it on load); use set_model instead.");
        return;
    }
    if (Stream::isGeneratedMesh(sc, signature)) {
        call->fail("The mesh is generated by its sprite, tilemap, mesh polygon or terrain component.");
        return;
    }
    std::shared_ptr<MeshSystem> meshSystem = sc->getSystem<MeshSystem>();
    if (!meshSystem) {
        call->fail("The scene has no mesh system.");
        return;
    }
    auto size = [&](const char* key, float fallback) {
        const float v = args.contains(key) && args[key].is_number() ? args[key].get<float>() : fallback;
        return std::isfinite(v) ? std::clamp(v, 0.01f, 10000.0f) : fallback;
    };
    auto count = [&](const char* key, unsigned int fallback, unsigned int minimum) {
        const long long v = args.contains(key) && args[key].is_number_integer() ? args[key].get<long long>() : fallback;
        return static_cast<unsigned int>(std::clamp<long long>(v, minimum, 512));
    };
    MeshComponent mesh = sc->getComponent<MeshComponent>(entity);
    const float radius = size("radius", 1.0f);
    if (shape.empty()) {
        // save_as alone: the geometry as it is
    } else if (shape == "plane") {
        meshSystem->createPlane(mesh, size("width", 10.0f), size("depth", 10.0f), count("tiles", 1, 1));
    } else if (shape == "wall") {
        meshSystem->createWall(mesh, size("width", 10.0f), size("height", 10.0f), count("tiles", 1, 1));
    } else if (shape == "box") {
        meshSystem->createBox(mesh, size("width", 1.0f), size("height", 1.0f), size("depth", 1.0f), count("tiles", 1, 1));
    } else if (shape == "sphere") {
        meshSystem->createSphere(mesh, radius, count("slices", 36, 3), count("stacks", 18, 3));
    } else if (shape == "cylinder") {
        meshSystem->createCylinder(mesh, radius, size("top_radius", radius), size("height", 2.0f), count("slices", 36, 3),
                                   count("stacks", 18, 1));
    } else if (shape == "capsule") {
        meshSystem->createCapsule(mesh, radius, size("top_radius", radius), size("height", 2.0f), count("slices", 36, 3),
                                  count("stacks", 18, 1));
    } else {
        meshSystem->createTorus(mesh, radius, size("ring_radius", 0.5f), count("sides", 36, 3), count("rings", 16, 3));
    }
    const uint32_t sceneId = scene->id;
    // S98 F1: the geometry to a .mesh the mesh shows from then on, in the same undo step
    std::string written;
    Command* command = nullptr;
    if (!saveAs.empty()) {
        command = MeshAssetFiles::saveAs(*project, sceneId, entity, mesh, saveAs, written, &error);
        if (!command) {
            call->fail(error);
            return;
        }
    } else {
        command = new MeshChangeCmd(project, sceneId, entity, mesh);
    }
    if (!runSceneCommand(sceneId, command, error, "Could not change the mesh.")) {
        call->fail(error);
        return;
    }
    SceneProject* current = project->getScene(sceneId);
    Json data = {{"entity", McpRefs::entityJson(current, entity)}};
    if (!shape.empty()) data["shape"] = shape;
    if (MeshComponent* now = current && current->scene ? current->scene->findComponent<MeshComponent>(entity) : nullptr) {
        // read now, so the sizes below are the file's
        if (!written.empty()) current->scene->getSystem<MeshSystem>()->loadMeshAsset(*now);
        data["local_size"] = vec3Json(now->aabb.getSize());
        data["local_center"] = vec3Json(now->aabb.getCenter());
    }
    std::string text = "Set the mesh of " + data["entity"].value("path", std::string()) + (shape.empty() ? "" : " to a " + shape);
    if (!written.empty()) {
        const std::string asset = FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(project->getAssetsPath() / FileUtils::pathFromUtf8(written)));
        data["mesh_asset"] = asset;
        text += (shape.empty() ? " to show " : ", saved as ") + asset;
    }
    call->ok(text + ".", data);
}


void listComponentTypesTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    std::string error;
    if (args.contains("component") && !args["component"].is_null()) {
        ComponentType type;
        if (!McpRefs::resolveComponent(args["component"], type, error)) {
            call->fail(error);
            return;
        }
        McpValues::ReadContext ctx;
        ctx.project = project;
        ctx.component = type;
        ctx.hasComponent = false;
        Json props = Json::object();
        for (const auto& [name, property] : Catalog::getProperties(type, nullptr)) {
            Json entry = {{"type", McpValues::propertyTypeName(property.type)}};
            if (property.def && property.type != PropertyType::Custom) entry["default"] = McpValues::readProperty(ctx, name, property, true);
            if (property.type == PropertyType::Enum) {
                if (const McpValues::EnumOptions* options = McpValues::enumOptions(type, name)) entry["options"] = McpValues::enumNames(*options);
            } else if (property.type == PropertyType::Ease) {
                entry["options"] = McpValues::enumNames(McpValues::easeOptions());
            } else if (isPlayerWrap(type, name)) {
                entry["type"] = "enum";
                entry["default"] = "default";
                entry["options"] = playerWrapNames();
            }
            props[name] = entry;
        }
        call->ok(McpRefs::componentName(type) + " (" + Catalog::getComponentDisplayName(type) + "): " +
                 std::to_string(props.size()) + " properties (indexed ones like submeshes[0].x or colliders[0].x exist per element; "
                 "see get_entity).",
                 Json{{"component", McpRefs::componentName(type)}, {"display_name", Catalog::getComponentDisplayName(type)},
                      {"addable", ComponentAddDialog::isListed(type)}, {"properties", props},
                      {"schema", reflect::find(type) ? reflect::schema(*reflect::find(type)) : Json::object()}});
        return;
    }
    Json list = Json::array();
    std::string text;
    for (int i = 0; i < ComponentTypeCount; i++) {
        const ComponentType type = static_cast<ComponentType>(i);
        const std::string name = McpRefs::componentName(type);
        if (name.empty()) continue;
        list.push_back({{"name", name}, {"display_name", Catalog::getComponentDisplayName(type)}, {"addable", ComponentAddDialog::isListed(type)}});
        text += (text.empty() ? "" : ", ") + name;
    }
    call->ok("Component types: " + text + ". Pass component to list one's properties.", Json{{"components", list}});
}

} // namespace

void registerComponentTools(McpRegistry& registry) {

    // jasper://reflection: every component and enum the editor knows, with their schemas and
    // the scene format version (S08 R27; the CLI and the scripting API description read it)
    {
        ResourceDef reflection;
        reflection.uri = "jasper://reflection";
        reflection.name = "reflection";
        reflection.title = "Component reflection";
        reflection.description = "Every component (key, fields with kind, YAML key, flags, range, unit, enum, JSON Schema) and enum "
                                 "(tokens, labels), with the scene format version.";
        reflection.mimeType = "application/json";
        reflection.read = [](const std::string& uri) {
            ResourceResult result;
            result.contents.push_back({uri, "application/json", reflect::reflectionDocument().dump(), std::string()});
            return result;
        };
        registry.addResource(std::move(reflection));
    }

    {
        ToolDef tool;
        tool.name = "get_entity";
        tool.title = "Get Entity";
        tool.description =
            "A GameObject and its components as the Inspector shows them. detail: summary (names), values ({component: {property: "
            "value}}), full (+ type, default, enum options, overridden flag), yaml (scene-file encoding). Filter "
            "by components and properties (globs: \"submeshes[0].*\"); big custom values are elided unless named.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"detail", withDefault(stringEnum("", {"summary", "values", "full", "yaml"}), "values")},
            {"components", componentsArgSchema("")},
            {"properties", array(string(""), "Only these properties (names or globs).")},
            {"runtime", withDefault(boolean("While playing: read the running scene."), false)}
        }, {"entity"});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getEntityTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "set_properties";
        tool.title = "Set Properties";
        tool.description =
            "Set component properties on GameObjects in one undo step (prefab overrides recorded); returns the "
            "values read back. Colors also \"#RRGGBB[AA]\"; enums/eases by name; textures/fonts/models by asset path "
            "(texture {\"camera\": <entity>} = render texture); material: fields object or a .material path (links "
            "it); GameObject refs or null; Prefab script properties a .prefab path; custom values (colliders, "
            "frames, scripts...) as get_entity returns them. Lists: {component, property, insert: value, index?} / "
            "{..., remove: index}. Paths index (\"submeshes[0].material.baseColorFactor\").";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"changes", array(anyObject("{component, property, value|insert|remove, index?}"), "")},
            {"values", anyObject("{component: {property: value}}")}
        });
        tool.handler = setPropertiesTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "set_transform";
        tool.title = "Set Transform";
        tool.description =
            "Move/rotate/scale GameObjects. relative=true adds position, applies rotation on top and multiplies "
            "scale.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"position", vec3("")},
            {"rotation", quat()},
            {"scale", {{"type", {"array", "number"}}, {"items", {{"type", "number"}}}, {"description", "[x,y,z] or uniform number."}}},
            {"space", withDefault(stringEnum("local = relative to the parent.", {"local", "world"}), "local")},
            {"relative", withDefault(boolean(""), false)}
        });
        tool.handler = setTransformTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "add_component";
        tool.title = "Add Component";
        tool.description =
            "Add components to GameObjects, with optional values (as set_properties); ones already there are "
            "skipped (AudioSource adds another). Names: list_component_types. Colliders: edit_colliders.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"component", componentsArgSchema("")},
            {"values", anyObject("{component: {property: value}}; spring_bones also: preset, chain_roots")}
        }, {"component"});
        tool.handler = addComponentTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "remove_component";
        tool.title = "Remove Component";
        tool.description = "Remove components from GameObjects.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"component", componentsArgSchema("")}
        }, {"component"});
        tool.annotations.destructive = true;
        tool.handler = removeComponentTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "reset_component";
        tool.title = "Reset Component";
        tool.description = "Inspector > Reset: a component's values back to defaults (a script component resets its scripts' fields).";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"component", componentName()}
        }, {"component"});
        tool.handler = resetComponentTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "copy_component";
        tool.activity = ToolActivity::Control;  // busy policy (McpServer::busyRefusal)
        tool.title = "Copy Component";
        tool.description = "Inspector > Copy Component: one component's values to the clipboard, for paste_component; save_preset saves a "
                           ".preset instead.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"component", componentName()},
            {"save_preset", string("")},
            {"exclude", array(string(""), "")}
        }, {"entity", "component"});
        tool.handler = copyComponentTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "paste_component";
        tool.title = "Paste Component";
        tool.description =
            "Paste the copied component onto GameObjects: over their component of that type (Paste Component Values), "
            "or as_new adds it (Paste Component As New). preset: a .preset instead; exclude: properties kept.";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()},
            {"as_new", withDefault(boolean(""), false)},
            {"preset", string("")},
            {"exclude", array(string(""), "")}
        });
        tool.handler = pasteComponentTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "list_component_types";
        tool.title = "List Component Types";
        tool.description =
            "Component names (with Unity display names, addable flag). With component: its properties with type, "
            "default and enum options.";
        tool.inputSchema = object({{"component", componentName("")}});
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = listComponentTypesTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "get_inspector_layout";
        tool.group = "editor_ux";  // S31 tool groups: listed once enabled, callable always
        tool.title = "Get Inspector Layout";
        tool.description =
            "The rows the Inspector drew for the selection on the last frame: [{component, path, label, kind, group, "
            "mixed, read_only, visible}] in drawing order. entities: must be the selection (select_entities first).";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"entities", entities()}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getInspectorLayoutTool;
        registry.addTool(std::move(tool));
    }
    {
        ToolDef tool;
        tool.name = "set_mesh_geometry";
        tool.title = "Set Mesh Geometry";
        tool.description =
            "Replace a mesh's geometry with a primitive. Sizes: plane width/depth, wall width/height, box "
            "width/height/depth, sphere radius, cylinder/capsule radius/top_radius/height, torus radius/ring_radius; "
            "segments tiles, slices/stacks, sides/rings. Omitted: defaults. Not for models or generated "
            "meshes. save_as: also a .mesh asset it then shows (alone: the current geometry).";
        tool.inputSchema = object({
            {"scene", sceneRef()},
            {"entity", entityRef()},
            {"shape", stringEnum("", {"plane", "box", "sphere", "cylinder", "capsule", "torus", "wall"})},
            {"save_as", assetPath("")},
            {"width", number("")},
            {"height", number("")},
            {"depth", number("")},
            {"radius", number("")},
            {"top_radius", number("Default: radius.")},
            {"ring_radius", number("")},
            {"tiles", integer("")},
            {"slices", integer("")},
            {"stacks", integer("")},
            {"sides", integer("")},
            {"rings", integer("")}
        }, {"entity"});
        tool.allowedWhilePlaying = false;
        tool.handler = setMeshGeometryTool;
        registry.addTool(std::move(tool));
    }
}

}
