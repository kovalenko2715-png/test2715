// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Every component type Stream writes: encode, decode, encode again, and the two YAML texts are
// the same, so loading and saving a scene does not drift. Each case starts from the defaults
// and changes a few fields, so a value that is written but not read back shows up.

#include "Stream.h"
#include "component/ActionComponent.h"
#include "component/AlphaTweenComponent.h"
#include "component/AnimationComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/BoneComponent.h"
#include "component/ButtonComponent.h"
#include "component/CameraComponent.h"
#include "component/ColorTweenComponent.h"
#include "component/FogComponent.h"
#include "component/ImageComponent.h"
#include "component/InputFieldComponent.h"
#include "component/InstancedMeshComponent.h"
#include "component/Joint2DComponent.h"
#include "component/Joint3DComponent.h"
#include "component/KeyframeTracksComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/Light2DComponent.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/MeshPolygonComponent.h"
#include "component/MirrorComponent.h"
#include "component/ModelComponent.h"
#include "component/MorphTracksComponent.h"
#include "component/PanelComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/PointsComponent.h"
#include "component/PolygonComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/ProgressbarComponent.h"
#include "component/RectTransformComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/ScaleTracksComponent.h"
#include "component/ScaleTweenComponent.h"
#include "component/ScrollbarComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "component/SkyboxComponent.h"
#include "component/SpriteAnimationComponent.h"
#include "component/SpriteComponent.h"
#include "component/TerrainComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/TilemapComponent.h"
#include "component/Transform.h"
#include "component/TranslateTracksComponent.h"
#include "component/TweenComponent.h"
#include "component/UIComponent.h"
#include "component/UIDocumentComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "component/LineRendererComponent.h"
#include "Scene.h"
#include "Catalog.h"
#include "component/BuoyancyComponent.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/FluidSimulationComponent.h"
#include "component/ForceFieldComponent.h"
#include "component/LatticeComponent.h"
#include "component/LatticeFollowerComponent.h"
#include "component/LatticeModifierComponent.h"
#include "component/LatticeTracksComponent.h"
#include "component/WaterVolumeComponent.h"
#include "component/WaterExcluderComponent.h"
#include "component/WaterWakeComponent.h"
#include "component/SimulationCullingComponent.h"
#include "component/DialogueRunnerComponent.h"
#include "component/WheelColliderComponent.h"
#include "component/VehicleDrivetrainComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/MapImportComponent.h"
#include "component/ObjectLayerComponent.h"
#include "particles/ParticleEffectCodec.h"
#include "support/EditorTestSupport.h"
#include "reflect/Enums.h"
#include "reflect/Reflect.h"
#include "component/ActionComponent.h"

#include "LogCapture.h"
#include "Out.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <functional>
#include <string>

namespace StreamComponentTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::test;

namespace {

    // what a component value owns outside a scene (CameraComponent allocates its framebuffer, which
    // RenderSystem deletes when the entity goes)
    template<typename T>
    void releaseOwned(T&){}
    void releaseOwned(CameraComponent& camera){
        delete camera.framebuffer;
        camera.framebuffer = nullptr;
    }

    template<typename T>
    void streamComponentExpectStable(T& component, std::function<YAML::Node(const T&)> encode, std::function<T(const YAML::Node&)> decode){
        const YAML::Node first = encode(component);
        ASSERT_TRUE(first.IsDefined());
        T decoded = decode(YAML::Load(YAML::Dump(first)));
        const YAML::Node second = encode(decoded);
        EXPECT_EQ(YAML::Dump(first), YAML::Dump(second));
        releaseOwned(decoded);
        releaseOwned(component);
    }

}

// STABLE(<component type>, <its ComponentType>, <statements changing `component`>): through its
// reflection table, the generic codec or the component's own (editor/reflect/components)
#define STABLE(Type, Name, ...) \
    TEST(StreamComponent, Name##ReEncodesIdentically){ \
        Type component{}; \
        __VA_ARGS__; \
        streamComponentExpectStable<Type>(component, [](const Type& c){ return reflect::encodeValue(ComponentType::Name, &c); }, \
                           [](const YAML::Node& node){ return reflect::decodeValue<Type>(ComponentType::Name, node); }); \
        EXPECT_NO_ENGINE_ERRORS(); \
    }

STABLE(Transform, Transform,
    component.position = Vector3(1, 2, 3); component.scale = Vector3(2, 2, 2);
    component.rotation = Quaternion(30.0f, Vector3::UNIT_Y); component.visible = false)
STABLE(MeshComponent, MeshComponent, component.castShadows = false; component.receiveLights = false; component.allowGpuInstancing = false)
STABLE(UIComponent, UIComponent, component.color = Vector4(0.5f, 0.25f, 1.0f, 0.75f))
STABLE(ButtonComponent, ButtonComponent, component.colorHovered = Vector4(0.2f, 0.3f, 0.4f, 1.0f))
STABLE(ScrollbarComponent, ScrollbarComponent, component.type = ScrollbarType::HORIZONTAL)
STABLE(ProgressbarComponent, ProgressbarComponent, component.type = ProgressbarType::VERTICAL)
STABLE(InputFieldComponent, InputFieldComponent, component.cursorBlink = 0.8f; component.cursorWidth = 3)
STABLE(PanelComponent, PanelComponent, component.headerMarginLeft = 4; component.resizeMargin = 9)
STABLE(RectTransformComponent, RectTransformComponent, component.anchorPreset = AnchorPreset::CENTER)
STABLE(LayoutGroupComponent, LayoutGroupComponent, component.type = LayoutGroupType::HORIZONTAL)
STABLE(TextComponent, TextComponent, component.text = "Hello, YAML: [1, 2]"; component.multiline = false)
STABLE(ImageComponent, ImageComponent, component.textureScaleFactor = 2.0f)
STABLE(SpriteComponent, SpriteComponent, component.flipY = true; component.textureScaleFactor = 0.5f)
STABLE(TilemapComponent, TilemapComponent, )
STABLE(TerrainComponent, TerrainComponent, component.surfaceLayers.resize(1); component.surfaceLayers[0].hexTiling = true;
    component.surfaceLayers[0].hexRotation = 0.5f; component.surfaceLayers[0].stochasticTiling = true;
    component.surfaceLayers[0].stochasticCellSize = 2.0f)
STABLE(LightComponent, LightComponent,
    component.type = LightType::SPOT; component.color = Vector3(1, 0.5f, 0.25f); component.direction = Vector3(0, -1, 0);
    component.intensityUnit = LightUnit::LUMEN; component.useColorTemperature = true; component.colorTemperature = 3200.0f;
    component.shadows = true; component.contactShadows = true; component.contactShadowLength = 0.3f; component.contactShadowThickness = 0.1f;
    component.contactShadowSampleCount = 16)
STABLE(Light2DComponent, Light2DComponent, )
STABLE(ShadowCaster2DComponent, ShadowCaster2DComponent, )
STABLE(CapsuleShadowCasterComponent, CapsuleShadowCasterComponent,
    component.castShadows = CapsuleCastShadows::CAPSULES_ONLY;
    component.capsules.push_back({"Hips", 0.15f, 0.4f, Vector3(0, 0.1f, 0), CapsuleDirection::Y_AXIS});
    component.capsules.push_back({"", 0.05f, 0.2f, Vector3(0, 0, 0), CapsuleDirection::Z_AXIS}))
STABLE(FogComponent, FogComponent, component.type = FogType::EXPONENTIAL; component.density = 0.05f)
STABLE(MirrorComponent, MirrorComponent, )
STABLE(ReflectionProbeComponent, ReflectionProbeComponent, )
STABLE(UIDocumentComponent, UIDocumentComponent, )
// S92 R18: a texture-mode document's own MSAA samples
TEST(StreamComponent, UIDocumentMsaaSamplesRoundTrip){
    UIDocumentComponent component{};
    EXPECT_FALSE(reflect::encodeValue(ComponentType::UIDocumentComponent, &component)["msaaSamples"]) << "0 is not written";
    component.renderMode = UIDocumentRenderMode::TEXTURE;
    component.msaaSamples = 2;
    const YAML::Node node = reflect::encodeValue(ComponentType::UIDocumentComponent, &component);
    EXPECT_EQ(node["msaaSamples"].as<int>(), 2);
    EXPECT_EQ(reflect::decodeValue<UIDocumentComponent>(ComponentType::UIDocumentComponent, node).msaaSamples, 2);
    // a document saved before it
    EXPECT_EQ(reflect::decodeValue<UIDocumentComponent>(ComponentType::UIDocumentComponent, YAML::Load("renderMode: texture\n")).msaaSamples, 0);
    EXPECT_NO_ENGINE_ERRORS();
}
STABLE(CameraComponent, CameraComponent,
    component.type = CameraType::CAMERA_PERSPECTIVE; component.target = Vector3(0, 1, -5); component.cullingMask = 0x5u;
    component.transparencyMode = TransparencyMode::ORDER_INDEPENDENT; component.oitWeightScale = 0.5f)
// scene-rendering-controls R15: a render-to-texture camera's Update Mode, Interval and Render
// Shadows, written only away from their defaults; a camera saved before them renders every frame
TEST(StreamComponent, CameraUpdateModeRoundTrip){
    CameraComponent component{};
    const YAML::Node defaults = reflect::encodeValue(ComponentType::CameraComponent, &component);
    EXPECT_FALSE(defaults["updateMode"]) << "the default is not written";
    EXPECT_FALSE(defaults["updateInterval"]);
    EXPECT_FALSE(defaults["renderShadows"]);
    component.renderToTexture = true;
    component.updateMode = CameraUpdateMode::WHEN_VISIBLE;
    component.updateInterval = 0.25f;
    component.renderShadows = false;
    const YAML::Node node = reflect::encodeValue(ComponentType::CameraComponent, &component);
    EXPECT_EQ(node["updateMode"].as<std::string>(), "when_visible");
    EXPECT_FLOAT_EQ(node["updateInterval"].as<float>(), 0.25f);
    EXPECT_FALSE(node["renderShadows"].as<bool>());
    CameraComponent decoded = reflect::decodeValue<CameraComponent>(ComponentType::CameraComponent, node);
    EXPECT_EQ(decoded.updateMode, CameraUpdateMode::WHEN_VISIBLE);
    EXPECT_FLOAT_EQ(decoded.updateInterval, 0.25f);
    EXPECT_FALSE(decoded.renderShadows);
    releaseOwned(decoded);
    releaseOwned(component);
    // a camera saved before them
    CameraComponent old = reflect::decodeValue<CameraComponent>(ComponentType::CameraComponent,
        YAML::Load("renderToTexture: true\nframebufferWidth: 256\nframebufferHeight: 256\nframebufferFilter: linear\n"));
    EXPECT_EQ(old.updateMode, CameraUpdateMode::EVERY_FRAME);
    EXPECT_FLOAT_EQ(old.updateInterval, 1.0f);
    EXPECT_TRUE(old.renderShadows);
    releaseOwned(old);
    for (const char* token : {"every_frame", "when_visible", "interval", "via_scripting"}){
        YAML::Node mode;
        mode["updateMode"] = token;
        CameraComponent read = reflect::decodeValue<CameraComponent>(ComponentType::CameraComponent, mode);
        EXPECT_STREQ(reflect::enumToken(reflect::enums::kCameraUpdateMode, (int)read.updateMode), token);
        releaseOwned(read);
    }
    EXPECT_NO_ENGINE_ERRORS();
}
STABLE(AudioSourceComponent, AudioSourceComponent, component.filename = "sounds/hit.wav")
STABLE(ScriptComponent, ScriptComponent, )
STABLE(SkyboxComponent, SkyboxComponent, )
STABLE(ModelComponent, ModelComponent, )
STABLE(PrefabComponent, PrefabComponent, )
STABLE(Rigidbody2DComponent, Rigidbody2DComponent, )
STABLE(RigidbodyComponent, RigidbodyComponent, component.buoyancy = 1.5f; component.waterDrag = 0.25f; component.waterAngularDrag = 0.1f)
STABLE(Joint2DComponent, Joint2DComponent, )
STABLE(Joint3DComponent, Joint3DComponent, )
STABLE(ActionComponent, ActionComponent, component.state = ActionState::Paused)
STABLE(TweenComponent, TweenComponent, component.pingPong = true)
STABLE(PositionTweenComponent, PositionTweenComponent, )
STABLE(RotationTweenComponent, RotationTweenComponent, component.spin = true)
STABLE(ScaleTweenComponent, ScaleTweenComponent, )
STABLE(ColorTweenComponent, ColorTweenComponent, )
STABLE(AlphaTweenComponent, AlphaTweenComponent, )
STABLE(SpriteAnimationComponent, SpriteAnimationComponent, )
STABLE(AnimationComponent, AnimationComponent, )
STABLE(BoneComponent, BoneComponent, )
STABLE(KeyframeTracksComponent, KeyframeTracksComponent, component.loop = true; component.relative = true)
STABLE(TranslateTracksComponent, TranslateTracksComponent, )
STABLE(RotateTracksComponent, RotateTracksComponent, )
STABLE(ScaleTracksComponent, ScaleTracksComponent, )
STABLE(MorphTracksComponent, MorphTracksComponent, )
STABLE(ParticleSystemComponent, ParticleSystemComponent,
    component.playOnAwake = false; component.seed = 42; component.playbackSpeed = 1.5f;
    component.inlineEffect.duration = 3.0f; component.inlineEffect.noise.present = true;
    component.inlineEffect.emission.rateOverTime = particles::MinMaxCurve::twoConstants(2.0f, 8.0f);
    component.exposedValues.push_back({"Intensity", Vector4(2.0f, 0.0f, 0.0f, 0.0f)}))
STABLE(ForceFieldComponent, ForceFieldComponent,
    component.shape = ForceFieldShapeType::Box; component.kind = ForceFieldKind::Vortex; component.strength = -3.0f;
    component.falloff = Curve::linear(1.0f, 0.0f); component.layers = 0x6u)
STABLE(InstancedMeshComponent, InstancedMeshComponent, )
STABLE(PointsComponent, PointsComponent, )
STABLE(LineRendererComponent, LineRendererComponent, )
STABLE(PolygonComponent, PolygonComponent, )
STABLE(MeshPolygonComponent, MeshPolygonComponent, )
STABLE(FluidSimulationComponent, FluidSimulationComponent, component.output = FluidOutput::SCREEN; component.curl = 12.5f; component.seed = 7;
    component.backColor = Vector3(0.1f, 0.2f, 0.3f))
STABLE(LatticeComponent, LatticeComponent, component.resolutionX = 2; component.offsets.assign(18, Vector3(0.25f, 0, 0));
    component.interpolation = LatticeInterpolation::SMOOTH; component.poses.push_back(LatticePose{"bend", component.offsets}))
STABLE(LatticeModifierComponent, LatticeModifierComponent, component.bindings.push_back(LatticeBinding{5, 0.5f, LatticeStage::BEFORE_SKINNING, 1,
    LatticeMaskChannel::GREEN}); component.subdivisions = 4)
STABLE(LatticeFollowerComponent, LatticeFollowerComponent, component.lattice = 3; component.applyScale = true; component.weight = 0.75f)
STABLE(LatticeTracksComponent, LatticeTracksComponent, component.points = {0, 4}; component.values = {{Vector3(1, 0, 0), Vector3(0, 1, 0)}})

STABLE(CharacterController2DComponent, CharacterController2DComponent, component.center = Vector2(4.0f, 8.0f); component.height = 96.0f;
    component.pushBodies = false; component.maskBits = 0x00F0)
STABLE(CharacterControllerComponent, CharacterControllerComponent, component.radius = 0.4f; component.mass = 80.0f;
    component.enhancedEdgeRemoval = true; component.categoryBits = 4)
STABLE(WaterVolumeComponent, WaterVolumeComponent, component.infinite = true; component.flow = Vector3(1.0f, 0.0f, 0.5f);
    component.waves = WaterVolumeWaves::NONE)
STABLE(WaterExcluderComponent, WaterExcluderComponent, component.shape = WaterExcluderShape::SPHERE; component.center = Vector3(0.0f, 0.5f, 1.0f);
    component.size = Vector3(2.0f, 1.0f, 6.0f); component.enabled = false)
STABLE(WaterWakeComponent, WaterWakeComponent, component.foam = 1.5f; component.waves = 0.25f; component.width = 2.0f; component.length = 7.0f)
STABLE(SimulationCullingComponent, SimulationCullingComponent, component.simulationDistance = 80.0f; component.reducedRateDistance = 30.0f;
    component.reducedUpdateInterval = 6; component.cullPhysics = false; component.simulateWhenVisible = false)
STABLE(DialogueRunnerComponent, DialogueRunnerComponent, component.dialogue = "dialogue/guard.dialogue"; component.startEntry = "greet";
    component.autoStart = true; component.seed = 42)
STABLE(BuoyancyComponent, BuoyancyComponent, component.columns = BuoyancyColumns::CUSTOM;
    component.customPoints = {Vector3(-1.0f, 0.0f, -1.0f), Vector3(1.0f, 0.0f, 1.0f)}; component.volumeScale = 0.8f)
// docs/specs/physics-gameplay-volumes.md AC8: the Launch Pads and effectors, 3D and 2D
STABLE(LaunchPadComponent, LaunchPadComponent, component.target = 7; component.targetOffset = Vector3(1.0f, 2.0f, 3.0f);
    component.mode = LaunchMode::FIXED_SPEED_HIGH_ARC; component.speed = 22.0f; component.refireDelay = 0.25f; component.layers = 0x0F)
STABLE(LaunchPad2DComponent, LaunchPad2DComponent, component.targetOffset = Vector2(100.0f, 50.0f); component.flightTime = 0.8f)
STABLE(AreaEffectorComponent, AreaEffectorComponent, component.useColliderMask = true; component.colliderMask = 6;
    component.forceDirection = Vector3(0.0f, 0.0f, 1.0f); component.forceMagnitude = 3.5f; component.forceVariation = 1.0f;
    component.drag = 0.5f; component.angularDrag = 0.25f; component.forceTarget = EffectorForceTarget::COLLIDER)
STABLE(AreaEffector2DComponent, AreaEffector2DComponent, component.useGlobalAngle = true; component.forceAngle = 45.0f)
STABLE(SurfaceEffectorComponent, SurfaceEffectorComponent, component.speed = 2.0f; component.forceScale = 0.5f;
    component.direction = Vector3(0.0f, 0.0f, -1.0f))
STABLE(SurfaceEffector2DComponent, SurfaceEffector2DComponent, component.speed = -128.0f; component.speedVariation = 4.0f)
// S96 vehicles: the nested spring and friction curves, the drivetrain's lists
STABLE(WheelColliderComponent, WheelColliderComponent, component.radius = 0.35f; component.suspensionSpring.spring = 50000.0f;
    component.sidewaysFriction.stiffness = 1.3f; component.driveTransform = false; component.center = Vector3(0.0f, 0.1f, 0.0f))
STABLE(VehicleDrivetrainComponent, VehicleDrivetrainComponent, component.transmission = VehicleTransmissionMode::MANUAL;
    component.gearRatios = {3.0f, 2.0f}; component.differentials.push_back(VehicleDifferential{5, 6, 4.0f, 0.5f, 1.4f, 1.0f});
    component.antiRollBars.push_back(VehicleAntiRollBar{5, 6, 2000.0f}); component.maxTorque = 300.0f)
// S106 AC28: the Level, Level World, Object Layer and Map Import components round-trip, with
// the keys and tokens of the spec's scene data (§6.3)
STABLE(LevelComponent, LevelComponent, component.size = Vector2(640, 352); component.depth = -2; component.color = Vector4(0.3f, 0.5f, 0.8f, 1.0f))
STABLE(LevelWorldComponent, LevelWorldComponent,
    component.layout = LevelLayout::Grid; component.cellSize = Vector2(320, 176); component.spacing = 4.0f;
    component.streaming = LevelStreaming::Neighbours; component.neighbourSteps = 2; component.focus = {14, 15}; component.confineCamera = true)
STABLE(ObjectLayerComponent, ObjectLayerComponent, component.snap = ObjectSnap::CellBottom)
STABLE(MapImportComponent, MapImportComponent,
    component.source = std::string("maps/world.ldtk"); component.linked = true; component.autoLayers = MapAutoLayers::Rules;
    component.ids = {MapImportId{"a2c50d10-66b0-11ec-9cd7-c7e2a8a6e1b3", 14}, MapImportId{"7", 15}})

#undef STABLE

// The fields added after the S08 base (S11's photometric light, terrain hex tiling, the 64-bit
// submesh override mask and the material emissive strength, upstream's water, tween and keyframe
// switches) are read back with their values, not only re-encoded the same.
namespace {

    template<typename T>
    T streamComponentRoundTrip(ComponentType type, const T& component){
        return reflect::decodeValue<T>(type, YAML::Load(YAML::Dump(reflect::encodeValue(type, &component))));
    }

}

TEST(StreamComponent, LightPhotometricFieldsRoundTrip){
    LightComponent light{};
    light.intensityUnit = LightUnit::CANDELA;
    light.useColorTemperature = true;
    light.colorTemperature = 2700.0f;
    const LightComponent decoded = streamComponentRoundTrip(ComponentType::LightComponent, light);
    EXPECT_EQ(decoded.intensityUnit, LightUnit::CANDELA);
    EXPECT_TRUE(decoded.useColorTemperature);
    EXPECT_FLOAT_EQ(decoded.colorTemperature, 2700.0f);
    EXPECT_NO_ENGINE_ERRORS();
}

// text-entry-gamepad-cursor-back-button R32: Is Menu and Gamepad Cursor are additive (OmitIfDefault):
// an old document saves without them, set ones round-trip
TEST(StreamComponent, UIDocumentMenuAndCursorRoundTrip){
    UIDocumentComponent document{};
    document.filename = "ui/menu.html";
    const YAML::Node plain = reflect::encodeValue(ComponentType::UIDocumentComponent, &document);
    EXPECT_FALSE(plain["isMenu"]) << "default: omitted";
    EXPECT_FALSE(plain["gamepadCursor"]);
    const UIDocumentComponent old = reflect::decodeValue<UIDocumentComponent>(ComponentType::UIDocumentComponent, plain);
    EXPECT_FALSE(old.isMenu);
    EXPECT_FALSE(old.gamepadCursor);

    document.isMenu = true;
    document.gamepadCursor = true;
    const UIDocumentComponent decoded = streamComponentRoundTrip(ComponentType::UIDocumentComponent, document);
    EXPECT_TRUE(decoded.isMenu);
    EXPECT_TRUE(decoded.gamepadCursor);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, RigidbodyWaterFieldsRoundTrip){
    RigidbodyComponent body{};
    body.buoyancy = 1.25f;
    body.waterDrag = 0.75f;
    body.waterAngularDrag = 0.2f;
    const RigidbodyComponent decoded = streamComponentRoundTrip(ComponentType::RigidbodyComponent, body);
    EXPECT_FLOAT_EQ(decoded.buoyancy, 1.25f);
    EXPECT_FLOAT_EQ(decoded.waterDrag, 0.75f);
    EXPECT_FLOAT_EQ(decoded.waterAngularDrag, 0.2f);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, TerrainLayerTilingFieldsRoundTrip){
    TerrainComponent terrain{};
    terrain.surfaceLayers.resize(2);
    terrain.surfaceLayers[1].hexTiling = true;
    terrain.surfaceLayers[1].hexRotation = 0.25f;
    terrain.surfaceLayers[1].stochasticTiling = true;
    terrain.surfaceLayers[1].stochasticCellSize = 3.0f;
    terrain.surfaceLayers[1].stochasticContrast = 0.6f;
    const TerrainComponent decoded = streamComponentRoundTrip(ComponentType::TerrainComponent, terrain);
    ASSERT_GE(decoded.surfaceLayers.size(), 2u);
    EXPECT_FALSE(decoded.surfaceLayers[0].hexTiling);
    EXPECT_TRUE(decoded.surfaceLayers[1].hexTiling);
    EXPECT_FLOAT_EQ(decoded.surfaceLayers[1].hexRotation, 0.25f);
    EXPECT_TRUE(decoded.surfaceLayers[1].stochasticTiling);
    EXPECT_FLOAT_EQ(decoded.surfaceLayers[1].stochasticCellSize, 3.0f);
    EXPECT_FLOAT_EQ(decoded.surfaceLayers[1].stochasticContrast, 0.6f);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, TweenAndKeyframeSwitchesRoundTrip){
    TweenComponent tween{};
    tween.pingPong = true;
    EXPECT_TRUE(streamComponentRoundTrip(ComponentType::TweenComponent, tween).pingPong);
    RotationTweenComponent rotation{};
    rotation.spin = true;
    EXPECT_TRUE(streamComponentRoundTrip(ComponentType::RotationTweenComponent, rotation).spin);
    KeyframeTracksComponent tracks{};
    tracks.loop = true;
    tracks.relative = true;
    const KeyframeTracksComponent decoded = streamComponentRoundTrip(ComponentType::KeyframeTracksComponent, tracks);
    EXPECT_TRUE(decoded.loop);
    EXPECT_TRUE(decoded.relative);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, SubmeshOverrideMaskKeepsItsHighBits){
    MeshComponent mesh{};
    mesh.numSubmeshes = 1;
    mesh.submeshes[0].overrideFields = SubmeshOverride_EmissiveStrength | SubmeshOverride_StochasticTiling;
    mesh.submeshes[0].material.emissiveStrength = 4.0f;
    const MeshComponent decoded = streamComponentRoundTrip(ComponentType::MeshComponent, mesh);
    ASSERT_EQ(decoded.numSubmeshes, 1u);
    EXPECT_EQ(decoded.submeshes[0].overrideFields, (uint64_t)(SubmeshOverride_EmissiveStrength | SubmeshOverride_StochasticTiling))
        << "bit 32 and up survive the save";
    EXPECT_FLOAT_EQ(decoded.submeshes[0].material.emissiveStrength, 4.0f);
    EXPECT_NO_ENGINE_ERRORS();
}

// an asset effect: its path and GUID, and the inline effect left as it was
TEST(StreamComponent, ParticleSystemComponentAssetReEncodesIdentically){
    ParticleSystemComponent component{};
    component.effect.set("fx/fire.particles", Guid(1, 2));
    streamComponentExpectStable<ParticleSystemComponent>(component,
        [](const ParticleSystemComponent& c){ return reflect::encodeValue(ComponentType::ParticleSystemComponent, &c); },
        [](const YAML::Node& node){ return reflect::decodeValue<ParticleSystemComponent>(ComponentType::ParticleSystemComponent, node); });
    EXPECT_NO_ENGINE_ERRORS();
}

// S20's components through their tables: every field read back with its value
TEST(StreamComponent, ParticleSystemFieldsRoundTrip){
    ParticleSystemComponent inlineSystem{};
    inlineSystem.inlineEffect.duration = 4.5f;
    inlineSystem.inlineEffect.emission.rateOverTime = particles::MinMaxCurve::twoConstants(3.0f, 9.0f);
    inlineSystem.playOnAwake = false;
    inlineSystem.seed = 42;
    inlineSystem.playbackSpeed = 1.5f;
    inlineSystem.exposedValues.push_back({"Intensity", Vector4(2.0f, 0.5f, 0.0f, 1.0f)});
    inlineSystem.collisionPlanes = {7, 9};
    ParticleSystemComponent decoded = streamComponentRoundTrip(ComponentType::ParticleSystemComponent, inlineSystem);
    EXPECT_TRUE(decoded.effect.empty());
    EXPECT_FLOAT_EQ(decoded.inlineEffect.duration, 4.5f);
    EXPECT_EQ(particles::ParticleEffectCodec::write(decoded.inlineEffect), particles::ParticleEffectCodec::write(inlineSystem.inlineEffect));
    EXPECT_FALSE(decoded.playOnAwake);
    EXPECT_EQ(decoded.seed, 42u);
    EXPECT_FLOAT_EQ(decoded.playbackSpeed, 1.5f);
    ASSERT_EQ(decoded.exposedValues.size(), 1u);
    EXPECT_EQ(decoded.exposedValues[0], inlineSystem.exposedValues[0]);
    EXPECT_EQ(decoded.collisionPlanes, (std::vector<Entity>{7, 9}));

    ParticleSystemComponent assetSystem{};
    assetSystem.effect.set("fx/smoke.particles", Guid(3, 4));
    assetSystem.enabled = false;
    decoded = streamComponentRoundTrip(ComponentType::ParticleSystemComponent, assetSystem);
    EXPECT_EQ(decoded.effect.path, "fx/smoke.particles");
    EXPECT_EQ(decoded.effect.guid, Guid(3, 4));
    EXPECT_FALSE(decoded.enabled);
    EXPECT_NO_ENGINE_ERRORS();
}

// (docs/specs/particle-limits-paths-skinned-shape.md R28, AC13) the Path and the Skinned Mesh
// Renderer: written only when set (an old scene reads and writes as it was), read back; absent
// over a component that had them is their default again
TEST(StreamComponent, ParticleSystemBindings){
    ParticleSystemComponent plain{};
    const YAML::Node plainNode = reflect::encodeValue(ComponentType::ParticleSystemComponent, &plain);
    EXPECT_FALSE(plainNode["path"]) << "Authored: not written";
    EXPECT_FALSE(plainNode["skinnedMeshRenderer"]);

    ParticleSystemComponent bound{};
    bound.path.mode = VisualEffectPathMode::Endpoints;
    bound.path.fromObject = 7;
    bound.path.from = Vector3(0.0f, 1.0f, 0.0f);
    bound.path.to = Vector3(4.0f, 5.0f, 6.0f);
    bound.skinnedMeshRenderer = 9;
    ParticleSystemComponent decoded = streamComponentRoundTrip(ComponentType::ParticleSystemComponent, bound);
    EXPECT_EQ(decoded.path, bound.path);
    EXPECT_EQ(decoded.skinnedMeshRenderer, Entity(9));

    ParticleSystemComponent spline{};
    spline.path.mode = VisualEffectPathMode::Spline;
    spline.path.spline = 11;
    decoded = streamComponentRoundTrip(ComponentType::ParticleSystemComponent, spline);
    EXPECT_EQ(decoded.path, spline.path);

    // the old component decoded over: absent keys are the defaults again
    const ParticleSystemComponent over = Stream::decodeParticleSystemComponent(plainNode, &bound);
    EXPECT_EQ(over.path, VisualEffectPathBinding());
    EXPECT_EQ(over.skinnedMeshRenderer, NULL_ENTITY);
    EXPECT_NO_ENGINE_ERRORS();
}

// (ui-scaling-text) the GameObject's Unscaled Time: written only when on (a file from before it
// reads and writes as it was), read back; absent over a component that had it is off
TEST(StreamComponent, ParticleSystemUnscaledTimeOnlyWhenOn){
    ParticleSystemComponent plain{};
    const YAML::Node plainNode = reflect::encodeValue(ComponentType::ParticleSystemComponent, &plain);
    EXPECT_FALSE(plainNode["useUnscaledTime"]) << "off: not written";

    ParticleSystemComponent unscaled{};
    unscaled.useUnscaledTime = true;
    const YAML::Node node = reflect::encodeValue(ComponentType::ParticleSystemComponent, &unscaled);
    ASSERT_TRUE(node["useUnscaledTime"]);
    EXPECT_TRUE(node["useUnscaledTime"].as<bool>());
    EXPECT_TRUE(streamComponentRoundTrip(ComponentType::ParticleSystemComponent, unscaled).useUnscaledTime);

    // the old component decoded over: an absent key is off again
    const ParticleSystemComponent over = Stream::decodeParticleSystemComponent(plainNode, &unscaled);
    EXPECT_FALSE(over.useUnscaledTime);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a scene of one GameObject, Explosion, whose system holds `effect` inline
    std::string streamComponentEffectScene(const std::string& effect){
        return "formatVersion: 1\nid: 79\nname: Fx\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\n"
               "entities:\n  - type: Entity\n    entity: 1001\n    name: Explosion\n    components:\n      transform:\n        position: [0, 0, 0]\n"
               "      particlesystem:\n        inlineEffect: '" + effect + "'\n";
    }

}

// #1102: an inline effect stored with a Start Lifetime under 0.001 s (Unity's 0.0001) reads
// raised, with one warning naming its GameObject and the file and line, where it used to not read
// at all (the console said only "main.startLifetime", and the two that failed were looked for in
// the wrong scene)
TEST(StreamComponent, ParticleSystemInlineEffectRaisedLifetimeNamesTheGameObject){
    if (!Out::memorySinkId()) Out::startLogging();
    auto logsSince = [](uint64_t cursor, LogType type){
        std::vector<std::string> lines;
        for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(cursor)){
            if (entry.type == type && entry.message.find("inline particle effect") != std::string::npos) lines.push_back(entry.message);
        }
        return lines;
    };

    uint64_t cursor = Out::lastLogId();
    jasperengine::editor::test::DecodedScene raised = jasperengine::editor::test::decodeSceneText(streamComponentEffectScene(
        R"({"version": 1, "modules": [{"type": "main", "startLifetime": {"mode": "twoConstants", "constant": 0.0001, "constantMax": 2}}]})"));
    ASSERT_TRUE(raised.scene);
    const ParticleSystemComponent* system = raised.scene->scene->findComponent<ParticleSystemComponent>(1001);
    ASSERT_NE(system, nullptr);
    EXPECT_FLOAT_EQ(system->inlineEffect.main.startLifetime.constant, 0.001f) << "read, raised";
    EXPECT_FLOAT_EQ(system->inlineEffect.main.startLifetime.constantMax, 2.0f);
    std::vector<std::string> warnings = logsSince(cursor, LogType::Warning);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].rfind("The inline particle effect of \"Explosion\" (test.scene:", 0), 0u) << warnings[0];
    EXPECT_NE(warnings[0].find("): main.startLifetime: must be within 0.001 and 100000; "
                               "found Random Between Two Constants 0.0001 to 2; read as Random Between Two Constants 0.001 to 2"), std::string::npos)
        << warnings[0];
    EXPECT_TRUE(logsSince(cursor, LogType::Error).empty());
}

// #1102: an inline effect that does not read is named by the load report (GameObject, file and
// line), and kept: a save writes it back as authored, not the default effect the component then
// holds (the next save used to lose it)
TEST(StreamComponent, ParticleSystemInlineEffectThatDoesNotReadIsKeptOnSave){
    const std::string brokenEffect =
        R"({"version": 1, "modules": [{"type": "main", "startSize": {"mode": "twoConstants", "constant": -1, "constantMax": 2}}]})";
    jasperengine::editor::test::DecodedScene broken = jasperengine::editor::test::decodeSceneText(streamComponentEffectScene(brokenEffect));
    ASSERT_TRUE(broken.scene);
    const YAML::Node saved = YAML::Load(jasperengine::editor::test::encodeSceneText(broken));
    YAML::Node savedSystem;
    for (const YAML::Node& entity : saved["entities"]) {
        if (entity["name"] && entity["name"].as<std::string>() == "Explosion") savedSystem = entity["components"]["particlesystem"];
    }
    ASSERT_TRUE(savedSystem && savedSystem["inlineEffect"]) << jasperengine::editor::test::encodeSceneText(broken);
    EXPECT_EQ(savedSystem["inlineEffect"].as<std::string>(), brokenEffect) << "written back as authored";

    const LoadIssue* issue = nullptr;
    for (const LoadIssue& each : broken.report.issues) {
        if (each.field == "inlineEffect") issue = &each;
    }
    ASSERT_NE(issue, nullptr) << "the load report says it";
    EXPECT_EQ(issue->fate, LoadIssueFate::Preserved);
    EXPECT_EQ(issue->entityPath, "Explosion");
    EXPECT_GT(issue->line, 0);
    EXPECT_TRUE(issue->value.empty()) << "the reason, not the whole effect's text";
    const std::string line = issue->consoleLine();
    EXPECT_NE(line.find("test.scene:"), std::string::npos) << line;
    EXPECT_NE(line.find("main.startSize: must be within 0 and "), std::string::npos) << line;
    EXPECT_NE(line.find("; found Random Between Two Constants -1 to 2"), std::string::npos) << line;
    EXPECT_NE(line.find("(in Explosion)"), std::string::npos) << line;
}

// (runtime-core) an action's Start Offset and Random Start: written only away from their defaults
// (scenes from before them read and write as they were), read back, exported when set
TEST(StreamComponent, ActionStartOffsetRoundTripsAndOmitsDefaults){
    ActionComponent plain{};
    const YAML::Node plainNode = reflect::encodeValue(ComponentType::ActionComponent, &plain);
    EXPECT_FALSE(plainNode["startOffset"]) << "the default is not written";
    EXPECT_FALSE(plainNode["randomStart"]);

    ActionComponent set{};
    set.startOffset = 0.35f;
    set.randomStart = true;
    set.phase = 0.2f;
    set.runs = 3;
    const YAML::Node node = reflect::encodeValue(ComponentType::ActionComponent, &set);
    ASSERT_TRUE(node["startOffset"]);
    EXPECT_FLOAT_EQ(node["startOffset"].as<float>(), 0.35f);
    EXPECT_TRUE(node["randomStart"].as<bool>());
    EXPECT_FALSE(node["phase"]) << "runtime state is not saved";
    const ActionComponent decoded = streamComponentRoundTrip(ComponentType::ActionComponent, set);
    EXPECT_FLOAT_EQ(decoded.startOffset, 0.35f);
    EXPECT_TRUE(decoded.randomStart);
    EXPECT_FLOAT_EQ(decoded.phase, 0.0f);
    EXPECT_EQ(decoded.runs, 0u);

    // a file from before them (no keys) decodes to the defaults
    const ActionComponent old = reflect::decodeValue<ActionComponent>(ComponentType::ActionComponent, YAML::Load("speed: 2"));
    EXPECT_FLOAT_EQ(old.startOffset, 0.0f);
    EXPECT_FALSE(old.randomStart);

    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, ForceFieldFieldsRoundTrip){
    ForceFieldComponent field{};
    field.enabled = false;
    field.shape = ForceFieldShapeType::Cylinder;
    field.size = Vector3(2.0f, 3.0f, 4.0f);
    field.kind = ForceFieldKind::Turbulence;
    field.strength = -2.5f;
    field.direction = Vector3(0.0f, 1.0f, 0.0f);
    field.turbulence = 0.25f;
    field.pulseFrequency = 0.5f;
    field.frequency = 2.0f;
    field.falloff = Curve::linear(1.0f, 0.0f);
    field.layers = 0x5u;
    const ForceFieldComponent decoded = streamComponentRoundTrip(ComponentType::ForceFieldComponent, field);
    EXPECT_FALSE(decoded.enabled);
    EXPECT_EQ(decoded.shape, ForceFieldShapeType::Cylinder);
    EXPECT_EQ(decoded.size, Vector3(2.0f, 3.0f, 4.0f));
    EXPECT_EQ(decoded.kind, ForceFieldKind::Turbulence);
    EXPECT_FLOAT_EQ(decoded.strength, -2.5f);
    EXPECT_EQ(decoded.direction, Vector3(0.0f, 1.0f, 0.0f));
    EXPECT_FLOAT_EQ(decoded.turbulence, 0.25f);
    EXPECT_FLOAT_EQ(decoded.pulseFrequency, 0.5f);
    EXPECT_FLOAT_EQ(decoded.frequency, 2.0f);
    EXPECT_EQ(decoded.falloff, field.falloff);
    EXPECT_EQ(decoded.layers, 0x5u);
    EXPECT_NO_ENGINE_ERRORS();
}

// S22's components through their tables: every field read back with its value
TEST(StreamComponent, CharacterControllersRoundTrip){
    CharacterControllerComponent controller{};
    controller.enabled = false;
    controller.center = Vector3(0.0f, 1.0f, 0.0f);
    controller.height = 1.8f;
    controller.radius = 0.4f;
    controller.slopeLimit = 50.0f;
    controller.stepOffset = 0.25f;
    controller.skinWidth = 0.03f;
    controller.minMoveDistance = 0.002f;
    controller.mass = 90.0f;
    controller.pushStrength = 50.0f;
    controller.pushBodies = false;
    controller.movingPlatforms = false;
    controller.inheritPlatformYaw = false;
    controller.pushedByKinematics = true;
    controller.detectCollisions = false;
    controller.characterCollisions = false;
    controller.enhancedEdgeRemoval = true;
    controller.categoryBits = 2;
    controller.maskBits = 0x00FF;
    const CharacterControllerComponent decoded = streamComponentRoundTrip(ComponentType::CharacterControllerComponent, controller);
    EXPECT_FALSE(decoded.enabled);
    EXPECT_EQ(decoded.center, Vector3(0.0f, 1.0f, 0.0f));
    EXPECT_FLOAT_EQ(decoded.height, 1.8f);
    EXPECT_FLOAT_EQ(decoded.radius, 0.4f);
    EXPECT_FLOAT_EQ(decoded.slopeLimit, 50.0f);
    EXPECT_FLOAT_EQ(decoded.stepOffset, 0.25f);
    EXPECT_FLOAT_EQ(decoded.skinWidth, 0.03f);
    EXPECT_FLOAT_EQ(decoded.minMoveDistance, 0.002f);
    EXPECT_FLOAT_EQ(decoded.mass, 90.0f);
    EXPECT_FLOAT_EQ(decoded.pushStrength, 50.0f);
    EXPECT_FALSE(decoded.pushBodies);
    EXPECT_FALSE(decoded.movingPlatforms);
    EXPECT_FALSE(decoded.inheritPlatformYaw);
    EXPECT_TRUE(decoded.pushedByKinematics);
    EXPECT_FALSE(decoded.detectCollisions);
    EXPECT_FALSE(decoded.characterCollisions);
    EXPECT_TRUE(decoded.enhancedEdgeRemoval);
    EXPECT_EQ(decoded.categoryBits, 2);
    EXPECT_EQ(decoded.maskBits, 0x00FF);

    CharacterController2DComponent controller2d{};
    controller2d.center = Vector2(3.0f, -2.0f);
    controller2d.height = 100.0f;
    controller2d.radius = 20.0f;
    controller2d.slopeLimit = 30.0f;
    controller2d.stepOffset = 10.0f;
    controller2d.skinWidth = 2.0f;
    controller2d.minMoveDistance = 0.1f;
    controller2d.pushStrength = 20.0f;
    controller2d.pushBodies = false;
    controller2d.movingPlatforms = false;
    controller2d.categoryBits = 8;
    controller2d.maskBits = 0x0F0F;
    const CharacterController2DComponent decoded2d = streamComponentRoundTrip(ComponentType::CharacterController2DComponent, controller2d);
    EXPECT_EQ(decoded2d.center, Vector2(3.0f, -2.0f));
    EXPECT_FLOAT_EQ(decoded2d.height, 100.0f);
    EXPECT_FLOAT_EQ(decoded2d.radius, 20.0f);
    EXPECT_FLOAT_EQ(decoded2d.slopeLimit, 30.0f);
    EXPECT_FLOAT_EQ(decoded2d.stepOffset, 10.0f);
    EXPECT_FLOAT_EQ(decoded2d.skinWidth, 2.0f);
    EXPECT_FLOAT_EQ(decoded2d.minMoveDistance, 0.1f);
    EXPECT_FLOAT_EQ(decoded2d.pushStrength, 20.0f);
    EXPECT_FALSE(decoded2d.pushBodies);
    EXPECT_FALSE(decoded2d.movingPlatforms);
    EXPECT_EQ(decoded2d.categoryBits, 8);
    EXPECT_EQ(decoded2d.maskBits, 0x0F0F);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, PhysicsVolumeFieldsRoundTrip){
    LaunchPadComponent pad{};
    pad.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    pad.speed = 18.0f;
    pad.targetOffset = Vector3(0.0f, 1.0f, 12.0f);
    pad.layers = 0x3;
    const LaunchPadComponent decodedPad = streamComponentRoundTrip(ComponentType::LaunchPadComponent, pad);
    EXPECT_EQ(decodedPad.mode, LaunchMode::FIXED_SPEED_LOW_ARC);
    EXPECT_FLOAT_EQ(decodedPad.speed, 18.0f);
    EXPECT_EQ(decodedPad.targetOffset, Vector3(0.0f, 1.0f, 12.0f));
    EXPECT_EQ(decodedPad.layers, 0x3u);
    AreaEffector2DComponent area{};
    area.forceAngle = 135.0f;
    area.forceTarget = EffectorForceTarget::COLLIDER;
    const AreaEffector2DComponent decodedArea = streamComponentRoundTrip(ComponentType::AreaEffector2DComponent, area);
    EXPECT_FLOAT_EQ(decodedArea.forceAngle, 135.0f);
    EXPECT_EQ(decodedArea.forceTarget, EffectorForceTarget::COLLIDER);

    // the controllers' opt-in, and their keys absent while off (old files stay as they were)
    CharacterControllerComponent controller{};
    controller.affectedByEffectors = true;
    EXPECT_TRUE(streamComponentRoundTrip(ComponentType::CharacterControllerComponent, controller).affectedByEffectors);
    const CharacterControllerComponent off{};
    const YAML::Node offNode = reflect::encodeValue(ComponentType::CharacterControllerComponent, &off);
    EXPECT_FALSE(offNode["affectedByEffectors"].IsDefined());
    CharacterController2DComponent controller2d{};
    controller2d.affectedByEffectors = true;
    controller2d.mass = 35.0f;
    const CharacterController2DComponent decoded2d = streamComponentRoundTrip(ComponentType::CharacterController2DComponent, controller2d);
    EXPECT_TRUE(decoded2d.affectedByEffectors);
    EXPECT_FLOAT_EQ(decoded2d.mass, 35.0f);
    const CharacterController2DComponent default2d{};
    const YAML::Node off2d = reflect::encodeValue(ComponentType::CharacterController2DComponent, &default2d);
    EXPECT_FALSE(off2d["mass"].IsDefined());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, PerPartPhysicsMaterialsRoundTrip){
    RigidbodyComponent body{};
    body.colliders.resize(2);
    body.colliders[0].type = Collider3DType::MESH;
    body.colliders[0].source = Collider3DSource::ENTITY_MESH;
    body.colliders[0].physicsMaterials = {"", "physics/Rubber.physicsmaterial"};
    const RigidbodyComponent decoded = streamComponentRoundTrip(ComponentType::RigidbodyComponent, body);
    ASSERT_EQ(decoded.colliders.size(), 2u);
    ASSERT_EQ(decoded.colliders[0].physicsMaterials.size(), 2u);
    EXPECT_EQ(decoded.colliders[0].physicsMaterials[0], "");
    EXPECT_EQ(decoded.colliders[0].physicsMaterials[1], "physics/Rubber.physicsmaterial");
    EXPECT_TRUE(decoded.colliders[1].physicsMaterials.empty()) << "an empty list stays empty: the collider's material";

    TerrainComponent terrain{};
    terrain.surfaceLayers.resize(2);
    terrain.surfaceLayers[1].physicsMaterial = "physics/Grass.physicsmaterial";
    const TerrainComponent decodedTerrain = streamComponentRoundTrip(ComponentType::TerrainComponent, terrain);
    ASSERT_GE(decodedTerrain.surfaceLayers.size(), 2u);
    EXPECT_EQ(decodedTerrain.surfaceLayers[0].physicsMaterial, "");
    EXPECT_EQ(decodedTerrain.surfaceLayers[1].physicsMaterial, "physics/Grass.physicsmaterial");
    // an old layer without the key reads as none, and a layer without one writes no key
    const YAML::Node layerNode = Stream::encodeTerrainSurfaceLayer(TerrainSurfaceLayer{});
    EXPECT_FALSE(layerNode["physicsMaterial"].IsDefined());
    EXPECT_EQ(Stream::decodeTerrainSurfaceLayer(layerNode).physicsMaterial, "");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, WaterVolumeAndBuoyancyRoundTrip){
    WaterVolumeComponent volume{};
    volume.enabled = false;
    volume.size = Vector3(20.0f, 3.0f, 8.0f);
    volume.surfaceOffset = 0.5f;
    volume.infinite = true;
    volume.density = 1025.0f;
    volume.flow = Vector3(0.5f, 0.0f, -1.0f);
    volume.linearDrag = 2.0f;
    volume.angularDrag = 0.25f;
    volume.waves = WaterVolumeWaves::NONE;
    const WaterVolumeComponent decodedVolume = streamComponentRoundTrip(ComponentType::WaterVolumeComponent, volume);
    EXPECT_FALSE(decodedVolume.enabled);
    EXPECT_EQ(decodedVolume.size, Vector3(20.0f, 3.0f, 8.0f));
    EXPECT_FLOAT_EQ(decodedVolume.surfaceOffset, 0.5f);
    EXPECT_TRUE(decodedVolume.infinite);
    EXPECT_FLOAT_EQ(decodedVolume.density, 1025.0f);
    EXPECT_EQ(decodedVolume.flow, Vector3(0.5f, 0.0f, -1.0f));
    EXPECT_FLOAT_EQ(decodedVolume.linearDrag, 2.0f);
    EXPECT_FLOAT_EQ(decodedVolume.angularDrag, 0.25f);
    EXPECT_EQ(decodedVolume.waves, WaterVolumeWaves::NONE);

    BuoyancyComponent buoyancy{};
    buoyancy.enabled = false;
    buoyancy.columns = BuoyancyColumns::CUSTOM;
    buoyancy.customPoints = {Vector3(-0.5f, -0.5f, 0.0f), Vector3(0.5f, -0.5f, 0.0f), Vector3(0.0f, -0.5f, 1.0f)};
    buoyancy.volumeScale = 1.2f;
    buoyancy.dragScale = 0.5f;
    const BuoyancyComponent decodedBuoyancy = streamComponentRoundTrip(ComponentType::BuoyancyComponent, buoyancy);
    EXPECT_FALSE(decodedBuoyancy.enabled);
    EXPECT_EQ(decodedBuoyancy.columns, BuoyancyColumns::CUSTOM);
    EXPECT_EQ(decodedBuoyancy.customPoints, buoyancy.customPoints);
    EXPECT_FLOAT_EQ(decodedBuoyancy.volumeScale, 1.2f);
    EXPECT_FLOAT_EQ(decodedBuoyancy.dragScale, 0.5f);
    EXPECT_NO_ENGINE_ERRORS();
}

// prefab Apply/Revert copy one property between instances: a value no type branch names (the
// Buoyancy's customPoints) is copied by its table's ops
TEST(StreamComponent, CopyPropertyValueCopiesTableValues){
    Scene source;
    Scene target;
    const Entity from = source.createEntity();
    const Entity to = target.createEntity();
    BuoyancyComponent buoyancy{};
    buoyancy.customPoints = {Vector3(1.0f, 2.0f, 3.0f), Vector3(4.0f, 5.0f, 6.0f)};
    source.addComponent<BuoyancyComponent>(from, buoyancy);
    target.addComponent<BuoyancyComponent>(to, BuoyancyComponent{});
    Catalog::copyPropertyValue(&source, from, &target, to, ComponentType::BuoyancyComponent, "customPoints");
    EXPECT_EQ(target.getComponent<BuoyancyComponent>(to).customPoints, buoyancy.customPoints);
    EXPECT_NO_ENGINE_ERRORS();
}

// T3 AC42: every field of R49 round-trips, and a terrain at its defaults writes none of them
TEST(StreamComponent, TerrainMaterialsRoundTrip){
    TerrainComponent terrain{};
    terrain.surfaceLayers.resize(1);
    terrain.surfaceLayers[0].cliffProjection = TerrainCliffProjection::FLAT_ONLY;
    terrain.quality = TerrainQualitySetting::MEDIUM;
    terrain.limitLayersPerPixel = true;
    terrain.offscreenShadows = TerrainOffscreenShadows::OFF;
    terrain.macroMode = TerrainMacroMode::BASE_MAP;
    terrain.macroScale = 12.0f;
    terrain.macroStrength = 0.5f;
    terrain.macroTintA = Vector3(0.1f, 0.2f, 0.3f);
    terrain.macroTintB = Vector3(0.4f, 0.5f, 0.6f);
    terrain.macroSlopeFade = 0.1f;
    terrain.resampleEnabled = true;
    terrain.resampleNear = 5.0f;
    terrain.resampleFar = 50.0f;
    terrain.resampleReduction = 0.5f;
    terrain.heightBlendSharpness = 0.7f;
    terrain.macroNormal = true;
    terrain.holeMapHolds = 3;
    const TerrainComponent decoded = streamComponentRoundTrip(ComponentType::TerrainComponent, terrain);
    EXPECT_EQ(decoded.surfaceLayers[0].cliffProjection, TerrainCliffProjection::FLAT_ONLY);
    EXPECT_EQ(decoded.quality, TerrainQualitySetting::MEDIUM);
    EXPECT_TRUE(decoded.limitLayersPerPixel);
    EXPECT_EQ(decoded.offscreenShadows, TerrainOffscreenShadows::OFF);
    EXPECT_EQ(decoded.macroMode, TerrainMacroMode::BASE_MAP);
    EXPECT_FLOAT_EQ(decoded.macroScale, 12.0f);
    EXPECT_FLOAT_EQ(decoded.macroStrength, 0.5f);
    EXPECT_EQ(decoded.macroTintA, Vector3(0.1f, 0.2f, 0.3f));
    EXPECT_EQ(decoded.macroTintB, Vector3(0.4f, 0.5f, 0.6f));
    EXPECT_FLOAT_EQ(decoded.macroSlopeFade, 0.1f);
    EXPECT_TRUE(decoded.resampleEnabled);
    EXPECT_FLOAT_EQ(decoded.resampleNear, 5.0f);
    EXPECT_FLOAT_EQ(decoded.resampleFar, 50.0f);
    EXPECT_FLOAT_EQ(decoded.resampleReduction, 0.5f);
    EXPECT_FLOAT_EQ(decoded.heightBlendSharpness, 0.7f);
    EXPECT_TRUE(decoded.macroNormal);
    EXPECT_EQ(decoded.holeMapHolds, 0) << "a hold is not saved";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, OldTerrainResavesIdentical){
    TerrainComponent terrain{};
    terrain.surfaceLayers.resize(1);
    const YAML::Node node = Stream::encodeTerrainComponent(terrain);
    for (const char* key : {"quality", "limitLayersPerPixel", "offscreenShadows", "macroMode", "macroScale", "macroStrength", "macroTintA",
                            "macroTintB", "macroSlopeFade", "resampleEnabled", "resampleNear", "resampleFar", "resampleReduction",
                            "heightBlendSharpness", "macroNormal", "holeMap"}){
        EXPECT_FALSE(node[key]) << key << " written at its default";
    }
    EXPECT_FALSE(node["surfaceLayers"][0]["cliffProjection"]);
}

// S106 R137: a Script component saved before property attributes and the enum type re-saves byte
// for byte (the attributes are read from the script, never stored)
TEST(StreamComponent, ScriptPropertiesSavedBeforeAttributesResaveIdentical){
    const char* saved = R"(scripts:
  - type: lua
    path: Arena.lua
    className: Arena
    enabled: true
    properties:
      - name: duration
        displayName: Duration (frames)
        type: Int
        value: 180
        defaultValue: 180
      - name: push
        displayName: Push (m/s per step)
        type: Float
        value: 0.12
        defaultValue: 0.12
      - name: cloud
        displayName: Cloud
        type: EntityReference
        ptrTypeName: Sprite
        value: 1006
        defaultValue: 0
)";
    const YAML::Node node = YAML::Load(saved);
    ScriptComponent decoded = reflect::decodeValue<ScriptComponent>(ComponentType::ScriptComponent, node);
    // what a refresh from a script that declares a range and a tooltip gives the record: nothing stored
    ASSERT_EQ(decoded.scripts.size(), 1u);
    ASSERT_EQ(decoded.scripts[0].properties.size(), 3u);
    decoded.scripts[0].properties[0].attributes.hasMin = true;
    decoded.scripts[0].properties[0].attributes.min = 1;
    decoded.scripts[0].properties[0].attributes.tooltip = "Frames the round lasts";
    decoded.scripts[0].properties[2].attributes.required = true;
    EXPECT_EQ(YAML::Dump(reflect::encodeValue(ComponentType::ScriptComponent, &decoded)), YAML::Dump(node));
    EXPECT_NO_ENGINE_ERRORS();
}

// S106 R44, R137: an enum property is stored as type Enum with its name as a string, a list of them
// with elementType Enum
TEST(StreamComponent, ScriptEnumPropertiesRoundTrip){
    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    entry.path = AssetRef("Enemy.lua");
    entry.className = "Enemy";
    entry.enabled = true;
    ScriptProperty kind;
    kind.name = "kind";
    kind.displayName = "Kind";
    kind.type = ScriptPropertyType::Enum;
    kind.value = std::string("Wizard");
    kind.defaultValue = std::string("Grunt");
    kind.attributes.enumOptions = {ScriptEnumOption{"Grunt"}, ScriptEnumOption{"Archer"}};
    kind.attributes.tooltip = "never stored";
    ScriptProperty drops;
    drops.name = "drops";
    drops.displayName = "Drops";
    drops.type = ScriptPropertyType::List;
    drops.elementType = ScriptPropertyType::Enum;
    drops.value = ScriptPropertyList{{std::string("Key"), std::string("Gem")}};
    drops.defaultValue = ScriptPropertyList{};
    entry.properties = {kind, drops};
    ScriptComponent component;
    component.scripts = {entry};

    const YAML::Node node = reflect::encodeValue(ComponentType::ScriptComponent, &component);
    const std::string text = YAML::Dump(node);
    EXPECT_NE(text.find("type: Enum"), std::string::npos) << text;
    EXPECT_NE(text.find("elementType: Enum"), std::string::npos) << text;
    EXPECT_NE(text.find("value: Wizard"), std::string::npos) << "a name the list lacks is kept: " << text;
    EXPECT_EQ(text.find("never stored"), std::string::npos) << text;
    EXPECT_EQ(text.find("Archer"), std::string::npos) << "the names are the script's: " << text;

    const ScriptComponent decoded = reflect::decodeValue<ScriptComponent>(ComponentType::ScriptComponent, YAML::Load(text));
    ASSERT_EQ(decoded.scripts.size(), 1u);
    ASSERT_EQ(decoded.scripts[0].properties.size(), 2u);
    EXPECT_EQ(decoded.scripts[0].properties[0].type, ScriptPropertyType::Enum);
    EXPECT_EQ(std::get<std::string>(decoded.scripts[0].properties[0].value), "Wizard");
    EXPECT_EQ(std::get<std::string>(decoded.scripts[0].properties[0].defaultValue), "Grunt");
    EXPECT_EQ(decoded.scripts[0].properties[1].elementType, ScriptPropertyType::Enum);
    EXPECT_EQ(std::get<ScriptPropertyList>(decoded.scripts[0].properties[1].value), std::get<ScriptPropertyList>(drops.value));
    EXPECT_EQ(YAML::Dump(reflect::encodeValue(ComponentType::ScriptComponent, &decoded)), text);
    EXPECT_NO_ENGINE_ERRORS();
}

// S106 AC28 (R133, R135): the Tile Rules fields of a Tilemap Layer round-trip in the §6.3 shape
// (asset reference with its GUID, Value Source as a GameObject id, baked tiles per chunk) and of a
// collider (source values); a layer and a collider saved under S50 re-save byte for byte (every
// new field left out at its default)
TEST(StreamComponent, TilemapRuleFieldsRoundTripAndS50LayersResaveIdentical){
    TilemapLayerComponent layer;
    layer.tileset = AssetRef("tiles/cave.tileset");
    layer.tileRules = AssetRef("tiles/cave.tilerules", Guid::parse("0d5bb8bd3d2c4c559a641c9e0b8f2a11"));
    layer.ruleLayer = "Walls";
    layer.valueSource = 14;
    layer.enabledGroups = {"Plants"};
    layer.seed = 7;
    TileEntry entry;
    entry.value = makeCellValue(5, TILE_FLIP_X);
    entry.order = 1;
    entry.offsetX = -3;
    entry.offsetY = 4;
    entry.alpha = 128;
    const TileEntry entries[] = {entry};
    layer.bakedTiles.edit().replaceAt(CellCoord{-2, 3}, entries);
    const YAML::Node node = reflect::encodeValue(ComponentType::TilemapLayerComponent, &layer);
    EXPECT_EQ(node["tileRules"].as<std::string>(), "tiles/cave.tilerules");
    EXPECT_EQ(node["tileRulesGuid"].as<std::string>(), "0d5bb8bd3d2c4c559a641c9e0b8f2a11");
    EXPECT_EQ(node["ruleLayer"].as<std::string>(), "Walls");
    EXPECT_EQ(node["valueSource"].as<unsigned int>(), 14u);
    EXPECT_EQ(node["enabledGroups"][0].as<std::string>(), "Plants");
    EXPECT_FALSE(node["runtimeRules"]) << "false is the default";
    ASSERT_TRUE(node["bakedTiles"].IsMap());
    EXPECT_TRUE(node["bakedTiles"]["-1,0"]) << "R135: keyed by chunk (32-cell chunks)";
    EXPECT_FALSE(node["valueTable"]) << "R138: never in a scene file";
    TilemapLayerComponent decoded = reflect::decodeValue<TilemapLayerComponent>(ComponentType::TilemapLayerComponent, node);
    EXPECT_EQ(decoded.tileRules, layer.tileRules);
    EXPECT_EQ(decoded.ruleLayer, "Walls");
    EXPECT_EQ(decoded.valueSource, (Entity)14);
    EXPECT_EQ(decoded.enabledGroups, layer.enabledGroups);
    ASSERT_EQ(decoded.bakedTiles.read().at(CellCoord{-2, 3}).size(), 1u);
    EXPECT_EQ(decoded.bakedTiles.read().at(CellCoord{-2, 3})[0].offsetX, -3);
    EXPECT_EQ(decoded.bakedTiles.read().at(CellCoord{-2, 3})[0].alpha, 128);
    EXPECT_TRUE(decoded.bakedTiles == layer.bakedTiles);
    EXPECT_EQ(YAML::Dump(reflect::encodeValue(ComponentType::TilemapLayerComponent, &decoded)), YAML::Dump(node));
    TilemapLayerComponent values;
    values.tileRules = AssetRef("tiles/cave.tilerules");
    values.runtimeRules = true;
    const YAML::Node valuesNode = reflect::encodeValue(ComponentType::TilemapLayerComponent, &values);
    EXPECT_TRUE(valuesNode["runtimeRules"].as<bool>());
    EXPECT_TRUE(reflect::decodeValue<TilemapLayerComponent>(ComponentType::TilemapLayerComponent, valuesNode).runtimeRules);

    TilemapCollider2DComponent collider;
    collider.source = TileColliderSource::Values;
    const YAML::Node colliderNode = reflect::encodeValue(ComponentType::TilemapCollider2DComponent, &collider);
    EXPECT_EQ(colliderNode["source"].as<std::string>(), "values");
    EXPECT_EQ(reflect::decodeValue<TilemapCollider2DComponent>(ComponentType::TilemapCollider2DComponent, colliderNode).source, TileColliderSource::Values);

    // S50's shape (tools/fixtures/reflection-parity/AllComponents.scene), with a tileset
    const char* s50Layer = R"(version: 1
enabled: false
tileset: tiles/forest.tileset
tilesetGuid: 6f1c7b0e1a2b4c3d8e9f0a1b2c3d4e5f
tint: [0.5, 0.6, 0.7, 0.8]
mode: individual
chunkSize: 32
tileAnchor: [0.5, 0.25]
animationSpeed: 2.5
dualGrid: true
seed: 9
gpuResidency: always
chunks:
  "-1,2": "BYAIAQAAAA=="
)";
    const YAML::Node oldLayer = YAML::Load(s50Layer);
    const TilemapLayerComponent s50 = reflect::decodeValue<TilemapLayerComponent>(ComponentType::TilemapLayerComponent, oldLayer);
    EXPECT_EQ(YAML::Dump(reflect::encodeValue(ComponentType::TilemapLayerComponent, &s50)), YAML::Dump(oldLayer));
    const char* s50Collider = R"(enabled: false
source: terrain
solidTerrains:
  - Water
  - Lava
geometry: polygons
merge: false
offset: [1.5, 2.5]
friction: 0.25
restitution: 0.5
categoryBits: 2
maskBits: 4
groupIndex: -3
contactEvents: false
sensorEvents: true
enableHitEvents: true
)";
    const YAML::Node oldCollider = YAML::Load(s50Collider);
    const TilemapCollider2DComponent s50c = reflect::decodeValue<TilemapCollider2DComponent>(ComponentType::TilemapCollider2DComponent, oldCollider);
    EXPECT_EQ(YAML::Dump(reflect::encodeValue(ComponentType::TilemapCollider2DComponent, &s50c)), YAML::Dump(oldCollider));
    EXPECT_NO_ENGINE_ERRORS();
}

// S106 AC28 (R136): a layer whose .tilerules is missing keeps its values and fields, re-saves them,
// and the load report says what waits for it
TEST(StreamComponent, TilemapMissingTileRulesKeepsValuesAndReports){
    TileCells plane(8);
    plane.setTerrainValue(CellCoord{1, 1}, 2);
    plane.setTerrainValue(CellCoord{2, 1}, 2);
    const std::string chunk = plane.encodeChunk(ChunkCoord{0, 0});
    const std::string text = "formatVersion: 1\nid: 78\nname: Values\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_2d\nmainCamera: 0\n"
                             "entities:\n  - type: Entity\n    entity: 1001\n    name: Logic\n    components:\n      transform:\n        position: [0, 0, 0]\n"
                             "      tilemaplayer:\n        version: 1\n        tileRules: missing/cave.tilerules\n        runtimeRules: true\n"
                             "        chunks:\n          \"0,0\": \"" + chunk + "\"\n";
    jasperengine::editor::test::DecodedScene decoded = jasperengine::editor::test::decodeSceneText(text);
    ASSERT_TRUE(decoded.scene);
    const TilemapLayerComponent* layer = decoded.scene->scene->findComponent<TilemapLayerComponent>(1001);
    ASSERT_NE(layer, nullptr);
    EXPECT_EQ(layer->cells.read().getTerrainValue(CellCoord{2, 1}), 2) << "the values stay";
    EXPECT_TRUE(layer->runtimeRules);
    const LoadIssue* issue = nullptr;
    for (const LoadIssue& each : decoded.report.issues)
        if (each.field == "tileRules") issue = &each;
    ASSERT_NE(issue, nullptr);
    EXPECT_EQ(issue->fate, LoadIssueFate::Info);
    EXPECT_NE(issue->message.find("tile_rules_missing"), std::string::npos) << issue->message;
    EXPECT_NE(issue->message.find("2 values"), std::string::npos) << issue->message;
    EXPECT_EQ(issue->value, "missing/cave.tilerules");
    const std::string saved = jasperengine::editor::test::encodeSceneText(decoded);
    EXPECT_NE(saved.find("missing/cave.tilerules"), std::string::npos);
    EXPECT_NE(saved.find(chunk), std::string::npos) << "the values are saved as they are";
}

TEST(StreamComponent, LevelComponentsReadTheSpecsSceneData){
    const LevelComponent level = reflect::decodeValue<LevelComponent>(ComponentType::LevelComponent,
        YAML::Load("size: [640, 352]\ndepth: 1\ncolor: [0.37, 0.63, 0.31, 1]"));
    EXPECT_EQ(level.size, Vector2(640, 352));
    EXPECT_EQ(level.depth, 1);
    EXPECT_EQ(level.color, Vector4(0.37f, 0.63f, 0.31f, 1.0f));

    const LevelWorldComponent world = reflect::decodeValue<LevelWorldComponent>(ComponentType::LevelWorldComponent,
        YAML::Load("layout: grid\ncellSize: [320, 176]\nspacing: 0\nstreaming: neighbours\nneighbourSteps: 1\nfocus: [21]\nconfineCamera: true"));
    EXPECT_EQ(world.layout, LevelLayout::Grid);
    EXPECT_EQ(world.cellSize, Vector2(320, 176));
    EXPECT_EQ(world.streaming, LevelStreaming::Neighbours);
    EXPECT_EQ(world.neighbourSteps, 1);
    EXPECT_EQ(world.focus, (std::vector<Entity>{21}));
    EXPECT_TRUE(world.confineCamera);
    for (const char* token : {"free", "horizontal", "vertical"}) {
        const LevelWorldComponent other = reflect::decodeValue<LevelWorldComponent>(ComponentType::LevelWorldComponent, YAML::Load(std::string("layout: ") + token));
        EXPECT_NE(other.layout, LevelLayout::Grid) << token;
    }

    const ObjectLayerComponent objects = reflect::decodeValue<ObjectLayerComponent>(ComponentType::ObjectLayerComponent, YAML::Load("snap: cellcorner"));
    EXPECT_EQ(objects.snap, ObjectSnap::CellCorner);

    const MapImportComponent mapImport = reflect::decodeValue<MapImportComponent>(ComponentType::MapImportComponent,
        YAML::Load("source: maps/world.ldtk\nlinked: true\nautoLayers: baked\nids: [{id: \"a2c50d10-66b0-11ec-9cd7-c7e2a8a6e1b3\", entity: 14}]"));
    EXPECT_EQ(mapImport.source.path, "maps/world.ldtk");
    EXPECT_TRUE(mapImport.linked);
    EXPECT_EQ(mapImport.autoLayers, MapAutoLayers::Baked);
    ASSERT_EQ(mapImport.ids.size(), 1u);
    EXPECT_EQ(mapImport.ids[0].id, "a2c50d10-66b0-11ec-9cd7-c7e2a8a6e1b3");
    EXPECT_EQ(mapImport.ids[0].entity, 14u);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST(StreamComponent, LevelComponentsAtTheirDefaultsReadBack){
    // a component written by an older or newer build without a field reads the default (R133)
    const LevelWorldComponent world = reflect::decodeValue<LevelWorldComponent>(ComponentType::LevelWorldComponent, YAML::Load("{}"));
    EXPECT_EQ(world.layout, LevelLayout::Free);
    EXPECT_EQ(world.streaming, LevelStreaming::Off);
    EXPECT_EQ(world.neighbourSteps, 1);
    EXPECT_TRUE(world.focus.empty());
    const MapImportComponent mapImport = reflect::decodeValue<MapImportComponent>(ComponentType::MapImportComponent, YAML::Load("{}"));
    EXPECT_FALSE(mapImport.linked);
    EXPECT_EQ(mapImport.autoLayers, MapAutoLayers::Baked);
    EXPECT_FALSE(reflect::encodeValue(ComponentType::MapImportComponent, &mapImport)["source"]) << "no source written while it has none";
    EXPECT_NO_ENGINE_ERRORS();
}

// #1139: a Text's UI box is its glyphs' at the raster scale the view draws it at: not written (every
// load builds it again), and still read from a file an older editor wrote; any other UI keeps it
TEST(StreamComponent, ATextsUIBoxIsNotWrittenAndStillRead){
    UIComponent ui;
    ui.aabb = AABB(1, 2, 0, 510.41663f, 56.874996f, 0);
    EXPECT_FALSE(Stream::encodeUIComponent(ui, false, false, true)["aabb"]) << "a Text's";
    EXPECT_TRUE(Stream::encodeUIComponent(ui, false, false, false)["aabb"]) << "an Image's";
    const YAML::Node old = Stream::encodeUIComponent(ui, false, false, false);
    const UIComponent read = Stream::decodeUIComponent(old, nullptr, true);
    EXPECT_FLOAT_EQ(read.aabb.getMaximum().x, 510.41663f);
    EXPECT_NO_ENGINE_ERRORS();
}


// S107 R2, AC13: every Text Mesh field is optional. The defaults are not written, so a component
// saved before a field existed (or `textmesh: {}`) reads as the defaults. A non-default value of
// each field round-trips, and Sort Priority is clamped to -100..100 on load
TEST(StreamComponent, TextMeshRoundTrips){
    TextMeshComponent defaults{};
    const YAML::Node plain = reflect::encodeValue(ComponentType::TextMeshComponent, &defaults);
    for (const char* key : {"pixelsPerUnit", "width", "height", "sortPriority", "receiveFog"})
        EXPECT_FALSE(plain[key]) << key << ": the default is not written";

    const TextMeshComponent empty = reflect::decodeValue<TextMeshComponent>(ComponentType::TextMeshComponent, YAML::Load("{}"));
    EXPECT_TRUE(empty.enabled);
    EXPECT_FLOAT_EQ(empty.pixelsPerUnit, 100.0f);
    EXPECT_EQ(empty.width, 200u);
    EXPECT_EQ(empty.height, 50u);
    EXPECT_EQ(empty.sortPriority, 0);
    EXPECT_TRUE(empty.receiveFog);

    TextMeshComponent edited{};
    edited.enabled = false;
    edited.pixelsPerUnit = 50.0f;
    edited.width = 320;
    edited.height = 90;
    edited.sortPriority = -7;
    edited.receiveFog = false;
    const TextMeshComponent decoded = streamComponentRoundTrip(ComponentType::TextMeshComponent, edited);
    EXPECT_FALSE(decoded.enabled);
    EXPECT_FLOAT_EQ(decoded.pixelsPerUnit, 50.0f);
    EXPECT_EQ(decoded.width, 320u);
    EXPECT_EQ(decoded.height, 90u);
    EXPECT_EQ(decoded.sortPriority, -7);
    EXPECT_FALSE(decoded.receiveFog);

    const TextMeshComponent far = reflect::decodeValue<TextMeshComponent>(ComponentType::TextMeshComponent, YAML::Load("sortPriority: 500\n"));
    EXPECT_EQ(far.sortPriority, 100);
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace StreamComponentTest_cpp
