// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightPresetCmd.h"

#include "Catalog.h"
#include "Project.h"
#include "command/CommandGroup.h"
#include "command/CommandNames.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/LightComponent.h"
#include "math/Quaternion.h"
#include "object/Camera.h"
#include "object/GameObject.h"
#include "picking/MeshRaycast.h"
#include "render/SceneRender.h"
#include "util/Angle.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

using namespace jasperengine;

namespace {

    constexpr float LIGHT_PRESET_SURFACE_OFFSET = 0.25f;  // R71: off the surface under the view's centre
    constexpr float LIGHT_PRESET_AHEAD = 10.0f;           // R71: ahead of the camera when nothing is there
    constexpr float LIGHT_PRESET_REACH = 1000.0f;         // how far the centre ray looks for that surface

    // a PropertyCmd setting the Light's `name` to `wanted`, when it differs from `live`; presets set
    // floats, colours and enums only
    std::unique_ptr<editor::Command> lightPresetEdit(editor::Project* project, uint32_t sceneId, Entity entity, const std::string& name,
                                                     const editor::PropertyData& live, const editor::PropertyData& wanted){
        constexpr editor::ComponentType light = editor::ComponentType::LightComponent;
        switch (live.type){
            case editor::PropertyType::Float:
                if (*static_cast<float*>(live.ref) == *static_cast<float*>(wanted.ref)) return nullptr;
                return std::make_unique<editor::PropertyCmd<float>>(project, sceneId, entity, light, name, *static_cast<float*>(wanted.ref));
            case editor::PropertyType::Vector3:
                if (*static_cast<Vector3*>(live.ref) == *static_cast<Vector3*>(wanted.ref)) return nullptr;
                return std::make_unique<editor::PropertyCmd<Vector3>>(project, sceneId, entity, light, name, *static_cast<Vector3*>(wanted.ref));
            case editor::PropertyType::Enum: {
                const int64_t value = editor::readPropertyInteger(wanted, wanted.ref);
                if (editor::readPropertyInteger(live, live.ref) == value) return nullptr;
                return std::make_unique<editor::PropertyCmd<int>>(project, sceneId, entity, light, name, (int)value);
            }
            default:
                return nullptr;
        }
    }

    // the same value on the light CreateEntityCmd makes, set once its components exist
    void lightPresetCreatedValue(editor::CreateEntityCmd& create, const std::string& name, const editor::PropertyData& property){
        constexpr editor::ComponentType light = editor::ComponentType::LightComponent;
        switch (property.type){
            case editor::PropertyType::Float:
                create.addProperty<float>(light, name, *static_cast<float*>(property.ref));
                break;
            case editor::PropertyType::Vector3:
                create.addProperty<Vector3>(light, name, *static_cast<Vector3*>(property.ref));
                break;
            case editor::PropertyType::Enum:
                create.addProperty<int>(light, name, (int)editor::readPropertyInteger(property, property.ref));
                break;
            default:
                break;
        }
    }

    // the shortest rotation turning the light's up axis (+Y) onto `normal`
    Quaternion lightPresetUpTo(const Vector3& normal){
        const Vector3 to = normal.normalized();
        const float cosine = std::clamp(Vector3::UNIT_Y.dotProduct(to), -1.0f, 1.0f);
        Vector3 axis = Vector3::UNIT_Y.crossProduct(to);
        if (axis.squaredLength() <= 1e-12f)
            return cosine > 0.0f ? Quaternion() : Quaternion(Angle::radToDefault(3.14159265358979f), Vector3(1.0f, 0.0f, 0.0f));
        axis.normalize();
        return Quaternion(Angle::radToDefault(std::acos(cosine)), axis);
    }

}

std::vector<const LightPreset*> editor::LightPresetCmd::listed(){
    std::vector<const LightPreset*> presets;
    for (const LightPreset& preset : LightPresets::list()){
        if (preset.milestone <= LANDED_MILESTONE)
            presets.push_back(&preset);
    }
    return presets;
}

const LightPreset* editor::LightPresetCmd::findListed(const std::string& id){
    const LightPreset* preset = LightPresets::find(id);
    return preset && preset->milestone <= LANDED_MILESTONE ? preset : nullptr;
}

std::string editor::LightPresetCmd::unknownIdError(const std::string& id){
    std::string message = "Unknown light preset \"" + id + "\": the presets are ";
    const std::vector<const LightPreset*> presets = listed();
    for (size_t i = 0; i < presets.size(); i++){
        if (i > 0)
            message += ", ";
        message += presets[i]->id;
    }
    return message;
}

editor::LightPresetPlacement editor::LightPresetCmd::placeAtSceneView(SceneProject* scene){
    LightPresetPlacement placement;
    if (!scene || !scene->scene || !scene->sceneRender)
        return placement;
    Camera* camera = scene->sceneRender->getCamera();
    if (!camera)
        return placement;
    camera->updateTransform();
    const Vector3 origin = camera->getWorldPosition();
    // the view's forward is towards its target: the camera's worldDirection points back out of the view
    Vector3 direction = camera->getWorldTarget() - origin;
    if (!direction.isValid() || direction.squaredLength() <= 1e-8f)
        direction = Vector3::ZERO - camera->getWorldDirection();
    if (!origin.isValid() || !direction.isValid() || direction.squaredLength() <= 1e-8f)
        return placement;
    direction.normalize();
    const MeshRaycastHit hit = MeshRaycast::raycast(scene->scene, origin, direction, LIGHT_PRESET_REACH);
    if (hit.hit && hit.point.isValid() && hit.normal.isValid() && hit.normal.squaredLength() > 1e-8f){
        // the hit's normal faces the ray, so the light lands on the side the view sees
        placement.normal = hit.normal.normalized();
        placement.position = hit.point + placement.normal * LIGHT_PRESET_SURFACE_OFFSET;
        placement.onSurface = true;
    }else{
        placement.position = origin + direction * LIGHT_PRESET_AHEAD;
    }
    return placement;
}

editor::CreateEntityCmd* editor::LightPresetCmd::create(Project* project, uint32_t sceneId, const LightPreset& preset, Entity parent,
                                                         const LightPresetPlacement& placement, bool addToPrefab){
    auto* create = new CreateEntityCmd(project, sceneId, preset.name, EntityCreationType::POINT_LIGHT, parent, addToPrefab);

    LightComponent made;
    LightPresets::initializeCreated(preset, made);
    std::vector<std::string> keys = {"range", "intensity", "intensityUnit"};
    if (preset.innerConeAngle > 0.0f && preset.outerConeAngle > 0.0f){
        keys.push_back("innerConeCos");
        keys.push_back("outerConeCos");
    }
    for (const std::string& field : LightPresets::fieldNames(preset))
        keys.push_back(field);
    const std::map<std::string, PropertyData> values = Catalog::getProperties(ComponentType::LightComponent, &made);
    for (const std::string& key : keys){
        auto value = values.find(key);
        if (value != values.end() && value->second.ref)
            lightPresetCreatedValue(*create, key, value->second);
    }

    // the placement is a world point: a child's position and rotation are in its parent's space
    // (the callers give a parent with a Transform)
    Vector3 position = placement.position;
    Quaternion parentRotation;
    SceneProject* sceneProject = project->getScene(sceneId);
    if (parent != NULL_ENTITY && sceneProject && sceneProject->scene){
        const GameObject parentObject(sceneProject->scene, parent);
        position = parentObject.getModelMatrix().inverse() * placement.position;
        parentRotation = parentObject.getWorldRotation();
    }
    create->addProperty<Vector3>(ComponentType::Transform, "position", position);
    if (preset.orientation == LightPresetOrientation::UPRIGHT){
        create->addProperty<Quaternion>(ComponentType::Transform, "rotation", parentRotation.inverse());
    }else if (preset.orientation == LightPresetOrientation::SURFACE_NORMAL){
        create->addProperty<Quaternion>(ComponentType::Transform, "rotation", parentRotation.inverse() * lightPresetUpTo(placement.normal));
    }
    return create;
}

editor::Command* editor::LightPresetCmd::apply(Project* project, uint32_t sceneId, Entity entity, const LightPreset& preset, std::string& error){
    error.clear();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene){
        error = "Scene not found";
        return nullptr;
    }
    Scene* scene = sceneProject->scene;
    const LightComponent* light = scene->findComponent<LightComponent>(entity);
    if (!light){
        error = "GameObject \"" + scene->getEntityName(entity) + "\" has no Light component";
        return nullptr;
    }
    LightComponent copy = *light;
    if (!LightPresets::apply(preset, copy, &error))
        return nullptr;
    const std::map<std::string, PropertyData> live = Catalog::findEntityProperties(scene, entity, ComponentType::LightComponent);
    const std::map<std::string, PropertyData> wanted = Catalog::getProperties(ComponentType::LightComponent, &copy);
    std::vector<std::unique_ptr<Command>> commands;
    for (const std::string& name : LightPresets::fieldNames(preset)){
        auto liveProperty = live.find(name);
        auto wantedProperty = wanted.find(name);
        if (liveProperty == live.end() || wantedProperty == wanted.end() || !liveProperty->second.ref || !wantedProperty->second.ref ||
                liveProperty->second.type != wantedProperty->second.type)
            continue;
        if (std::unique_ptr<Command> edit = lightPresetEdit(project, sceneId, entity, name, liveProperty->second, wantedProperty->second))
            commands.push_back(std::move(edit));
    }
    if (commands.empty())
        return nullptr;
    const std::string label = CommandNames::verb("Apply Light Preset", CommandNames::entity(project, sceneId, entity));
    return new CommandGroup(std::move(commands), label, false);
}
