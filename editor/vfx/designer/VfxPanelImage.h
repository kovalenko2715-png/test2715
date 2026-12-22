// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A picture the Visual Effect Designer's panels show with ImGui (a pre-rendered library thumbnail,
// a Variations still, a bake's sheet): pixels kept until the next texture() makes them a texture,
// as VfxThumbnails uploads its tiles. Released with the panel. Main thread.

#pragma once

#include "pose/PoseImage.h"
#include "texture/Texture.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    class VfxPanelImage {
    public:
        // straight RGBA8, width * height * 4 bytes; replaces what it showed
        void set(std::vector<uint8_t> rgba, int width, int height);
        void set(const PoseImage& image);
        // a PNG file; false (and empty) when it does not read
        bool load(const std::string& path);
        // the ImGui texture (made from the pixels on the first call after set); 0 when empty or the upload failed
        uint64_t texture();
        int width() const { return imageWidth; }
        int height() const { return imageHeight; }
        bool empty() const { return imageWidth <= 0 || imageHeight <= 0; }
        void reset();

    private:
        Texture uploaded;
        std::vector<uint8_t> pixels;
        int imageWidth = 0;
        int imageHeight = 0;
        uint64_t handle = 0;
        bool dirty = false;
    };

}
