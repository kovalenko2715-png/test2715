// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "preset/Preset.h"

#include "Out.h"
#include "Project.h"
#include "asset/AssetFileWrite.h"
#include "command/type/ComponentValuesCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "reflect/Reflect.h"
#include "util/EntityClipboard.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"
#include "component/ScriptComponent.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <span>
#include <variant>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // a Model preset's apply: Paste Component Values' steps, named as one
    class PresetApplyCmd : public MultiPropertyCmd {
    public:
        explicit PresetApplyCmd(std::string name) : stepName(std::move(name)) {}
        std::string describe() const override { return stepName; }
        const char* typeName() const override { return "PresetApplyCmd"; }

    private:
        std::string stepName;
    };

    // a component whose values are no settings a preset can carry: a prefab instance's link
    std::string presetRefusal(ComponentType type) {
        if (type == ComponentType::PrefabComponent) return "a Prefab instance's link is no setting a preset can hold";
        return std::string();
    }

    std::string presetLower(std::string text) {
        for (char& c : text) c = (char)std::tolower((unsigned char)c);
        return text;
    }

    bool presetGlob(const char* pattern, const char* text) {
        if (*pattern == '\0') return *text == '\0';
        if (*pattern == '*') return presetGlob(pattern + 1, text) || (*text != '\0' && presetGlob(pattern, text + 1));
        if (*text == '\0') return false;
        return (*pattern == '?' || *pattern == *text) && presetGlob(pattern + 1, text + 1);
    }

    // the component type of a preset file, cached by its size and time (the Presets popup lists them)
    struct PresetTypeCache {
        std::map<std::string, std::pair<std::pair<uintmax_t, int64_t>, int>> types;
    };

    PresetTypeCache& presetTypeCache() {
        static PresetTypeCache cache;
        return cache;
    }


    bool presetOpsIsEntity(const reflect::TypeOps* ops) {
        return ops && (ops->kind == reflect::Kind::Entity || ops->kind == reflect::Kind::EntityReference);
    }

    // a field that is a reference or a list of references itself
    bool presetFieldIsEntity(const reflect::FieldDesc& field) {
        return presetOpsIsEntity(field.ops) || (field.arrayOps && presetOpsIsEntity(field.elementOps));
    }

    constexpr uint32_t kPresetSkippedFields = reflect::Proxy;

    // whether a table can hold a reference at all (cached per component: most hold none)
    bool presetFieldsHoldEntities(std::span<const reflect::FieldDesc> fields, int depth) {
        if (depth > 8) return false;
        for (const reflect::FieldDesc& field : fields) {
            if (field.flags & kPresetSkippedFields) continue;
            if (presetFieldIsEntity(field)) return true;
            if (field.structDesc && presetFieldsHoldEntities(field.structDesc->fields, depth + 1)) return true;
        }
        return false;
    }

    void presetVisitEntities(std::span<const reflect::FieldDesc> fields, void* owner, const std::function<void(Entity)>& visit, int depth) {
        if (!owner || depth > 8) return;
        for (const reflect::FieldDesc& field : fields) {
            if (field.flags & kPresetSkippedFields) continue;
            const bool entity = presetOpsIsEntity(field.ops);
            const bool entityList = field.arrayOps && presetOpsIsEntity(field.elementOps);
            if (!entity && !entityList && !field.structDesc) continue;
            void* value = field.peek ? const_cast<void*>(field.peek(owner)) : field.ref(owner);
            if (!value) continue;
            auto one = [&](const reflect::TypeOps* ops, void* at) {
                if (ops->kind == reflect::Kind::Entity) visit(*static_cast<Entity*>(at));
                else visit(static_cast<EntityReference*>(at)->entity);
            };
            if (entity) {
                one(field.ops, value);
            } else if (field.arrayOps) {
                const size_t count = field.count ? field.count(owner) : field.arrayOps->size(value);
                for (size_t i = 0; i < count; i++) {
                    void* element = field.arrayOps->at(value, i);
                    if (entityList) one(field.elementOps, element);
                    else presetVisitEntities(field.structDesc->fields, element, visit, depth + 1);
                }
            } else {
                presetVisitEntities(field.structDesc->fields, value, visit, depth + 1);
            }
        }
    }

    // own: null strips the references, else they become own's
    void presetEntityYaml(std::span<const reflect::FieldDesc> fields, YAML::Node value, const YAML::Node* own, int depth) {
        if (!value.IsMap() || depth > 8) return;
        for (const reflect::FieldDesc& field : fields) {
            if (field.flags & (reflect::Proxy | reflect::NoSave)) continue;
            const std::string key = field.yamlKey;
            if (presetFieldIsEntity(field)) {
                if (own && (*own)[key]) value[key] = YAML::Clone((*own)[key]);
                else value.remove(key);
                continue;
            }
            if (!field.structDesc || !value[key]) continue;
            YAML::Node sub = value[key];
            const YAML::Node ownSub = own ? (*own)[key] : YAML::Node();
            if (sub.IsSequence()) {
                for (size_t i = 0; i < sub.size(); i++) {
                    const YAML::Node ownElement = own && ownSub && ownSub.IsSequence() && i < ownSub.size() ? ownSub[i] : YAML::Node();
                    presetEntityYaml(field.structDesc->fields, sub[i], own ? &ownElement : nullptr, depth + 1);
                }
            } else {
                presetEntityYaml(field.structDesc->fields, sub, own ? &ownSub : nullptr, depth + 1);
            }
        }
    }

    bool presetScriptPropertyIsEntity(const YAML::Node& property) {
        const std::string type = property["type"] && property["type"].IsScalar() ? property["type"].as<std::string>() : std::string();
        const std::string element = property["elementType"] && property["elementType"].IsScalar() ? property["elementType"].as<std::string>() : std::string();
        return type == "EntityReference" || (type == "List" && element == "EntityReference");
    }

    // a Script component's encode: its properties holding GameObjects
    void presetScriptYaml(YAML::Node value, const YAML::Node* own) {
        YAML::Node scripts = value["scripts"];
        if (!scripts || !scripts.IsSequence()) return;
        const YAML::Node ownScripts = own ? (*own)["scripts"] : YAML::Node();
        for (size_t s = 0; s < scripts.size(); s++) {
            YAML::Node properties = scripts[s]["properties"];
            if (!properties || !properties.IsSequence()) continue;
            YAML::Node ownProperties;
            if (own && ownScripts && ownScripts.IsSequence() && s < ownScripts.size()) ownProperties = ownScripts[s]["properties"];
            for (size_t p = 0; p < properties.size(); p++) {
                YAML::Node property = properties[p];
                if (!presetScriptPropertyIsEntity(property)) continue;
                property.remove("value");
                property.remove("sceneId");
                if (!ownProperties || !ownProperties.IsSequence()) continue;
                const std::string name = property["name"] ? property["name"].as<std::string>() : std::string();
                for (const YAML::Node& mine : ownProperties) {
                    if (!mine["name"] || mine["name"].as<std::string>() != name) continue;
                    if (mine["value"]) property["value"] = YAML::Clone(mine["value"]);
                    if (mine["sceneId"]) property["sceneId"] = YAML::Clone(mine["sceneId"]);
                    break;
                }
            }
        }
    }

}

std::string presets::componentKey(ComponentType type) {
    const reflect::ComponentDesc* desc = reflect::find(type);
    return desc ? std::string(desc->key) : Catalog::getComponentName(type, true);
}

bool presets::componentFromName(const std::string& name, ComponentType& out) {
    if (const reflect::ComponentDesc* desc = reflect::findByKey(name)) {
        out = desc->type;
        return true;
    }
    for (const reflect::ComponentDesc* desc : reflect::all()) {
        if (desc && presetLower(desc->displayName) == presetLower(name)) {
            out = desc->type;
            return true;
        }
    }
    return false;
}

std::string presets::componentLabel(ComponentType type) {
    return Catalog::getComponentDisplayName(type);
}

std::vector<std::string> presets::propertyNames(ComponentType type) {
    std::vector<std::string> names;
    if (const reflect::ComponentDesc* desc = reflect::find(type)) {
        for (const reflect::FieldDesc& field : desc->body.fields) names.push_back(field.name);
    }
    return names;
}

void presets::forEachEntityReference(Scene* scene, Entity entity, ComponentType type, const std::function<void(Entity)>& visit) {
    if (!scene || !scene->isEntityCreated(entity)) return;
    if (type == ComponentType::ScriptComponent) {
        const ScriptComponent* scripts = scene->findComponent<ScriptComponent>(entity);
        if (!scripts) return;
        for (const ScriptEntry& entry : scripts->scripts) {
            for (const ScriptProperty& property : entry.properties) {
                if (const EntityReference* ref = std::get_if<EntityReference>(&property.value)) {
                    visit(ref->entity);
                } else if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value)) {
                    for (const ScriptPropertyElement& item : list->items) {
                        if (const EntityReference* element = std::get_if<EntityReference>(&item)) visit(element->entity);
                    }
                }
            }
        }
        return;
    }
    const reflect::ComponentDesc* desc = reflect::find(type);
    if (!desc || !desc->find) return;
    static std::map<ComponentType, bool> holds;
    auto it = holds.find(type);
    if (it == holds.end()) it = holds.emplace(type, presetFieldsHoldEntities(desc->body.fields, 0)).first;
    if (!it->second) return;
    presetVisitEntities(desc->body.fields, desc->find(scene, entity), visit, 0);
}

void presets::stripEntityReferences(ComponentType type, YAML::Node value) {
    if (type == ComponentType::ScriptComponent) {
        presetScriptYaml(value, nullptr);
        return;
    }
    if (const reflect::ComponentDesc* desc = reflect::find(type)) presetEntityYaml(desc->body.fields, value, nullptr, 0);
}

void presets::keepEntityReferences(ComponentType type, YAML::Node value, const YAML::Node& own) {
    if (type == ComponentType::ScriptComponent) {
        presetScriptYaml(value, &own);
        return;
    }
    if (const reflect::ComponentDesc* desc = reflect::find(type)) presetEntityYaml(desc->body.fields, value, &own, 0);
}

std::vector<std::string> presets::changedFromDefault(Scene* scene, Entity entity, ComponentType type) {
    std::vector<std::string> out;
    const reflect::ComponentDesc* desc = reflect::find(type);
    if (!desc || !scene) return out;
    const YAML::Node now = EntityClipboard::encodeComponent(scene, entity, type);
    const YAML::Node defaults = EntityClipboard::encodeDefaultComponent(type);
    for (const reflect::FieldDesc& field : desc->body.fields) {
        const YAML::Node a = now[field.yamlKey];
        const YAML::Node b = defaults[field.yamlKey];
        if ((bool)a != (bool)b || (a && YAML::Dump(a) != YAML::Dump(b))) out.push_back(field.name);
    }
    return out;
}

bool presets::checkProperties(ComponentType type, const std::vector<std::string>& names, std::string& error) {
    const std::vector<std::string> known = propertyNames(type);
    for (const std::string& name : names) {
        if (std::find(known.begin(), known.end(), name) != known.end()) continue;
        std::string list;
        for (const std::string& property : known) list += (list.empty() ? "" : ", ") + property;
        error = "\"" + name + "\" is no property of " + componentLabel(type) + "; its properties: " + (list.empty() ? std::string("none") : list);
        return false;
    }
    return true;
}

bool presets::parse(const std::string& text, Preset& out, std::string& error) {
    YAML::Node root;
    try {
        root = YAML::Load(text);
    } catch (const std::exception& e) {
        error = std::string("not YAML: ") + e.what();
        return false;
    }
    const YAML::Node node = root.IsMap() ? root["preset"] : YAML::Node();
    if (!node || !node.IsMap()) {
        error = "no preset: map (not a preset file)";
        return false;
    }
    const std::string component = node["component"] && node["component"].IsScalar() ? node["component"].as<std::string>() : std::string();
    if (!componentFromName(component, out.type)) {
        error = "\"" + component + "\" is no component (the preset's component: key)";
        return false;
    }
    const YAML::Node values = node["values"];
    if (!values || !values.IsMap()) {
        error = "the preset has no values: map";
        return false;
    }
    out.values = YAML::Clone(values);
    out.excluded.clear();
    if (const YAML::Node excluded = node["excluded"]; excluded && excluded.IsSequence()) {
        for (const YAML::Node& item : excluded) {
            if (item.IsScalar()) out.excluded.push_back(item.as<std::string>());
        }
    }
    // what this version does not read stays for the next save
    out.unknown = YAML::Clone(root);
    out.unknown["preset"].remove("component");
    out.unknown["preset"].remove("excluded");
    out.unknown["preset"].remove("values");
    return true;
}

std::string presets::encode(const Preset& preset) {
    YAML::Node root = preset.unknown && preset.unknown.IsMap() ? YAML::Clone(preset.unknown) : YAML::Node(YAML::NodeType::Map);
    YAML::Node node = root["preset"];
    if (!node.IsMap()) node = YAML::Node(YAML::NodeType::Map);
    YAML::Node fresh(YAML::NodeType::Map);
    fresh["component"] = componentKey(preset.type);
    YAML::Node excluded(YAML::NodeType::Sequence);
    for (const std::string& name : preset.excluded) excluded.push_back(name);
    excluded.SetStyle(YAML::EmitterStyle::Flow);
    fresh["excluded"] = excluded;
    for (const auto& item : node) {
        const std::string key = item.first.as<std::string>();
        if (key != "component" && key != "excluded" && key != "values") fresh[key] = item.second;
    }
    fresh["values"] = preset.values ? YAML::Clone(preset.values) : YAML::Node(YAML::NodeType::Map);
    root["preset"] = fresh;
    YAML::Emitter out;
    out << root;
    return std::string(out.c_str()) + "\n";
}

std::string presets::projectRelativePath(Project* project, const std::string& path) {
    std::string rel = path;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (rel.empty() || rel[0] == '/' || rel.find(':') != std::string::npos || rel.rfind("..", 0) == 0) return std::string();
    if (rel.size() < 8 || presetLower(rel.substr(rel.size() - 7)) != EXTENSION) return std::string();
    const std::string assetsDir = project->getAssetRoots().assetsDir;
    std::error_code ec;
    if (!assetsDir.empty() && rel.rfind(assetsDir + "/", 0) != 0 && !fs::exists(project->getProjectPath() / FileUtils::pathFromUtf8(rel), ec))
        rel = assetsDir + "/" + rel;
    return FileUtils::pathToGenericUtf8(FileUtils::pathFromUtf8(rel).lexically_normal());
}

bool presets::read(Project* project, const std::string& path, Preset& out, std::string& error, std::string* projectRelative) {
    const std::string rel = projectRelativePath(project, path);
    if (rel.empty()) {
        error = "\"" + path + "\" is no .preset path inside the project";
        return false;
    }
    std::string text;
    if (!assetio::readFile(project->getProjectPath() / FileUtils::pathFromUtf8(rel), text)) {
        error = rel + " does not exist";
        return false;
    }
    if (!parse(text, out, error)) {
        error = rel + ": " + error;
        return false;
    }
    if (projectRelative) *projectRelative = rel;
    return true;
}

bool presets::fromComponent(Project* project, uint32_t sceneId, Entity entity, ComponentType type, const std::vector<std::string>& excluded,
                            Preset& out, std::string& error) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene || !sceneProject->scene->isEntityCreated(entity)) {
        error = "the GameObject is not in a loaded scene";
        return false;
    }
    Scene* scene = sceneProject->scene;
    const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
    if (std::find(has.begin(), has.end(), type) == has.end()) {
        error = "\"" + scene->getEntityName(entity) + "\" has no " + componentLabel(type);
        return false;
    }
    if (const std::string refusal = presetRefusal(type); !refusal.empty()) {
        error = refusal;
        return false;
    }
    if (!checkProperties(type, excluded, error)) return false;
    // R7: the scene's GameObjects are not the preset's: every reference is left out of the encode
    out.values = EntityClipboard::encodeComponent(scene, entity, type);
    stripEntityReferences(type, out.values);
    out.type = type;
    out.excluded = excluded;
    out.unknown = YAML::Node();
    return true;
}

bool presets::save(Project* project, const std::string& path, const Preset& preset, std::string& error, std::string* projectRelative,
                   const std::string& stepName) {
    const std::string rel = projectRelativePath(project, path);
    if (rel.empty()) {
        error = "\"" + path + "\": a preset is saved to a relative path inside the project ending with .preset (e.g. Presets/Sun.preset)";
        return false;
    }
    std::vector<WriteFilesCmd::Item> items = {{project->getProjectPath() / FileUtils::pathFromUtf8(rel), encode(preset)}};
    const std::string name = !stepName.empty() ? stepName : "Save Preset " + FileUtils::pathToUtf8(FileUtils::pathFromUtf8(rel).filename());
    if (!ProjectFileWrites::writeUndoable(project, std::move(items), error, nullptr, nullptr, {}, false, name)) {
        return false;
    }
    presetTypeCache().types.erase(rel);
    if (projectRelative) *projectRelative = rel;
    return true;
}

Command* presets::buildApply(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, const Preset& preset,
                             const std::string& presetName, const std::vector<std::string>& extraExcluded, std::string& error) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene || entities.empty()) {
        error = "no GameObject to apply it to";
        return nullptr;
    }
    if (const std::string refusal = presetRefusal(preset.type); !refusal.empty()) {
        error = refusal;
        return nullptr;
    }
    Scene* scene = sceneProject->scene;
    for (Entity entity : entities) {
        const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
        if (std::find(has.begin(), has.end(), preset.type) != has.end()) continue;
        error = presetName + " is a " + componentLabel(preset.type) + " preset: \"" + scene->getEntityName(entity) + "\" has no " +
                componentLabel(preset.type);
        return nullptr;
    }
    std::vector<std::string> excluded = preset.excluded;
    for (const std::string& name : extraExcluded) {
        if (std::find(excluded.begin(), excluded.end(), name) == excluded.end()) excluded.push_back(name);
    }
    if (!checkProperties(preset.type, extraExcluded, error)) return nullptr;
    std::vector<std::string> keys;
    if (const reflect::ComponentDesc* desc = reflect::find(preset.type)) {
        for (const reflect::FieldDesc& field : desc->body.fields) {
            if (std::find(excluded.begin(), excluded.end(), field.name) != excluded.end()) keys.push_back(field.yamlKey);
        }
    }
    auto clip = std::make_shared<ComponentClip>();
    clip->project = EntityClipboard::projectKey(project);
    clip->sceneId = 0;
    clip->type = preset.type;
    clip->entity = NULL_ENTITY;
    clip->value = YAML::Clone(preset.values);
    std::string reason;
    if (!ComponentValuesCmd::canPasteValues(project, sceneId, entities, preset.type, clip.get(), &reason)) {
        error = reason;
        return nullptr;
    }
    const std::string stepName = "Apply Preset " + FileUtils::pathToUtf8(FileUtils::pathFromUtf8(presetName).stem());
    if (preset.type == ComponentType::ModelComponent) {
        // a Model's values load its file and import flags (Paste Component Values' Model path): per
        // GameObject, its excluded properties taken from its own Model first
        auto* steps = new PresetApplyCmd(stepName);
        for (Entity entity : entities) {
            auto own = std::make_shared<ComponentClip>(*clip);
            own->value = YAML::Clone(preset.values);
            const YAML::Node current = EntityClipboard::encodeComponent(scene, entity, preset.type);
            for (const std::string& key : keys) {
                if (current[key]) own->value[key] = YAML::Clone(current[key]);
                else own->value.remove(key);
            }
            Command* step = ComponentValuesCmd::buildPasteValues(project, sceneId, {entity}, preset.type, own, &reason);
            if (!step) {
                delete steps;
                error = reason;
                return nullptr;
            }
            steps->addCommand(std::unique_ptr<Command>(step));
        }
        return steps;
    }
    auto* command = new ComponentValuesCmd(project, sceneId, entities, preset.type, clip);
    command->setKeptKeys(keys);
    command->setKeepReferences(true);
    command->setName(stepName);
    return command;
}

std::vector<std::pair<std::string, ComponentType>> presets::listAll(Project* project) {
    std::vector<std::pair<std::string, ComponentType>> out;
    if (!project) return out;
    const fs::path projectPath = project->getProjectPath();
    PresetTypeCache& cache = presetTypeCache();
    project->getAssetDatabase().forEachAsset([&](const AssetDatabase::AssetInfo& info) {
        if (info.type != AssetType::Preset) return;
        const fs::path file = projectPath / FileUtils::pathFromUtf8(info.path);
        std::error_code ec;
        const uintmax_t size = fs::file_size(file, ec);
        const int64_t time = ec ? 0 : (int64_t)fs::last_write_time(file, ec).time_since_epoch().count();
        auto it = cache.types.find(info.path);
        if (it == cache.types.end() || it->second.first != std::make_pair(size, time)) {
            std::string text, error;
            Preset preset;
            const int read = assetio::readFile(file, text) && parse(text, preset, error) ? (int)preset.type : -1;
            it = cache.types.insert_or_assign(info.path, std::make_pair(std::make_pair(size, time), read)).first;
        }
        if (it->second.second >= 0) out.emplace_back(info.path, (ComponentType)it->second.second);
    });
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> presets::list(Project* project, ComponentType type) {
    std::vector<std::string> out;
    for (const auto& [path, presetType] : listAll(project)) {
        if (presetType == type) out.push_back(path);
    }
    return out;
}

bool presets::filterMatches(const std::string& filter, const std::string& name) {
    if (filter.empty()) return true;
    return presetGlob(presetLower(filter).c_str(), presetLower(name).c_str());
}

std::shared_ptr<const Preset> presets::defaultFor(Project* project, Scene* scene, Entity entity, ComponentType type, const DefaultPreset** row) {
    if (!project || !scene || project->getPresetManager().empty()) return nullptr;
    // one warning per row and project (a project switch warns again)
    static std::set<std::string> warned;
    const std::string key = FileUtils::pathToGenericUtf8(project->getProjectPath()) + "|" + componentKey(type);
    const std::string name = scene->getEntityName(entity);
    for (const DefaultPreset& candidate : project->getPresetManager()) {
        ComponentType rowType;
        if (!componentFromName(candidate.component, rowType) || rowType != type || !filterMatches(candidate.filter, name)) continue;
        // the GUID first: the file may have moved
        std::string path = candidate.path;
        AssetDatabase::AssetInfo info;
        const Guid guid = Guid::parse(candidate.guid);
        if (!guid.isNull() && project->getAssetDatabase().getInfo(guid, info)) path = info.path;
        auto preset = std::make_shared<Preset>();
        std::string error;
        if (!read(project, path, *preset, error) || preset->type != type) {
            const std::string why = error.empty() ? path + " is a " + componentLabel(preset->type) + " preset" : error;
            if (warned.insert(key + "|" + candidate.path + "|" + candidate.filter).second)
                Out::warning("Preset Manager: the default %s preset %s is skipped: %s", componentLabel(type).c_str(), candidate.path.c_str(), why.c_str());
            continue;
        }
        if (row) *row = &candidate;
        return preset;
    }
    return nullptr;
}

YAML::Node presets::encodeManager(const std::vector<DefaultPreset>& rows) {
    YAML::Node list(YAML::NodeType::Sequence);
    for (const DefaultPreset& row : rows) {
        YAML::Node node(YAML::NodeType::Map);
        node["component"] = row.component;
        YAML::Node preset(YAML::NodeType::Map);
        if (!row.guid.empty()) preset["guid"] = row.guid;
        preset["path"] = row.path;
        node["preset"] = preset;
        if (!row.filter.empty()) node["filter"] = row.filter;
        list.push_back(node);
    }
    return list;
}

std::vector<DefaultPreset> presets::decodeManager(const YAML::Node& node) {
    std::vector<DefaultPreset> rows;
    if (!node || !node.IsSequence()) return rows;
    for (const YAML::Node& item : node) {
        if (!item.IsMap()) continue;
        DefaultPreset row;
        if (item["component"] && item["component"].IsScalar()) row.component = item["component"].as<std::string>();
        const YAML::Node preset = item["preset"];
        if (preset && preset.IsMap()) {
            if (preset["guid"] && preset["guid"].IsScalar()) row.guid = preset["guid"].as<std::string>();
            if (preset["path"] && preset["path"].IsScalar()) row.path = preset["path"].as<std::string>();
        }
        if (item["filter"] && item["filter"].IsScalar()) row.filter = item["filter"].as<std::string>();
        if (!row.component.empty() && !row.path.empty()) rows.push_back(row);
    }
    return rows;
}

mcp::Json presets::managerJson(Project* project) {
    return rowsJson(project, project->getPresetManager());
}

mcp::Json presets::rowsJson(Project* project, const std::vector<DefaultPreset>& list) {
    mcp::Json rows = mcp::Json::array();
    for (const DefaultPreset& row : list) {
        std::string path = row.path;
        AssetDatabase::AssetInfo info;
        const Guid guid = Guid::parse(row.guid);
        if (!guid.isNull() && project->getAssetDatabase().getInfo(guid, info)) path = info.path;
        rows.push_back({{"component", row.component}, {"preset", path}, {"filter", row.filter}});
    }
    return rows;
}

bool presets::managerFromJson(Project* project, const mcp::Json& value, std::vector<DefaultPreset>& out, std::string& error) {
    out.clear();
    if (!value.is_array()) {
        error = "must be a list of {component, preset, filter} (preset: a .preset path; filter: a name glob, optional)";
        return false;
    }
    for (size_t i = 0; i < value.size(); i++) {
        const mcp::Json& item = value[i];
        const std::string where = "row " + std::to_string(i);
        if (!item.is_object() || !item.contains("component") || !item["component"].is_string() || !item.contains("preset") ||
            !item["preset"].is_string()) {
            error = where + ": {component, preset, filter} with component and preset strings";
            return false;
        }
        for (auto it = item.begin(); it != item.end(); ++it) {
            if (it.key() != "component" && it.key() != "preset" && it.key() != "filter") {
                error = where + ": unknown key \"" + it.key() + "\" (component, preset, filter)";
                return false;
            }
        }
        ComponentType type;
        if (!componentFromName(item["component"].get<std::string>(), type)) {
            error = where + ": \"" + item["component"].get<std::string>() + "\" is no component (list_component_types)";
            return false;
        }
        Preset preset;
        std::string rel;
        if (!read(project, item["preset"].get<std::string>(), preset, error, &rel)) {
            error = where + ": " + error;
            return false;
        }
        if (preset.type != type) {
            error = where + ": " + rel + " is a " + componentLabel(preset.type) + " preset, not a " + componentLabel(type) + " one";
            return false;
        }
        DefaultPreset row;
        row.component = componentKey(type);
        row.path = rel;
        row.guid = project->getAssetDatabase().getAssetGuid(FileUtils::pathFromUtf8(rel)).str();
        if (item.contains("filter")) {
            if (!item["filter"].is_string()) {
                error = where + ": filter is a name glob string (* and ?)";
                return false;
            }
            row.filter = item["filter"].get<std::string>();
        }
        out.push_back(row);
    }
    return true;
}
