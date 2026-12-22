// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (indicators-camera-avoidance-stick-response R1, D1)
// - Purpose: the screen geometry of an off-screen indicator, shared by the HTML UI world anchors
//   (UIDocumentSystem) and the World Marker component (UISystem): where a world point a camera sees
//   goes on the screen, whether it is inside an area (the safe area less a margin), and where it
//   clamps to that area's edge or to the ellipse inscribed in it, with the angle toward it.
// - A point behind a perspective camera clamps to the side its view-space x and y are on, never to
//   the mirrored side its projection gives.
// - Pure: no engine state, any thread.

#ifndef OFFSCREEN_INDICATOR_H
#define OFFSCREEN_INDICATOR_H

#include "Export.h"
#include "math/Rect.h"
#include "math/Vector2.h"
#include "math/Vector3.h"

namespace jasperengine{

    enum class IndicatorClamp{
        None,       // an outside point stays where it projects (hidden by the caller)
        Rect,       // to the area's edge
        Ellipse     // to the ellipse inscribed in the area
    };

    struct JASPERENGINE_API IndicatorResult{
        Vector2 point;          // where the indicator goes (the projection, or the clamped point)
        bool front = false;     // in front of the camera (always for an orthographic one)
        bool inside = false;    // in front and inside the area
        bool clamped = false;   // moved onto the edge or the ellipse
        float angle = 0.0f;     // degrees clockwise from screen-up, from the area's centre toward the point
    };

    // eye: the point in view space (Camera::worldToViewPoint); projected: its screen point (y down,
    // Camera::worldToScreenPoint's x and y); area: the rectangle in the same units (y down)
    JASPERENGINE_API IndicatorResult computeIndicator(const Vector3& eye, const Vector2& projected, bool orthographic,
                                                      const Rect& area, IndicatorClamp clamp);

}

#endif //OFFSCREEN_INDICATOR_H
