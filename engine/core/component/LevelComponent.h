// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_COMPONENT_H
#define LEVEL_COMPONENT_H

#include "Export.h"
#include "math/Vector2.h"
#include "math/Vector4.h"

#include <cstdint>

namespace jasperengine{

    // A Level (docs/specs/S106-level-design.md R55, R58, §6.3): its GameObject is a rectangle of
    // the world with content, its descendants (Grids, layers, Object Layers, objects). The
    // rectangle runs from the GameObject's position, its bottom-left corner, `size` world units
    // right and up. Under a Level World its neighbours and activation follow (R56-R62); alone it
    // still bounds what it holds (R66). Level data for the game is ordinary scripts on it.
    struct JASPERENGINE_API LevelComponent{
        Vector2 size = Vector2(320.0f, 180.0f);
        // data for the game and the editor: Levels one depth apart that intersect are above /
        // below each other; neighbours are found at the same depth only
        int32_t depth = 0;
        // its frame in the editor; a new Level takes the least used colour of the palette (R108)
        Vector4 color = Vector4(0.37f, 0.63f, 0.31f, 1.0f);
    };

}

#endif //LEVEL_COMPONENT_H
