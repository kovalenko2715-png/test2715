// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effect component on S08's reflection tables (docs/specs/VFX-visual-effects.md R24,
// R29, R30, R106): the scene codec (defaults omitted), the Catalog properties, MCP, the exported
// code and the asset locators all read this table. `overrides` is saved as a list of entries and
// listed as one property per exposed parameter, "overrides.<name>" (extraProperty), so a prefab
// variant overrides one parameter and keeps following its base for the others; entries are
// matched by name, never by index. Field order is the YAML key order.

#include "reflect/Components.h"

#include "component/VisualEffectComponent.h"
#include "vfx/VisualEffectOverrides.h"
#include "vfx/VisualEffectReflect.h"

namespace jasperengine::editor::reflect {

namespace {

    template<typename E>
    constexpr int vfxEnumValue(E value) { return static_cast<int>(value); }

    constexpr EnumItem kVisualEffectLoopItems[] = {
        {vfxEnumValue(VisualEffectLoop::Asset), "asset", "Asset", "VisualEffectLoop::Asset"},
        {vfxEnumValue(VisualEffectLoop::On), "on", "On", "VisualEffectLoop::On"},
        {vfxEnumValue(VisualEffectLoop::Off), "off", "Off", "VisualEffectLoop::Off"},
    };

    constexpr EnumItem kVisualEffectStopActionItems[] = {
        {vfxEnumValue(VisualEffectStopAction::None), "none", "None", "VisualEffectStopAction::None"},
        {vfxEnumValue(VisualEffectStopAction::Disable), "disable", "Disable", "VisualEffectStopAction::Disable"},
        {vfxEnumValue(VisualEffectStopAction::Destroy), "destroy", "Destroy", "VisualEffectStopAction::Destroy"},
        {vfxEnumValue(VisualEffectStopAction::Callback), "callback", "Callback", "VisualEffectStopAction::Callback"},
    };

    constexpr EnumItem kVisualEffectRenderModeItems[] = {
        {vfxEnumValue(VisualEffectRenderMode::Live), "live", "Live", "VisualEffectRenderMode::Live"},
        {vfxEnumValue(VisualEffectRenderMode::Baked), "baked", "Baked", "VisualEffectRenderMode::Baked"},
        {vfxEnumValue(VisualEffectRenderMode::Auto), "auto", "Auto", "VisualEffectRenderMode::Auto"},
    };

    constexpr EnumItem kVisualEffectPathModeItems[] = {
        {vfxEnumValue(VisualEffectPathMode::Authored), "authored", "Authored", "VisualEffectPathMode::Authored"},
        {vfxEnumValue(VisualEffectPathMode::Endpoints), "endpoints", "Endpoints", "VisualEffectPathMode::Endpoints"},
        {vfxEnumValue(VisualEffectPathMode::Spline), "spline", "Spline", "VisualEffectPathMode::Spline"},
    };

}

const EnumDesc kVisualEffectLoop{"VisualEffectLoop", kVisualEffectLoopItems, vfxEnumValue(VisualEffectLoop::Asset)};
const EnumDesc kVisualEffectStopAction{"VisualEffectStopAction", kVisualEffectStopActionItems, vfxEnumValue(VisualEffectStopAction::None)};
const EnumDesc kVisualEffectRenderMode{"VisualEffectRenderMode", kVisualEffectRenderModeItems, vfxEnumValue(VisualEffectRenderMode::Live)};
const EnumDesc kVisualEffectPathMode{"VisualEffectPathMode", kVisualEffectPathModeItems, vfxEnumValue(VisualEffectPathMode::Authored)};

namespace {

    bool vfxPathIsEndpoints(const void* owner) {
        return static_cast<const VisualEffectPathBinding*>(owner)->mode == VisualEffectPathMode::Endpoints;
    }
    bool vfxPathIsSpline(const void* owner) {
        return static_cast<const VisualEffectPathBinding*>(owner)->mode == VisualEffectPathMode::Spline;
    }

    // the entries of `paths` (R29)
    constexpr FieldDesc kVisualEffectPathFields[] = {
        JE_FIELD(VisualEffectPathBinding, path, .tooltip = "The effect's path id this binding replaces."),
        JE_FIELD(VisualEffectPathBinding, mode, .enumDesc = &kVisualEffectPathMode, .flags = OmitIfDefault,
                 .tooltip = "Authored: the path as drawn. Endpoints: moved, turned and scaled so its ends land on From and To. "
                            "Spline: follows a GameObject's Spline."),
        JE_FIELD(VisualEffectPathBinding, from, .flags = OmitIfDefault, .unit = Unit::Meters,
                 .tooltip = "Endpoints: where the path starts, world space (with a From Object: in that object's space).",
                 .enabledIf = &vfxPathIsEndpoints),
        JE_FIELD(VisualEffectPathBinding, to, .flags = OmitIfDefault, .unit = Unit::Meters,
                 .tooltip = "Endpoints: where the path ends, world space (with a To Object: in that object's space).",
                 .enabledIf = &vfxPathIsEndpoints),
        JE_FIELD(VisualEffectPathBinding, spline, .ops = &ops::Entity, .flags = OmitIfDefault, .tooltip = "Spline: the GameObject with the Spline.",
                 .enabledIf = &vfxPathIsSpline),
        // (docs/specs/particle-limits-paths-skinned-shape.md R7): a tether between two moving objects
        JE_FIELD(VisualEffectPathBinding, fromObject, .ops = &ops::Entity, .flags = OmitIfDefault, .label = "From Object",
                 .tooltip = "Endpoints: the start follows this GameObject (From is then an offset in its space).", .enabledIf = &vfxPathIsEndpoints),
        JE_FIELD(VisualEffectPathBinding, toObject, .ops = &ops::Entity, .flags = OmitIfDefault, .label = "To Object",
                 .tooltip = "Endpoints: the end follows this GameObject (To is then an offset in its space).", .enabledIf = &vfxPathIsEndpoints),
    };

    // the entries of `overrides` (saved; listed only as "overrides.<name>")
    constexpr FieldDesc kVisualEffectOverrideFields[] = {
        JE_FIELD(VisualEffectOverride, name),
        JE_FIELD(VisualEffectOverride, type),
        JE_FIELD(VisualEffectOverride, value, .flags = OmitIfDefault),
        JE_FIELD(VisualEffectOverride, color, .flags = OmitIfDefault | ColorLinear | Hdr),
        JE_FIELD(VisualEffectOverride, gradient, .flags = OmitIfDefault),
    };

}

const StructDesc kVisualEffectPathBindingStruct = JE_STRUCT_DESC(VisualEffectPathBinding, "VisualEffectPathBinding", kVisualEffectPathFields);
JE_REFLECT_STRUCT_TRAITS(VisualEffectOverride, kVisualEffectOverrideStruct);
const StructDesc kVisualEffectOverrideStruct = JE_STRUCT_DESC(VisualEffectOverride, "VisualEffectOverride", kVisualEffectOverrideFields);

namespace {

    bool vfxSeedIsFixed(const void* owner) {
        return !static_cast<const VisualEffectComponent*>(owner)->autoRandomSeed;
    }

    constexpr FieldDesc kVisualEffectFields[] = {
        JE_FIELD(VisualEffectComponent, enabled),
        JE_FIELD(VisualEffectComponent, effect, .ops = &ops::AssetRefIfSet, .asset = AssetKind::VisualEffect, .label = "Effect",
                 .tooltip = "The Visual Effect (.vfx) this GameObject plays.", .uiOrder = 1),
        JE_FIELD(VisualEffectComponent, playOnAwake, .flags = OmitIfDefault, .label = "Play On Awake",
                 .tooltip = "Plays when the scene starts or the GameObject is enabled.", .uiOrder = 2),
        JE_FIELD(VisualEffectComponent, loop, .enumDesc = &kVisualEffectLoop, .flags = OmitIfDefault,
                 .tooltip = "Asset: as the effect says. On and Off replace it for this GameObject.", .uiOrder = 3),
        JE_FIELD(VisualEffectComponent, speed, .flags = OmitIfDefault | Clamped, .min = 0.0f, .max = 10.0f, .step = 0.01f,
                 .tooltip = "Multiplies how fast the effect plays.", .uiOrder = 4),
        JE_FIELD(VisualEffectComponent, time, .flags = OmitIfDefault, .unit = Unit::Seconds, .min = 0.0f, .step = 0.01f,
                 .tooltip = "The effect's time. With Drive Time on, a clip, an Animator or a script sets it and the effect shows that time.",
                 .uiOrder = 5),
        JE_FIELD(VisualEffectComponent, driveTime, .flags = OmitIfDefault, .label = "Drive Time",
                 .tooltip = "The effect does not advance by itself: it shows Time, which a clip, an Animator or a script sets.", .uiOrder = 6),
        JE_FIELD(VisualEffectComponent, useUnscaledTime, .flags = OmitIfDefault, .label = "Use Unscaled Time",
                 .tooltip = "Plays on real time: Time.timeScale and hit-stop do not slow it (pause menus, UI).", .uiOrder = 7),
        JE_FIELD(VisualEffectComponent, autoRandomSeed, .flags = OmitIfDefault, .label = "Auto Random Seed",
                 .tooltip = "Each play picks a new seed, so repeated plays differ.", .uiOrder = 8),
        JE_FIELD(VisualEffectComponent, seed, .flags = OmitIfDefault, .tooltip = "The seed every play uses (0: the effect's own).",
                 .enabledIf = &vfxSeedIsFixed, .uiOrder = 9),
        JE_FIELD(VisualEffectComponent, stopAction, .enumDesc = &kVisualEffectStopAction, .flags = OmitIfDefault, .label = "Stop Action",
                 .tooltip = "What happens when the effect finishes: nothing, disable the GameObject, destroy it, or call onFinished only.",
                 .uiOrder = 10),
        JE_FIELD(VisualEffectComponent, screenEffects, .flags = OmitIfDefault, .label = "Screen Effects",
                 .tooltip = "Off: this effect's flashes, shakes and screen overlays are dropped.", .uiOrder = 11),
        JE_FIELD(VisualEffectComponent, renderMode, .enumDesc = &kVisualEffectRenderMode, .flags = OmitIfDefault, .label = "Render Mode",
                 .tooltip = "Live draws the layers. Baked plays the effect's bake as one sprite. Auto: Baked on low-end devices when a bake "
                            "is current.", .uiOrder = 12),
        JE_FIELD(VisualEffectComponent, paths, .flags = OmitIfDefault | NullIfEmpty, .label = "Path Bindings",
                 .tooltip = "Per path of the effect: the authored path, two points it lands on, or a Spline it follows.", .uiOrder = 20),
        JE_FIELD(VisualEffectComponent, overrides, .flags = OmitIfDefault | NullIfEmpty | NotListed | Hidden, .label = "Parameters",
                 .uiOrder = 21),
    };

    // the instance stays with the GameObject (VfxSystem keys it by entity); a decode changes
    // values, and the system binds them again
    void visualEffectPostDecode(void* comp, const DecodeContext&) {
        static_cast<VisualEffectComponent*>(comp)->needUpdate = true;
    }

    PropertyData visualEffectExtraProperty(void* comp, const std::string& path) {
        return visualEffectOverrideProperty(*static_cast<VisualEffectComponent*>(comp), path);
    }

    void visualEffectExtraProperties(void* comp, std::map<std::string, PropertyData>& out) {
        if (comp) listVisualEffectOverrideProperties(*static_cast<VisualEffectComponent*>(comp), out);
    }

}

const ComponentDesc kVisualEffectDesc{
    .type = ComponentType::VisualEffectComponent, .cppName = "VisualEffectComponent", .key = "visualeffect",
    .displayName = "Visual Effect", .icon = ICON_FA_BURST,
    .body = JE_STRUCT_DESC(VisualEffectComponent, "VisualEffectComponent", kVisualEffectFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(VisualEffectComponent),
    .postDecode = &visualEffectPostDecode,
    .extraProperty = &visualEffectExtraProperty,
    .extraProperties = &visualEffectExtraProperties,
    .extraUpdateFlags = 0,
};

}
