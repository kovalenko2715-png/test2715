// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector component (docs/specs/decal-projector.md), with Unity's names. Field order
// is the YAML key order; its build state (MeshSystemDecal.cpp) is not saved.

#include "reflect/Components.h"

#include "component/DecalProjectorComponent.h"

namespace jasperengine::editor::reflect {

namespace {

    constexpr FieldDesc kDecalProjectorFields[] = {
        JE_FIELD(DecalProjectorComponent, enabled),
        JE_FIELD(DecalProjectorComponent, size, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.001f, .label = "Size",
                 .tooltip = "Width, height and projection depth of the box, centred on the GameObject: the decal lands on the "
                            "surfaces inside it that face its +Z."),
        JE_FIELD(DecalProjectorComponent, maxAngle, .flags = OmitIfDefault | Clamped, .unit = Unit::Degrees, .min = 0.0f, .max = 90.0f,
                 .label = "Max Angle", .tooltip = "Surfaces turned further than this from facing the projector take no decal."),
        JE_FIELD(DecalProjectorComponent, surfaceOffset, .ops = &ops::NonNegativeFiniteFloat, .flags = OmitIfDefault, .unit = Unit::Meters,
                 .min = 0.0f, .label = "Surface Offset", .tooltip = "How far the decal lies off the surfaces, along their normals."),
        JE_FIELD(DecalProjectorComponent, depthBias, .ops = &ops::NonNegativeFiniteFloat, .flags = OmitIfDefault, .min = 0.0f,
                 .label = "Depth Bias", .tooltip = "Pulls the decal towards the camera (a polygon offset) so it never flickers on its surface."),
    };

}

const ComponentDesc kDecalProjectorDesc{
    .type = ComponentType::DecalProjectorComponent, .cppName = "DecalProjectorComponent", .key = "decalprojector",
    .displayName = "Decal Projector", .icon = ICON_FA_STAMP,
    .body = JE_STRUCT_DESC(DecalProjectorComponent, "DecalProjectorComponent", kDecalProjectorFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(DecalProjectorComponent),
};

}
