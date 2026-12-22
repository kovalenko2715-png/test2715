// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxPanelImage.h"

#include "Backend.h"
#include "texture/TextureData.h"

#include <cstdlib>
#include <cstring>
#include <utility>

namespace jasperengine::editor::vfxedit {

namespace {

    uint64_t& vfxPanelImageCounter() {
        static uint64_t counter = 0;
        return counter;
    }

}

void VfxPanelImage::set(std::vector<uint8_t> rgba, int width, int height) {
    reset();
    if (width <= 0 || height <= 0 || rgba.size() < (size_t)width * (size_t)height * 4u) return;
    pixels = std::move(rgba);
    imageWidth = width;
    imageHeight = height;
    dirty = true;
}

void VfxPanelImage::set(const PoseImage& image) {
    set(image.getPixels(), image.getWidth(), image.getHeight());
}

bool VfxPanelImage::load(const std::string& path) {
    PoseImage image;
    if (!PoseImage::readPng(path, image) || image.isEmpty()) {
        reset();
        return false;
    }
    set(image);
    return true;
}

uint64_t VfxPanelImage::texture() {
    if (!dirty) return handle;
    dirty = false;
    // TextureData frees what it is given (stbi_image_free = free)
    void* data = std::malloc(pixels.size());
    if (!data) return 0;
    std::memcpy(data, pixels.data(), pixels.size());
    Texture texture;
    TextureData textureData(imageWidth, imageHeight, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, data);
    texture.setData("editor:vfx-panel-image:" + std::to_string(++vfxPanelImageCounter()), textureData);
    texture.setMinFilter(TextureFilter::LINEAR);
    texture.setMagFilter(TextureFilter::LINEAR);
    TextureRender* render = texture.getRender();
    texture.releaseData();
    pixels.clear();
    pixels.shrink_to_fit();
    if (!render || !render->isCreated()) return 0;
    handle = (uint64_t)Backend::getImGuiTexture(render);
    uploaded = texture;
    return handle;
}

void VfxPanelImage::reset() {
    uploaded = Texture();
    pixels.clear();
    imageWidth = imageHeight = 0;
    handle = 0;
    dirty = false;
}

}
