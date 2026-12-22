// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TEXT_MESH_COMPONENT_H
#define TEXT_MESH_COMPONENT_H

#include "Export.h"

namespace jasperengine{

    // the pixel height a Text Mesh's distance-field glyphs are rastered at (S107 R4, D4), whatever
    // its Font Size: the camera magnifies and minifies them
    constexpr float TEXT_MESH_RASTER_SIZE = 48.0f;

    // Text Mesh (docs/specs/S107-text-mesh.md, Unity's TextMesh / TextMesh Pro 3D): the Text on the
    // same GameObject drawn in the world, without a RectTransform. The TextComponent keeps the
    // typography in text units, its UIComponent the colour and the draw; this is the box the text
    // lays out in and the scale to metres. It draws with the transparent objects (sorted by
    // distance, depth tested, depth write off unless the UIComponent asks), both faces, culled on
    // its bounds. Not a UI element: no pointer events, Canvas Groups or layout reach it.
    struct JASPERENGINE_API TextMeshComponent{
        bool enabled = true;

        // text units per world unit (the World Space UI Document's Pixels Per Unit): Font Size 20
        // is 0.2 m at 100; an unset or broken value reads as 100
        float pixelsPerUnit = 100.0f;
        // the box, text units: the wrap, alignment, Auto Size and clip width and height while the
        // Text's fixedWidth / fixedHeight are set
        unsigned int width = 200;
        unsigned int height = 50;
        // its place in the transparent queue among equal distances (Points' and Lines'
        // sortPriority): a higher value draws later
        int sortPriority = 0;
        // the scene fog applies (S107 R8), as it does to the meshes around it
        bool receiveFog = true;

        // runtime: the box the text was laid out in (a size the Text does not fix is its content's),
        // and the glyph build and Pixels Per Unit its UIComponent bounds were scaled to metres for
        unsigned int layoutWidth = 0;
        unsigned int layoutHeight = 0;
        unsigned long boundsBuildCount = 0;
        float boundsPixelsPerUnit = 0.0f;
    };

    // text units per world unit, as drawn: an unset or broken value is the default
    inline float textMeshPixelsPerUnit(const TextMeshComponent& textMesh){
        return (textMesh.pixelsPerUnit > 0.0f && textMesh.pixelsPerUnit < 1e30f) ? textMesh.pixelsPerUnit : 100.0f;
    }

}

#endif //TEXT_MESH_COMPONENT_H
