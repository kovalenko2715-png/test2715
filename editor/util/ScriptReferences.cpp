// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "ScriptReferences.h"

#include "Scene.h"
#include "component/ScriptComponent.h"
#include "util/ProjectUtils.h"

#include <variant>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    bool scriptReferenceHere(const EntityReference& ref, uint32_t sceneId) {
        return ref.entity != NULL_ENTITY && (ref.sceneId == 0 || (sceneId != 0 && ref.sceneId == sceneId));
    }

    template <class Match>
    std::vector<ScriptReferenceSite> scriptReferencesWhere(Scene* scene, uint32_t sceneId, const Match& matches) {
        std::vector<ScriptReferenceSite> sites;
        if (!scene) return sites;
        auto scripts = scene->getComponentArray<ScriptComponent>();
        for (size_t i = 0; i < scripts->size(); i++) {
            const Entity referrer = scripts->getEntity(i);
            if (referrer == NULL_ENTITY) continue;
            const ScriptComponent& component = scripts->getComponentFromIndex(i);
            for (size_t s = 0; s < component.scripts.size(); s++) {
                const ScriptEntry& entry = component.scripts[s];
                for (size_t p = 0; p < entry.properties.size(); p++) {
                    const ScriptProperty& property = entry.properties[p];
                    auto add = [&](Entity target, int element) {
                        ScriptReferenceSite site;
                        site.referrer = referrer;
                        site.scriptIndex = static_cast<uint32_t>(s);
                        site.propertyIndex = static_cast<uint32_t>(p);
                        site.script = entry.className;
                        site.property = property.name;
                        site.element = element;
                        site.target = target;
                        sites.push_back(std::move(site));
                    };
                    if (property.type == ScriptPropertyType::EntityReference) {
                        const EntityReference* ref = std::get_if<EntityReference>(&property.value);
                        if (ref && scriptReferenceHere(*ref, sceneId) && matches(ref->entity)) add(ref->entity, -1);
                    } else if (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::EntityReference) {
                        const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value);
                        if (!list) continue;
                        for (size_t e = 0; e < list->items.size(); e++) {
                            const EntityReference* ref = std::get_if<EntityReference>(&list->items[e]);
                            if (ref && scriptReferenceHere(*ref, sceneId) && matches(ref->entity)) add(ref->entity, static_cast<int>(e));
                        }
                    }
                }
            }
        }
        return sites;
    }

    bool scriptReferenceAnyType(const std::string& typeName) {
        return typeName.empty() || typeName == "EntityHandle" || typeName == "GameObject";
    }

}

std::vector<ScriptReferenceSite> ScriptReferences::to(Scene* scene, Entity target, uint32_t sceneId) {
    if (target == NULL_ENTITY) return {};
    return scriptReferencesWhere(scene, sceneId, [target](Entity entity) { return entity == target; });
}

std::vector<ScriptReferenceSite> ScriptReferences::toAny(Scene* scene, const std::unordered_set<Entity>& targets, uint32_t sceneId) {
    if (targets.empty()) return {};
    return scriptReferencesWhere(scene, sceneId, [&targets](Entity entity) { return targets.count(entity) != 0; });
}

bool ScriptReferences::isValidTarget(Scene* scene, Entity target, const std::string& typeName) {
    if (!scene || target == NULL_ENTITY || !scene->isEntityCreated(target)) return false;
    if (scriptReferenceAnyType(typeName)) return true;
    // a script class: a GameObject carrying it (self.door:open() calls into that script)
    if (const ScriptComponent* scripts = scene->findComponent<ScriptComponent>(target)) {
        for (const ScriptEntry& entry : scripts->scripts) {
            if (entry.className == typeName) return true;
        }
    }
    const ProjectUtils::EntityClassInfo info = ProjectUtils::getEntityClassInfo(scene, target);
    if (info.name == typeName) return true;
    if (typeName == "Mesh") return info.derivesMesh;
    if (typeName == "Object") return info.derivesObject;
    return false;
}

std::string ScriptReferences::describe(Scene* scene, const ScriptReferenceSite& site) {
    std::string name = scene && scene->isEntityCreated(site.referrer) ? scene->getEntityName(site.referrer) : std::string();
    if (name.empty()) name = "GameObject " + std::to_string(site.referrer);
    std::string text = name + ": " + (site.script.empty() ? std::string() : site.script + ".") + site.property;
    if (site.element >= 0) text += "[" + std::to_string(site.element) + "]";
    return text;
}
