// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/type/MultiPropertyCmd.h"
#include "render/PostProcessingProfile.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

    // Link, New, Clone and Unlink of a Post-processing Volume's profile
    // (docs/specs/scene-rendering-controls.md R9, R12) as one undo step: the reference set by a
    // PropertyCmd on every GameObject given, and a preset's or Look's first use copied into
    // assets/PostProcessingProfiles/<id>.postprofile (PostProcessingProfileAssetCmd) in that step.
    // Undoing it undoes the file too. The volume Inspector and MCP apply_post_processing_preset
    // use it. Every builder returns nullptr with `error` when the scene, a component or the
    // profile is wrong, or nothing would change (error empty then).
    class LinkPostProcessingProfileCmd : public MultiPropertyCmd {
    private:
        std::string label;

    public:
        explicit LinkPostProcessingProfileCmd(std::string label);

        // `profile`: a .postprofile path, project- or assets-relative, or a preset or Look
        // (postprofiles::resolveProfileName)
        static LinkPostProcessingProfileCmd* link(Project* project, uint32_t sceneId, const std::vector<Entity>& entities,
                                                  const std::string& profile, std::string& error);
        // New and Clone: a new file at `assetPath` (assets-relative) holding `data`, with a new
        // GUID, linked as link() links
        static LinkPostProcessingProfileCmd* linkNew(Project* project, uint32_t sceneId, const std::vector<Entity>& entities,
                                                     const std::string& assetPath, const PostProcessingProfileData& data, std::string& error);
        // the volumes lose their profile (they blend nothing until linked again)
        static LinkPostProcessingProfileCmd* unlink(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, std::string& error);

        std::string describe() const override { return label; }
        const char* typeName() const override { return "LinkPostProcessingProfileCmd"; }
        bool mergeWith(Command*) override { return false; }
    };

}
