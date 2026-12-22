// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a reference starts with when a texture is assigned in the editor (docs/specs/S42-pixel-art-
// mode.md R7, D4): the import's Filter Mode (absent: Point under Pixel Art, else the project's
// Default Filter Mode) as the reference's min/mag filters, and the import's Pixels Per Unit for a
// Sprite or Tilemap when it differs from the project's. The reference stays the truth for
// sampling; the filtering rule reports references that drifted. Used by the Inspector's texture
// fields, shader texture slots and drops, the Project window's drags and MCP's create_entity /
// set_properties / add_component (shaderTextures included).

#include "pixelart/PixelArtCheck.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ecs/Entity.h"

namespace jasperengine {
    class Texture;
    class Scene;
}

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::pixelart {

    struct AssignmentDefaults {
        bool known = false;                 // a project image (else nothing is copied)
        int minFilter = 0, magFilter = 0;   // TextureFilter values
        // the import's Pixels Per Unit when it has one that differs from the project's
        std::optional<int> pixelsPerUnit;
    };

    // texturePath: as a Texture stores it (assets-relative)
    AssignmentDefaults assignmentDefaults(const Project& project, const std::string& texturePath);
    // the texture's filters set from them; false when the texture is no project image
    bool applyAssignmentFilters(const Project& project, Texture& texture);
    // the same for the image a shader texture slot (`uniform` of shaderTextures) was just given
    bool applyAssignmentFilters(const Project& project, std::vector<std::pair<std::string, Texture>>& textures, const std::string& uniform);

    // #1006, #1020, Unity's "assigning a Sprite to a renderer that has none also sets its size": an
    // image (a texture, or a sheet) given to a Sprite that shows none, while its size and pivot are still the ones Create >
    // Sprite gives it (100 x 100 or native, Size unset; Bottom Left), makes it native (width and
    // height 0: the image's size, following each texture and frame from then on) and its pivot
    // From Frame, in the same step. A sprite whose size or pivot were set keeps them, and so does
    // one whose caller sets them in the same step (the MCP values' guard).
    struct FirstSpriteImage {
        bool native = false;        // width and height to 0
        bool framePivot = false;    // pivotPreset to FRAME
    };
    // assignedPath: the texture or sheet path being assigned ("" or a render target: nothing)
    FirstSpriteImage firstSpriteImage(Scene* scene, Entity entity, const std::string& assignedPath);

    // the importer's "Apply to N references": the references to the texture in the open scenes
    // whose filters differ from the import's Filter Mode, as filtering-fix changes (applyChanges)
    std::vector<FixChange> referenceFilterChanges(Project& project, const std::string& texturePath);

}
