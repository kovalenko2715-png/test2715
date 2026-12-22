// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "DrawSourceLookup.h"

#include "Project.h"
#include "Scene.h"
#include "render/RenderCost.h"


namespace jasperengine::editor {

namespace {

    SceneProject* drawSourceSceneProject(Project* project, const void* scene){
        return project ? project->findSceneProjectOfAddress(scene) : nullptr;
    }

}

bool resolveDrawSource(Project* project, const void* scene, Entity entity, DrawSourceInfo& out){
    out = DrawSourceInfo();
    SceneProject* sceneProject = drawSourceSceneProject(project, scene);
    if (!sceneProject || !sceneProject->scene || entity == NULL_ENTITY || !sceneProject->scene->isEntityCreated(entity))
        return false;
    Scene* live = sceneProject->scene;
    out.sceneProject = sceneProject;
    out.scene = live;
    out.sceneName = sceneProject->name;
    out.name = live->getEntityName(entity);
    out.model = RenderCost::modelPathOf(live, entity);
    return true;
}

bool selectDrawSource(Project* project, const void* scene, Entity entity){
    DrawSourceInfo info;
    if (!resolveDrawSource(project, scene, entity, info))
        return false;
    project->setSelectedEntity(info.sceneProject->id, entity);
    return true;
}

}
