// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (indicators-camera-avoidance-stick-response R8-R13, D3)
// - Purpose: World Marker, a component UI element (a Rect Transform) pinned over a world target:
//   an objective marker that clamps to the screen's edge with an arrow when the target leaves the
//   view, a nameplate or a health bar that simply follows (Off-screen Hide), a timed ping (Lifetime).
// - UISystem::updateWorldMarkers runs it each frame of Play after the cameras moved (UISystem
//   updates after CameraControlSystem; Engine::runFrame calls it again after the late transform
//   pass when something moved then). While enabled it owns its Transform's x and y (anchors off).
// - The world: the target's scene (a Lua target of any scene), else this scene when Target or
//   Camera is set, else the main scene (a marker in a HUD UI scene follows the gameplay scene).
// - Only the authored fields are serialized; the runtime fields after the marker are not.

#ifndef WORLD_MARKER_COMPONENT_H
#define WORLD_MARKER_COMPONENT_H

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Vector2.h"
#include "math/Vector3.h"

namespace jasperengine{

    class Scene;

    enum class WorldMarkerOffscreen{
        // hidden while off screen or behind the camera (nameplates, health bars)
        Hide,
        // on the Safe Area's edge less Padding, the Arrow turned toward the target
        ClampToEdge,
        // on the ellipse inscribed in that rectangle
        ClampToEllipse
    };

    struct JASPERENGINE_API WorldMarkerComponent{
        bool enabled = true;
        // the GameObject followed (this scene's; Lua may set another scene's); none: Target Point
        Entity target = NULL_ENTITY;
        Vector3 targetPoint = Vector3(0, 0, 0);
        // added to the target's world position (world units): over the head
        Vector3 worldOffset = Vector3(0, 0, 0);
        // the camera that sees the target (this scene's); none: the world scene's main camera
        Entity camera = NULL_ENTITY;
        WorldMarkerOffscreen offscreen = WorldMarkerOffscreen::ClampToEdge;
        // UI units from the Safe Area's edges to the marker's pivot when clamped
        float padding = 32.0f;
        // a child turned toward the target and shown only while clamped (its art points up)
        Entity arrow = NULL_ENTITY;
        // alpha 1 nearer than fadeStart, 0 past fadeEnd (world units from the camera), through the
        // GameObject's Canvas Group (added in Play when missing)
        bool fadeByDistance = false;
        float fadeStart = 20.0f;
        float fadeEnd = 60.0f;
        // game seconds until the GameObject is destroyed (a ping); 0: forever
        float lifetime = 0.0f;

        // ---- runtime (not serialized) ----
        // a target or camera Lua set in another scene (null: as above)
        Scene* targetScene = nullptr;
        Scene* cameraScene = nullptr;
        Vector2 screenPosition = Vector2(0, 0);   // canvas px of the pivot, top-left origin
        bool onScreen = false;
        bool clamped = false;
        bool behind = false;
        float arrowAngle = 0.0f;                  // degrees clockwise from screen-up
        float distance = 0.0f;                    // world units from the camera
        float alpha = 1.0f;
        float age = 0.0f;                         // game seconds enabled in Play
        bool resolved = false;                    // the target and a camera were found this frame
        bool shown = true;                        // what the marker last made its subtree's visibility
        bool arrowShown = true;
        bool warnedPerspective = false;
        bool expired = false;
    };

}

#endif //WORLD_MARKER_COMPONENT_H
