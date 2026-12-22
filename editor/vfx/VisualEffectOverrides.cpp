// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffectOverrides.h"

#include <algorithm>
#include <cstring>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    PropertyData vfxOverrideEntryProperty(VisualEffectOverride& entry){
        static float defaultValue = 0.0f;
        static Vector4 defaultColor(1.0f, 1.0f, 1.0f, 1.0f);
        static Gradient defaultGradient;
        if (entry.type == "color") return {PropertyType::Vector4, 0, &defaultColor, &entry.color};
        if (entry.type == "gradient") return {PropertyType::Gradient, 0, &defaultGradient, &entry.gradient};
        return {PropertyType::Float, 0, &defaultValue, &entry.value};
    }

}

bool editor::splitVisualEffectOverrideProperty(const std::string& property, std::string& name){
    const size_t prefix = std::strlen(VISUAL_EFFECT_OVERRIDES_PREFIX);
    if (property.size() <= prefix || property.compare(0, prefix, VISUAL_EFFECT_OVERRIDES_PREFIX) != 0) return false;
    name = property.substr(prefix);
    return name.find('.') == std::string::npos && name.find('[') == std::string::npos;
}

PropertyData editor::visualEffectOverrideProperty(VisualEffectComponent& effect, const std::string& property){
    std::string name;
    if (!splitVisualEffectOverrideProperty(property, name)) return PropertyData();
    VisualEffectOverride* entry = findVisualEffectOverride(effect, name);
    return entry ? vfxOverrideEntryProperty(*entry) : PropertyData();
}

void editor::listVisualEffectOverrideProperties(VisualEffectComponent& effect, std::map<std::string, PropertyData>& out){
    for (VisualEffectOverride& entry : effect.overrides)
        if (!entry.name.empty()) out[VISUAL_EFFECT_OVERRIDES_PREFIX + entry.name] = vfxOverrideEntryProperty(entry);
}

VisualEffectOverride* editor::findVisualEffectOverride(VisualEffectComponent& effect, const std::string& name){
    for (VisualEffectOverride& entry : effect.overrides)
        if (entry.name == name) return &entry;
    return nullptr;
}

const VisualEffectOverride* editor::findVisualEffectOverride(const VisualEffectComponent& effect, const std::string& name){
    for (const VisualEffectOverride& entry : effect.overrides)
        if (entry.name == name) return &entry;
    return nullptr;
}

bool editor::removeVisualEffectOverride(VisualEffectComponent& effect, const std::string& name){
    auto it = std::find_if(effect.overrides.begin(), effect.overrides.end(), [&](const VisualEffectOverride& e){ return e.name == name; });
    if (it == effect.overrides.end()) return false;
    effect.overrides.erase(it);
    effect.needUpdate = true;
    return true;
}

void editor::copyVisualEffectOverride(const VisualEffectComponent& source, VisualEffectComponent& target, const std::string& name){
    const VisualEffectOverride* from = findVisualEffectOverride(source, name);
    if (!from){
        removeVisualEffectOverride(target, name);
        return;
    }
    if (VisualEffectOverride* to = findVisualEffectOverride(target, name)) *to = *from;
    else target.overrides.push_back(*from);
    target.needUpdate = true;
}
