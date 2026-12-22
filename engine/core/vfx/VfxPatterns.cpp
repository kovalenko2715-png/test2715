// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxPatterns.h"

namespace jasperengine::vfx {

namespace {

    struct VfxBuiltinPattern {
        const char* token;
        const char* path;
    };

    // the Pattern options of VfxLayerFields.cpp that have an image
    constexpr VfxBuiltinPattern vfxBuiltinPatterns[] = {
        {"clouds", "vfx/patterns/clouds.png"},
        {"flames", "vfx/patterns/flames.png"},
        {"cells", "vfx/patterns/cells.png"},
        {"sigil", "vfx/patterns/sigil.png"},
        {"streaks", "vfx/patterns/streaks.png"},
        {"waves", "vfx/patterns/waves.png"},
        {"dots", "vfx/patterns/dots.png"},
    };

    constexpr std::string_view vfxBuiltinFolders[] = {"vfx/patterns/", "vfx/sprites/"};

}

const char* builtinPatternPath(std::string_view patternToken){
    for (const VfxBuiltinPattern& p : vfxBuiltinPatterns){
        if (patternToken == p.token) return p.path;
    }
    return nullptr;
}

bool isBuiltinResourcePath(std::string_view path){
    for (const std::string_view folder : vfxBuiltinFolders){
        if (path.size() > folder.size() && path.substr(0, folder.size()) == folder) return true;
    }
    return false;
}

}  // namespace jasperengine::vfx
