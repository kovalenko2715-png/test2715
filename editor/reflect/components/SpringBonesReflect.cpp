// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spring Bones (docs/specs/skeleton-sharing-spring-bones-variations.md R17-R19, R40): its chains and
// colliders as lists of structs, with the generic YAML codec. The system binds the bones by name
// at its next update (a changed root bone or hierarchy binds again), so no field needs an update flag.

#include "reflect/Components.h"
#include "component/SpringBonesComponent.h"

namespace jasperengine::editor::reflect {

namespace {

    bool isCapsule(const void* c) { return static_cast<const SpringBoneCollider*>(c)->shape == SpringColliderShape::CAPSULE; }

    constexpr FieldDesc kSpringBoneChainFields[] = {
        JE_FIELD(SpringBoneChain, name, .tooltip = "Scripts and tools find the chain by this name."),
        JE_FIELD(SpringBoneChain, rootBone, .label = "Root Bone",
                 .tooltip = "The name of the bone (a GameObject under this one) where the chain starts: it follows the animation and "
                            "every bone under it swings."),
        JE_FIELD(SpringBoneChain, enabled),
        JE_FIELD(SpringBoneChain, stiffness, .flags = Clamped, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How strongly the bones return to the animated pose (0: loose, 1: rigid)."),
        JE_FIELD(SpringBoneChain, damping, .flags = Clamped, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How fast the swing dies out (0: it never stops, 1: no swing)."),
        JE_FIELD(SpringBoneChain, gravity, .tooltip = "World acceleration on the bones, m/s² (0, -9.81, 0 is Earth's)."),
        JE_FIELD(SpringBoneChain, drag, .flags = Clamped, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How much the bones trail behind when the character moves (0: they move with it, 1: full inertia)."),
        JE_FIELD(SpringBoneChain, angleLimit, .flags = Clamped, .unit = Unit::Degrees, .min = 0.0f, .max = 180.0f, .label = "Angle Limit",
                 .tooltip = "How far a bone may swing from its animated direction (180: no limit)."),
        JE_FIELD(SpringBoneChain, radius, .unit = Unit::Meters, .min = 0.0f, .tooltip = "The bones' thickness against the colliders."),
    };

    constexpr FieldDesc kSpringBoneColliderFields[] = {
        JE_FIELD(SpringBoneCollider, shape, .enumDesc = &enums::kSpringColliderShape),
        JE_FIELD(SpringBoneCollider, bone, .tooltip = "The name of the bone (a GameObject under this one) the collider follows. Empty: this GameObject."),
        JE_FIELD(SpringBoneCollider, offset, .unit = Unit::Meters, .tooltip = "The collider's centre in the bone's space."),
        JE_FIELD(SpringBoneCollider, radius, .unit = Unit::Meters, .min = 0.0f),
        JE_FIELD(SpringBoneCollider, length, .unit = Unit::Meters, .min = 0.0f, .tooltip = "The distance between the centres of the two caps.",
                 .visibleIf = &isCapsule),
        JE_FIELD(SpringBoneCollider, direction, .enumDesc = &enums::kCapsuleDirection, .tooltip = "The bone axis the capsule lies along.",
                 .visibleIf = &isCapsule),
    };

}

JE_REFLECT_STRUCT_TRAITS(SpringBoneChain, kSpringBoneChainStruct);
const StructDesc kSpringBoneChainStruct = JE_STRUCT_DESC(SpringBoneChain, "SpringBoneChain", kSpringBoneChainFields);
JE_REFLECT_STRUCT_TRAITS(SpringBoneCollider, kSpringBoneColliderStruct);
const StructDesc kSpringBoneColliderStruct = JE_STRUCT_DESC(SpringBoneCollider, "SpringBoneCollider", kSpringBoneColliderFields);

namespace {

    constexpr FieldDesc kSpringBonesFields[] = {
        JE_FIELD(SpringBonesComponent, enabled),
        JE_FIELD(SpringBonesComponent, chains, .ops = &ops::Array<SpringBoneChain>, .flags = ListWhole | ListTemplate,
                 .tooltip = "Bone chains that swing after the animation: hair, tails, ears, cloth."),
        JE_FIELD(SpringBonesComponent, colliders, .ops = &ops::Array<SpringBoneCollider>, .flags = ListWhole | ListTemplate,
                 .tooltip = "Spheres and capsules on the character's bones that every chain stays out of."),
        JE_FIELD(SpringBonesComponent, teleportDistance, .unit = Unit::Meters, .min = 0.0f, .label = "Teleport Distance",
                 .tooltip = "A chain root that moves farther than this in one frame resets the chain to the animated pose."),
    };

    // the MCP spelling of the spec ("spring_bones")
    constexpr const char* kSpringBonesAliases[] = {"spring_bones"};

}

const ComponentDesc kSpringBonesDesc{
    .type = ComponentType::SpringBonesComponent, .cppName = "SpringBonesComponent", .key = "springbones",
    .displayName = "Spring Bones", .icon = ICON_FA_WIND,
    .body = JE_STRUCT_DESC(SpringBonesComponent, "SpringBonesComponent", kSpringBonesFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(SpringBonesComponent),
    .keyAliases = kSpringBonesAliases,
};

}
