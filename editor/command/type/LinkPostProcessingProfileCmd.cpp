// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LinkPostProcessingProfileCmd.h"

#include "Catalog.h"
#include "PostProcessingProfileAssets.h"
#include "Project.h"
#include "Scene.h"
#include "asset/AssetTypes.h"
#include "command/CommandNames.h"
#include "command/type/PostProcessingProfileAssetCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/PostProcessingVolumeComponent.h"
#include "util/AssetDatabase.h"

#include <memory>

using namespace jasperengine;
using namespace jasperengine::editor;

// file-local, in a namespace of its own: a unity build merges the editor's sources
namespace jasperengine::editor::linkpostprofile {
namespace {

    bool samePostRef(const AssetRef& a, const AssetRef& b) {
        return a.path == b.path && a.guid == b.guid;
    }

    const AssetRef* postProfileRefOf(Scene* scene, Entity entity) {
        if (!scene->isComponentRegistered<PostProcessingVolumeComponent>()) return nullptr;
        const PostProcessingVolumeComponent* volume = scene->findComponent<PostProcessingVolumeComponent>(entity);
        return volume ? &volume->profile : nullptr;
    }

    // the scene and every GameObject having a volume, or null with the error
    Scene* checkPostTargets(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, std::string& error) {
        error.clear();
        SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
        if (!sceneProject || !sceneProject->scene) {
            error = "Scene not found";
            return nullptr;
        }
        if (entities.empty()) {
            error = "No GameObject given";
            return nullptr;
        }
        for (Entity entity : entities) {
            if (!postProfileRefOf(sceneProject->scene, entity)) {
                error = "GameObject " + sceneProject->scene->getEntityName(entity) + " has no " +
                        Catalog::getComponentDisplayName(ComponentType::PostProcessingVolumeComponent) + " component";
                return nullptr;
            }
        }
        return sceneProject->scene;
    }

    // the reference on every GameObject, after `prefix` (a file it creates)
    LinkPostProcessingProfileCmd* buildPostLink(Project* project, uint32_t sceneId, Scene* scene, const std::vector<Entity>& entities,
                                                std::unique_ptr<Command> prefix, const AssetRef& ref, const PostProcessingProfileData& data,
                                                std::string& error) {
        const std::string name = data.name.empty() ? CommandNames::file(ref.path) : data.name;
        auto command = std::make_unique<LinkPostProcessingProfileCmd>("Link Post-processing Profile " + name + " (" +
                                                                      CommandNames::entities(project, sceneId, entities) + ")");
        if (prefix) command->addCommand(std::move(prefix));
        bool changes = false;
        for (Entity entity : entities) {
            if (!samePostRef(*postProfileRefOf(scene, entity), ref)) {
                command->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::PostProcessingVolumeComponent, "profile", ref);
                changes = true;
            }
        }
        if (!changes) {
            error.clear();
            return nullptr;
        }
        return command.release();
    }

}
}

editor::LinkPostProcessingProfileCmd::LinkPostProcessingProfileCmd(std::string label) : label(std::move(label)) {
    // one step of its own: a later edit never folds into it
    setNoMerge();
}

editor::LinkPostProcessingProfileCmd* editor::LinkPostProcessingProfileCmd::link(Project* project, uint32_t sceneId, const std::vector<Entity>& entities,
                                                                                 const std::string& profile, std::string& error) {
    Scene* scene = linkpostprofile::checkPostTargets(project, sceneId, entities, error);
    if (!scene) return nullptr;
    const postprofiles::ResolvedPostProfile resolved = postprofiles::resolveProfileName(*project, profile);
    if (!resolved.ok) {
        error = resolved.error;
        return nullptr;
    }
    std::unique_ptr<Command> copy;
    AssetRef ref;
    if (resolved.needsCopy) {
        // a preset's or Look's first use: its project copy, made in this step (R12)
        const Guid guid = Guid::parse(AssetDatabase::generateGuid());
        copy = std::make_unique<PostProcessingProfileAssetCmd>(project, resolved.assetPath, std::string(), resolved.copyText, guid);
        ref = AssetRef(resolved.assetPath, guid);
    } else {
        ref = project->makeAssetRef(resolved.assetPath, AssetPathBase::Assets);
        if (ref.path.empty()) ref = AssetRef(resolved.assetPath);
    }
    return linkpostprofile::buildPostLink(project, sceneId, scene, entities, std::move(copy), ref, resolved.data, error);
}

editor::LinkPostProcessingProfileCmd* editor::LinkPostProcessingProfileCmd::linkNew(Project* project, uint32_t sceneId, const std::vector<Entity>& entities,
                                                                                    const std::string& assetPath, const PostProcessingProfileData& data,
                                                                                    std::string& error) {
    Scene* scene = linkpostprofile::checkPostTargets(project, sceneId, entities, error);
    if (!scene) return nullptr;
    if (!PostProcessingProfileIO::isProfilePath(assetPath)) {
        error = "'" + assetPath + "' is not a .postprofile path";
        return nullptr;
    }
    std::unique_ptr<PostProcessingProfileAssetCmd> create(PostProcessingProfileAssetCmd::create(project, assetPath, data));
    const AssetRef ref(create->getPath(), create->getGuid());
    return linkpostprofile::buildPostLink(project, sceneId, scene, entities, std::move(create), ref, data, error);
}

editor::LinkPostProcessingProfileCmd* editor::LinkPostProcessingProfileCmd::unlink(Project* project, uint32_t sceneId, const std::vector<Entity>& entities,
                                                                                   std::string& error) {
    Scene* scene = linkpostprofile::checkPostTargets(project, sceneId, entities, error);
    if (!scene) return nullptr;
    auto command = std::make_unique<LinkPostProcessingProfileCmd>(
        CommandNames::verb("Unlink Post-processing Profile", CommandNames::entities(project, sceneId, entities)));
    for (Entity entity : entities) {
        if (!linkpostprofile::postProfileRefOf(scene, entity)->isSet()) continue;
        command->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::PostProcessingVolumeComponent, "profile", AssetRef());
    }
    if (command->empty()) {
        error.clear();
        return nullptr;
    }
    return command.release();
}
