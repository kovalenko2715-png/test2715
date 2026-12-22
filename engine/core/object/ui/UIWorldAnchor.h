// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef UIWORLDANCHOR_H
#define UIWORLDANCHOR_H

// The options and the per-frame state of an HTML UI world anchor (doc:setWorldAnchor;
// indicators-camera-avoidance-stick-response R2-R5). Plain data: UIDocument, UIDocumentSystem,
// the Lua binding and the MCP inspector share it.

#include "Export.h"
#include "registry/TagManager.h"

#include <cstdint>

namespace jasperengine{

    struct JASPERENGINE_API UIWorldAnchorOptions{
        // off screen (or behind the camera): false hides the element (visibility), true clamps it to
        // the screen's edge (the safe area less `margin`)
        bool clamp = false;
        float margin = 0.0f;            // document px inside the safe-area insets
        float maxDistance = 0.0f;       // world units from the camera; 0: no limit (always in range)
        // a budgeted 3D raycast from the camera to the point (the target's hierarchy ignored)
        bool occlusion = false;
        uint32_t occlusionLayers = LAYER_MASK_DEFAULT_RAYCAST;
    };

    struct JASPERENGINE_API UIWorldAnchorState{
        bool resolved = false;      // the point was seen this frame (a target alive, a camera, a running scene)
        bool onscreen = false;      // in front of the camera and inside the clamp area
        bool clamped = false;       // shown on the edge
        bool hidden = false;        // visibility hidden by the anchor
        bool occluded = false;      // the last occlusion test hit something
        bool inRange = true;        // within maxDistance (always without one)
        float angle = 0.0f;         // degrees clockwise from screen-up, from the area's centre toward the point
        float distance = 0.0f;      // world units from the camera
        float x = 0.0f, y = 0.0f;   // document px written (left, top)
    };

}

#endif //UIWORLDANCHOR_H
