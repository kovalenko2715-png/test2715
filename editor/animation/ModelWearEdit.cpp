// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelWearEdit.h"

#include "Catalog.h"
#include "Scene.h"
#include "animation/ModelWear.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/AnimatorComponent.h"
#include "component/ModelComponent.h"

#include <memory>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace{

    // the wear's own name in the history
    class WearCmd : public MultiPropertyCmd {
    public:
        explicit WearCmd(std::string label) : label(std::move(label)) {}
        std::string describe() const override { return label; }
    private:
        std::string label;
    };

}

bool modelwear::planWear(Scene* scene, const std::vector<Entity>& selection, Entity& character, std::vector<Entity>& wearers, std::string& reason){
    character = NULL_ENTITY;
    wearers.clear();
    std::vector<Entity> models;
    for (Entity entity : selection){
        if (scene->isEntityCreated(entity) && scene->findComponent<ModelComponent>(entity)) models.push_back(entity);
    }
    if (models.size() < 2){
        reason = "Select the character and the models to put on it (two or more GameObjects with a Model)";
        return false;
    }
    std::vector<Entity> animated;
    for (Entity entity : models) if (scene->findComponent<AnimatorComponent>(entity)) animated.push_back(entity);
    if (animated.size() > 1){
        reason = "More than one selected model has an Animator: select only one character";
        return false;
    }
    character = animated.empty() ? models.back() : animated.front();
    for (Entity entity : models){
        if (entity == character) continue;
        const std::string error = anim::wearSourceError(scene, entity, character);
        if (!error.empty()){
            reason = scene->getEntityName(entity) + ": " + error;
            return false;
        }
        wearers.push_back(entity);
    }
    return true;
}

Command* modelwear::wearCommand(Project* project, uint32_t sceneId, Scene* scene, Entity character, const std::vector<Entity>& wearers){
    const std::string label = character == NULL_ENTITY ? std::string("Clear Root Bone Source") : "Wear on " + scene->getEntityName(character);
    std::unique_ptr<WearCmd> command = std::make_unique<WearCmd>(label);
    for (Entity wearer : wearers){
        const ModelComponent* model = scene->findComponent<ModelComponent>(wearer);
        if (!model || model->rootBoneSource == character) continue;
        command->addPropertyCmd<Entity>(project, sceneId, wearer, ComponentType::ModelComponent, "rootBoneSource", character);
    }
    if (command->empty()) return nullptr;
    return command.release();
}
