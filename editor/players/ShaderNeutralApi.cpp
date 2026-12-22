// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ShaderNeutralApi.h"

using namespace jasperengine::editor;

const std::map<std::string, uint32_t>& ShaderNeutralApi::neutralClasses() {
    // math and values; input; logs, files and the system; physics and water queries; audio;
    // navigation; the animators (bones, not materials); scenes, prefabs and entities (spawned
    // prefabs are cooked into every scene); actions that move, turn or scale; spline followers
    static const std::map<std::string, uint32_t> classes = {
        {"Vector2", 0x6a40cf56u},
        {"Vector3", 0x1a174e11u},
        {"Vector4", 0xb983b941u},
        {"Rect", 0x0fdd61eau},
        {"Sphere", 0x35e0411fu},
        {"Matrix3", 0x5afdc774u},
        {"Matrix4", 0xce8af031u},
        {"Quaternion", 0x3bbaca7eu},
        {"Plane", 0xdc3127fcu},
        {"AABB", 0xd4223d35u},
        {"OBB", 0xbf5e79a2u},
        {"RayReturn", 0xf23b0ea9u},
        {"Ray", 0x3727652du},
        {"Angle", 0x213e3b03u},
        {"Base64", 0xb1bee96du},
        {"Color", 0xc47156c1u},
        {"Keyframe", 0x73fa28f4u},
        {"AnimationCurve", 0xdac0a235u},
        {"GradientColorKey", 0x8fd5ad9fu},
        {"GradientAlphaKey", 0x51d0e120u},
        {"Gradient", 0x3b609eadu},
        {"MinMaxCurve", 0x8ab6ce8du},
        {"MinMaxGradient", 0xd41b5db4u},
        {"Ease", 0x9897fd4eu},
        {"LayerMask", 0xc0bc567fu},
        {"Input", 0x42e0f06fu},
        {"InputActionEvent", 0x0f075b4cu},
        {"InputBinding", 0xca780f92u},
        {"InputAction", 0x82b8c81bu},
        {"InputActionMap", 0xcddbff0bu},
        {"InputActions", 0x8db61bfcu},
        {"Log", 0xeeef4a57u},
        {"LogCategory", 0xe96f7290u},
        {"System", 0x83950f95u},
        {"FileData", 0x80c088d6u},
        {"File", 0xb59cd2d9u},
        {"Data", 0x812fbef9u},
        {"UserSettings", 0xf73aa4a8u},
        {"ThreadPoolManager", 0x47d517d2u},
        {"ResourceProgress", 0x71d03622u},
        {"ResourceBuildInfo", 0x044de46au},
        {"OverallBuildProgress", 0x2336bf6fu},
        {"PhysicsMaterial", 0xbfd7eb57u},
        {"ControllerStateInfo", 0x4c569349u},
        // (spatial-queries' overlap*NonAlloc reviewed: GameObject ids into a table, nothing drawn;
        // raycastXY: numbers into a table)
        {"Physics2D", 0x0cb83107u},
        {"PhysicsSystem", 0x20f6cb78u},
        // S96: movePosition / moveRotation, attachToParentBody / attachedRigidbody, a joint's
        // gameObject and destroy (bodies and joints draw nothing); the numeric getters, setters and
        // forces, Rigidbody2D's contact counts
        {"Rigidbody", 0x0cb722f9u},
        // (#453's worldCenterOfMass and getPointVelocity reviewed: a body's centre and velocities)
        {"Rigidbody2D", 0x6a5b60b3u},
        {"Joint2D", 0x85abe0c4u},
        {"Joint3D", 0x8c95c8b0u},
        {"Contact2D", 0x9896e5eau},
        {"Contact3D", 0x1f37020du},
        {"Manifold2D", 0x44d54ffau},
        {"CollideShapeResult3D", 0x5fa5c569u},
        {"CharacterController", 0xf75ba330u},
        {"CharacterController2D", 0xb6eb9cf4u},
        {"ControllerColliderHit", 0x8de113a0u},
        // S96: what the queries return (a collider's GameObject, body, index, tag and trigger flag)
        {"Collider", 0x0940b3f2u},
        {"Collider2D", 0x0940b3f2u},
        {"Buoyancy", 0x4d7d14b5u},
        {"WaterVolume", 0x1399452eu},
        {"Water", 0x91f19d94u},
        {"WaterSample", 0xca646e06u},
        {"MeshRaycast", 0x6b033ad7u},
        {"MeshOverlapHit", 0xc182acc9u},
        {"MeshRaycastHit", 0x79d628f8u},
        // (ambience-zones.md's setAmbience and getAmbience reviewed: which Sound Events play, nothing drawn)
        // (#1201's getMusicSmoothPosition and getMusicSmoothTime reviewed: a position table and a number, nothing drawn)
        {"Audio", 0xaf9ba62du},
        {"SoundHandle", 0x3606cf71u},
        // (S97's effects, Audio Source slots, load state and Load Type, Spatial Blend, AudioSystem.unload
        // reviewed: what a voice plays and how it is held; a slot is a child with a Transform and an
        // Audio Source only)
        // (and AudioSource.channels reviewed: the clip's channel count, nothing drawn)
        // (the music's volume and pitch, the DSP clock, playScheduled, getPlaybackTime and the occlusion
        // fields reviewed: what a voice plays and when, nothing drawn)
        {"AudioSource", 0x574cf163u},
        {"AudioSourceEffect", 0xf5f832f0u},
        {"AudioSystem", 0x96434a93u},
        {"AudioSourceComponent", 0x04442df2u},
        {"NavMeshQueryFilter", 0xda689962u},
        {"GridCell", 0xa297eb80u},
        {"NavigationSystem", 0x0b2f5764u},
        {"NavMeshAgent", 0x882d33eau},
        {"NavMeshSurface", 0x10e29c7fu},
        {"NavAreaOverride", 0x29479b88u},
        {"NavGrid", 0x5911c33cu},
        // (S74's isIKReached, setIKSoften, setIKHingeAxis, setIKTwist, setIKAimOffset reviewed: an IK
        // constraint's shape and its last solve, bones only; mesh-space-rotation's
        // setLayerMeshSpaceRotation, getLayerMeshSpaceRotation reviewed: a layer's rotation space
        // where its mask starts or stops, bones only; S94's legacyRootDrift reviewed: where the root goes;
        // hasState reviewed: a controller query, setTrigger's max age a parameter's lifetime)
        // (skeleton-sharing-spring-bones-variations' setRandomSeed reviewed: which clip a state's
        // Variations pick, clips of the controller only)
        {"Animator", 0x549a6c21u},
        // (S94 applyRootMotion and legacyRootDrift reviewed: where the root goes, never what it draws with;
        // mesh-space-rotation's setLayerMeshSpaceRotation, getLayerMeshSpaceRotation reviewed: a
        // layer's rotation space where its mask starts or stops, bones only)
        {"AnimationPlayer", 0x55468727u},
        {"PoseAnimator", 0x9efa391cu},
        {"AnimationEvent", 0x3191cc4eu},
        // (trackCount, boundTracks reviewed: read-only binding counts)
        {"AnimationState", 0x8918b0b4u},
        // (variation, variationClip reviewed: what a state plays, read only)
        {"AnimatorStateInfo", 0xe885c188u},
        {"SceneManager", 0x0261a82cu},
        {"PrefabManager", 0x49a7b220u},
        {"PrefabAsset", 0xd4cce93du},
        {"AssetRef", 0x0fdd37b1u},
        {"EntityRegistry", 0x6e532592u},
        {"EntityManager", 0x11ab3e29u},
        // (exists reviewed: whether the GameObject and its scene are still there, nothing drawn;
        // #409's hasComponent and getComponent: a lookup, what the wrapper it returns does is that
        // class's members)
        {"EntityHandle", 0xbf73a3efu},
        {"Action", 0x17f3a2a8u},
        {"Tween", 0x54f157bbu},
        {"PositionTween", 0x65f4ac81u},
        {"RotationTween", 0x2b655209u},
        {"ScaleTween", 0x65f4ac81u},
        {"Animation", 0x3a6f5527u},
        {"KeyframeTracks", 0x932a474au},
        {"RotateTracks", 0x47b47619u},
        {"ScaleTracks", 0x47b47619u},
        {"TranslateTracks", 0x47b47619u},
        {"ActionComponent", 0x92602a96u},
        {"ActionFrame", 0x598a12d6u},
        {"AnimationComponent", 0x1f9ef76eu},
        {"TweenComponent", 0x6fb2e681u},
        {"ActionSystem", 0x2b5420b8u},
        {"AnimationPlayerComponent", 0xbe9bec49u},
        {"AnimatorComponent", 0x25dc74deu},
        {"PoseAnimatorComponent", 0x39f009a9u},
        {"SplineFrame", 0x2e6a235du},
        {"SplineHit", 0x923264d8u},
        {"SplineAnimate", 0x00658326u},
        // S81 R67: a script changes a title's values, never its asset, its Render Mode or which
        // Live Effects it has (the export collects title_fx for the titles of shipped content)
        // (S85's playback (animation, animationSpeed, animationTime, paused, playOverlay, prepare,
        // sample, reset, getDuration, isAnimationPlaying, isAnimationReady, onAnimationEvent),
        // S87's languages (language, getLanguage, setLanguage, getLanguages, getResolvedLanguage,
        // isLanguageReady, onLanguageReady, onLanguageChanged) and S86's qualityTier and
        // getMeshStats reviewed: they play, show or measure what the title's asset already holds,
        // which Play Automatically and the device's tier reach without a script; the export cooks
        // a 3D title's programs and meshes at every Realtime tier and bakes every language)
        {"TitleArt", 0x6b2b23a2u},
        // the native bridge (native-bridge.md): call, callAsync, has, on, off, setMock, clearMock,
        // emitMock and pending move JSON values (numbers, strings, booleans, tables) between Lua and
        // platform code or a Lua mock, and give back a NativeCall, an integer handle, a boolean or
        // nothing; NativeCall's id, plugin, method, result, errorCode, errorMessage, isDone,
        // cancel, resolve and reject read or finish one such call. No object of the engine is handed
        // out, so neither can reach a shader, a material or a mesh
        {"Native", 0x76b9dbdcu},
        {"NativeCall", 0xc06a05f6u},
    };
    return classes;
}

const std::map<std::string, std::set<std::string>>& ShaderNeutralApi::mixedClasses() {
    static const std::map<std::string, std::set<std::string>> classes = {
        // Debug Draw's lines are a LineRenderer's, made at runtime, as Physics.debugDraw's: its draw*
        // functions are relevant (when the build draws them); clearing and Debug.breakPlay are not
        {"Debug", {"clear", "breakPlay", "drawEnabled"}},
        // queries and collision rules, not the debug drawing: its lines are a LineRenderer's, made at
        // runtime, whose shader no scene's cook asked for
        {"Physics", {
            "ALL_LAYERS", "DEFAULT_RAYCAST_LAYERS", "IGNORE_RAYCAST_LAYER", "getIgnoreCollision",
            "getIgnoreLayerCollision", "getLayerCollisionMask", "ignoreCollision",
            "ignoreLayerCollision", "raycast", "raycastAll", "resetLayerCollisionMatrix",
            "setLayerCollisionMask",
            // S96 shape queries, spatial-queries' NonAlloc forms (not debugDrawQueries, which draws lines)
            "boxCast", "boxCastAll", "capsuleCast", "capsuleCastAll", "checkBox", "checkCapsule",
            "checkSphere", "closestPoint", "overlapBox", "overlapBoxNonAlloc", "overlapCapsule",
            "overlapCapsuleNonAlloc", "overlapSphere", "overlapSphereNonAlloc", "queriesHitBackfaces",
            "queriesHitTriggers", "sphereCast", "sphereCastAll",
            // numbers in, the hit into a table
            "raycastXYZ"
        }},
        // scene layers and loading, the canvas and input routing, time, threads, events (not the
        // texture or atmosphere quality setters, nor rendering into a framebuffer; the foliage distance only
        // moves the chunks' fades, drawn with the variants their scene cooked)
        {"Engine", {
            "setScene", "getScene", "addSceneLayer", "executeSceneOnce", "removeScene",
            "removeAllSceneLayers", "removeAllScenes", "isSceneRunning", "hasScenesToExecuteOnce",
            "getMainScene", "getLastScene", "pauseGameEvents", "setCanvasSize", "getTextureQuality",
            "getTextureMemoryBudget", "getTextureMemoryUsage", "isTextureFormatSupported",
            "isTextureLowMemoryFallback", "getAtmosphereQuality", "foliageDistanceScale", "resetFoliageDistanceScale", "setCallTouchInMouseEvent",
            "isUIEventReceived", "wantsGamepadNavigation", "setUpdateTimeMS", "setMousePosition",
            "isHeadless", "quit", "startAsyncThread", "commitThreadQueue", "endAsyncThread", "isAsyncThread",
            "isViewLoaded", "setMaxResourceLoadingThreads", "getQueuedResourceCount",
            "clearAllSubscriptions", "clearComponentSubscriptions", "scene", "canvasWidth", "canvasHeight",
            "preferredCanvasWidth", "preferredCanvasHeight", "viewRect", "scalingMode",
            "callMouseInTouchEvent", "callTouchInMouseEvent", "useDegrees", "allowEventsOutCanvas",
            "ignoreEventsHandledByUI", "updateTime", "interpolationAlpha", "mouseCursor", "mouseMode",
            "platform", "graphicBackend", "openGL", "framerate", "deltatime", "systemTime", "timeScale",
            "fixedDeltatime", "gameTime", "frameCount", "asyncLoading", "onViewLoaded", "onCanvasChanged",
            "onViewDestroyed", "onDraw", "onUpdate", "onFixedUpdate", "onPostUpdate", "onPause", "onResume",
            "onShutdown", "onSceneLoaded", "onTouchStart", "onTouchEnd", "onTouchMove", "onTouchCancel",
            "onMouseDown", "onMouseUp", "onMouseScroll", "onMouseMove", "onMouseEnter", "onMouseLeave",
            "onKeyDown", "onKeyUp", "onCharInput", "onGamepadConnect", "onGamepadDisconnect",
            "onGamepadButtonDown", "onGamepadButtonUp", "onGamepadAxisMove"}},
        // loading, the camera, background colour, gravity, systems without drawing, ECS queries,
        // and the switches the collector cooks every state of
        {"Scene", {
            "load", "destroy", "draw", "update", "updateCameraSize", "setCamera", "setBackgroundColor",
            "getGlobalIlluminationColorLinear", "getAmbientLight2DColorLinear", "setGravity2D",
            "setGravity3D", "getPostProcessUniform", "isPostProcessPassEnabled", "canReceiveUIEvents",
            "getActionSystem", "getAudioSystem", "getPhysicsSystem", "getNavigationSystem", "getChangeTick",
            "findEntitiesWith", "findChangedEntities", "markChanged",
            "setPositions", "setRotations", "setScales", "getPositions", "camera", "backgroundColor",
            "gravity2D", "gravity3D", "physicsInterpolation", "rebuildPhysics", "fixedTimestep", "enableUIEvents", "maxLightsPerObject",
            "shadowQuality", "litQuality", "effectiveShadowTier",
            // ShaderVariantCollector includes AO's passes, depth variants and Lit receivers.
            // The remaining controls change uniforms or render targets only.
            "ssaoEnabled", "ssaoMethod", "ssaoQuality", "ssaoCombine", "ssaoBentNormals", "ssaoDepthPyramid",
            "ssaoTemporal", "ssaoHalfResolution", "ssaoRadius", "ssaoIntensity", "ssaoBias", "ssaoDebug",
            // (Environment Lighting's source and gradient bind other textures and SH, never another variant)
            "ambientMode", "ambientSkyColor", "ambientEquatorColor", "ambientGroundColor",
            // the game-time clock shaders read (a value, never a variant) and a component lookup
            "sceneTime", "sceneTimePaused", "hasComponent"}},
        // the hierarchy, the transform, visibility, destruction, and the components above that draw
        // nothing (not instantiate: a clone can land in a scene of other lighting; not
        // billboarding)
        {"GameObject", {
            "destroy", "destroyImmediate", "addChild", "removeChild", "removeParent", "moveToTop", "moveUp",
            "moveDown", "moveToBottom", "setPosition", "getWorldPosition", "getPositionXYZ", "getScaleXYZ",
            "getWorldPositionXYZ", "setRotation", "getWorldRotation",
            "setScale", "getWorldScale", "setVisibleOnly", "updateTransform", "getRigidbody2D",
            "removeRigidbody2D", "getCharacterController2D", "removeCharacterController2D", "getRigidbody",
            "removeRigidbody", "getCharacterController", "removeCharacterController", "getBuoyancy",
            "getWaterVolume", "getSplineAnimate", "getRay", "getAnimationPlayer", "hasAnimationPlayer",
            "hasVertexAnimator", "getAnimator", "hasAnimator", "getTitleArt", "position", "rotation", "scale", "visible",
            "localMatrix", "modelMatrix", "normalMatrix"}},
        // HTTP (NetClassesLua.cpp; content-bundles.md, Deviations: a game's bundle download flow is
        // Http.get + Http.download + Bundles.compare/mount). Requests, their bytes, files, headers,
        // JSON and progress are values and files, never something drawn. Not the texture from a URL:
        // Http.getTexture decodes an image and HttpResponse.textureData hands it to the script to put
        // on an Image or a material, and a texture slot that gets filled can select another variant
        // (RenderSystem: a material's normalTexture present sets the variant's Nmp bit, HAS_NORMAL_MAP in
        // ShaderVariantCompiler), so those two stay relevant. Bundles and SaveGame are no Lua API
        // classes (luaL_newlib tables, which the scan never counts): Bundles.mount registers scenes
        // whose variants their bundle ships, cooked by the same collector as a build's scenes
        // (BundleClosure, R33; one nobody shipped takes the nearest shipped variant with a warning on a
        // player without the compiler), and SaveGame keeps Lua values in files
        {"Http", {
            "get", "head", "delete", "post", "put", "patch", "request", "download", "cancelAll", "isAvailable",
            "encodeUrl", "decodeUrl", "maxConcurrentRequests", "userAgent", "timeout", "logFailures"}},
        {"HttpRequest", {
            "id", "url", "method", "state", "progress", "bytesReceived", "bytesTotal", "response", "isDone", "cancel"}},
        {"HttpResponse", {
            "ok", "status", "errorCode", "error", "url", "method", "redirected", "file", "elapsed", "bytesReceived",
            "headers", "body", "data", "json", "header"}},
        // its projection, transform and culling (not its render target, sorting or depth test)
        {"Camera", {
            "activate", "setOrtho", "setPerspective", "setType", "setTarget", "disableTarget",
            "isUsingTarget", "useTarget", "setUp", "getUp", "getDirection", "getRight", "getWorldTarget",
            "getWorldDirection", "getWorldForward", "getWorldUp", "getWorldRight", "getViewMatrix", "getProjectionMatrix",
            "getViewProjectionMatrix", "rotateView", "rotatePosition", "elevateView", "elevatePosition",
            "walkForward", "zoom", "slide", "slideForward", "slideUp", "screenToRay", "worldToScreenPoint", "screenToWorldPoint",
            "getDistanceFromTarget", "updateCamera", "autoResize", "nearClip", "farClip", "leftClip",
            "rightClip", "bottomClip", "topClip", "aspect", "yfov", "type", "target", "up", "cullingMask"}},
    };
    return classes;
}

bool ShaderNeutralApi::isDebugDrawName(const std::string& name) {
    return name == "drawLine" || name == "drawRay" || name == "drawWireBox" || name == "drawWireSphere" || name == "drawText";
}

bool ShaderNeutralApi::isNeutralClass(const std::string& name) {
    // the event objects (FunctionSubscribe_*) only call back
    return neutralClasses().count(name) > 0 || name.rfind("FunctionSubscribe_", 0) == 0;
}

uint32_t ShaderNeutralApi::memberHash(const std::set<std::string>& names) {
    uint32_t hash = 0x811c9dc5u;
    for (const std::string& name : names) {
        for (unsigned char c : name) hash = (hash ^ c) * 0x01000193u;
        hash = (hash ^ (unsigned char)'\n') * 0x01000193u;
    }
    return hash;
}
