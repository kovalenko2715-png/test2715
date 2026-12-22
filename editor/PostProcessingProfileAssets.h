// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The project's Post-processing Profiles (docs/specs/scene-rendering-controls.md R2, R9, R10, R12) for
// the inspectors, the commands and MCP: listing them, the one way a profile is named (a
// .postprofile path, or a built-in post-processing preset or Look, which resolves through the
// project's copy of it, assets/PostProcessingProfiles/<id>.postprofile, made on first use and
// reused afterwards), who uses one, and telling the engine that the editor wrote one. What a
// Post-processing Volume stores is always the assets-relative path of a project file.

#include "ecs/Entity.h"
#include "render/PostProcessingProfile.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::postprofiles {

    struct ProjectPostProfile {
        std::string path;        // project-relative ("assets/PostProcessingProfiles/cave.postprofile")
        std::string assetPath;   // assets-relative: what PostProcessingVolume.profile stores
        PostProcessingProfileData data;
    };

    // every readable .postprofile under the assets directory, by path (hidden folders skipped)
    std::vector<ProjectPostProfile> listProjectProfiles(const Project& project);

    struct ResolvedPostProfile {
        bool ok = false;
        std::string error;          // what is wrong and the fix (ok false)
        std::string path;           // project-relative
        std::string assetPath;      // assets-relative: store this in the reference
        bool preset = false;        // named as a built-in preset or Look
        std::string presetId;
        // a preset with no copy yet: write copyText at path (in the same undo step as the link
        // that uses it), then store assetPath. copyText is PostProcessingProfileIO::write's.
        bool needsCopy = false;
        std::string copyText;
        PostProcessingProfileData data;
    };

    // a .postprofile path (project- or assets-relative), else a preset or Look (its id or name,
    // as findPostProcessingPreset): its copy, the preset's non-default blendable fields ticked
    ResolvedPostProfile resolveProfileName(const Project& project, const std::string& name);

    // a Post-processing Volume of an open scene (or prefab stage) whose profile is that file
    struct PostProfileUser {
        uint32_t sceneId = 0;
        std::string sceneName;
        Entity entity = NULL_ENTITY;
    };
    // Everything that references a profile (`assetPath` assets-relative): its volumes in open
    // scenes and prefabs, and the project files that are not open (the asset reference index;
    // complete once it is ready)
    struct PostProfileUsers {
        std::vector<PostProfileUser> open;
        std::vector<std::string> closedFiles;   // project-relative
        bool indexReady = false;                // false: closedFiles may miss some
        size_t count() const { return open.size() + closedFiles.size(); }
    };
    PostProfileUsers profileUsers(Project& project, const std::string& assetPath);

    // The editor wrote a profile file (a command's do or undo, MCP): the engine takes `data` at
    // once and every open scene draws again, so every volume shows it on the next frame.
    // `assetPath` assets-relative.
    void profileWritten(Project& project, const std::string& assetPath, const PostProcessingProfileData& data);
    // the profile file is gone or changed in a way to read again (an undone creation)
    void profileChanged(Project& project, const std::string& assetPath);

    // a profile key as PostProcessingVolume.profile stores it (assets-relative) as a
    // project-relative path; a key that is no path (a GUID) as it is
    std::string projectPathOfKey(const Project& project, const std::string& key);

}
