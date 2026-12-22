// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef OBJECT_LAYER_COMPONENT_H
#define OBJECT_LAYER_COMPONENT_H

#include "Export.h"

namespace jasperengine{

    // where a placed object sits in its cell: the centre, the middle of the bottom edge (a character
    // standing on a tile), the anchor corner, or where it was dropped
    enum class ObjectSnap { CellCenter, CellBottom, CellCorner, None };

    // An Object Layer (docs/specs/S106-level-design.md R48, R54): on a child of a Grid, the
    // GameObject placed objects (prefab instances) live under, and how they snap to the Grid's
    // cells. Data for the editor's placement; nothing reads it at run time.
    struct JASPERENGINE_API ObjectLayerComponent{
        ObjectSnap snap = ObjectSnap::CellCenter;
    };

}

#endif //OBJECT_LAYER_COMPONENT_H
