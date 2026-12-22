// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R30, AC49)
// - Purpose: the Visual Effect component's `overrides` as one property per exposed parameter,
//   "overrides.<name>", as TitleArtOverrides.h does for the Title Art Renderer: set_properties,
//   prefab overrides (Catalog::copyPropertyValue), undo and the Inspector address an entry by
//   name, so a prefab variant that overrides `power` alone keeps following its base's colour.
// - The property of an entry: float a Float (value), color a Vector4 (linear rgba), gradient a
//   Gradient.
// - An entry whose name the effect no longer exposes is kept: nothing here deletes one unless
//   asked (removeVisualEffectOverride).
// - Thread-safety: main thread.

#pragma once

#include "Catalog.h"
#include "component/VisualEffectComponent.h"

#include <map>
#include <string>

namespace jasperengine::editor {

    constexpr const char* VISUAL_EFFECT_OVERRIDES_PREFIX = "overrides.";

    // "overrides.<name>" -> name; false for any other property
    bool splitVisualEffectOverrideProperty(const std::string& property, std::string& name);

    // the property of one entry (no ref when there is none of that name)
    PropertyData visualEffectOverrideProperty(VisualEffectComponent& effect, const std::string& property);
    void listVisualEffectOverrideProperties(VisualEffectComponent& effect, std::map<std::string, PropertyData>& out);

    VisualEffectOverride* findVisualEffectOverride(VisualEffectComponent& effect, const std::string& name);
    const VisualEffectOverride* findVisualEffectOverride(const VisualEffectComponent& effect, const std::string& name);
    // removes the entry; false when there was none
    bool removeVisualEffectOverride(VisualEffectComponent& effect, const std::string& name);
    // the target's entry becomes the source's (made when missing, removed when the source has none):
    // a prefab override of "overrides.<name>"
    void copyVisualEffectOverride(const VisualEffectComponent& source, VisualEffectComponent& target, const std::string& name);

}
