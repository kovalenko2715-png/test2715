// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The World Marker component (docs/specs/indicators-camera-avoidance-stick-response.md R8), with
// Unity-like names. Field order is the YAML key order; its runtime state (UISystem) is not saved.

#include "reflect/Components.h"

#include "component/WorldMarkerComponent.h"

namespace jasperengine::editor::reflect {

namespace {

    template<typename E>
    constexpr int v(E value) { return static_cast<int>(value); }

    constexpr EnumItem kWorldMarkerOffscreenItems[] = {
        {v(WorldMarkerOffscreen::Hide), "hide", "Hide", "WorldMarkerOffscreen::Hide"},
        {v(WorldMarkerOffscreen::ClampToEdge), "clamp_to_edge", "Clamp to Edge", "WorldMarkerOffscreen::ClampToEdge"},
        {v(WorldMarkerOffscreen::ClampToEllipse), "clamp_to_ellipse", "Clamp to Ellipse", "WorldMarkerOffscreen::ClampToEllipse"},
    };
    const EnumDesc kWorldMarkerOffscreen{"WorldMarkerOffscreen", kWorldMarkerOffscreenItems, v(WorldMarkerOffscreen::ClampToEdge)};

    constexpr FieldDesc kWorldMarkerFields[] = {
        JE_FIELD(WorldMarkerComponent, enabled),
        JE_FIELD(WorldMarkerComponent, target, .ops = &ops::Entity, .label = "Target",
                 .tooltip = "The GameObject the marker stays over (this scene's; a script may set another scene's). None: Target Point."),
        JE_FIELD(WorldMarkerComponent, targetPoint, .flags = OmitIfDefault, .label = "Target Point",
                 .tooltip = "The world point followed without a Target (of the main scene unless Camera is set)."),
        JE_FIELD(WorldMarkerComponent, worldOffset, .flags = OmitIfDefault, .label = "World Offset",
                 .tooltip = "Added to the target's position, in world units: over the head."),
        JE_FIELD(WorldMarkerComponent, camera, .ops = &ops::Entity, .label = "Camera",
                 .tooltip = "The camera that sees the target. None: the main camera of the target's scene (the gameplay scene "
                            "for a marker in a HUD scene)."),
        JE_FIELD(WorldMarkerComponent, offscreen, .enumDesc = &kWorldMarkerOffscreen, .label = "Off-screen",
                 .tooltip = "Off screen or behind the camera: Hide (nameplates), or on the screen's edge (Clamp to Edge, Clamp to "
                            "Ellipse) with the Arrow turned toward the target."),
        JE_FIELD(WorldMarkerComponent, padding, .flags = OmitIfDefault, .min = 0.0f, .label = "Padding",
                 .tooltip = "UI units from the Safe Area's edges to the marker's pivot when it is clamped."),
        JE_FIELD(WorldMarkerComponent, arrow, .ops = &ops::Entity, .label = "Arrow",
                 .tooltip = "A child whose art points up: turned toward the target and shown only while the marker is clamped."),
        JE_FIELD(WorldMarkerComponent, fadeByDistance, .flags = OmitIfDefault, .label = "Fade By Distance",
                 .tooltip = "Fades the marker out between Fade Start and Fade End (world units from the camera) through its Canvas Group."),
        JE_FIELD(WorldMarkerComponent, fadeStart, .flags = OmitIfDefault, .min = 0.0f, .label = "Fade Start"),
        JE_FIELD(WorldMarkerComponent, fadeEnd, .flags = OmitIfDefault, .min = 0.0f, .label = "Fade End"),
        JE_FIELD(WorldMarkerComponent, lifetime, .flags = OmitIfDefault, .unit = Unit::Seconds, .min = 0.0f, .label = "Lifetime",
                 .tooltip = "Game seconds until the GameObject is destroyed (a ping); 0: forever."),
    };

}

const ComponentDesc kWorldMarkerDesc{
    .type = ComponentType::WorldMarkerComponent, .cppName = "WorldMarkerComponent", .key = "worldmarker", .displayName = "World Marker",
    .icon = ICON_FA_LOCATION_ARROW,
    .body = JE_STRUCT_DESC(WorldMarkerComponent, "WorldMarkerComponent", kWorldMarkerFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(WorldMarkerComponent),
};

}
