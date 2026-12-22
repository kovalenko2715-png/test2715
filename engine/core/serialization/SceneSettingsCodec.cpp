// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SceneSettingsCodec.h"

#include "Scene.h"
#include "serialization/RuntimeFields.h"
#include "util/Fnv.h"

using namespace jasperengine;

namespace jasperengine::cook {

    template<>
    struct Codec<PostProcessPass> {
        static void write(Writer& w, const PostProcessPass& pass) {
            cook::write(w, pass.shader);
            w.boolean(pass.enabled);
            cook::write(w, pass.uniforms);
            cook::write(w, pass.textures);
            w.f32(pass.scale);
        }
        static void read(Reader& r, PostProcessPass& pass) {
            cook::read(r, pass.shader);
            pass.enabled = r.boolean();
            cook::read(r, pass.uniforms);
            cook::read(r, pass.textures);
            pass.scale = r.f32();
        }
    };

    // the engine's own post-processing table (PostProcessingSettings::getFields): one record
    // per field, {u32 FNV-1a 32 of its name, u8 type, u32 length, value}; a reader skips a field
    // it does not know
    template<>
    struct Codec<PostProcessingSettings> {
        using Type = PostProcessingSettings::FieldType;
        static void write(Writer& w, const PostProcessingSettings& settings) {
            for (const PostProcessingSettings::Field& field : PostProcessingSettings::getFields()) {
                const void* value = settings.getFieldRef(field);
                w.u32(fnv1a32(field.name));
                w.u8(static_cast<uint8_t>(field.type));
                const size_t at = w.beginLength();
                switch (field.type) {
                    case Type::Bool: w.boolean(*static_cast<const bool*>(value)); break;
                    case Type::Int: w.svarint(*static_cast<const int*>(value)); break;
                    case Type::Enum: w.svarint(*static_cast<const int*>(value)); break;
                    case Type::Float: w.f32(*static_cast<const float*>(value)); break;
                    case Type::Vector3: cook::write(w, *static_cast<const Vector3*>(value)); break;
                    case Type::String: w.string(*static_cast<const std::string*>(value)); break;
                    case Type::Asset: cook::write(w, *static_cast<const AssetRef*>(value)); break;
                }
                w.endLength(at);
            }
            w.u32(0);
        }
        static void read(Reader& r, PostProcessingSettings& settings) {
            const std::vector<PostProcessingSettings::Field>& fields = PostProcessingSettings::getFields();
            while (!r.failed()) {
                const uint32_t id = r.u32();
                if (id == 0) break;
                const Type type = static_cast<Type>(r.u8());
                Reader value = r.record();
                const PostProcessingSettings::Field* field = nullptr;
                for (const PostProcessingSettings::Field& candidate : fields)
                    if (fnv1a32(candidate.name) == id) field = &candidate;
                if (!field || field->type != type) continue;
                void* ref = field->ref(settings);
                switch (type) {
                    case Type::Bool: *static_cast<bool*>(ref) = value.boolean(); break;
                    case Type::Int: *static_cast<int*>(ref) = static_cast<int>(value.svarint()); break;
                    case Type::Enum: *static_cast<int*>(ref) = static_cast<int>(value.svarint()); break;
                    case Type::Float: *static_cast<float*>(ref) = value.f32(); break;
                    case Type::Vector3: cook::read(value, *static_cast<Vector3*>(ref)); break;
                    case Type::String: *static_cast<std::string*>(ref) = value.string(); break;
                    case Type::Asset: cook::read(value, *static_cast<AssetRef*>(ref)); break;
                }
            }
        }
    };

}

namespace jasperengine::cook {

namespace {
    const ShaderType kDefaultShaderTypes[] = {ShaderType::MESH, ShaderType::UI, ShaderType::SKYBOX, ShaderType::POINTS, ShaderType::LINES};
}

void writeSceneSettings(Writer& w, const Scene& scene) {
    write(w, scene.getBackgroundColor());
    write(w, scene.getShadowQuality());
    w.f32(scene.getShadowDistance());
    w.f32(scene.getShadowFadeFraction());
    w.boolean(scene.isShadowCascadeBlend());
    w.boolean(scene.isMeshLodEnabled());
    w.f32(scene.getMeshLodThreshold());
    w.boolean(scene.isDepthPrepassEnabled());
    write(w, scene.getSceneColorScale());
    w.f32(scene.getGlobalIlluminationIntensity());
    write(w, scene.getGlobalIlluminationColor());
    w.svarint(scene.getMaxLightsPerObject());
    write(w, scene.getLitQuality());
    w.f32(scene.getPhysicalLightEV100());
    w.f32(scene.getAmbientLight2DIntensity());
    write(w, scene.getAmbientLight2DColor());
    write(w, scene.getShadow2DQuality());
    write(w, scene.getGravity2D());
    write(w, scene.getGravity3D());
    w.boolean(scene.isPhysicsInterpolation());
    write(w, scene.getLightState());
    w.boolean(scene.isSSAOEnabled());
    w.f32(scene.getSSAORadius());
    w.f32(scene.getSSAOIntensity());
    w.f32(scene.getSSAOBias());
    w.boolean(scene.isSSREnabled());
    w.f32(scene.getSSRMaxDistance());
    w.f32(scene.getSSRThickness());
    w.svarint(scene.getSSRMaxSteps());
    w.f32(scene.getSSRIntensity());
    w.f32(scene.getSSRBlur());
    w.varint(scene.getFixedResolutionWidth());
    w.varint(scene.getFixedResolutionHeight());
    write(w, scene.getFixedResolutionFilter());
    w.boolean(scene.isFixedResolutionEnabled());
    write(w, scene.getEnableUIEvents());
    for (ShaderType type : kDefaultShaderTypes) write(w, scene.getDefaultShaderRef(type));
    write(w, scene.getPostProcessPasses());
    write(w, scene.getPostProcessing());
    // format 1.1 (S57): appended, so a 1.0 player skips them inside the record
    w.boolean(scene.isCapsuleShadowsEnabled());
    w.f32(scene.getCapsuleShadowIntensity());
    w.f32(scene.getCapsuleShadowSoftness());
    // format 1.2 (S54)
    w.boolean(scene.isMeshLodCrossFade());
    w.f32(scene.getMeshLodCrossFadeDuration());
    // format 1.3: the default shaders' property values
    for (ShaderType type : kDefaultShaderTypes) write(w, scene.getDefaultShaderUniforms(type));
    // format 1.4 (water-reflections): the planar reflections
    w.u8(static_cast<uint8_t>(scene.getPlanarReflectionResolution()));
    w.u32(scene.getPlanarReflectionLayers());
    w.boolean(scene.getPlanarReflectionShadows());
    w.f32(scene.getPlanarReflectionFarClip());
    w.f32(scene.getPlanarReflectionClipOffset());
    w.svarint(scene.getMaxPlanarReflections());
    // format 1.5 (water-boats): the Water Wakes' map
    w.u8(static_cast<uint8_t>(scene.getWaterWakeResolution()));
    w.f32(scene.getWaterWakeArea());
    w.f32(scene.getWaterWakeFade());
    // format 1.6 (S96): the Box2D sub-steps and the physics world settings, one record per field
    // {u32 FNV-1a 32 of its key, u8 type, u32 length, value}, 0 ends them; a reader skips a field
    // it does not know
    w.svarint(scene.getPhysics2DSubSteps());
    for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) {
        const double value = getPhysicsWorldSetting(field, scene.getPhysics2DWorldSettings(), scene.getPhysics3DWorldSettings());
        w.u32(fnv1a32(field.key));
        w.u8(static_cast<uint8_t>(field.type));
        const size_t at = w.beginLength();
        switch (field.type) {
            case PhysicsWorldSettingField::Type::Float: w.f32(static_cast<float>(value)); break;
            case PhysicsWorldSettingField::Type::Int: w.svarint(static_cast<int>(value)); break;
            case PhysicsWorldSettingField::Type::Bool: w.boolean(value != 0.0); break;
        }
        w.endLength(at);
    }
    w.u32(0);
    // format 1.7 (S98 D1): the scene's own Canvas Scaler, which a Compile build's generated scene
    // code set and its cooked scenes now carry
    w.boolean(scene.isCanvasScalerUseProjectDefault());
    const CanvasScalerSettings& scaler = scene.getCanvasScaler();
    w.u8(static_cast<uint8_t>(scaler.mode));
    w.f32(scaler.scaleFactor);
    write(w, scaler.referenceResolution);
    w.u8(static_cast<uint8_t>(scaler.screenMatchMode));
    w.f32(scaler.matchWidthOrHeight);
    w.u8(static_cast<uint8_t>(scaler.physicalUnit));
    w.f32(scaler.fallbackScreenDPI);
    // format 1.8 (S78): the Light Steps, the 2D ambient without a Light 2D
    w.svarint(scene.getLight2DSteps());
    w.boolean(scene.isAmbientLight2DWithoutLights());
    // format 1.9 (S92): the screen HTML UI documents' composite and MSAA samples
    w.u8(static_cast<uint8_t>(scene.getHtmlUiRenderMode()));
    w.u8(static_cast<uint8_t>(scene.getHtmlUiMsaaSamples()));
    // format 1.10 (S99 R30): Environment Lighting's ambientMode and the Gradient's colours (sRGB)
    w.u8(static_cast<uint8_t>(scene.getAmbientMode()));
    write(w, scene.getAmbientSkyColor());
    write(w, scene.getAmbientEquatorColor());
    write(w, scene.getAmbientGroundColor());
    // format 1.13 (S95): the Fixed Timestep override
    w.f32(scene.getFixedTimestep());
    // format 1.14 (S105 R83, R86): the scene's .lightbake and the settings it was asked to bake with
    write(w, scene.getBakedLighting());
    w.f32(scene.getBakeTexelsPerMeter());
    w.svarint(scene.getBakeMaxAtlasSize());
    w.svarint(scene.getBakeMaskChannels());
    w.svarint(scene.getBakeBounceChannels());
    w.svarint(scene.getBakeBounceSamples());
    w.svarint(scene.getBakeDepthTileSize());
    // Format 1.16. The original four AO fields stay before SSR for older readers.
    w.u8(static_cast<uint8_t>(scene.getSSAOMethod()));
    w.u8(static_cast<uint8_t>(scene.getSSAOQuality()));
    w.u8(static_cast<uint8_t>(scene.getSSAOCombine()));
    w.boolean(scene.isSSAOBentNormals());
    w.boolean(scene.isSSAOTemporal());
    w.boolean(scene.isSSAOHalfResolution());
    w.boolean(scene.isSSAODepthPyramid());
}

void readSceneSettings(Reader& r, Scene& scene) {
    // a record before 1.8 was cooked from a scene whose 2D ambient never tinted without a Light 2D
    scene.setAmbientLight2DWithoutLights(false);
    // Every older record can end before the new tail. Reset even on a reused scene.
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    scene.setSSAOQuality(SSAOQuality::MEDIUM);
    scene.setSSAOCombine(SSAOCombine::MULTIPLY);
    scene.setSSAOBentNormals(false);
    scene.setSSAOTemporal(false);
    scene.setSSAOHalfResolution(false);
    scene.setSSAODepthPyramid(false);
    Vector4 backgroundColor;
    read(r, backgroundColor);
    scene.setBackgroundColor(backgroundColor);
    ShadowQuality shadowQuality{};
    read(r, shadowQuality);
    scene.setShadowQuality(shadowQuality);
    scene.setShadowDistance(r.f32());
    scene.setShadowFadeFraction(r.f32());
    scene.setShadowCascadeBlend(r.boolean());
    scene.setMeshLodEnabled(r.boolean());
    scene.setMeshLodThreshold(r.f32());
    scene.setDepthPrepassEnabled(r.boolean());
    SceneColorScale colorScale{};
    read(r, colorScale);
    scene.setSceneColorScale(colorScale);
    scene.setGlobalIllumination(r.f32());
    Vector3 globalIllumination;
    read(r, globalIllumination);
    scene.setGlobalIllumination(globalIllumination);
    scene.setMaxLightsPerObject(static_cast<int>(r.svarint()));
    LitQuality litQuality{};
    read(r, litQuality);
    scene.setLitQuality(litQuality);
    scene.setPhysicalLightEV100(r.f32());
    scene.setAmbientLight2D(r.f32());
    Vector3 ambient2D;
    read(r, ambient2D);
    scene.setAmbientLight2D(ambient2D);
    ShadowQuality shadow2D{};
    read(r, shadow2D);
    scene.setShadow2DQuality(shadow2D);
    Vector2 gravity2D;
    read(r, gravity2D);
    scene.setGravity2D(gravity2D);
    Vector3 gravity3D;
    read(r, gravity3D);
    scene.setGravity3D(gravity3D);
    scene.setPhysicsInterpolation(r.boolean());
    LightState lightState{};
    read(r, lightState);
    scene.setLightState(lightState);
    scene.setSSAOEnabled(r.boolean());
    scene.setSSAORadius(r.f32());
    scene.setSSAOIntensity(r.f32());
    scene.setSSAOBias(r.f32());
    scene.setSSREnabled(r.boolean());
    scene.setSSRMaxDistance(r.f32());
    scene.setSSRThickness(r.f32());
    scene.setSSRMaxSteps(static_cast<int>(r.svarint()));
    scene.setSSRIntensity(r.f32());
    scene.setSSRBlur(r.f32());
    const unsigned int fixedWidth = static_cast<unsigned int>(r.varint());
    const unsigned int fixedHeight = static_cast<unsigned int>(r.varint());
    scene.setFixedResolutionSize(fixedWidth, fixedHeight);
    TextureFilter fixedFilter{};
    read(r, fixedFilter);
    scene.setFixedResolutionFilter(fixedFilter);
    scene.setFixedResolutionEnabled(r.boolean());
    UIEventState uiEvents{};
    read(r, uiEvents);
    scene.setEnableUIEvents(uiEvents);
    for (ShaderType type : kDefaultShaderTypes) {
        ShaderRef ref;
        read(r, ref);
        if (!ref.empty() || ref.isSet()) scene.setDefaultShaderRef(type, ref);
    }
    std::vector<PostProcessPass> passes;
    read(r, passes);
    if (!passes.empty()) scene.setPostProcessPasses(passes);
    PostProcessingSettings postProcessing;
    read(r, postProcessing);
    if (postProcessing != PostProcessingSettings()) scene.setPostProcessing(postProcessing);
    // a record older than 1.9 drew its screen documents in the camera pass, before S92's Screen
    // Space - Overlay default; a 1.9 record reads its own mode below
    scene.setHtmlUiRenderMode(UIRenderMode::CAMERA);
    // a 1.0 record ends here: the capsule shadows keep their defaults
    if (r.atEnd()) return;
    scene.setCapsuleShadowsEnabled(r.boolean());
    scene.setCapsuleShadowIntensity(r.f32());
    scene.setCapsuleShadowSoftness(r.f32());
    // a 1.1 record ends here: the LOD cross-fade keeps its defaults (format 1.2)
    if (r.atEnd()) return;
    scene.setMeshLodCrossFade(r.boolean());
    scene.setMeshLodCrossFadeDuration(r.f32());
    // a 1.2 record ends here: no default shader property values (format 1.3)
    if (r.atEnd()) return;
    for (ShaderType type : kDefaultShaderTypes) {
        ShaderUniformValues values;
        read(r, values);
        if (!values.empty()) scene.setDefaultShaderUniforms(type, values);
    }
    // a 1.3 record ends here: the planar reflections keep their defaults (format 1.4)
    if (r.atEnd()) return;
    const uint8_t resolution = r.u8();
    if (resolution <= static_cast<uint8_t>(PlanarReflectionResolution::FULL))
        scene.setPlanarReflectionResolution(static_cast<PlanarReflectionResolution>(resolution));
    scene.setPlanarReflectionLayers(r.u32());
    scene.setPlanarReflectionShadows(r.boolean());
    scene.setPlanarReflectionFarClip(r.f32());
    scene.setPlanarReflectionClipOffset(r.f32());
    scene.setMaxPlanarReflections(static_cast<int>(r.svarint()));
    // a 1.4 record ends here: the Water Wakes' map keeps its defaults (format 1.5)
    if (r.atEnd()) return;
    const uint8_t wakeResolution = r.u8();
    if (wakeResolution <= static_cast<uint8_t>(WaterWakeResolution::HIGH))
        scene.setWaterWakeResolution(static_cast<WaterWakeResolution>(wakeResolution));
    scene.setWaterWakeArea(r.f32());
    scene.setWaterWakeFade(r.f32());
    // a 1.5 record ends here: the physics world settings keep their defaults (format 1.6)
    if (r.atEnd()) return;
    scene.setPhysics2DSubSteps(static_cast<int>(r.svarint()));
    ScenePhysics2DSettings settings2D;
    ScenePhysics3DSettings settings3D;
    while (!r.failed()) {
        const uint32_t id = r.u32();
        if (id == 0) break;
        const auto type = static_cast<PhysicsWorldSettingField::Type>(r.u8());
        Reader value = r.record();
        for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) {
            if (fnv1a32(field.key) != id || field.type != type) continue;
            switch (type) {
                case PhysicsWorldSettingField::Type::Float: setPhysicsWorldSetting(field, settings2D, settings3D, value.f32()); break;
                case PhysicsWorldSettingField::Type::Int: setPhysicsWorldSetting(field, settings2D, settings3D, (double)value.svarint()); break;
                case PhysicsWorldSettingField::Type::Bool: setPhysicsWorldSetting(field, settings2D, settings3D, value.boolean() ? 1.0 : 0.0); break;
            }
        }
    }
    scene.setPhysics2DWorldSettings(settings2D);
    scene.setPhysics3DWorldSettings(settings3D);
    // a 1.6 record ends here: the project's Canvas Scaler (format 1.7)
    if (r.atEnd()) return;
    scene.setCanvasScalerUseProjectDefault(r.boolean());
    CanvasScalerSettings scaler;
    const uint8_t mode = r.u8();
    if (mode <= static_cast<uint8_t>(UIScaleMode::ConstantPhysicalSize)) scaler.mode = static_cast<UIScaleMode>(mode);
    scaler.scaleFactor = r.f32();
    read(r, scaler.referenceResolution);
    const uint8_t match = r.u8();
    if (match <= static_cast<uint8_t>(ScreenMatchMode::Shrink)) scaler.screenMatchMode = static_cast<ScreenMatchMode>(match);
    scaler.matchWidthOrHeight = r.f32();
    const uint8_t unit = r.u8();
    if (unit <= static_cast<uint8_t>(PhysicalUnit::Picas)) scaler.physicalUnit = static_cast<PhysicalUnit>(unit);
    scaler.fallbackScreenDPI = r.f32();
    if (scaler != CanvasScalerSettings()) scene.setCanvasScaler(scaler);
    // a 1.7 record ends here: the Light Steps are off and the 2D ambient leaves a scene without a
    // Light 2D as it was drawn (format 1.8)
    if (r.atEnd()) return;
    scene.setLight2DSteps(static_cast<int>(r.svarint()));
    scene.setAmbientLight2DWithoutLights(r.boolean());
    // a 1.8 record ends here: the screen documents stay in the camera pass (above) and keep the
    // default samples, the project's (format 1.9)
    if (r.atEnd()) return;
    const uint8_t uiRenderMode = r.u8();
    if (uiRenderMode <= static_cast<uint8_t>(UIRenderMode::OVERLAY_ABOVE_LAYERS))
        scene.setHtmlUiRenderMode(static_cast<UIRenderMode>(uiRenderMode));
    scene.setHtmlUiMsaaSamples(r.u8());
    // an older record ends here: the Color source and the default gradient (format 1.10)
    if (r.atEnd()) return;
    const uint8_t ambientMode = r.u8();
    if (ambientMode <= static_cast<uint8_t>(AmbientMode::GRADIENT))
        scene.setAmbientMode(static_cast<AmbientMode>(ambientMode));
    Vector3 sky, equator, ground;
    read(r, sky);
    read(r, equator);
    read(r, ground);
    scene.setAmbientSkyColor(sky);
    scene.setAmbientEquatorColor(equator);
    scene.setAmbientGroundColor(ground);
    // a 1.10 to 1.12 record ends here: the project's fixed step (format 1.13)
    if (r.atEnd()) return;
    scene.setFixedTimestep(r.f32());
    // a 1.13 record ends here: no baked lighting, the default bake settings (format 1.14)
    if (r.atEnd()) return;
    AssetRef lightBake;
    read(r, lightBake);
    scene.setBakedLighting(lightBake);
    scene.setBakeTexelsPerMeter(r.f32());
    scene.setBakeMaxAtlasSize(static_cast<int>(r.svarint()));
    scene.setBakeMaskChannels(static_cast<int>(r.svarint()));
    scene.setBakeBounceChannels(static_cast<int>(r.svarint()));
    scene.setBakeBounceSamples(static_cast<int>(r.svarint()));
    scene.setBakeDepthTileSize(static_cast<int>(r.svarint()));
    // A 1.14 or 1.15 record ends here. The Scene setters ignore unknown enum values.
    if (r.atEnd()) return;
    scene.setSSAOMethod(static_cast<SSAOMethod>(r.u8()));
    scene.setSSAOQuality(static_cast<SSAOQuality>(r.u8()));
    scene.setSSAOCombine(static_cast<SSAOCombine>(r.u8()));
    scene.setSSAOBentNormals(r.boolean());
    scene.setSSAOTemporal(r.boolean());
    scene.setSSAOHalfResolution(r.boolean());
    scene.setSSAODepthPyramid(r.boolean());
}

}  // namespace jasperengine::cook
