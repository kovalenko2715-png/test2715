// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Launch Pads and Unity's Area and Surface Effectors, 3D and 2D
// (docs/specs/physics-gameplay-volumes.md R5, R14), with Unity's names. Field order is the YAML key
// order; their runtime state (PhysicsVolumes) and events are not saved.

#include "reflect/Components.h"

#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"

namespace jasperengine::editor::reflect {

namespace {

    constexpr FieldDesc kLaunchPadFields[] = {
        JE_FIELD(LaunchPadComponent, enabled),
        JE_FIELD(LaunchPadComponent, target, .ops = &ops::Entity, .label = "Target",
                 .tooltip = "Where it throws to: this GameObject's position plus Target Offset. None: Target Offset from the pad."),
        JE_FIELD(LaunchPadComponent, targetOffset, .unit = Unit::Meters, .label = "Target Offset",
                 .tooltip = "Added to the Target's position (world axes); without a Target, the point in the pad's own space."),
        JE_FIELD(LaunchPadComponent, mode, .enumDesc = &enums::kLaunchMode, .label = "Mode",
                 .tooltip = "Fixed Flight Time always reaches; Fixed Speed throws at Speed on the low or high arc."),
        JE_FIELD(LaunchPadComponent, flightTime, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Seconds, .min = 0.01f,
                 .step = 0.05f, .format = "%.2f", .label = "Flight Time"),
        JE_FIELD(LaunchPadComponent, speed, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::MetersPerSecond, .min = 0.01f,
                 .step = 0.1f, .format = "%.2f", .label = "Speed"),
        JE_FIELD(LaunchPadComponent, refireDelay, .ops = &ops::NonNegativeFiniteFloat, .unit = Unit::Seconds, .min = 0.0f, .step = 0.05f,
                 .format = "%.2f", .label = "Refire Delay", .tooltip = "A body it launched is not launched by it again before this."),
        JE_FIELD(LaunchPadComponent, layers, .ops = &ops::LayerMask, .label = "Layers",
                 .tooltip = "The layers of the GameObjects it launches."),
    };

    constexpr FieldDesc kLaunchPad2DFields[] = {
        JE_FIELD(LaunchPad2DComponent, enabled),
        JE_FIELD(LaunchPad2DComponent, target, .ops = &ops::Entity, .label = "Target",
                 .tooltip = "Where it throws to: this GameObject's position plus Target Offset. None: Target Offset from the pad."),
        JE_FIELD(LaunchPad2DComponent, targetOffset, .unit = Unit::Pixels, .label = "Target Offset",
                 .tooltip = "Added to the Target's position (world axes); without a Target, the point in the pad's own space."),
        JE_FIELD(LaunchPad2DComponent, mode, .enumDesc = &enums::kLaunchMode, .label = "Mode",
                 .tooltip = "Fixed Flight Time always reaches; Fixed Speed throws at Speed on the low or high arc."),
        JE_FIELD(LaunchPad2DComponent, flightTime, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Seconds, .min = 0.01f,
                 .step = 0.05f, .format = "%.2f", .label = "Flight Time"),
        JE_FIELD(LaunchPad2DComponent, speed, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .min = 0.01f, .step = 1.0f,
                 .format = "%.1f", .label = "Speed", .tooltip = "Points per second."),
        JE_FIELD(LaunchPad2DComponent, refireDelay, .ops = &ops::NonNegativeFiniteFloat, .unit = Unit::Seconds, .min = 0.0f, .step = 0.05f,
                 .format = "%.2f", .label = "Refire Delay", .tooltip = "A body it launched is not launched by it again before this."),
        JE_FIELD(LaunchPad2DComponent, layers, .ops = &ops::LayerMask, .label = "Layers",
                 .tooltip = "The layers of the GameObjects it launches."),
    };

    constexpr FieldDesc kAreaEffectorFields[] = {
        JE_FIELD(AreaEffectorComponent, enabled),
        JE_FIELD(AreaEffectorComponent, useColliderMask, .label = "Use Collider Mask"),
        JE_FIELD(AreaEffectorComponent, colliderMask, .ops = &ops::LayerMask, .label = "Collider Mask",
                 .tooltip = "With Use Collider Mask: only GameObjects on these layers."),
        JE_FIELD(AreaEffectorComponent, useGlobalDirection, .label = "Use Global Direction",
                 .tooltip = "Force Direction in world axes; off: in the effector's."),
        JE_FIELD(AreaEffectorComponent, forceDirection, .label = "Force Direction"),
        JE_FIELD(AreaEffectorComponent, forceMagnitude, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Newtons,
                 .step = 0.1f, .format = "%.2f", .label = "Force Magnitude"),
        JE_FIELD(AreaEffectorComponent, forceVariation, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Newtons,
                 .step = 0.1f, .format = "%.2f", .label = "Force Variation", .tooltip = "Up to this much more or less, at random each step."),
        JE_FIELD(AreaEffectorComponent, drag, .ops = &ops::NonNegativeFiniteFloat, .min = 0.0f, .step = 0.01f, .format = "%.2f", .label = "Drag"),
        JE_FIELD(AreaEffectorComponent, angularDrag, .ops = &ops::NonNegativeFiniteFloat, .min = 0.0f, .step = 0.01f, .format = "%.2f",
                 .label = "Angular Drag"),
        JE_FIELD(AreaEffectorComponent, forceTarget, .enumDesc = &enums::kEffectorForceTarget, .label = "Force Target",
                 .tooltip = "Rigidbody: at the centre of mass. Collider: at the touching collider's centre, which can turn the body."),
    };

    constexpr FieldDesc kAreaEffector2DFields[] = {
        JE_FIELD(AreaEffector2DComponent, enabled),
        JE_FIELD(AreaEffector2DComponent, useColliderMask, .label = "Use Collider Mask"),
        JE_FIELD(AreaEffector2DComponent, colliderMask, .ops = &ops::LayerMask, .label = "Collider Mask",
                 .tooltip = "With Use Collider Mask: only GameObjects on these layers."),
        JE_FIELD(AreaEffector2DComponent, useGlobalAngle, .label = "Use Global Angle",
                 .tooltip = "Force Angle from the world's +X; off: from the effector's."),
        JE_FIELD(AreaEffector2DComponent, forceAngle, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Degrees,
                 .step = 1.0f, .format = "%.1f", .label = "Force Angle"),
        JE_FIELD(AreaEffector2DComponent, forceMagnitude, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Newtons,
                 .step = 0.1f, .format = "%.2f", .label = "Force Magnitude"),
        JE_FIELD(AreaEffector2DComponent, forceVariation, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::Newtons,
                 .step = 0.1f, .format = "%.2f", .label = "Force Variation", .tooltip = "Up to this much more or less, at random each step."),
        JE_FIELD(AreaEffector2DComponent, drag, .ops = &ops::NonNegativeFiniteFloat, .min = 0.0f, .step = 0.01f, .format = "%.2f", .label = "Drag"),
        JE_FIELD(AreaEffector2DComponent, angularDrag, .ops = &ops::NonNegativeFiniteFloat, .min = 0.0f, .step = 0.01f, .format = "%.2f",
                 .label = "Angular Drag"),
        JE_FIELD(AreaEffector2DComponent, forceTarget, .enumDesc = &enums::kEffectorForceTarget, .label = "Force Target",
                 .tooltip = "Rigidbody: at the centre of mass. Collider: at the touching collider's centre, which can turn the body."),
    };

    constexpr FieldDesc kSurfaceEffectorFields[] = {
        JE_FIELD(SurfaceEffectorComponent, enabled),
        JE_FIELD(SurfaceEffectorComponent, useColliderMask, .label = "Use Collider Mask"),
        JE_FIELD(SurfaceEffectorComponent, colliderMask, .ops = &ops::LayerMask, .label = "Collider Mask",
                 .tooltip = "With Use Collider Mask: only GameObjects on these layers."),
        JE_FIELD(SurfaceEffectorComponent, speed, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::MetersPerSecond,
                 .step = 0.05f, .format = "%.2f", .label = "Speed", .tooltip = "Along Direction, laid on the surface."),
        JE_FIELD(SurfaceEffectorComponent, speedVariation, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .unit = Unit::MetersPerSecond,
                 .step = 0.05f, .format = "%.2f", .label = "Speed Variation", .tooltip = "Up to this much more or less, at random each step."),
        JE_FIELD(SurfaceEffectorComponent, forceScale, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite | Clamped, .min = 0.0f, .max = 1.0f,
                 .step = 0.01f, .format = "%.2f", .label = "Force Scale", .tooltip = "The share of the gap to Speed made up each step (1: at once)."),
        JE_FIELD(SurfaceEffectorComponent, direction, .label = "Direction", .tooltip = "The belt's direction in the effector's own axes."),
    };

    constexpr FieldDesc kSurfaceEffector2DFields[] = {
        JE_FIELD(SurfaceEffector2DComponent, enabled),
        JE_FIELD(SurfaceEffector2DComponent, useColliderMask, .label = "Use Collider Mask"),
        JE_FIELD(SurfaceEffector2DComponent, colliderMask, .ops = &ops::LayerMask, .label = "Collider Mask",
                 .tooltip = "With Use Collider Mask: only GameObjects on these layers."),
        JE_FIELD(SurfaceEffector2DComponent, speed, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .step = 1.0f, .format = "%.1f",
                 .label = "Speed", .tooltip = "Points per second along the surface: positive moves right along a floor."),
        JE_FIELD(SurfaceEffector2DComponent, speedVariation, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite, .step = 1.0f, .format = "%.1f",
                 .label = "Speed Variation", .tooltip = "Up to this much more or less, at random each step."),
        JE_FIELD(SurfaceEffector2DComponent, forceScale, .ops = &ops::FiniteFloat, .flags = OmitIfNonFinite | Clamped, .min = 0.0f, .max = 1.0f,
                 .step = 0.01f, .format = "%.2f", .label = "Force Scale", .tooltip = "The share of the gap to Speed made up each step (1: at once)."),
    };

}

const ComponentDesc kLaunchPadDesc{
    .type = ComponentType::LaunchPadComponent, .cppName = "LaunchPadComponent", .key = "launchpad",
    .displayName = "Launch Pad", .icon = ICON_FA_ROCKET,
    .body = JE_STRUCT_DESC(LaunchPadComponent, "LaunchPadComponent", kLaunchPadFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(LaunchPadComponent),
};

const ComponentDesc kLaunchPad2DDesc{
    .type = ComponentType::LaunchPad2DComponent, .cppName = "LaunchPad2DComponent", .key = "launchpad2d",
    .displayName = "Launch Pad 2D", .icon = ICON_FA_ROCKET,
    .body = JE_STRUCT_DESC(LaunchPad2DComponent, "LaunchPad2DComponent", kLaunchPad2DFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(LaunchPad2DComponent),
};

const ComponentDesc kAreaEffectorDesc{
    .type = ComponentType::AreaEffectorComponent, .cppName = "AreaEffectorComponent", .key = "areaeffector",
    .displayName = "Area Effector", .icon = ICON_FA_WIND,
    .body = JE_STRUCT_DESC(AreaEffectorComponent, "AreaEffectorComponent", kAreaEffectorFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(AreaEffectorComponent),
};

const ComponentDesc kAreaEffector2DDesc{
    .type = ComponentType::AreaEffector2DComponent, .cppName = "AreaEffector2DComponent", .key = "areaeffector2d",
    .displayName = "Area Effector 2D", .icon = ICON_FA_WIND,
    .body = JE_STRUCT_DESC(AreaEffector2DComponent, "AreaEffector2DComponent", kAreaEffector2DFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(AreaEffector2DComponent),
};

const ComponentDesc kSurfaceEffectorDesc{
    .type = ComponentType::SurfaceEffectorComponent, .cppName = "SurfaceEffectorComponent", .key = "surfaceeffector",
    .displayName = "Surface Effector", .icon = ICON_FA_ANGLES_RIGHT,
    .body = JE_STRUCT_DESC(SurfaceEffectorComponent, "SurfaceEffectorComponent", kSurfaceEffectorFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(SurfaceEffectorComponent),
};

const ComponentDesc kSurfaceEffector2DDesc{
    .type = ComponentType::SurfaceEffector2DComponent, .cppName = "SurfaceEffector2DComponent", .key = "surfaceeffector2d",
    .displayName = "Surface Effector 2D", .icon = ICON_FA_ANGLES_RIGHT,
    .body = JE_STRUCT_DESC(SurfaceEffector2DComponent, "SurfaceEffector2DComponent", kSurfaceEffector2DFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(SurfaceEffector2DComponent),
};

}
