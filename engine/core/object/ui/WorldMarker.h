// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (indicators-camera-avoidance-stick-response R8-R12)
// - Purpose: the World Marker object (Lua `WorldMarker`, `object:getWorldMarker()`): reads and
//   writes a marker's settings and its live state, and spawns timed markers (pings).
// - The constructor ADDS the component when the entity has none.
// - target / camera: a GameObject of any scene (the HUD scene's marker of a gameplay object);
//   NULL_ENTITY: none.
// - Main thread (ECS).

#ifndef WORLDMARKER_H
#define WORLDMARKER_H

#include "EntityHandle.h"
#include "component/WorldMarkerComponent.h"
#include "math/Vector2.h"
#include "math/Vector3.h"

#include <string>

namespace jasperengine{

    class JASPERENGINE_API WorldMarker: public EntityHandle{
    public:
        // adds the World Marker component to the entity when it has none
        WorldMarker(Scene* scene, Entity entity);
        virtual ~WorldMarker();

        WorldMarker(const WorldMarker& rhs);
        WorldMarker& operator=(const WorldMarker& rhs);

        void setEnabled(bool enabled);
        bool isEnabled() const;
        // a GameObject of any scene, or NULL_ENTITY (the Target Point is followed)
        void setTarget(Scene* targetScene, Entity target);
        Entity getTarget() const;
        Scene* getTargetScene() const;
        // the world point followed without a target, in `worldScene` (null: the main scene)
        void setTargetPoint(Vector3 point, Scene* worldScene = nullptr);
        Vector3 getTargetPoint() const;
        void setWorldOffset(Vector3 offset);
        Vector3 getWorldOffset() const;
        // a camera of any scene, or NULL_ENTITY (the world scene's main camera)
        void setCamera(Scene* cameraScene, Entity camera);
        Entity getCamera() const;
        Scene* getCameraScene() const;
        // "hide", "clamp_to_edge" or "clamp_to_ellipse"; false for another name (nothing changes)
        bool setOffscreen(const std::string& mode);
        std::string getOffscreen() const;
        void setPadding(float padding);
        float getPadding() const;
        void setArrow(Entity arrow);
        Entity getArrow() const;
        void setFadeByDistance(bool fade);
        bool isFadeByDistance() const;
        void setFadeStart(float distance);
        float getFadeStart() const;
        void setFadeEnd(float distance);
        float getFadeEnd() const;
        // game seconds until the GameObject goes (0: forever); setting it starts the count again
        void setLifetime(float seconds);
        float getLifetime() const;

        // this frame (UISystem::updateWorldMarkers)
        bool isOnScreen() const;
        bool isClamped() const;
        bool isBehind() const;
        Vector2 getScreenPosition() const;   // canvas px of the pivot, top-left origin
        float getArrowAngle() const;         // degrees clockwise from screen-up
        float getDistance() const;           // world units from the camera
        float getAlpha() const;
        float getAge() const;

        // A copy of `templateEntity` (a GameObject of `templateScene` with a World Marker) under the
        // same parent, active, aimed at `point` of `worldScene` (null: the main scene), living
        // `lifetime` game seconds (< 0: the template's). NULL_ENTITY when the template has no marker
        static Entity spawn(Scene* templateScene, Entity templateEntity, Vector3 point, Scene* worldScene, float lifetime);

        static std::string offscreenToString(WorldMarkerOffscreen mode);
        static bool offscreenFromString(const std::string& text, WorldMarkerOffscreen& out);
    };

}

#endif //WORLDMARKER_H
