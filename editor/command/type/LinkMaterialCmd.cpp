// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LinkMaterialCmd.h"

#include "subsystem/MeshSystem.h"

using namespace jasperengine;

editor::LinkMaterialCmd::LinkMaterialCmd(Project* project, uint32_t sceneId, Entity entity, ComponentType componentType,
                                          std::string propertyName, unsigned int submeshIndex,
                                          Material newMaterial, std::function<void()> onValueChanged){
    this->project = project;
    this->sceneId = sceneId;
    this->entity = entity;
    this->componentType = componentType;
    this->propertyName = propertyName;
    this->submeshIndex = submeshIndex;
    this->newMaterial = newMaterial;
    this->onValueChanged = onValueChanged;
    this->wasModified = project->getScene(sceneId)->isModified;

    // Save current material value
    PropertyData prop = Catalog::getProperty(project->getScene(sceneId)->scene, entity, componentType, propertyName);
    if (prop.ref) {
        oldMaterial = *static_cast<Material*>(prop.ref);
    }

    // Save current linked file path (if any)
    oldLinkedFilePath = project->getMaterialFilePath(sceneId, entity, submeshIndex);
}

bool editor::LinkMaterialCmd::execute(){
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject) {
        return false;
    }

    PropertyData prop = Catalog::getProperty(sceneProject->scene, entity, componentType, propertyName);
    if (prop.ref) {
        prefabUndo.capture(project, sceneId, entity);
        Material* matRef = static_cast<Material*>(prop.ref);
        // a Sprite or Tilemap keeps its own texture under a shared material (#978)
        Material applied = newMaterial;
        if (componentType == ComponentType::MeshComponent) {
            MeshSystem::keepRendererTexture(sceneProject->scene, entity, *matRef, applied);
        }
        *matRef = applied;
        Catalog::updateEntity(sceneProject->scene, entity, prop.updateFlags);

        // The linked material is the user's now, not the model file's.
        uint64_t propertyFields = 0;
        if (uint64_t* overrideMask = Catalog::getSubmeshOverrideMask(sceneProject->scene, entity, componentType, propertyName, propertyFields)) {
            oldOverrideFields = *overrideMask;
            *overrideMask |= propertyFields;
        }

        // Unity: a prefab instance's material changed is an override of it
        project->recordPrefabEdit(sceneId, entity, componentType, {propertyName});
    }

    // Link the new material file
    if (!newMaterial.name.empty()) {
        project->linkMaterialFile(sceneId, entity, submeshIndex, newMaterial.name);
    }

    sceneProject->isModified = true;

    if (onValueChanged) {
        onValueChanged();
    }

    return true;
}

void editor::LinkMaterialCmd::undo(){
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject) {
        return;
    }

    // Unlink the current material file
    project->unlinkMaterialFile(sceneId, entity, submeshIndex);

    // Restore old material value
    PropertyData prop = Catalog::getProperty(sceneProject->scene, entity, componentType, propertyName);
    if (prop.ref) {
        Material* matRef = static_cast<Material*>(prop.ref);
        *matRef = oldMaterial;
        Catalog::updateEntity(sceneProject->scene, entity, prop.updateFlags);

        uint64_t propertyFields = 0;
        if (uint64_t* overrideMask = Catalog::getSubmeshOverrideMask(sceneProject->scene, entity, componentType, propertyName, propertyFields)) {
            *overrideMask = oldOverrideFields;
        }
    }
    prefabUndo.restore(project, sceneId);

    // Re-link old file if there was one
    if (!oldLinkedFilePath.empty()) {
        project->linkMaterialFile(sceneId, entity, submeshIndex, oldLinkedFilePath);
    }

    sceneProject->isModified = wasModified;

    if (onValueChanged) {
        onValueChanged();
    }
}
