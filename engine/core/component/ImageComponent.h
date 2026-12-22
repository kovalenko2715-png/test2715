// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef IMAGE_COMPONENT_H
#define IMAGE_COMPONENT_H

#include "Export.h"

#include <cmath>

namespace jasperengine{

    struct JASPERENGINE_API ImageComponent{
        //Nine patch rect
        unsigned int patchMarginLeft = 0;
        unsigned int patchMarginRight = 0;
        unsigned int patchMarginTop = 0;
        unsigned int patchMarginBottom = 0;

        float textureScaleFactor = 0.0;

        // Unity's Image.pixelsPerUnitMultiplier for a sliced texture: the margins cut the texture as
        // they are, and draw on screen divided by it (2: corners half as big). At least 0.01
        float pixelsPerUnitMultiplier = 1.0f;

        // children are laid out inside the patch margins (their anchors' reference box) and clipped
        // to them. True keeps what a scene or a script made before had; an Image or Button made in the
        // editor or by the tools has both false, as Unity's Image (#982). A Button never clips its
        // children, whatever clipChildren holds (ui-components decision 14)
        bool childrenInsideMargins = true;
        bool clipChildren = true;

        bool needUpdatePatches = true;
    };

    // a margin as it is drawn: the texture's pixels over Pixels Per Unit Multiplier (UI units)
    inline float screenPatchMargin(const ImageComponent& img, unsigned int margin){
        const float multiplier = img.pixelsPerUnitMultiplier >= 0.01f ? img.pixelsPerUnitMultiplier : 0.01f;
        return static_cast<float>(margin) / multiplier;
    }

    // the same in whole UI units, for the widgets laid out in them (Panel, InputField)
    inline unsigned int drawnPatchMargin(const ImageComponent& img, unsigned int margin){
        return static_cast<unsigned int>(std::lround(screenPatchMargin(img, margin)));
    }

}

#endif //IMAGE_COMPONENT_H