// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// The Lua wrapper classes over a GameObject by name (docs/mcp/guide/lua-api.md 1.2, 4): the one
// table getComponent, hasComponent, Scene.hasComponent, findObjectsOfType and the typed script
// references (pushEntityHandleByType) read. Each entry sits under the guard of its class's
// registration; LuaHierarchy.EveryWrapperClassIsAComponentType fails for a bound wrapper class
// missing here (#987: two hand-kept lists had drifted from the bound classes).

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"

#include "Export.h"
#include "Scene.h"
#include "dialogue/DialogueSwitch.h"

#include "object/EntityHandle.h"
#include "object/GameObject.h"
#include "object/AnimationPlayer.h"
#include "object/Animator.h"
#include "object/Bone.h"
#include "object/Camera.h"
#include "object/CameraFollow.h"
#include "object/CameraShaker.h"
#include "object/CapsuleShadowCaster.h"
#include "object/DecalProjector.h"
#include "object/FluidSimulation.h"
#include "object/HitStopExempt.h"
#include "object/Lattice.h"
#include "object/Light.h"
#include "object/Light2D.h"
#include "object/LineRenderer.h"
#include "object/Mesh.h"
#include "object/MeshPolygon.h"
#include "object/Mirror.h"
#include "object/Model.h"
#include "object/Outline.h"
#include "object/ParticleSystem.h"
#include "object/PixelPerfectCamera.h"
#include "object/Points.h"
#include "object/PoseAnimator.h"
#include "object/Primitive.h"
#include "object/ShadowCaster2D.h"
#include "object/SimulationCulling.h"
#include "object/SortingGroup.h"
#include "object/Sprite.h"
#include "object/SpriteBatch.h"
#include "object/SpriteSkin.h"
#include "object/SpringBones.h"
#include "object/Terrain.h"
#include "object/Tilemap.h"
#include "object/TitleArt.h"
#include "object/TrailRenderer.h"
#include "object/VertexAnimator.h"
#include "object/VertexColors.h"
#include "object/VideoPlayer.h"
#include "object/VisualEffect.h"
#include "object/environment/Fog.h"
#include "object/environment/FogZone.h"
#include "object/environment/LocalVolumetricFog.h"
#include "object/environment/PostProcessingVolume.h"
#include "object/environment/ReflectionProbe.h"
#include "object/environment/Skybox.h"
#include "object/environment/VolumetricClouds.h"
#include "object/environment/WaterExcluder.h"
#include "object/environment/WaterVolume.h"
#include "object/environment/WaterWake.h"
#include "object/level/LevelWorld.h"
#include "object/level/WorldLevel.h"
#include "object/navigation/NavGrid.h"
#include "object/navigation/NavMeshAgent.h"
#include "object/navigation/NavMeshLink.h"
#include "object/navigation/NavMeshModifier.h"
#include "object/navigation/NavMeshObstacle.h"
#include "object/navigation/NavMeshSurface.h"
#include "object/sound/AudioSource.h"
#include "object/spline/Spline.h"
#include "object/spline/SplineAnimate.h"
#include "object/spline/SplineExtrude.h"
#include "object/spline/SplineInstantiate.h"
#include "object/tilemap/Grid.h"
#include "object/tilemap/TilemapLayer.h"
#include "object/ui/Button.h"
#include "object/ui/CanvasGroup.h"
#include "object/ui/Image.h"
#include "object/ui/InputField.h"
#include "object/ui/LayoutGroup.h"
#include "object/ui/OnScreenControls.h"
#include "object/ui/Panel.h"
#include "object/ui/Polygon.h"
#include "object/ui/Progressbar.h"
#include "object/ui/RectTransform.h"
#include "object/ui/Scrollbar.h"
#include "object/ui/Slider.h"
#include "object/ui/Text.h"
#include "object/TextMesh.h"
#include "object/ui/WorldMarker.h"
#include "action/Action.h"
#include "action/AlphaTween.h"
#include "action/Animation.h"
#include "action/ColorTween.h"
#include "action/PositionTween.h"
#include "action/RotationTween.h"
#include "action/ScaleTween.h"
#include "action/SpriteAnimation.h"
#include "action/Tween.h"
#include "action/keyframe/KeyframeTracks.h"
#include "action/keyframe/LatticeTracks.h"
#include "action/keyframe/MorphTracks.h"
#include "action/keyframe/RotateTracks.h"
#include "action/keyframe/ScaleTracks.h"
#include "action/keyframe/TranslateTracks.h"
#if JASPERENGINE_HTMLUI
#include "object/ui/UIDocument.h"
#include "component/UIDocumentComponent.h"
#endif
#if JASPERENGINE_VOXEL
#include "object/voxel/VoxelVolume.h"
#include "component/VoxelVolumeComponent.h"
#endif
#if JASPERENGINE_TERRAIN_WORLD
#include "object/TerrainWorld.h"
#include "component/TerrainWorldComponent.h"
#endif
#if JASPERENGINE_DIALOGUE_ENABLED
#include "object/DialogueRunner.h"
#include "component/DialogueRunnerComponent.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "object/physics/CharacterController2D.h"
#include "object/physics/Joint2D.h"
#include "object/physics/Rigidbody2D.h"
#include "component/CharacterController2DComponent.h"
#include "component/Joint2DComponent.h"
#include "component/Rigidbody2DComponent.h"
#endif
#ifdef JASPERENGINE_PHYSICS_3D
#include "object/physics/Buoyancy.h"
#include "object/physics/CharacterController.h"
#include "object/physics/Joint3D.h"
#include "object/physics/Ragdoll.h"
#include "object/physics/Rigidbody.h"
#include "object/physics/VehicleDrivetrain.h"
#include "object/physics/WheelCollider.h"
#include "component/BuoyancyComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/Joint3DComponent.h"
#include "component/RagdollComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/VehicleDrivetrainComponent.h"
#include "component/WheelColliderComponent.h"
#endif

#include "component/ActionComponent.h"
#include "component/AlphaTweenComponent.h"
#include "component/AnimationComponent.h"
#include "component/AnimationPlayerComponent.h"
#include "component/AnimatorComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/BoneComponent.h"
#include "component/ButtonComponent.h"
#include "component/CameraComponent.h"
#include "component/CameraFollowComponent.h"
#include "component/CameraShakerComponent.h"
#include "component/CanvasGroupComponent.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "component/ColorTweenComponent.h"
#include "component/DecalProjectorComponent.h"
#include "component/FluidSimulationComponent.h"
#include "component/FogComponent.h"
#include "component/FogZoneComponent.h"
#include "component/GridComponent.h"
#include "component/HitStopExemptComponent.h"
#include "component/ImageComponent.h"
#include "component/InputFieldComponent.h"
#include "component/KeyframeTracksComponent.h"
#include "component/LatticeComponent.h"
#include "component/LatticeTracksComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/Light2DComponent.h"
#include "component/LightComponent.h"
#include "component/LineRendererComponent.h"
#include "component/LocalVolumetricFogComponent.h"
#include "component/MeshComponent.h"
#include "component/MeshPolygonComponent.h"
#include "component/MirrorComponent.h"
#include "component/ModelComponent.h"
#include "component/MorphTracksComponent.h"
#include "component/NavGridComponent.h"
#include "component/NavMeshAgentComponent.h"
#include "component/NavMeshLinkComponent.h"
#include "component/NavMeshModifierComponent.h"
#include "component/NavMeshObstacleComponent.h"
#include "component/NavMeshSurfaceComponent.h"
#include "component/OnScreenControlComponents.h"
#include "component/OutlineComponent.h"
#include "component/PanelComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/PixelPerfectCameraComponent.h"
#include "component/PointsComponent.h"
#include "component/PolygonComponent.h"
#include "component/PoseAnimatorComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/ProgressbarComponent.h"
#include "component/RectTransformComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/ScaleTracksComponent.h"
#include "component/ScaleTweenComponent.h"
#include "component/ScrollbarComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "component/SliderComponent.h"
#include "component/SimulationCullingComponent.h"
#include "component/SkyboxComponent.h"
#include "component/SortingGroupComponent.h"
#include "component/SplineAnimateComponent.h"
#include "component/SplineComponent.h"
#include "component/SplineExtrudeComponent.h"
#include "component/SplineInstantiateComponent.h"
#include "component/SpriteAnimationComponent.h"
#include "component/SpriteBatchComponent.h"
#include "component/SpriteComponent.h"
#include "component/SpriteSkinComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/TerrainComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/TilemapComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/TitleArtRendererComponent.h"
#include "component/TrailRendererComponent.h"
#include "component/TranslateTracksComponent.h"
#include "component/TweenComponent.h"
#include "component/VertexAnimatorComponent.h"
#include "component/VertexColorsComponent.h"
#include "component/VideoPlayerComponent.h"
#include "component/VisualEffectComponent.h"
#include "component/VolumetricCloudsComponent.h"
#include "component/WaterExcluderComponent.h"
#include "component/WaterVolumeComponent.h"
#include "component/WaterWakeComponent.h"
#include "component/WorldMarkerComponent.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

using namespace jasperengine;

namespace {

    template<typename C>
    bool wrapperHasComponent(Scene* scene, Entity entity) {
        return scene->findComponent<C>(entity) != nullptr;
    }

    // a Text Mesh's Text is a TextMesh: a Text handle would read the RectTransform it has not (S107)
    bool wrapperHasUIText(Scene* scene, Entity entity) {
        return scene->findComponent<TextComponent>(entity) &&
               (!scene->findComponent<TextMeshComponent>(entity) || scene->findComponent<RectTransformComponent>(entity));
    }

    bool wrapperHasTextMesh(Scene* scene, Entity entity) {
        return scene->findComponent<TextMeshComponent>(entity) && !scene->findComponent<RectTransformComponent>(entity);
    }

    template<typename T>
    bool pushWrapper(lua_State* L, Scene* scene, Entity entity) {
        T handle(scene, entity);
        if (!luabridge::push<T>(L, handle)) {
            lua_pushnil(L);
            return false;
        }
        return true;
    }

    std::string lowerWrapperName(std::string name) {
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return name;
    }

    // name -> index into the table: by the exact name, and lower-cased (typed references and the
    // "did you mean" of a misspelt case)
    struct WrapperIndex {
        std::unordered_map<std::string, size_t> exact;
        std::unordered_map<std::string, size_t> lower;
    };

    const WrapperIndex& wrapperIndex() {
        static const WrapperIndex index = []() {
            WrapperIndex built;
            const std::vector<LuaBinding::LuaWrapperType>& types = LuaBinding::getWrapperTypes();
            for (size_t i = 0; i < types.size(); i++) {
                built.exact.emplace(types[i].name, i);
                built.lower.emplace(lowerWrapperName(types[i].name), i);
            }
            return built;
        }();
        return index;
    }

}

#define JASPER_COMPONENT_WRAPPER(Type, Component) {#Type, &wrapperHasComponent<Component>, &pushWrapper<Type>, false}
// its (scene, entity) constructor adds the component when the GameObject has none
#define JASPER_ADDING_WRAPPER(Type, Component) {#Type, &wrapperHasComponent<Component>, &pushWrapper<Type>, true}
// a wrapper of the GameObject itself, not of one component
#define JASPER_OBJECT_WRAPPER(Type) {#Type, nullptr, &pushWrapper<Type>, false}

const std::vector<LuaBinding::LuaWrapperType>& LuaBinding::getWrapperTypes() {
    static const std::vector<LuaWrapperType> types = {
        JASPER_OBJECT_WRAPPER(EntityHandle),
        JASPER_OBJECT_WRAPPER(GameObject),
        // a builder of a Mesh's shape: every Mesh would be one
        JASPER_OBJECT_WRAPPER(Primitive),
        JASPER_COMPONENT_WRAPPER(Camera, CameraComponent),
        JASPER_ADDING_WRAPPER(CameraFollow, CameraFollowComponent),
        JASPER_ADDING_WRAPPER(CameraShaker, CameraShakerComponent),
        JASPER_ADDING_WRAPPER(PixelPerfectCamera, PixelPerfectCameraComponent),
        JASPER_COMPONENT_WRAPPER(Light, LightComponent),
        JASPER_COMPONENT_WRAPPER(Light2D, Light2DComponent),
        JASPER_COMPONENT_WRAPPER(ShadowCaster2D, ShadowCaster2DComponent),
        JASPER_COMPONENT_WRAPPER(CapsuleShadowCaster, CapsuleShadowCasterComponent),
        JASPER_COMPONENT_WRAPPER(Mesh, MeshComponent),
        JASPER_COMPONENT_WRAPPER(Mirror, MirrorComponent),
        JASPER_COMPONENT_WRAPPER(Model, ModelComponent),
        JASPER_COMPONENT_WRAPPER(MeshPolygon, MeshPolygonComponent),
        JASPER_COMPONENT_WRAPPER(Sprite, SpriteComponent),
        JASPER_ADDING_WRAPPER(SpriteSkin, SpriteSkinComponent),
        JASPER_ADDING_WRAPPER(SpriteBatch, SpriteBatchComponent),
        JASPER_ADDING_WRAPPER(SortingGroup, SortingGroupComponent),
        JASPER_COMPONENT_WRAPPER(Terrain, TerrainComponent),
        JASPER_COMPONENT_WRAPPER(Tilemap, TilemapComponent),
        JASPER_COMPONENT_WRAPPER(TilemapLayer, TilemapLayerComponent),
        JASPER_ADDING_WRAPPER(Grid, GridComponent),
        JASPER_COMPONENT_WRAPPER(Lattice, LatticeComponent),
        JASPER_ADDING_WRAPPER(SpringBones, SpringBonesComponent),
        JASPER_COMPONENT_WRAPPER(Points, PointsComponent),
        JASPER_COMPONENT_WRAPPER(LineRenderer, LineRendererComponent),
        JASPER_COMPONENT_WRAPPER(TrailRenderer, TrailRendererComponent),
        JASPER_ADDING_WRAPPER(DecalProjector, DecalProjectorComponent),
        JASPER_ADDING_WRAPPER(Outline, OutlineComponent),
        JASPER_COMPONENT_WRAPPER(VertexColors, VertexColorsComponent),
        JASPER_ADDING_WRAPPER(VisualEffect, VisualEffectComponent),
        JASPER_COMPONENT_WRAPPER(TitleArt, TitleArtRendererComponent),
        JASPER_COMPONENT_WRAPPER(Bone, BoneComponent),
        JASPER_COMPONENT_WRAPPER(Fog, FogComponent),
        JASPER_COMPONENT_WRAPPER(FogZone, FogZoneComponent),
        JASPER_COMPONENT_WRAPPER(LocalVolumetricFog, LocalVolumetricFogComponent),
        JASPER_COMPONENT_WRAPPER(PostProcessingVolume, PostProcessingVolumeComponent),
        JASPER_COMPONENT_WRAPPER(VolumetricClouds, VolumetricCloudsComponent),
        JASPER_COMPONENT_WRAPPER(Skybox, SkyboxComponent),
        JASPER_COMPONENT_WRAPPER(ReflectionProbe, ReflectionProbeComponent),
        JASPER_COMPONENT_WRAPPER(WaterVolume, WaterVolumeComponent),
        JASPER_COMPONENT_WRAPPER(WaterExcluder, WaterExcluderComponent),
        JASPER_COMPONENT_WRAPPER(WaterWake, WaterWakeComponent),
        JASPER_COMPONENT_WRAPPER(FluidSimulation, FluidSimulationComponent),
        JASPER_COMPONENT_WRAPPER(AudioSource, AudioSourceComponent),
        JASPER_COMPONENT_WRAPPER(VideoPlayer, VideoPlayerComponent),
        JASPER_COMPONENT_WRAPPER(RectTransform, RectTransformComponent),
        JASPER_ADDING_WRAPPER(CanvasGroup, CanvasGroupComponent),
        JASPER_COMPONENT_WRAPPER(LayoutGroup, LayoutGroupComponent),
        JASPER_COMPONENT_WRAPPER(Polygon, PolygonComponent),
        {"Text", &wrapperHasUIText, &pushWrapper<Text>, false},
        {"TextMesh", &wrapperHasTextMesh, &pushWrapper<TextMesh>, false},
        JASPER_COMPONENT_WRAPPER(Image, ImageComponent),
        JASPER_COMPONENT_WRAPPER(Button, ButtonComponent),
        JASPER_COMPONENT_WRAPPER(Panel, PanelComponent),
        JASPER_COMPONENT_WRAPPER(Scrollbar, ScrollbarComponent),
        JASPER_COMPONENT_WRAPPER(Slider, SliderComponent),
        JASPER_COMPONENT_WRAPPER(Progressbar, ProgressbarComponent),
        JASPER_COMPONENT_WRAPPER(InputField, InputFieldComponent),
        JASPER_ADDING_WRAPPER(OnScreenStick, OnScreenStickComponent),
        JASPER_ADDING_WRAPPER(OnScreenButton, OnScreenButtonComponent),
        JASPER_ADDING_WRAPPER(TouchArea, TouchAreaComponent),
        JASPER_ADDING_WRAPPER(WorldMarker, WorldMarkerComponent),
#if JASPERENGINE_HTMLUI
        JASPER_COMPONENT_WRAPPER(UIDocument, UIDocumentComponent),
#endif
        JASPER_COMPONENT_WRAPPER(Spline, SplineComponent),
        JASPER_COMPONENT_WRAPPER(SplineExtrude, SplineExtrudeComponent),
        JASPER_COMPONENT_WRAPPER(SplineInstantiate, SplineInstantiateComponent),
        JASPER_COMPONENT_WRAPPER(SplineAnimate, SplineAnimateComponent),
#if JASPERENGINE_VOXEL
        JASPER_COMPONENT_WRAPPER(VoxelVolume, VoxelVolumeComponent),
#endif
#if JASPERENGINE_TERRAIN_WORLD
        JASPER_COMPONENT_WRAPPER(TerrainWorld, TerrainWorldComponent),
#endif
        JASPER_COMPONENT_WRAPPER(WorldLevel, LevelComponent),
        JASPER_COMPONENT_WRAPPER(LevelWorld, LevelWorldComponent),
        JASPER_COMPONENT_WRAPPER(NavMeshAgent, NavMeshAgentComponent),
        JASPER_COMPONENT_WRAPPER(NavMeshSurface, NavMeshSurfaceComponent),
        JASPER_COMPONENT_WRAPPER(NavMeshObstacle, NavMeshObstacleComponent),
        JASPER_COMPONENT_WRAPPER(NavMeshLink, NavMeshLinkComponent),
        JASPER_COMPONENT_WRAPPER(NavMeshModifier, NavMeshModifierComponent),
        JASPER_COMPONENT_WRAPPER(NavGrid, NavGridComponent),
        JASPER_ADDING_WRAPPER(HitStopExempt, HitStopExemptComponent),
        JASPER_ADDING_WRAPPER(SimulationCulling, SimulationCullingComponent),
#if JASPERENGINE_DIALOGUE_ENABLED
        JASPER_ADDING_WRAPPER(DialogueRunner, DialogueRunnerComponent),
#endif
#ifdef JASPERENGINE_PHYSICS_2D
        JASPER_COMPONENT_WRAPPER(Rigidbody2D, Rigidbody2DComponent),
        JASPER_COMPONENT_WRAPPER(Joint2D, Joint2DComponent),
        JASPER_COMPONENT_WRAPPER(CharacterController2D, CharacterController2DComponent),
#endif
#ifdef JASPERENGINE_PHYSICS_3D
        JASPER_COMPONENT_WRAPPER(Rigidbody, RigidbodyComponent),
        JASPER_COMPONENT_WRAPPER(Joint3D, Joint3DComponent),
        JASPER_COMPONENT_WRAPPER(CharacterController, CharacterControllerComponent),
        JASPER_COMPONENT_WRAPPER(Buoyancy, BuoyancyComponent),
        JASPER_COMPONENT_WRAPPER(Ragdoll, RagdollComponent),
        JASPER_COMPONENT_WRAPPER(WheelCollider, WheelColliderComponent),
        JASPER_COMPONENT_WRAPPER(VehicleDrivetrain, VehicleDrivetrainComponent),
#endif
        JASPER_ADDING_WRAPPER(Animator, AnimatorComponent),
        JASPER_ADDING_WRAPPER(AnimationPlayer, AnimationPlayerComponent),
        JASPER_ADDING_WRAPPER(PoseAnimator, PoseAnimatorComponent),
        JASPER_ADDING_WRAPPER(VertexAnimator, VertexAnimatorComponent),
        JASPER_COMPONENT_WRAPPER(ParticleSystem, ParticleSystemComponent),
        JASPER_COMPONENT_WRAPPER(Action, ActionComponent),
        JASPER_COMPONENT_WRAPPER(Tween, TweenComponent),
        JASPER_COMPONENT_WRAPPER(AlphaTween, AlphaTweenComponent),
        JASPER_COMPONENT_WRAPPER(ColorTween, ColorTweenComponent),
        JASPER_COMPONENT_WRAPPER(PositionTween, PositionTweenComponent),
        JASPER_COMPONENT_WRAPPER(RotationTween, RotationTweenComponent),
        JASPER_COMPONENT_WRAPPER(ScaleTween, ScaleTweenComponent),
        JASPER_COMPONENT_WRAPPER(Animation, AnimationComponent),
        JASPER_COMPONENT_WRAPPER(SpriteAnimation, SpriteAnimationComponent),
        JASPER_COMPONENT_WRAPPER(KeyframeTracks, KeyframeTracksComponent),
        JASPER_COMPONENT_WRAPPER(MorphTracks, MorphTracksComponent),
        JASPER_COMPONENT_WRAPPER(LatticeTracks, LatticeTracksComponent),
        JASPER_COMPONENT_WRAPPER(RotateTracks, RotateTracksComponent),
        JASPER_COMPONENT_WRAPPER(ScaleTracks, ScaleTracksComponent),
        JASPER_COMPONENT_WRAPPER(TranslateTracks, TranslateTracksComponent),
    };
    return types;
}

#undef JASPER_COMPONENT_WRAPPER
#undef JASPER_ADDING_WRAPPER
#undef JASPER_OBJECT_WRAPPER

const LuaBinding::LuaWrapperType* LuaBinding::findWrapperType(const std::string& name, bool ignoreCase) {
    const WrapperIndex& index = wrapperIndex();
    const auto& map = ignoreCase ? index.lower : index.exact;
    const auto it = map.find(ignoreCase ? lowerWrapperName(name) : name);
    return it == map.end() ? nullptr : &getWrapperTypes()[it->second];
}
