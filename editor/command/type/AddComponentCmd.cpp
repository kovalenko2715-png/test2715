// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AddComponentCmd.h"
#include "preset/Preset.h"
#include "component/SplineComponent.h"
#include "component/TrailRendererComponent.h"
#include "component/ImageComponent.h"
#include "component/ActionComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/RectTransformComponent.h"
#include "component/SpriteComponent.h"
#include "component/TilemapComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "component/ModelComponent.h"
#include "component/MeshComponent.h"
#include "object/DecalProjector.h"
#include "model/ModelImportSettings.h"
#include "subsystem/TitleArtSystem.h"

#include <algorithm>

#include "Out.h"
#include "component/Light2DComponent.h"
#include "util/CameraTextureLink.h"
#include "util/ProjectUtils.h"
#include "Stream.h"

using namespace jasperengine;

editor::AddComponentCmd::AddComponentCmd(Project* project, size_t sceneId, Entity entity, ComponentType componentType){
    this->project = project;
    this->sceneId = sceneId;
    this->entities.push_back(entity);
    this->componentType = componentType;

    this->wasModified = project->getScene(sceneId)->isModified;
}

bool editor::AddComponentCmd::execute() {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (sceneProject) {
        Scene* scene = sceneProject->scene;

        // a character controller and a rigidbody of its dimension never share a GameObject
        for (Entity entity : entities){
            const std::string conflict = Catalog::getComponentConflict(scene, entity, componentType);
            if (!conflict.empty()){
                Out::error("%s", conflict.c_str());
                return false;
            }
        }

        required.clear();
        if (componentType == ComponentType::Transform){
            trackedBefore = sceneProject->entities;
        }
        for (Entity& entity : entities){
            prefabUndo.capture(project, sceneId, entity);
            // a spline consumer reads its GameObject's Spline; an extrude draws with its Mesh
            if (componentType == ComponentType::SplineExtrudeComponent || componentType == ComponentType::SplineInstantiateComponent){
                std::vector<ComponentType> needs = {ComponentType::SplineComponent};
                if (componentType == ComponentType::SplineExtrudeComponent) needs.push_back(ComponentType::MeshComponent);
                const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
                for (ComponentType need : needs){
                    if (std::find(has.begin(), has.end(), need) == has.end()){
                        ProjectUtils::addEntityComponent(scene, entity, need, sceneProject->entities);
                        project->recordPrefabComponentAdded(sceneId, entity, need);
                        required.emplace_back(entity, need);
                    }
                }
            }
            // a Tilemap Collider 2D writes its colliders into its GameObject's Rigidbody 2D: one comes
            // with it, static (its default), unless the GameObject cannot hold one (a Character
            // Controller 2D), where the collider warns that it has no body
            if (componentType == ComponentType::TilemapCollider2DComponent){
                const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
                if (std::find(has.begin(), has.end(), ComponentType::Rigidbody2DComponent) == has.end() &&
                        Catalog::getComponentConflict(scene, entity, ComponentType::Rigidbody2DComponent).empty()){
                    ProjectUtils::addEntityComponent(scene, entity, ComponentType::Rigidbody2DComponent, sceneProject->entities);
                    project->recordPrefabComponentAdded(sceneId, entity, ComponentType::Rigidbody2DComponent);
                    required.emplace_back(entity, ComponentType::Rigidbody2DComponent);
                }
            }
            // a Title Art Renderer draws through an Image (UI) or a Sprite (world): with neither, the
            // one the scene calls for comes in the same undo step (S81 R1)
            if (componentType == ComponentType::TitleArtRendererComponent && TitleArtSystem::spaceOf(scene, entity) == titleart::TitleArtSpace::None){
                bool ui = sceneProject->sceneType == SceneType::SCENE_UI;
                for (Entity parent = scene->findComponent<Transform>(entity) ? scene->getComponent<Transform>(entity).parent : NULL_ENTITY;
                     !ui && parent != NULL_ENTITY;
                     parent = scene->findComponent<Transform>(parent) ? scene->getComponent<Transform>(parent).parent : NULL_ENTITY){
                    ui = scene->findComponent<RectTransformComponent>(parent) != nullptr;
                }
                std::vector<ComponentType> needs;
                if (ui) needs = {ComponentType::RectTransformComponent, ComponentType::UIComponent, ComponentType::ImageComponent};
                else needs = {ComponentType::MeshComponent, ComponentType::SpriteComponent};
                const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
                for (ComponentType need : needs){
                    if (std::find(has.begin(), has.end(), need) != has.end()) continue;
                    ProjectUtils::addEntityComponent(scene, entity, need, sceneProject->entities);
                    project->recordPrefabComponentAdded(sceneId, entity, need);
                    required.emplace_back(entity, need);
                }
            }
            // a Decal Projector draws with a Mesh of its own (its material the decal's look), which
            // comes in the same undo step
            if (componentType == ComponentType::DecalProjectorComponent && !scene->findComponent<MeshComponent>(entity)){
                ProjectUtils::addEntityComponent(scene, entity, ComponentType::MeshComponent, sceneProject->entities);
                project->recordPrefabComponentAdded(sceneId, entity, ComponentType::MeshComponent);
                required.emplace_back(entity, ComponentType::MeshComponent);
                MeshComponent& decalMesh = scene->getComponent<MeshComponent>(entity);
                decalMesh.submeshes[0].material = DecalProjector::defaultMaterial();
                decalMesh.castShadows = false;
            }
            // a Text Mesh draws the Text on its GameObject through its renderer: both come with it in
            // the same undo step (S107 R21); removing it later leaves them
            if (componentType == ComponentType::TextMeshComponent){
                for (ComponentType need : {ComponentType::UIComponent, ComponentType::TextComponent}){
                    const std::vector<ComponentType> has = Catalog::findComponents(scene, entity);
                    if (std::find(has.begin(), has.end(), need) != has.end()) continue;
                    ProjectUtils::addEntityComponent(scene, entity, need, sceneProject->entities);
                    project->recordPrefabComponentAdded(sceneId, entity, need);
                    required.emplace_back(entity, need);
                }
            }
            ProjectUtils::addEntityComponent(scene, entity, componentType, sceneProject->entities);
            // a 2D scene's splines lie in the XY plane (S18 R13)
            if (componentType == ComponentType::SplineComponent && sceneProject->sceneType == SceneType::SCENE_2D){
                scene->getComponent<SplineComponent>(entity).spline.setUpAxis(Vector3(0.0f, 0.0f, 1.0f));
            }
            for (const auto& [requiredEntity, requiredType] : required){
                if (requiredEntity == entity && requiredType == ComponentType::SplineComponent && sceneProject->sceneType == SceneType::SCENE_2D){
                    scene->getComponent<SplineComponent>(entity).spline.setUpAxis(Vector3(0.0f, 0.0f, 1.0f));
                }
            }

            // a Light 2D added in the editor (Add Component, add_component) starts at the
            // virtual height normal maps respond to, as a created one (CreateEntityCmd); the
            // struct default (0) stays the loader's and the scripts'. Redo adds it again here
            if (componentType == ComponentType::Light2DComponent){
                if (Light2DComponent* light = scene->findComponent<Light2DComponent>(entity)){
                    light->height = Light2DComponent::NEW_HEIGHT;
                }
            }

            // an Image added in the editor (Add Component, add_component, one a component needs)
            // starts as a created one: Unity's, its children not inset nor clipped (#982)
            const bool imageAdded = componentType == ComponentType::ImageComponent ||
                std::find(required.begin(), required.end(), std::make_pair(entity, ComponentType::ImageComponent)) != required.end();
            if (imageAdded){
                if (ImageComponent* image = scene->findComponent<ImageComponent>(entity)){
                    ProjectUtils::setupNewImage(*image);
                }
            }

            // a Mesh that comes to a Sprite or a Tilemap (Add Component, add_component, a Title Art
            // Renderer's) starts unlit, as a created one (CreateEntityCmd, #364); a Mesh already
            // there keeps its Receive Lights
            const bool meshAdded = componentType == ComponentType::MeshComponent ||
                std::find(required.begin(), required.end(), std::make_pair(entity, ComponentType::MeshComponent)) != required.end();
            if (meshAdded && (scene->findComponent<SpriteComponent>(entity) || scene->findComponent<TilemapComponent>(entity) ||
                              scene->findComponent<TilemapLayerComponent>(entity))){
                if (MeshComponent* mesh = scene->findComponent<MeshComponent>(entity)){
                    mesh->receiveLights = false;
                }
            }
            // a Mesh whose geometry a component generates has, before that first build, the
            // submeshes it loads with, as a created one (CreateEntityCmd)
            if (MeshComponent* mesh = scene->findComponent<MeshComponent>(entity)){
                const Signature signature = scene->getSignature(entity);
                if (Stream::isGeneratedMesh(scene, signature))
                    mesh->numSubmeshes = Stream::savedSubmeshCount(*mesh, scene, signature);
            }

            // a Model added in the editor follows Project Settings > Mesh > Preserve Hierarchy for New
            // Models, as a created one does (S94 F44)
            if (componentType == ComponentType::ModelComponent){
                if (ModelComponent* model = scene->findComponent<ModelComponent>(entity)){
                    model->preserveHierarchy = project->getModelSettings().preserveHierarchyForNewModels;
                }
            }

            // a Line or Trail Renderer added in the editor starts as a new one from the menu does
            // (a 2-point polyline with a width, a fading trail); the struct defaults stay the
            // loader's and the scripts'
            if (componentType == ComponentType::LineRendererComponent){
                if (LineRendererComponent* lines = scene->findComponent<LineRendererComponent>(entity)){
                    ProjectUtils::setupNewLineRenderer(*lines, sceneProject->sceneType != SceneType::SCENE_3D);
                }
            }
            if (componentType == ComponentType::TrailRendererComponent){
                if (TrailRendererComponent* trail = scene->findComponent<TrailRendererComponent>(entity)){
                    ProjectUtils::setupNewTrailRenderer(*trail, sceneProject->sceneType != SceneType::SCENE_3D);
                }
            }

            // a Particle System added in the editor: Unity's default effect, in a 2D scene in its
            // pixel units (40 a unit, the presets' scale) under the 2D gravity
            if (componentType == ComponentType::ParticleSystemComponent){
                if (ParticleSystemComponent* ps = scene->findComponent<ParticleSystemComponent>(entity)){
                    if (sceneProject->sceneType != SceneType::SCENE_3D && ps->effect.empty()){
                        particles::ParticleEffectDocument& d = ps->inlineEffect;
                        d.main.startSpeed = particles::MinMaxCurve(200.0f);
                        d.main.startSize = particles::MinMaxCurve(40.0f);
                        d.main.gravitySource = particles::GravitySource::Physics2D;
                        d.shape.radius = 40.0f;
                        ps->needReload = true;
                    }
                }
                if (ActionComponent* action = scene->findComponent<ActionComponent>(entity)){
                    if (action->target == NULL_ENTITY) action->target = entity;
                }
            }

            if (componentType == ComponentType::InstancedMeshComponent &&
                ProjectUtils::hasModelMeshChildrenWithoutRootGeometry(scene, entity)){
                Out::warning(
                    "Instanced Mesh on '%s' will not render: this model stores its geometry in child mesh entities. "
                    "Right-click the model in the Hierarchy and choose 'Merge static model'.",
                    scene->getEntityName(entity).c_str());
            }

            project->recordPrefabComponentAdded(sceneId, entity, componentType);
        }

        // textures that name this fluid or player ("fluid|<entity>", "video|<entity>") show its output now
        if (componentType == ComponentType::FluidSimulationComponent || componentType == ComponentType::VideoPlayerComponent){
            CameraTextureLink::resolve(scene);
        }

        if (componentType == ComponentType::AnimationPlayerComponent){
            if (!executed){
                for (Entity entity : entities){
                    PlayerModelLayout::ensureNodeHierarchyForPlayer(project, (uint32_t)sceneId, entity, layoutReloads);
                }
            }else{
                PlayerModelLayout::redoReloads(layoutReloads);
            }
        }
        executed = true;

        // R11: the default preset of each GameObject, the same values on redo
        if (applyDefaultPresets) {
            for (Entity entity : entities) {
                if (std::find(presetsResolved.begin(), presetsResolved.end(), entity) != presetsResolved.end()) continue;
                presetsResolved.push_back(entity);
                const DefaultPreset* row = nullptr;
                std::shared_ptr<const Preset> preset = presets::defaultFor(project, scene, entity, componentType, &row);
                if (!preset) continue;
                std::string error;
                const std::string name = row ? row->path : std::string("default preset");
                std::unique_ptr<Command> apply(presets::buildApply(project, (uint32_t)sceneId, {entity}, *preset, name, {}, error));
                if (!apply) {
                    Out::warning("Preset Manager: %s not applied to \"%s\": %s", name.c_str(), scene->getEntityName(entity).c_str(), error.c_str());
                    continue;
                }
                presetApplies.push_back({entity, name, std::move(apply)});
            }
            for (PresetApply& apply : presetApplies) apply.command->execute();
        }

        sceneProject->isModified = true;
    }

    return true;
}

std::vector<std::string> editor::AddComponentCmd::appliedPresets() const {
    std::vector<std::string> out;
    SceneProject* sceneProject = project->getScene(sceneId);
    for (const PresetApply& apply : presetApplies) {
        const std::string name = sceneProject && sceneProject->scene ? sceneProject->scene->getEntityName(apply.entity) : std::to_string(apply.entity);
        out.push_back(name + ": " + apply.name);
    }
    return out;
}

void editor::AddComponentCmd::undo() {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (sceneProject) {
        Scene* scene = sceneProject->scene;

        // the default presets went on after the add
        for (auto it = presetApplies.rbegin(); it != presetApplies.rend(); ++it) it->command->undo();
        // the model reloads ran after the component was added
        PlayerModelLayout::undoReloads(layoutReloads);

        for (Entity& entity : entities){
            // Undoing an add removes only the component introduced by this command. Any
            // ownership configured later belongs to later commands and must not broaden undo.
            ProjectUtils::removeEntityComponent(scene, entity, componentType, sceneProject->entities);
        }
        for (auto it = required.rbegin(); it != required.rend(); ++it){
            ProjectUtils::removeEntityComponent(scene, it->first, it->second, sceneProject->entities);
        }
        prefabUndo.restore(project, sceneId);

        ProjectUtils::reconcileTrackedEntities(scene, sceneProject->entities, project, sceneId);
        if (componentType == ComponentType::Transform){
            ProjectUtils::keepUntransformedPlaces(scene, trackedBefore, sceneProject->entities);
        }

        if (CameraTextureLink::isLinkSourceType(componentType)){
            CameraTextureLink::resolve(scene);
        }

        sceneProject->isModified = wasModified;
    }
}

bool editor::AddComponentCmd::mergeWith(Command* otherCommand){
    AddComponentCmd* otherCmd = dynamic_cast<AddComponentCmd*>(otherCommand);
    if (otherCmd != nullptr){
        if (project == otherCmd->project && sceneId == otherCmd->sceneId && componentType == otherCmd->componentType){

            for (Entity& otherEntity :  otherCmd->entities){
                entities.push_back(otherEntity);
            }
            prefabUndo.mergeOlder(otherCmd->prefabUndo);
            // the older step's list is the one from before both
            trackedBefore = otherCmd->trackedBefore;
            // the older command's reloads ran first
            PlayerModelLayout::Reloads reloads = std::move(otherCmd->layoutReloads);
            for (auto& reload : layoutReloads) reloads.push_back(std::move(reload));
            layoutReloads = std::move(reloads);

            wasModified = wasModified && otherCmd->wasModified;
            // the older command's presets went on first
            applyDefaultPresets = applyDefaultPresets || otherCmd->applyDefaultPresets;
            std::vector<PresetApply> applies = std::move(otherCmd->presetApplies);
            for (PresetApply& apply : presetApplies) applies.push_back(std::move(apply));
            presetApplies = std::move(applies);
            presetsResolved.insert(presetsResolved.end(), otherCmd->presetsResolved.begin(), otherCmd->presetsResolved.end());

            return true;
        }
    }

    return false;
}
