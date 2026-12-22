// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PostProcessingProfileAssets.h"
#include "io/watch/FileWatcher.h"

#include "PostProcessingPresets.h"
#include "Project.h"
#include "Scene.h"
#include "component/PostProcessingVolumeComponent.h"
#include "util/FileUtils.h"
#include "asset/ExcludedFolders.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;

// file-local, in a namespace of its own: a unity build merges the editor's sources
namespace jasperengine::editor::postprofiles::assets {
namespace {

    bool readPostProfile(const std::filesystem::path& file, PostProcessingProfileData& out, std::string* error = nullptr) {
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            if (error) *error = "cannot open the file";
            return false;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return PostProcessingProfileIO::parse(text, out, error);
    }

    std::string postRelativeTo(const std::filesystem::path& file, const std::filesystem::path& root) {
        return FileUtils::pathToGenericUtf8(file.lexically_normal().lexically_relative(root.lexically_normal()));
    }

    bool samePostReference(const AssetRef& ref, const Guid& guid, const std::string& assetPath) {
        if (!guid.isNull() && !ref.guid.isNull()) return ref.guid == guid;
        return !ref.path.empty() && PostProcessingProfileLibrary::normalizeKey(ref.path) == assetPath;
    }

    std::vector<std::string> postReferencingFiles(const Project& project, const std::string& assetPath) {
        const std::string normal = PostProcessingProfileLibrary::normalizeKey(assetPath);
        const std::string projectRelative = postRelativeTo(project.getAssetsPath() / FileUtils::pathFromUtf8(normal), project.getProjectPath());
        const AssetDatabase::Resolution resolution = project.getAssetDatabase().lookupPath(projectRelative);
        std::set<std::string> files;
        for (const DepEdge& edge : project.getAssetIndex().referencesTo(resolution.found() ? resolution.guid : Guid(), projectRelative, false, 4096)) {
            const std::string referrer = project.getAssetIndex().referrerPath(edge.referrer);
            if (!referrer.empty()) files.insert(referrer);
        }
        return std::vector<std::string>(files.begin(), files.end());
    }

}
}


std::vector<postprofiles::ProjectPostProfile> jasperengine::editor::postprofiles::listProjectProfiles(const Project& project) {
    std::vector<ProjectPostProfile> profiles;
    const std::filesystem::path assets = project.getAssetsPath();
    std::error_code error;
    if (!std::filesystem::is_directory(assets, error)) return profiles;
    for (std::filesystem::recursive_directory_iterator it(assets, std::filesystem::directory_options::skip_permission_denied, error), end;
         it != end; it.increment(error)) {
        if (error) break;
        const std::filesystem::path& file = it->path();
        // hidden folders (.git, editor caches), build trees and node_modules hold no project profiles
        if (it->is_directory(error) && (watch::isExcludedName(FileUtils::pathToUtf8(file.filename())) || ExcludedFolders::isExcluded(file))) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(error) || !PostProcessingProfileIO::isProfilePath(file.filename().string())) continue;
        ProjectPostProfile entry;
        if (!postprofiles::assets::readPostProfile(file, entry.data)) continue;
        entry.path = postprofiles::assets::postRelativeTo(file, project.getProjectPath());
        entry.assetPath = postprofiles::assets::postRelativeTo(file, assets);
        profiles.push_back(std::move(entry));
    }
    std::sort(profiles.begin(), profiles.end(), [](const ProjectPostProfile& a, const ProjectPostProfile& b) { return a.path < b.path; });
    return profiles;
}

postprofiles::ResolvedPostProfile jasperengine::editor::postprofiles::resolveProfileName(const Project& project, const std::string& name) {
    ResolvedPostProfile result;
    if (name.empty()) {
        result.error = "no post-processing profile named: give a .postprofile path, or a preset or Look id (list_post_processing_presets)";
        return result;
    }

    // a path: project-relative first, else relative to the assets directory
    if (PostProcessingProfileIO::isProfilePath(name)) {
        std::filesystem::path file = project.getProjectPath() / FileUtils::pathFromUtf8(name);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) file = project.getAssetsPath() / FileUtils::pathFromUtf8(name);
        if (!std::filesystem::is_regular_file(file, ec)) {
            result.error = "no post-processing profile at '" + name +
                           "': give a project .postprofile path (edit_post_processing_profile creates one), or a preset or Look id "
                           "(list_post_processing_presets)";
            return result;
        }
        std::string error;
        if (!postprofiles::assets::readPostProfile(file, result.data, &error)) {
            result.error = "'" + name + "' does not read as a post-processing profile (" + error + "): fix the file or pick another";
            return result;
        }
        result.path = postprofiles::assets::postRelativeTo(file, project.getProjectPath());
        result.assetPath = postprofiles::assets::postRelativeTo(file, project.getAssetsPath());
        result.ok = true;
        return result;
    }

    // a preset or a Look: through the project's copy of it
    const PostProcessingPreset* preset = findPostProcessingPreset(name);
    if (!preset) {
        result.error = "'" + name + "' is not a .postprofile path, a preset or a Look: list_post_processing_presets lists the presets";
        return result;
    }
    result.preset = true;
    result.presetId = preset->id;
    const std::filesystem::path copy = project.getAssetsPath() / FileUtils::pathFromUtf8(PostProcessingProfileIO::presetCopyPath(preset->id));
    result.path = postprofiles::assets::postRelativeTo(copy, project.getProjectPath());
    result.assetPath = postprofiles::assets::postRelativeTo(copy, project.getAssetsPath());
    std::error_code ec;
    if (std::filesystem::is_regular_file(copy, ec)) {
        std::string error;
        if (!postprofiles::assets::readPostProfile(copy, result.data, &error)) {
            result.error = "the project's copy of the preset '" + preset->id + "' (" + result.path + ") does not read (" + error +
                           "): fix it, or delete it (a new copy is made on the next use)";
            return result;
        }
    } else {
        result.needsCopy = true;
        result.data = PostProcessingProfileData::fromSettings(preset->settings, preset->name);
        result.copyText = PostProcessingProfileIO::write(result.data);
    }
    result.ok = true;
    return result;
}

postprofiles::PostProfileUsers jasperengine::editor::postprofiles::profileUsers(Project& project, const std::string& assetPath) {
    PostProfileUsers users;
    const std::string normal = PostProcessingProfileLibrary::normalizeKey(assetPath);
    const std::string projectRelative = postprofiles::assets::postRelativeTo(project.getAssetsPath() / FileUtils::pathFromUtf8(normal),
                                                                             project.getProjectPath());
    const AssetDatabase::Resolution resolution = project.getAssetDatabase().lookupPath(projectRelative);
    const Guid guid = resolution.found() ? resolution.guid : Guid();
    // an open scene's or prefab's file holds what it held when saved: its live GameObjects count instead
    std::set<std::string> openFiles;
    for (SceneProject* sceneProject : project.getScenesAndPrefabStages()) {
        Scene* scene = sceneProject->scene;
        if (!scene) continue;
        if (!sceneProject->filepath.empty()) openFiles.insert(project.normalizeToProjectRelative(sceneProject->filepath).generic_string());
        if (const PrefabStage* stage = project.getPrefabStage(sceneProject->id))
            openFiles.insert(project.normalizeToProjectRelative(stage->assetPath).generic_string());
        if (!scene->isComponentRegistered<PostProcessingVolumeComponent>()) continue;
        auto volumes = scene->getComponentArray<PostProcessingVolumeComponent>();
        for (size_t i = 0; i < volumes->size(); i++) {
            if (postprofiles::assets::samePostReference(volumes->getComponentFromIndex(i).profile, guid, normal))
                users.open.push_back({sceneProject->id, sceneProject->name, volumes->getEntity(i)});
        }
    }
    users.indexReady = project.getAssetIndex().isOpen() && project.getAssetIndex().isReady();
    for (const std::string& file : postprofiles::assets::postReferencingFiles(project, assetPath)) {
        if (!openFiles.count(file)) users.closedFiles.push_back(file);
    }
    return users;
}

void jasperengine::editor::postprofiles::profileWritten(Project& project, const std::string& assetPath, const PostProcessingProfileData& data) {
    PostProcessingProfileLibrary::set(assetPath, data);
    for (SceneProject* sceneProject : project.getScenesAndPrefabStages())
        if (sceneProject->scene) sceneProject->needUpdateRender = true;
}

void jasperengine::editor::postprofiles::profileChanged(Project& project, const std::string& assetPath) {
    PostProcessingProfileLibrary::reload(assetPath);
    for (SceneProject* sceneProject : project.getScenesAndPrefabStages())
        if (sceneProject->scene) sceneProject->needUpdateRender = true;
}

std::string jasperengine::editor::postprofiles::projectPathOfKey(const Project& project, const std::string& key) {
    if (key.empty() || !PostProcessingProfileIO::isProfilePath(key)) return key;
    return postprofiles::assets::postRelativeTo(project.getAssetsPath() / FileUtils::pathFromUtf8(PostProcessingProfileLibrary::normalizeKey(key)),
                                                project.getProjectPath());
}
