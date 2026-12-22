// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Lights, capsule shadow casters, fog, clouds, mirrors, reflection probes and the sky
// (docs/specs/S08-reflection.md).
// Field order is each component's YAML key order.

#include "reflect/Components.h"

#include "Stream.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "component/FogComponent.h"
#include "component/Light2DComponent.h"
#include "component/LightComponent.h"
#include "component/LocalVolumetricFogComponent.h"
#include "component/FogZoneComponent.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/MirrorComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/LightProbeGroupComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "component/SkyboxComponent.h"
#include "component/VolumetricCloudsComponent.h"
#include "lighting/LightModeRules.h"

namespace jasperengine::editor::reflect {

namespace {

    // ---------------------------------------------------------------- Light

    bool lightNotPoint(const void* light) { return static_cast<const LightComponent*>(light)->type != LightType::POINT; }
    bool lightNotDirectional(const void* light) { return static_cast<const LightComponent*>(light)->type != LightType::DIRECTIONAL; }
    // S105 R42: a Discoball pattern reads a point light's inner and outer cone (one per beam)
    bool lightDiscoball(const LightComponent* l) {
        return l->type == LightType::POINT && l->pattern == LightPattern::DISCOBALL;
    }
    bool lightSpot(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return l->type == LightType::SPOT || lightDiscoball(l);
    }
    bool lightSpotUnmasked(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return (l->type == LightType::SPOT && l->spotMask.empty()) || lightDiscoball(l);
    }
    bool lightSpotOnly(const void* light) { return static_cast<const LightComponent*>(light)->type == LightType::SPOT; }

    // contact shadows march towards a directional or spot light that casts shadows
    bool lightCastsContactShadows(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return l->type != LightType::POINT && l->type != LightType::AREA && l->shadows;
    }

    // S99: an Area Light's shape and size, a spot or point light's IES Profile
    bool lightArea(const void* light) { return static_cast<const LightComponent*>(light)->type == LightType::AREA; }
    bool lightAreaRectangle(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return l->type == LightType::AREA && l->areaShape == AreaLightShape::RECTANGLE;
    }
    bool lightAreaDisc(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return l->type == LightType::AREA && l->areaShape == AreaLightShape::DISC;
    }
    bool lightTakesIesProfile(const void* light) {
        const LightType type = static_cast<const LightComponent*>(light)->type;
        return type == LightType::SPOT || type == LightType::POINT;
    }

    // S105: the Mode row is enabled on the types that take Mixed (R10), the Effect and Pattern
    // groups show the rows their value reads (R2, R42), the Bounce group a Mixed light's (R45)
    bool lightTakesMixed(const void* light) { return lightmode::takesMixed(static_cast<const LightComponent*>(light)->type); }
    bool lightTakesPatterns(const void* light) { return lightmode::takesPatterns(static_cast<const LightComponent*>(light)->type); }
    bool lightMixed(const void* light) { return lightmode::isMixed(*static_cast<const LightComponent*>(light)); }
    template<uint32_t Input>
    bool effectReads(const void* light) {
        return (lightmode::effectInputs(static_cast<const LightComponent*>(light)->effect) & Input) != 0;
    }
    template<uint32_t Input>
    bool patternReads(const void* light) {
        const LightComponent* l = static_cast<const LightComponent*>(light);
        return lightmode::takesPatterns(l->type) && (lightmode::patternInputs(l->pattern) & Input) != 0;
    }

    constexpr uint64_t kShadowCamera = UpdateFlags_LightShadowCamera;

    constexpr FieldDesc kLightFields[] = {
        JE_FIELD(LightComponent, enabled),
        JE_FIELD(LightComponent, type, .enumDesc = &enums::kLightType, .flags = NoDefault,
                 .updateFlags = UpdateFlags_LightShadowMap | UpdateFlags_LightShadowCamera | UpdateFlags_Scene_Mesh_Variant),
        JE_FIELD(LightComponent, direction, .updateFlags = UpdateFlags_Transform, .drawer = "direction", .visibleIf = &lightNotPoint),
        JE_FIELD(LightComponent, worldDirection, .flags = Derived | Hidden | NotWritten),
        JE_FIELD(LightComponent, color, .flags = ColorLinear),
        JE_FIELD(LightComponent, range, .updateFlags = kShadowCamera, .unit = Unit::Meters,
                 .tooltip = "How far the light reaches. A bake input of a Mixed light (needs a bake)."),
        JE_FIELD(LightComponent, intensity),
        JE_FIELD(LightComponent, innerConeCos, .updateFlags = kShadowCamera, .label = "Inner Cone", .drawer = "halfCone",
                 .visibleIf = &lightSpotUnmasked),
        JE_FIELD(LightComponent, outerConeCos, .updateFlags = kShadowCamera, .label = "Outer Cone", .drawer = "halfCone", .visibleIf = &lightSpot),
        JE_FIELD(LightComponent, spotMask, .updateFlags = kShadowCamera, .label = "Mask",
                 .tooltip = "Optional image projected by the spotlight. Alpha controls intensity when transparency is present; otherwise "
                            "luminance is used. Empty uses the default circular cone.",
                 .visibleIf = &lightSpotOnly),
        JE_FIELD(LightComponent, cullingMask, .ops = &ops::LayerMask,
                 .tooltip = "Layers this light lights. GameObjects on other layers get no light and cast no shadow from it."),
        JE_FIELD(LightComponent, shadows, .updateFlags = kShadowCamera | UpdateFlags_Scene_Mesh_Variant,
                 .tooltip = "Shadow maps. On a Mixed light these are its Dynamic Shadows, of moving objects: static shadows come from the "
                            "bake.",
                 .group = "Shadows"),
        JE_FIELD(LightComponent, automaticShadowCamera, .updateFlags = kShadowCamera, .label = "Auto Near Plane", .group = "Shadows"),
        JE_FIELD(LightComponent, shadowBias, .min = 0.0f, .label = "Bias", .group = "Shadows"),
        JE_FIELD(LightComponent, mapResolution, .updateFlags = UpdateFlags_LightShadowMap | UpdateFlags_Scene_Mesh_Variant, .label = "Resolution",
                 .group = "Shadows", .drawer = "po2Slider"),
        JE_FIELD(LightComponent, shadowCameraNearFar, .flags = Derived | Hidden),
        JE_FIELD(LightComponent, numShadowCascades, .updateFlags = kShadowCamera | UpdateFlags_Scene_Mesh_Variant, .label = "Cascade Count",
                 .group = "Shadows"),
        // read by RenderSystem when it picks each mesh's lights
        JE_FIELD(LightComponent, shading, .enumDesc = &enums::kLightShading, .flags = OmitIfDefault,
                 .tooltip = "Where this light is evaluated on materials whose Lighting is Mixed: Per Pixel (specular, shadows, spot masks) "
                            "or Per Vertex (diffuse only, cheapest). Both leaves it to the material (per pixel under Mixed). Materials lit "
                            "Per Pixel or Per Vertex evaluate every light their own way."),
        // the shadow settings added with S10 (docs/rendering/shadows.md), written only away from their defaults
        JE_FIELD(LightComponent, softShadows, .flags = OmitIfDefault,
                 .tooltip = "Soft shadows, widened by the Source Radius. A bake input of a Mixed light (needs a bake).", .group = "Shadows"),
        JE_FIELD(LightComponent, shadowStrength, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f, .label = "Strength",
                 .tooltip = "How dark the shadows are: 0 casts none, 1 full shadow.", .group = "Shadows"),
        JE_FIELD(LightComponent, shadowNormalBias, .flags = OmitIfDefault, .min = 0.0f, .label = "Normal Bias", .group = "Shadows"),
        JE_FIELD(LightComponent, cascadeSplitMode, .enumDesc = &enums::kCascadeSplitMode, .flags = OmitIfDefault, .updateFlags = kShadowCamera,
                 .group = "Shadows"),
        JE_FIELD(LightComponent, cascadeSplits, .flags = OmitIfDefault, .updateFlags = kShadowCamera, .group = "Shadows"),
        JE_FIELD(LightComponent, shadowDistance, .flags = OmitIfDefault, .updateFlags = kShadowCamera, .unit = Unit::Meters, .min = 0.0f,
                 .group = "Shadows"),
        JE_FIELD(LightComponent, shadowAngularDiameter, .flags = OmitIfDefault, .unit = Unit::Degrees, .min = 0.0f, .label = "Angular Diameter",
                 .group = "Shadows"),
        JE_FIELD(LightComponent, shadowSourceRadius, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f, .label = "Source Radius",
                 .tooltip = "The radius of the light's emitting sphere: how soft its shadows get away from their caster. A bake input of a "
                            "Mixed light with Soft Shadows (needs a bake).",
                 .group = "Shadows"),
        JE_FIELD(LightComponent, shadowUpdateMode, .enumDesc = &enums::kShadowUpdateMode, .flags = OmitIfDefault,
                 .label = "Update Mode", .group = "Shadows"),
        // contact shadows (S57 R3): a screen-space march towards a directional or spot light. The
        // render system finds the lights that ask for it each frame (no update flag)
        JE_FIELD(LightComponent, contactShadows, .flags = OmitIfDefault,
                 .tooltip = "Screen-space shadows of small details the shadow map misses, from a directional or spot light with Shadows "
                            "on. A fullscreen pass after the depth pre-pass (which it turns on) marching 8-16 depth samples a pixel; "
                            "full resolution on High, half on Medium, off on Low.",
                 .group = "Shadows", .visibleIf = &lightCastsContactShadows),
        JE_FIELD(LightComponent, contactShadowLength, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .label = "Contact Length", .tooltip = "How far the march reaches towards the light.", .group = "Shadows",
                 .visibleIf = &lightCastsContactShadows),
        JE_FIELD(LightComponent, contactShadowThickness, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .label = "Contact Thickness", .tooltip = "How thick a surface in the depth buffer is taken to be: thicker shadows more "
                                                         "behind thin objects.",
                 .group = "Shadows", .visibleIf = &lightCastsContactShadows),
        JE_FIELD(LightComponent, contactShadowSampleCount, .flags = OmitIfDefault, .min = 8.0f, .max = 16.0f,
                 .label = "Contact Sample Count", .tooltip = "Depth samples a pixel marches: more are smoother and cost more.",
                 .group = "Shadows", .visibleIf = &lightCastsContactShadows),
        // the volumetric fog's share of the light
        JE_FIELD(LightComponent, volumetricIntensity, .flags = OmitIfDefault, .min = 0.0f,
                 .tooltip = "How much of this light the volumetric fog scatters (the nearest 1, 2 or 4 point and spot lights in view, at "
                            "Low, Medium and High atmosphere quality). With its Shadows on, they reach the fog while the Fog's Light "
                            "Shafts is on. 0: none.",
                 .visibleIf = &lightNotDirectional),
        // photometric units and colour temperature (util/LightPhotometry.h), resolved on the CPU
        JE_FIELD(LightComponent, intensityUnit, .enumDesc = &enums::kLightUnit, .flags = OmitIfDefault, .label = "Unit",
                 .tooltip = "What Intensity is in: Engine (unitless), Lux (a directional light), Candela or Lumen (a point or spot light), "
                            "Nits (an area light's face), converted through the scene's Physical Light Exposure."),
        JE_FIELD(LightComponent, useColorTemperature, .flags = OmitIfDefault, .label = "Use Temperature"),
        JE_FIELD(LightComponent, colorTemperature, .ops = &ops::Kelvin, .flags = OmitIfDefault, .unit = Unit::Kelvin,
                 .uiMin = 1000.0f, .uiMax = 20000.0f, .label = "Temperature"),
        // S99 R32, R37: the Area Light's shape (sized here, not by the transform's scale) and the
        // IES Profile of a spot or point light, written only away from their defaults
        JE_FIELD(LightComponent, areaShape, .enumDesc = &enums::kAreaLightShape, .flags = OmitIfDefault,
                 .updateFlags = kShadowCamera, .label = "Shape", .visibleIf = &lightArea),
        JE_FIELD(LightComponent, areaWidth, .flags = OmitIfDefault, .updateFlags = kShadowCamera, .unit = Unit::Meters,
                 .min = 0.01f, .label = "Width", .visibleIf = &lightAreaRectangle),
        JE_FIELD(LightComponent, areaHeight, .flags = OmitIfDefault, .updateFlags = kShadowCamera, .unit = Unit::Meters,
                 .min = 0.01f, .label = "Height", .visibleIf = &lightAreaRectangle),
        JE_FIELD(LightComponent, areaRadius, .flags = OmitIfDefault, .updateFlags = kShadowCamera, .unit = Unit::Meters,
                 .min = 0.005f, .label = "Radius", .visibleIf = &lightAreaDisc),
        JE_FIELD(LightComponent, iesProfile, .flags = OmitIfDefault, .asset = AssetKind::IesProfile, .label = "IES Profile",
                 .tooltip = "An .ies photometric file shaping the light, turned with it (vertical angle 0 along its forward axis). "
                            "Intensity stays the profile's peak.",
                 .visibleIf = &lightTakesIesProfile),
        // S105 (docs/specs/S105-baked-dynamic-lighting.md R1, R10, R41, R45): Mode, the Effect, Pattern and
        // Bounce groups, written only away from their defaults. effectValue is the frame's multiplier,
        // never a property
        JE_FIELD(LightComponent, bakeMode, .enumDesc = &enums::kLightBakeMode, .flags = OmitIfDefault,
                 .updateFlags = kShadowCamera, .label = "Mode",
                 .tooltip = "Realtime: lit and shadowed at run time. Mixed: lit at run time, its shadows from static geometry come from "
                            "the scene's bake (needs a bake). Point and Spot lights only.",
                 .enabledIf = &lightTakesMixed),
        JE_FIELD(LightComponent, effect, .enumDesc = &enums::kLightEffect, .flags = OmitIfDefault, .label = "Effect",
                 .tooltip = "An animated multiplier on the intensity (Candle, Fire, Strobe...), from the game time: no bake.",
                 .group = "Effect"),
        JE_FIELD(LightComponent, effectSpeed, .flags = OmitIfDefault, .min = 0.0f, .label = "Speed",
                 .tooltip = "A multiplier on the effect's own rate.", .group = "Effect", .visibleIf = &effectReads<lightmode::EFFECT_SPEED>),
        JE_FIELD(LightComponent, effectMinimum, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f, .label = "Minimum",
                 .tooltip = "The lowest multiplier the effect reaches.", .group = "Effect",
                 .visibleIf = &effectReads<lightmode::EFFECT_MINIMUM>),
        JE_FIELD(LightComponent, effectPhase, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f, .label = "Phase",
                 .tooltip = "An offset into the effect's cycle or noise, so copies of a light do not move together.", .group = "Effect",
                 .visibleIf = &effectReads<lightmode::EFFECT_PHASE>),
        JE_FIELD(LightComponent, effectRate, .flags = OmitIfDefault, .unit = Unit::Hertz, .min = 1.0f, .max = 120.0f, .label = "Rate",
                 .tooltip = "The steps a second of Flicker, Random and Strobe: each holds its level for one step.", .group = "Effect",
                 .visibleIf = &effectReads<lightmode::EFFECT_RATE>),
        JE_FIELD(LightComponent, effectSeed, .flags = OmitIfDefault, .label = "Seed",
                 .tooltip = "The effect's random sequence. 0: derived from the GameObject, so two copies of a light do not move in step.",
                 .group = "Effect", .visibleIf = &effectReads<lightmode::EFFECT_SEED>),
        JE_FIELD(LightComponent, pattern, .enumDesc = &enums::kLightPattern, .flags = OmitIfDefault,
                 .updateFlags = UpdateFlags_Scene_Mesh_Variant, .label = "Pattern",
                 .tooltip = "An animated shape on the light per pixel (Rotor, Wave, Disco...): no bake. Discoball needs a Point light.",
                 .group = "Pattern", .visibleIf = &lightTakesPatterns),
        JE_FIELD(LightComponent, patternSpeed, .flags = OmitIfDefault, .label = "Speed",
                 .tooltip = "How fast the pattern moves; negative reverses it.", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_SPEED>),
        JE_FIELD(LightComponent, patternFrequency, .flags = OmitIfDefault, .min = 0.0f, .label = "Frequency",
                 .tooltip = "How many rings, bands, blades or spots the pattern has.", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_FREQUENCY>),
        JE_FIELD(LightComponent, patternPhase, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f, .label = "Phase",
                 .tooltip = "An offset into the pattern's cycle.", .group = "Pattern", .visibleIf = &patternReads<lightmode::PATTERN_PHASE>),
        JE_FIELD(LightComponent, rotorCenter, .flags = OmitIfDefault, .min = -1.0f, .max = 1.0f,
                 .tooltip = "Rotor: the width of the light at the centre of the blades (-1 dark, 1 lit).", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_ROTOR_CENTER>),
        JE_FIELD(LightComponent, discoVerticalSpeed, .flags = OmitIfDefault,
                 .tooltip = "Disco: how fast the spots rise along the light's up axis.", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_DISCO_VERTICAL_SPEED>),
        JE_FIELD(LightComponent, shimmerScale, .flags = OmitIfDefault, .min = 0.01f,
                 .tooltip = "Water and Fire Shimmer: how many blocks a metre the shimmer has.", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_SHIMMER_SCALE>),
        JE_FIELD(LightComponent, shimmerMinimum, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f,
                 .tooltip = "Water and Fire Shimmer: the darkest a block gets.", .group = "Pattern",
                 .visibleIf = &patternReads<lightmode::PATTERN_SHIMMER_MINIMUM>),
        JE_FIELD(LightComponent, bakeBounce, .flags = OmitIfDefault,
                 .tooltip = "Bake one diffuse bounce of this light off the contributors; its colour, intensity and effect drive it at run "
                            "time (needs a bake).",
                 .group = "Bounce", .visibleIf = &lightMixed),
        JE_FIELD(LightComponent, indirectMultiplier, .flags = OmitIfDefault, .min = 0.0f,
                 .tooltip = "A multiplier on the baked bounce light: no bake.", .group = "Bounce", .visibleIf = &lightMixed),
        JE_FIELD(LightComponent, bounceTint, .flags = ColorLinear | OmitIfDefault,
                 .tooltip = "A colour the baked bounce light is multiplied by: no bake.", .group = "Bounce", .visibleIf = &lightMixed),
        JE_PROXY(LightComponent, "shadowCameraNear", shadowCameraNearFar.x, .flags = NoDefault, .updateFlags = kShadowCamera, .min = 0.0f,
                 .label = "Near Plane", .group = "Shadows"),
        JE_PROXY(LightComponent, "shadowCameraFar", shadowCameraNearFar.y, .flags = NoDefault, .updateFlags = kShadowCamera, .min = 0.0f,
                 .label = "Far Plane", .group = "Shadows"),
    };

    // ---------------------------------------------------------------- Light 2D

    constexpr FieldDesc kLight2DFields[] = {
        JE_FIELD(Light2DComponent, enabled),
        JE_FIELD(Light2DComponent, color, .flags = ColorLinear, .uiOrder = 4),
        JE_FIELD(Light2DComponent, intensity),
        JE_FIELD(Light2DComponent, range),
        JE_FIELD(Light2DComponent, falloff),
        JE_FIELD(Light2DComponent, height,
                 .tooltip = "Virtual Z height of the light above the 2D plane. Gives normal maps a direction to respond to; 0 disables "
                            "normal response (pure radial light)."),
        JE_FIELD(Light2DComponent, shadows, .updateFlags = UpdateFlags_Scene_Mesh_Variant, .label = "Enabled", .group = "Shadow settings"),
        JE_FIELD(Light2DComponent, shadowBias, .step = 0.001f, .format = "%.4f", .label = "Bias", .group = "Shadow settings"),
        JE_FIELD(Light2DComponent, shadowSoftness, .label = "Softness", .group = "Shadow settings"),
        JE_FIELD(Light2DComponent, mapResolution, .group = "Shadow settings", .drawer = "po2Slider"),
    };

    // ---------------------------------------------------------------- Shadow Caster 2D

    bool shadowCasterPolygon(const void* caster) {
        return static_cast<const ShadowCaster2DComponent*>(caster)->shape == ShadowCaster2DShape::POLYGON;
    }

    constexpr FieldDesc kShadowCaster2DFields[] = {
        JE_FIELD(ShadowCaster2DComponent, shape, .enumDesc = &enums::kShadowCaster2DShape,
                 .tooltip = "Auto Quad derives the outline from this GameObject's mesh bounds; Polygon uses the point list below (local space)."),
        JE_FIELD(ShadowCaster2DComponent, closed, .visibleIf = &shadowCasterPolygon),
        JE_FIELD(ShadowCaster2DComponent, enabled),
        JE_FIELD(ShadowCaster2DComponent, points, .ops = &ops::Array<Vector2>, .flags = NoDefault | ListWhole, .visibleIf = &shadowCasterPolygon),
    };

    // ---------------------------------------------------------------- Capsule Shadow Caster (S57 R2)

    // The render system resolves the bones by name each frame (resolvedHash), so no field needs
    // an update flag
    constexpr FieldDesc kCapsuleShadowShapeFields[] = {
        JE_FIELD(CapsuleShadowShape, bone,
                 .tooltip = "The name of the bone (a GameObject under this one) the capsule follows. Empty: this GameObject."),
        JE_FIELD(CapsuleShadowShape, radius, .unit = Unit::Meters, .min = 0.0f),
        JE_FIELD(CapsuleShadowShape, length, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The distance between the centres of the two caps."),
        JE_FIELD(CapsuleShadowShape, offset, .unit = Unit::Meters, .tooltip = "The capsule's centre in the bone's space."),
        JE_FIELD(CapsuleShadowShape, direction, .enumDesc = &enums::kCapsuleDirection, .tooltip = "The bone axis the capsule lies along."),
    };

}

JE_REFLECT_STRUCT_TRAITS(CapsuleShadowShape, kCapsuleShadowShapeStruct);
const StructDesc kCapsuleShadowShapeStruct = JE_STRUCT_DESC(CapsuleShadowShape, "CapsuleShadowShape", kCapsuleShadowShapeFields);

namespace {

    // the capsules: the whole list is what a prefab override holds (up to MAX_CAPSULES are drawn)
    constexpr FieldDesc kCapsuleShadowCasterFields[] = {
        JE_FIELD(CapsuleShadowCasterComponent, enabled),
        JE_FIELD(CapsuleShadowCasterComponent, castShadows, .enumDesc = &enums::kCapsuleCastShadows,
                 .tooltip = "On: the meshes also cast their shadow-map shadows (their own Cast Shadows decides). Capsules Only: the "
                            "meshes leave the shadow maps, so a moving character keeps the static shadow cache valid."),
        JE_FIELD(CapsuleShadowCasterComponent, capsules, .ops = &ops::Array<CapsuleShadowShape>, .flags = ListWhole | ListTemplate,
                 .tooltip = "Up to 8 capsules on the character's bones."),
    };

    // ---------------------------------------------------------------- Fog

    constexpr FieldDesc kFogFields[] = {
        JE_FIELD(FogComponent, type, .enumDesc = &enums::kFogType,
                 .tooltip = "Linear, Exponential, Exponential Squared: fog by distance. Height: physically based fog, dense up to the Base "
                            "Height and thinning above it, lit by the sun, with an optional volumetric part."),
        // docs/specs/S101-vapor.md R39: written only when set, so a Fog without one is as it was
        JE_FIELD(FogComponent, profile, .ops = &ops::AssetRefIfSet, .flags = OmitIfDefault, .asset = AssetKind::FogProfile,
                 .label = "Profile",
                 .tooltip = "A Fog Profile (.fogprofile): the look fields it sets come from it and are shared by every Fog and Fog Zone "
                            "using it; the others are this Fog's own."),
        JE_FIELD(FogComponent, color, .flags = ColorLinear),
        JE_FIELD(FogComponent, density, .step = 0.001f, .format = "%.4f"),
        JE_FIELD(FogComponent, linearStart),
        JE_FIELD(FogComponent, linearEnd),
        // the height fog's fields, written only away from their defaults: a distance fog's file is as it was
        JE_FIELD(FogComponent, colorMode, .enumDesc = &enums::kFogColorMode, .flags = OmitIfDefault,
                 .tooltip = "Constant Color: the fog takes its Color. Sky Color: the colour of the sky at the horizon (a cube map Skybox, or a "
                            "sky shader with a horizonColor property). Lit: the fog scatters the sun and the scene ambient by its Albedo, "
                            "so one look holds from day to night.",
                 .group = "Height Fog"),
        JE_FIELD(FogComponent, albedo, .flags = ColorLinear | OmitIfDefault,
                 .tooltip = "Lit: the share of the light the fog scatters, per channel. Dark values absorb, white scatters everything.",
                 .group = "Height Fog"),
        JE_FIELD(FogComponent, ambientMultiplier, .flags = OmitIfDefault, .min = 0.0f,
                 .tooltip = "Lit: how much of the scene ambient the fog scatters. 0: lit by the sun alone.", .group = "Height Fog"),
        JE_FIELD(FogComponent, emissive, .flags = ColorLinear | Hdr | OmitIfDefault,
                 .tooltip = "Lit: light the fog gives off itself, whatever lights it (a glowing, toxic or infernal fog).",
                 .group = "Height Fog"),
        JE_FIELD(FogComponent, attenuationDistance, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The distance light travels in the fog below the Base Height before 63% of it is absorbed. Smaller: denser fog.",
                 .group = "Height Fog"),
        JE_FIELD(FogComponent, baseHeight, .flags = OmitIfDefault, .unit = Unit::Meters,
                 .tooltip = "The fog is uniform below this height and thins above it.", .group = "Height Fog"),
        JE_FIELD(FogComponent, maximumHeight, .flags = OmitIfDefault, .unit = Unit::Meters,
                 .tooltip = "The height where the fog has thinned to a thousandth of its density.", .group = "Height Fog"),
        JE_FIELD(FogComponent, startDistance, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "No fog nearer the camera than this.", .group = "Height Fog"),
        JE_FIELD(FogComponent, maxFogDistance, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "No more fog past this distance from the camera.", .group = "Height Fog"),
        JE_FIELD(FogComponent, maxOpacity, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f,
                 .tooltip = "The most the fog hides of what is behind it.", .group = "Height Fog"),
        JE_FIELD(FogComponent, directionalInscattering, .flags = OmitIfDefault, .min = 0.0f, .label = "Intensity",
                 .tooltip = "How much of the main directional light the fog scatters towards the camera.", .group = "Directional Inscattering"),
        JE_FIELD(FogComponent, anisotropy, .flags = OmitIfDefault,
                 .tooltip = "-1 scatters the light back towards the sun, 0 evenly, 1 forward (a glow around the sun).",
                 .group = "Directional Inscattering"),
        JE_FIELD(FogComponent, skyFill, .flags = OmitIfDefault,
                 .tooltip = "The sky takes the fog's colour near the horizon, so the fogged ground meets it without a seam.", .group = "Sky"),
        JE_FIELD(FogComponent, skyFillAngle, .flags = OmitIfDefault, .unit = Unit::Degrees, .min = 0.0f,
                 .tooltip = "How far above the horizon the sky fill reaches.", .group = "Sky"),
        JE_FIELD(FogComponent, volumetric, .flags = OmitIfDefault, .label = "Enabled",
                 .tooltip = "Raymarches the fog near the camera, with the sun's shadows (light shafts), Local Volumetric Fog volumes and a "
                            "density noise. The main camera only; off at Atmosphere Quality Off.",
                 .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, volumetricDistance, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f, .label = "Distance",
                 .tooltip = "How far from the camera the fog is raymarched; the analytic fog continues beyond.", .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, lightShafts, .flags = OmitIfDefault,
                 .tooltip = "Shadows darken the fog behind objects (light shafts): the main directional light's and those of the point "
                            "and spot lights the fog scatters. Each light needs its shadows on.",
                 .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, noiseIntensity, .flags = OmitIfDefault, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How much a 3D noise varies the fog's density, fading out towards the Distance.", .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, noiseScale, .flags = OmitIfDefault, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The size of the noise's features.", .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, wind, .flags = OmitIfDefault, .unit = Unit::MetersPerSecond,
                 .tooltip = "The speed the noise drifts at.", .group = "Volumetric Fog"),
        JE_FIELD(FogComponent, qualityOverride, .enumDesc = &enums::kAtmosphereQualityOverride, .flags = OmitIfDefault,
                 .tooltip = "Caps this fog's tier below the project's Atmosphere Quality (never raises it).", .group = "Volumetric Fog"),
    };

    // ---------------------------------------------------------------- Local Volumetric Fog

    constexpr FieldDesc kLocalVolumetricFogFields[] = {
        JE_FIELD(LocalVolumetricFogComponent, shape, .enumDesc = &enums::kFogVolumeShape,
                 .tooltip = "Box or Sphere, placed, turned and scaled by the Transform."),
        JE_FIELD(LocalVolumetricFogComponent, size, .unit = Unit::Meters,
                 .tooltip = "The volume's extent before the Transform's scale (a sphere's: its diameters)."),
        JE_FIELD(LocalVolumetricFogComponent, attenuationDistance, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The distance light travels in the volume before 63% of it is absorbed. Smaller: denser fog."),
        JE_FIELD(LocalVolumetricFogComponent, albedo, .flags = ColorLinear,
                 .tooltip = "The colour the volume's fog scatters."),
        JE_FIELD(LocalVolumetricFogComponent, blendDistance, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The density fades in over this distance inside the volume's edge."),
        JE_FIELD(LocalVolumetricFogComponent, falloff, .enumDesc = &enums::kFogVolumeFalloff,
                 .tooltip = "How the density fades in over the Blend Distance: Linear, or Exponential (faster at the edge)."),
        JE_FIELD(LocalVolumetricFogComponent, noiseIntensity, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How much a 3D noise varies the volume's density (0 none, 1 full)."),
        JE_FIELD(LocalVolumetricFogComponent, noiseScale, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The size of the noise's features."),
        JE_FIELD(LocalVolumetricFogComponent, scrollSpeed, .unit = Unit::MetersPerSecond,
                 .tooltip = "The speed the noise drifts at."),
    };

    // ---------------------------------------------------------------- Fog Zone

    constexpr FieldDesc kFogZoneFields[] = {
        JE_FIELD(FogZoneComponent, shape, .enumDesc = &enums::kFogZoneShape,
                 .tooltip = "A box or a sphere, in the GameObject's space: its Transform moves, turns and scales it."),
        JE_FIELD(FogZoneComponent, size, .unit = Unit::Meters, .tooltip = "The shape's size before the Transform's scale."),
        JE_FIELD(FogZoneComponent, blendDistance, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "How far outside the shape the zone's look starts fading in as the camera comes closer. 0: it switches at "
                            "the surface."),
        JE_FIELD(FogZoneComponent, priority,
                 .tooltip = "Zones apply in ascending priority over the scene's fog: a higher one wins where they overlap."),
        JE_FIELD(FogZoneComponent, weight, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How much of the zone's look applies inside it (0..1)."),
        JE_FIELD(FogZoneComponent, profile, .ops = &ops::AssetRefIfSet, .flags = OmitIfDefault, .asset = AssetKind::FogProfile,
                 .label = "Profile",
                 .tooltip = "The Fog Profile whose set fields blend over the scene's fog while the camera is in the zone. None: no effect."),
    };

    // ---------------------------------------------------------------- Post-processing Volume

    // Size and Blend Distance mean nothing to a Global volume
    bool postVolumeHasShape(const void* owner){
        return static_cast<const PostProcessingVolumeComponent*>(owner)->shape != PostProcessingVolumeShape::GLOBAL;
    }

    constexpr FieldDesc kPostProcessingVolumeFields[] = {
        JE_FIELD(PostProcessingVolumeComponent, shape, .enumDesc = &enums::kPostProcessingVolumeShape, .label = "Mode",
                 .tooltip = "Global applies everywhere; a Box or a Sphere in the GameObject's space (its Transform moves, turns and "
                            "scales it) applies by where the camera is."),
        JE_FIELD(PostProcessingVolumeComponent, size, .unit = Unit::Meters, .tooltip = "The shape's size before the Transform's scale.",
                 .visibleIf = &postVolumeHasShape),
        JE_FIELD(PostProcessingVolumeComponent, blendDistance, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "How far outside the shape the volume's look starts fading in as the camera comes closer. 0: it switches "
                            "at the surface.",
                 .visibleIf = &postVolumeHasShape),
        JE_FIELD(PostProcessingVolumeComponent, priority,
                 .tooltip = "Volumes apply in ascending priority over the scene's Post-processing: a higher one wins where they overlap."),
        JE_FIELD(PostProcessingVolumeComponent, weight, .min = 0.0f, .max = 1.0f,
                 .tooltip = "How much of the volume's look applies inside it (0..1)."),
        JE_FIELD(PostProcessingVolumeComponent, profile, .ops = &ops::AssetRefIfSet, .flags = OmitIfDefault,
                 .asset = AssetKind::PostProcessingProfile, .label = "Profile",
                 .tooltip = "The Post-processing Profile whose ticked fields blend over the scene's Post-processing. None: no effect."),
    };

    // ---------------------------------------------------------------- Volumetric Clouds

    constexpr FieldDesc kVolumetricCloudsFields[] = {
        JE_FIELD(VolumetricCloudsComponent, preset, .enumDesc = &enums::kCloudsPreset),
        JE_FIELD(VolumetricCloudsComponent, rendering, .enumDesc = &enums::kCloudsRendering),
        JE_FIELD(VolumetricCloudsComponent, coverage, .min = 0.0f, .max = 1.0f),
        JE_FIELD(VolumetricCloudsComponent, density, .min = 0.0f, .max = 1.0f),
        JE_FIELD(VolumetricCloudsComponent, shapeScale, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, shapeFactor, .min = 0.0f, .max = 1.0f),
        JE_FIELD(VolumetricCloudsComponent, erosionFactor, .min = 0.0f, .max = 1.0f),
        JE_FIELD(VolumetricCloudsComponent, erosionScale, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, bottomAltitude, .unit = Unit::Meters),
        JE_FIELD(VolumetricCloudsComponent, altitudeRange, .unit = Unit::Meters, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, earthCurvature, .min = 0.0f, .max = 1.0f),
        JE_FIELD(VolumetricCloudsComponent, windDirection, .unit = Unit::Degrees),
        JE_FIELD(VolumetricCloudsComponent, windSpeed, .unit = Unit::MetersPerSecond),
        JE_FIELD(VolumetricCloudsComponent, weatherMap),
        JE_FIELD(VolumetricCloudsComponent, weatherMapScale, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, sunLightDimmer, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, ambientLightDimmer, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, maxDistance, .unit = Unit::Meters, .min = 0.0f),
        JE_FIELD(VolumetricCloudsComponent, qualityOverride, .enumDesc = &enums::kAtmosphereQualityOverride),
    };

    // ---------------------------------------------------------------- Mirror

    constexpr FieldDesc kMirrorFields[] = {
        JE_FIELD(MirrorComponent, normal,
                 .tooltip = "Reflecting surface normal in local space (the mirror plane is this normal at the GameObject's position). Flip "
                            "its sign if the reflection clips the wrong side. The reflection camera is created automatically.",
                 .drawer = "direction"),
    };

    // ---------------------------------------------------------------- Reflection Probe

    constexpr uint64_t kProbeSampling = UpdateFlags_Reflection_Probe_Sampling;
    constexpr uint64_t kProbeCapture = UpdateFlags_Reflection_Probe_Capture;

    constexpr FieldDesc kReflectionProbeFields[] = {
        JE_FIELD(ReflectionProbeComponent, mode, .enumDesc = &enums::kReflectionProbeMode, .updateFlags = kProbeCapture),
        JE_FIELD(ReflectionProbeComponent, updateMode, .enumDesc = &enums::kReflectionProbeUpdateMode, .updateFlags = kProbeSampling),
        JE_FIELD(ReflectionProbeComponent, boxOffset, .updateFlags = kProbeSampling, .unit = Unit::Meters),
        JE_FIELD(ReflectionProbeComponent, boxSize, .updateFlags = kProbeSampling, .unit = Unit::Meters),
        JE_FIELD(ReflectionProbeComponent, blendDistance, .updateFlags = kProbeSampling, .unit = Unit::Meters, .min = 0.0f),
        JE_FIELD(ReflectionProbeComponent, intensity, .updateFlags = kProbeSampling, .min = 0.0f),
        JE_FIELD(ReflectionProbeComponent, priority, .updateFlags = kProbeSampling),
        JE_FIELD(ReflectionProbeComponent, resolution, .updateFlags = kProbeCapture),
        JE_FIELD(ReflectionProbeComponent, nearClip, .updateFlags = kProbeCapture, .unit = Unit::Meters),
        JE_FIELD(ReflectionProbeComponent, farClip, .updateFlags = kProbeCapture, .unit = Unit::Meters),
        JE_FIELD(ReflectionProbeComponent, updateInterval, .updateFlags = kProbeSampling, .unit = Unit::Seconds, .min = 0.0f),
        JE_FIELD(ReflectionProbeComponent, includeSky, .updateFlags = kProbeCapture),
        JE_FIELD(ReflectionProbeComponent, cullingMask, .ops = &ops::LayerMask, .updateFlags = kProbeCapture),
        JE_FIELD(ReflectionProbeComponent, texture, .updateFlags = kProbeCapture, .asset = AssetKind::Cubemap),
        // docs/specs/baked-probes-and-indirect.md R22, R26: the bake sets it, not an edit
        JE_FIELD(ReflectionProbeComponent, bakedTexture, .flags = OmitIfDefault | ReadOnly, .updateFlags = kProbeCapture,
                 .asset = AssetKind::Cubemap, .label = "Baked Texture",
                 .tooltip = "The cube texture the scene's bake captured for this Baked probe (Generate Lighting writes it)."),
    };

    void reflectionProbePostDecode(void* comp, const DecodeContext&) {
        static_cast<ReflectionProbeComponent*>(comp)->needUpdate = true;
    }

    // ---------------------------------------------------------------- Skybox (its own codec: the default sky)

    constexpr FieldDesc kSkyboxFields[] = {
        JE_FIELD(SkyboxComponent, texture, .updateFlags = UpdateFlags_Sky_Texture, .asset = AssetKind::Cubemap),
        JE_FIELD(SkyboxComponent, color),
        JE_FIELD(SkyboxComponent, rotation, .updateFlags = UpdateFlags_Sky, .unit = Unit::Degrees),
        JE_FIELD(SkyboxComponent, visible),
        JE_FIELD(SkyboxComponent, customShader, .updateFlags = UpdateFlags_Shader_Reload),
        JE_FIELD(SkyboxComponent, shaderUniforms, .ops = &ops::ShaderUniformValues, .updateFlags = UpdateFlags_Shader_Uniforms),
        JE_FIELD(SkyboxComponent, shaderTextures, .ops = &ops::ShaderTextures, .updateFlags = UpdateFlags_Shader_Reload),
        JE_FIELD(SkyboxComponent, shaderFeatures, .ops = &ops::ShaderFeatures, .updateFlags = UpdateFlags_Shader_Reload),
        JE_FIELD(SkyboxComponent, shaderGlobalBindings, .ops = &ops::ShaderGlobalBindings, .flags = Hidden, .updateFlags = UpdateFlags_Shader_Uniforms),
    };

    const ComponentCodec kSkyboxCodec = JE_STREAM_CODEC(SkyboxComponent, encodeSkyboxComponent, decodeSkyboxComponent);

}

const ComponentDesc kLightDesc{
    .type = ComponentType::LightComponent, .cppName = "LightComponent", .key = "light", .displayName = "Light", .icon = ICON_FA_LIGHTBULB,
    .body = JE_STRUCT_DESC(LightComponent, "LightComponent", kLightFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(LightComponent),
    .structuralUpdateFlags = UpdateFlags_Scene_Mesh_Variant,
};

const ComponentDesc kLight2DDesc{
    .type = ComponentType::Light2DComponent, .cppName = "Light2DComponent", .key = "light2d", .displayName = "Light 2D", .icon = ICON_FA_LIGHTBULB,
    .body = JE_STRUCT_DESC(Light2DComponent, "Light2DComponent", kLight2DFields),
    .hasEnabled = true, .structural = true, JE_COMPONENT_ACCESS(Light2DComponent),
    // adding/removing a 2D light toggles the USE_LIGHT2D shader variant
    .structuralUpdateFlags = UpdateFlags_Scene_Mesh_Variant,
};

const ComponentDesc kShadowCaster2DDesc{
    .type = ComponentType::ShadowCaster2DComponent, .cppName = "ShadowCaster2DComponent", .key = "shadowcaster2d",
    .displayName = "Shadow Caster 2D", .icon = ICON_FA_CIRCLE_HALF_STROKE,
    .body = JE_STRUCT_DESC(ShadowCaster2DComponent, "ShadowCaster2DComponent", kShadowCaster2DFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(ShadowCaster2DComponent),
};

const ComponentDesc kCapsuleShadowCasterDesc{
    .type = ComponentType::CapsuleShadowCasterComponent, .cppName = "CapsuleShadowCasterComponent", .key = "capsuleshadowcaster",
    .displayName = "Capsule Shadow Caster", .icon = ICON_FA_CAPSULES,
    .body = JE_STRUCT_DESC(CapsuleShadowCasterComponent, "CapsuleShadowCasterComponent", kCapsuleShadowCasterFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(CapsuleShadowCasterComponent),
};

const ComponentDesc kFogDesc{
    .type = ComponentType::FogComponent, .cppName = "FogComponent", .key = "fog", .displayName = "Fog", .icon = ICON_FA_SMOG,
    .body = JE_STRUCT_DESC(FogComponent, "FogComponent", kFogFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(FogComponent),
    .structuralUpdateFlags = UpdateFlags_Scene_Mesh_Variant,
};

const ComponentDesc kLocalVolumetricFogDesc{
    .type = ComponentType::LocalVolumetricFogComponent, .cppName = "LocalVolumetricFogComponent", .key = "localvolumetricfog",
    .displayName = "Local Volumetric Fog", .icon = ICON_FA_SMOG,
    .body = JE_STRUCT_DESC(LocalVolumetricFogComponent, "LocalVolumetricFogComponent", kLocalVolumetricFogFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(LocalVolumetricFogComponent),
};

const ComponentDesc kFogZoneDesc{
    .type = ComponentType::FogZoneComponent, .cppName = "FogZoneComponent", .key = "fogzone", .displayName = "Fog Zone", .icon = ICON_FA_SMOG,
    .body = JE_STRUCT_DESC(FogZoneComponent, "FogZoneComponent", kFogZoneFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(FogZoneComponent),
};

const ComponentDesc kPostProcessingVolumeDesc{
    .type = ComponentType::PostProcessingVolumeComponent, .cppName = "PostProcessingVolumeComponent", .key = "postprocessingvolume",
    .displayName = "Post-processing Volume", .icon = ICON_FA_FILM,
    .body = JE_STRUCT_DESC(PostProcessingVolumeComponent, "PostProcessingVolumeComponent", kPostProcessingVolumeFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(PostProcessingVolumeComponent),
};

const ComponentDesc kVolumetricCloudsDesc{
    .type = ComponentType::VolumetricCloudsComponent, .cppName = "VolumetricCloudsComponent", .key = "volumetricclouds",
    .displayName = "Volumetric Clouds", .icon = ICON_FA_CLOUD,
    .body = JE_STRUCT_DESC(VolumetricCloudsComponent, "VolumetricCloudsComponent", kVolumetricCloudsFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(VolumetricCloudsComponent),
};

const ComponentDesc kMirrorDesc{
    .type = ComponentType::MirrorComponent, .cppName = "MirrorComponent", .key = "mirror", .displayName = "Mirror", .icon = ICON_FA_CLONE,
    .body = JE_STRUCT_DESC(MirrorComponent, "MirrorComponent", kMirrorFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(MirrorComponent),
    // adding/removing a mirror toggles the inverted-culling pipeline baked into meshes
    .structuralUpdateFlags = UpdateFlags_Scene_Mesh_Reload,
};

namespace {
    // docs/specs/baked-probes-and-indirect.md R11: bake data, nothing to update at run time
    constexpr FieldDesc kLightProbeGroupFields[] = {
        JE_FIELD(LightProbeGroupComponent, size, .unit = Unit::Meters, .min = 0.0f,
                 .tooltip = "The box's size, centred on the GameObject and scaled by it (needs a bake)."),
        JE_FIELD(LightProbeGroupComponent, spacing, .unit = Unit::Meters, .min = 0.25f, .max = 16.0f,
                 .tooltip = "Metres between the probes the bake places in the box (needs a bake)."),
    };
}

const ComponentDesc kLightProbeGroupDesc{
    .type = ComponentType::LightProbeGroupComponent, .cppName = "LightProbeGroupComponent", .key = "lightprobegroup",
    .displayName = "Light Probe Group", .icon = ICON_FA_BRAILLE,
    .body = JE_STRUCT_DESC(LightProbeGroupComponent, "LightProbeGroupComponent", kLightProbeGroupFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(LightProbeGroupComponent),
};

const ComponentDesc kReflectionProbeDesc{
    .type = ComponentType::ReflectionProbeComponent, .cppName = "ReflectionProbeComponent", .key = "reflectionprobe",
    .displayName = "Reflection Probe", .icon = ICON_FA_CIRCLE_DOT,
    .body = JE_STRUCT_DESC(ReflectionProbeComponent, "ReflectionProbeComponent", kReflectionProbeFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(ReflectionProbeComponent),
    .postDecode = &reflectionProbePostDecode,
    .structuralUpdateFlags = UpdateFlags_Scene_Mesh_Variant,
};

// the keys its codec reads
constexpr const char* kSkyboxExtraKeys[] = {"blendMode", "color", "customShader", "depthWrite", "rotation", "shaderFeatures", "shaderGlobalBindings", "shaderTextures",
    "shaderUniforms", "texture", "useDefaultTexture", "visible"};

const ComponentDesc kSkyboxDesc{
    .type = ComponentType::SkyboxComponent, .cppName = "SkyboxComponent", .key = "skybox", .displayName = "Skybox", .icon = ICON_FA_CLOUD_SUN,
    .body = JE_STRUCT_DESC(SkyboxComponent, "SkyboxComponent", kSkyboxFields),
    .hasEnabled = false, .structural = true, JE_COMPONENT_ACCESS(SkyboxComponent),
    .codec = &kSkyboxCodec,
    .extraKeys = kSkyboxExtraKeys,
};

}
