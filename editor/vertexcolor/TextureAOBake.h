// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "VertexColorEditing.h"

namespace jasperengine::editor::vertexcolor {

    struct TextureAOResult {
        bool ok = false;
        bool async = false;
        bool cancelled = false;
        bool stale = false;  // the target or its bake changed, so discard the preview
        bool assigned = false;
        std::string error;
        // Statistics include only texels covered by the receiver, in linear visibility.
        uint32_t covered = 0, padded = 0;
        float minimum = 1, maximum = 1, mean = 1;
        std::string hash;   // resolution and R8 bytes including padding, 16 lowercase hex digits
        std::shared_ptr<const std::vector<uint8_t>> pixels;   // linear R8, first row at glTF v = 0
    };

    struct TextureAORequest {
        vc::TargetKey key;   // one part of listTargets
        std::string path;    // new assets-relative .png
        int size = 512;      // 16 .. 4096
        int padding = 4;     // 0 .. 64
        int uvSet = 0;       // 0 or 1
        int rays = 64;       // 1 .. 4096
        float distance = 1.0f;   // positive world units
        uint32_t seed = 0;
        bool sceneScope = false;  // include static shadow casters alongside the target part
        bool assign = true;       // set the local Lit material's occlusion texture
        bool dryRun = false;      // preview only, no path or material required
        std::string expectedHash; // optional guard against applying a different preview
        std::function<bool()> cancelled;          // main and worker threads
        std::function<void(float)> progress;      // worker, 0 .. 1
        std::function<void(const TextureAOResult&)> done;
    };

    // Main thread. With done, returns async=true and calls done once on the main thread,
    // or an immediate error (async=false, no callback). Without done, runs synchronously.
    TextureAOResult bakeTextureAO(Project* project, uint32_t sceneId, Entity entity, const TextureAORequest& request);

}
