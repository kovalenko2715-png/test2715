// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxDocument.h"

using namespace jasperengine;

namespace jasperengine::vfx {

namespace {

    struct DocLayerTypeName {
        const char* key;
        const char* label;
    };

    // indexed by LayerType
    constexpr DocLayerTypeName kDocLayerTypes[] = {
        {"particles", "Particles"},
        {"ribbon", "Ribbon"},
        {"mesh", "Mesh"},
        {"screen", "Screen"},
        {"lettering", "Lettering"},
        {"overlay", "Overlay"},
        {"occluder", "Occluder"},
        {"media", "Media"},
    };
    static_assert(sizeof(kDocLayerTypes) / sizeof(kDocLayerTypes[0]) == (size_t)LayerType::Count, "one name per layer type");

    constexpr const char* kDocAlignKeys[] = {"none", "path", "camera"};
    constexpr const char* kDocExposedTypeKeys[] = {"float", "color", "gradient"};

}

const char* layerTypeKey(LayerType type){
    const size_t i = (size_t)type;
    return i < (size_t)LayerType::Count ? kDocLayerTypes[i].key : "";
}

const char* layerTypeLabel(LayerType type){
    const size_t i = (size_t)type;
    return i < (size_t)LayerType::Count ? kDocLayerTypes[i].label : "";
}

bool layerTypeFromKey(std::string_view key, LayerType& type){
    for (size_t i = 0; i < (size_t)LayerType::Count; i++){
        if (key == kDocLayerTypes[i].key){
            type = (LayerType)i;
            return true;
        }
    }
    return false;
}

const char* alignKey(Align align){
    const size_t i = (size_t)align;
    return i < 3 ? kDocAlignKeys[i] : "none";
}

bool alignFromKey(std::string_view key, Align& align){
    for (size_t i = 0; i < 3; i++){
        if (key == kDocAlignKeys[i]){
            align = (Align)i;
            return true;
        }
    }
    return false;
}

const char* exposedTypeKey(ExposedType type){
    const size_t i = (size_t)type;
    return i < 3 ? kDocExposedTypeKeys[i] : "float";
}

bool exposedTypeFromKey(std::string_view key, ExposedType& type){
    for (size_t i = 0; i < 3; i++){
        if (key == kDocExposedTypeKeys[i]){
            type = (ExposedType)i;
            return true;
        }
    }
    return false;
}

const std::vector<std::string>& previewBackgrounds(){
    static const std::vector<std::string> backgrounds = {"dark", "light", "checker", "sky", "plates"};
    return backgrounds;
}

bool Preview::isDefault() const{
    const Preview defaults{};
    return camera == defaults.camera && background == defaults.background && figure == defaults.figure && look.empty() &&
           backdrop.empty() && foreground.empty() && unknown.empty();
}

}  // namespace jasperengine::vfx
