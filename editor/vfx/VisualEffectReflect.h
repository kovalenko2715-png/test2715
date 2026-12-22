// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The table of a Visual Effect path binding (VisualEffectReflect.cpp), which a Particle System's
// Path holds too (docs/specs/particle-limits-paths-skinned-shape.md R6: one binding struct, the
// same field names in both Inspectors and files).

#include "reflect/Components.h"

#include "component/VisualEffectComponent.h"

namespace jasperengine::editor::reflect {

    extern const EnumDesc kVisualEffectPathMode;
    JE_REFLECT_STRUCT_TRAITS(VisualEffectPathBinding, kVisualEffectPathBindingStruct);

}
