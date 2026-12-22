// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "TextureAOBake.h"

#include <memory>
#include <string>

namespace jasperengine::editor::vertexcolor {

    // Both calls run on the main thread. Preparation reserves nothing on disk. Commit
    // checks the destination and material again after the worker finishes.
    struct TextureAOOutput;
    std::shared_ptr<TextureAOOutput> prepareTextureAOOutput(Project* project, uint32_t sceneId, Entity entity,
                                                           const TextureAORequest& request, std::string& error);
    bool commitTextureAOOutput(Project* project, uint32_t sceneId, Entity entity, const TextureAORequest& request,
                               const TextureAOOutput& output, const std::string& png, std::string& error);

}
