# Unity glossary

JasperEngine uses Unity's names for its editor and scripting API. The table maps
each Unity term to the name JasperEngine used before.
The old names are gone: there are no aliases.

Projects made before the rename are migrated once with
`tools/unity_rename.py --project <project dir>`. It rewrites scenes, prefabs,
`project.yaml`, Lua and C++ scripts, and renames `*.bundle` files to `*.prefab`.

## Editor

| Unity term | Old JasperEngine name |
|---|---|
| Hierarchy window | Structure window |
| Inspector window | Properties window |
| Project window | Resources window |
| Edit > Duplicate (Ctrl+D) on assets: copies beside the originals named `hero 1.png`, the copies selected | none (new); Copy then Paste in the same folder made such a copy |
| The Project window's Create menu (toolbar "+", right-click > Create on empty space, a file, a folder, a folder of the tree), the same as Assets > Create, into the right-clicked folder | a Create menu without scripts, only in the folder shown ([docs/editor/project-window.md](editor/project-window.md)) |
| Maximize On Play (the Game view toolbar; F11, on macOS Control+Cmd+F; Edit > Maximize On Play) | the toolbar toggle only |
| Preset (a saved set of a component's settings) | **Preset** (`.preset`): one component's values and its excluded properties, from the component header's Presets button (Save Current To..., a click applies one as one undo step); its asset references keep their GUIDs, GameObject references are left out. For a Title Art layer's style, a Title Art **Look** (`.titlelook`, Apply Look) |
| Preset Manager (Default Presets) | Project Settings > **Preset Manager**: a default preset per component type, with a name filter; Add Component and `add_component` apply the first matching row (`editor.preset_manager`) |
| Preset Library | the **Title Library** (Looks, Color Schemes, Templates in the Title Designer's Library) (none before) |
| Swatches / Color Presets | a Title Art **Color Scheme** (`.titlecolors`): colours by role, applied without changing the style (none before) |
| Console window | Output window |
| Game view (Window > General > Game) | none: play ran inside the scene tab |
| Main toolbar: Hand, Move, Rotate, Scale, Rect tools; Play, Pause, Step | Per-scene toolbar: Pan, Translate, Rotate, Scale, 2D gizmo; Play, Pause, Stop |
| GameObject | Entity / Object |
| Create Empty / Create Empty (No Transform) | Empty object / Empty entity |
| Active, Tag, Layer, component Enabled checkbox | none (new) |
| Prefab | Entity bundle (`.bundle` file) |
| Prefab > Unpack, Unpack Completely; the Inspector's Prefab bar (Select, Unpack) | none (new) |
| Override Prefab Component (component menu) | Make Unique |
| Removed GameObject overrides (deleting a Prefab GameObject in an instance); the Prefab bar's Overrides dropdown (Revert, Apply, Revert All, Apply All) | none (new): deleting removed it from the Prefab |
| Asset GUID (a prefab found by GUID after a rename or move); Missing Prefab (red row, Inspector bar) | none (new): references were paths, a deleted bundle took its instances with it |
| Assets > Prefabs... | Project > Bundles... |
| A Prefab field in the Inspector (a script property of type Prefab: drag a `.prefab` from the Project window onto it) | none (new) |
| Assets > Scenes in Build... | Project > Manage Scenes... |
| File > Build Settings... | File > Export Project... |
| Build Report (the Build Report Inspector package), comparing two builds' reports | Window > Analysis > Build Report: Compare With..., Changes, Referenced By, Unreferenced, Left Out; Size Budgets in Project Settings > Player (none before) |
| Edit > Preferences... | Edit > Editor Settings... |
| Edit > Project Settings... | Project > Project Settings... |
| Project Settings > Physics / Physics 2D > Layer Collision Matrix | none (new) |
| none: Unity has no editor list of global shader values (Godot: Project Settings > Shader Globals) | none (new): Project Settings > Graphics > Shader Globals (name, type, default; a Live column in Play) |
| Project Settings > Input Manager (virtual axes and buttons; the Input System's actions) | Project Settings > Input (the actions asset and its Input Manager map) and Window > Input Actions (see [Input](#input) below) |
| Window menu | View menu |
| GameObject, Component, Assets menus | Scene and Project menus, the Structure "+" menu |
| Animation Clip (`.anim` asset; Assets > Create > Animation Clip) | none (new): keyframe animations lived only inside a scene or prefab as an Animation entity. A JasperEngine clip is JSON (`{"format": "jasperengine.anim"}`; a Unity YAML clip comes in through Assets > Import Unity Animation...), binds tracks by path relative to the GameObject that plays it, and is referenced by GUID; see [animation-clips.md](animation-clips.md) |
| An Animation Clip's `m_IsActive` curve (GameObject active) | the property track `gameobject.active` (stepped; applied after the other values, parents first) |
| An Animation Clip's `m_Enabled` curve (a component's checkbox) | the property track `<component>.enabled` (`ui`, `light`, `canvasgroup`, `rigidbody`...; `script:<Class>.enabled` for a Lua script) |
| An Animation Clip's `m_Color` curve (Image, Text, SpriteRenderer), TMP `m_fontColor` | `ui.color` on the UI element (keys in sRGB); a sprite's `mesh.submeshes[0].material.baseColorFactor` (Add Property: Sprite Renderer : Color); one channel: `ui.color.a` |
| Material curves (`material._Color`, `_EmissionColor`, `_Metallic`, `_MainTex_ST`) | `mesh.submeshes[N].material.baseColorFactor`, `.emissiveFactor`, `.metallicFactor`, `submeshes[N].textureRect`; shader library parameters `submeshes[N].material.shaderParams.<member>` |
| An Animation Clip's MonoBehaviour field curves | `script:<Class>.<field>` (a declared Lua `properties` field: bool, int, float, vector, color); not C++ script fields |
| `m_AnchoredPosition`, `m_SizeDelta`, `m_Pivot`, `m_AnchorMin` / `m_AnchorMax` curves (RectTransform) | `recttransform.positionOffset`, `width` / `height`, `pivot`, `anchorPointLeft` / `Right` / `Bottom` / `Top`; layout space is y-down, so y values convert: position y -> -y, pivot y -> 1 - y, `m_AnchorMin.y` -> `anchorPointBottom` 1 - y, `m_AnchorMax.y` -> `anchorPointTop` 1 - y |
| A sprite swap (`m_Sprite` PPtr curve) | `sprite.frame` (the frame index, stepped) |
| Animation window key tangents (Clamped Auto, Free Smooth, Flat, Broken, Linear / Constant per side) | the curves view's key menu (Auto, Free Smooth, Flat, Broken, Left / Right / Both Tangents) and its draggable handles |
| Animation window with an Animation Clip (Preview, Record, Dopesheet / Curves, Add Property, events) | Animation window (entity Animations only). It now edits clips when the selected GameObject or an ancestor has an Animation Player, or when a clip is opened from the Project window or the Inspector; entity Animations still open in its older mode |
| A model's imported clips (the Animation tab of a model's Import Settings; sub-assets such as `Take 001`) | none (new): model clips, read-only, named `<model>#<animation>` (`hero.gltf#Walk`; `"Wave 2"` for a second animation named Wave), with **Extract to .anim** for an editable copy and the Model section's **Use Animation Player** |
| Model Import Settings > Model: Preserve Hierarchy | none (new): the Model's **Preserve Hierarchy** (every node of the file its own GameObject; Project Settings > Mesh > Preserve Hierarchy for New Models, on in new projects) |
| Model Import Settings > Geometry: Normals (Import, Calculate, None), Normals Mode, Smoothness Source, Tangents | Model Import Settings > Meshes: Normals (Import, Calculate, None), Normals Weighting (Area And Angle, Area), Smoothness Source (From Angle, From Smoothing Groups, Prefer Smoothing Groups), Tangents (Import, Calculate Mikktspace, None) |
| The imported pose of an FBX that has clips (Unity takes the clip's first frame) | Model Import Settings > Rig: Rest Pose (Node Values, First Frame) and Take |
| `Model@Clip.fbx` (an FBX with only animation) | an FBX of a skeleton and takes imports as a clip source: `"Model@Clip.fbx#<take>"` |
| A model's submeshes, one per material slot of the FBX node in slot order | the same (Project Settings > Mesh > FBX Submesh Order: Material Slots); projects made before keep Used Materials: the used slots in order, an empty slot moving the next ones up |
| Animator Controller (`.controller`), Animator window (Window > Animation > Animator: Layers, Parameters, state machine graph, blend trees), Avatar Mask (`.mask`), Animation Montage (Unreal's montages, `.montage`), Avatar / Configure Avatar | none (new): Assets > Create > Animator Controller / Avatar Mask / Animation Montage; the Avatar is the model's `.humanoid` map |
| none: Unity has no pose-to-pose animation (the closest is keyframing a humanoid clip in the Animation window) | none (new): Pose Animation (Window > Animation > Pose Animation; `.poseanim` assets and templates), played by the Pose Animator or baked to an Animation Clip or an Animation; see [pose-animation.md](pose-animation.md) |
| Avatar (Rig > Configure Avatar) | none (new): the model's humanoid map (22 body slots, fingers, eyes, jaw) detected from bone names, with twist corrections; edited in the Avatar Configuration window (Inspector > Model > Rig > Configure Avatar...) or MCP `set_humanoid`, stored in a `<model>.humanoid` file next to the model; see [pose-animation.md](pose-animation.md#the-avatar-configuration-window) |
| Rig > Animation Type: Humanoid / Generic | Rig > Animation Type (`animation_type` in the `.humanoid` file): a Humanoid model's clips play retargeted on any humanoid character |
| humanoid (muscle) clip, retargeting | humanoid clip: a `.anim` with `humanoid` tracks (per-slot joint rotations from the neutral pose, body position, foot goals; no muscles), from Animation Type Humanoid, an entry's **Retarget**, or Convert to Humanoid Clip...; see [animation-clips.md](animation-clips.md#humanoid-clips-and-retargeting) |
| Animation clip Root Transform Rotation / Position (Y) / Position (XZ): Bake Into Pose, Based Upon (Original, Body Orientation, Center of Mass, Feet), Offset; Animator Apply Root Motion off keeps the character in place | the same names in the clip's (and the model clip's) Inspector Root Motion section, the `.anim`'s `root_motion` block (MCP `edit_animation {root_motion}`); the **Animation Player** has **Apply Root Motion** too (Lua `AnimationPlayer.applyRootMotion`); see [animator.md](animator.md#root-motion) |
| Animator state Mirror / Foot IK | the Animator state's **Mirror** / **Foot IK** (and **Retarget**; a blend tree child's Mirror), the player entry's **Mirror** / **Foot IK**: one retarget path for both; Lua `state.mirror` / `state.footIK` (player), `AnimatorStateInfo.mirror` / `.footIK` |
| Color picker (the Color window: Hexadecimal, Intensity, the eyedropper, Swatches and `.colors` libraries) | ImGui's colour popup (no eyedropper, swatches or HDR Intensity); see [editor/color-picker.md](editor/color-picker.md) |
| Curve Editor, Gradient Editor, curve presets (`.curves`), Wrap Mode (Clamp, Loop, Ping Pong), tangent modes (Clamped Auto, Auto, Free Smooth, Flat, Broken; Free, Linear, Constant) | the Particle System's key tables; see [editor/curves.md](editor/curves.md) |
| Particle Effect panel (a Particle System selected: Play, Pause, Restart, Stop, Playback Speed, Playback Time), the Particle System's module list (Reset, Copy / Paste of a component) | the Scene view's Particle Effect panel; and none (new): the Particle Effect window (Window > Visual Effects > Particle Effect; a `.particles` double-clicked, or Open in Particle Effect on a GameObject) with the Outline, timing bars, a Preview Stage and the module rows; the rows mark values off their defaults and have Reset, Copy Module, Paste Module and Paste Values; see [editor/particle-effect.md](editor/particle-effect.md) |
| Unity Hub (projects, templates, Add project from disk) | none (new): the Project Hub (File > Project Hub..., Shift at launch, `--hub`), with zip and Git import; the editor used to open a temporary project; see [editor/project-hub.md](editor/project-hub.md) |
| Unity Recorder (Window > General > Recorder: Image Sequence and Movie recorders, Recording Mode, Take, Exit Play Mode) | none (new): movies go through the user's FFmpeg; see [editor/recorder.md](editor/recorder.md) |
| Visual Effect Graph: the Visual Effect asset (`.vfx`) and the Visual Effect component (GameObject > Visual Effects > Visual Effect) | none (new): a **Visual Effect** (`.vfx`) is a timeline of layers, not a graph (ribbons, meshes, particles, screen flashes and overlays on paths); the **Visual Effect** component plays one at its GameObject (GameObject > Effects > Visual Effect, or drop a `.vfx`); see [visual-effects.md](visual-effects.md) and [visual-effect.md](visual-effect.md) |
| Visual Effect Graph window (the node graph editor of a `.vfx`) | none (new): the **Visual Effect Designer** (Window > Visual Effects > Visual Effect Designer) edits a `.vfx` as a timeline of layers, not a graph: a path, layer bars and their Properties; see [editor/visual-effect-designer.md](editor/visual-effect-designer.md) |
| none: Unity has no vertex animation textures built in (they come from Asset Store packages or Houdini's exporter, played by a custom material) | none (new): Vertex Animation (a `.vat` asset and its generated `.vat.glb`; Window > Animation > Vertex Animation Baker, the `.vat` Inspector's Rebake and Create Crowd...), baked from model clips, Animation Clips, Animation Players, pose animations and lattices, or imported from Houdini Labs VAT 3 and OpenVAT exports; see [vertex-animation.md](vertex-animation.md) |
| Animator Controller (`.controller`; Assets > Create > Animator Controller; the Animator window with layers, parameters, states, Any State, transitions, 1D blend trees) | none (new): Animator Controller, a JSON `.controller` (`{"format": "jasperengine.controller"}`; Assets > Import Unity Animation... or MCP `create: {unity}` imports a Unity one with its clips and masks) played by an **Animator** component and edited in Window > Animation > Animator (`Ctrl+7`) or with MCP `edit_animator_controller`; an Animation Player's Create Animator Controller from Clips makes one; see [animator.md](animator.md) |
| Shader Graph / VFX Graph window (a node graph asset opened in its own window: Create Node search, ports and wires, Blackboard) | none (new): **Graph Editor** (Window > Assets > Graph Editor), the window of a graph file of any registered kind (S23's graph model); a kind with a window of its own (Procedural Material) opens there. Wires dragged between ports, a wire dropped on empty canvas opens the node search, the selected node's parameters in the Inspector, Copy / Paste as JSON text, Arrange; see [editor/graph-editor.md](editor/graph-editor.md) |
| none: Unity has no procedural material authoring built in (Substance materials come from Adobe's plugin, baked to textures) | none (new): **Procedural Material**, a `.procmat` node graph (Assets > Create > Procedural Material; double-click opens the Procedural Material window) baked to ordinary PNGs and a `.material`. Every node shows its image and cost, the preview follows the selection (Pin A and B, a lit ball, a 2×2 tile, an image per output), the graph's Seed with Lock, Reroll and Variations, Exposed Properties and Presets; see [editor/procedural-material.md](editor/procedural-material.md) |
| Tile Rules (Unity's Rule Tile, 2D Tilemap Extras: a tiling rule's neighbour grid of This / Not This, Output Random, Rotated and Mirror rules) | none (new): **Tile Rules**, a `.tilerules` asset (Assets > Create > 2D > Tile Rules; double-click opens Window > 2D > Tile Rules). Cells hold named values on a Values layer, and Rule layers draw tiles chosen by ordered rules whose patterns of values reach up to 9 × 9 cells, in groups, with templates; see [tilemaps.md](tilemaps.md#the-tile-rules-window) |
| none: Unity has no room concept (a room is a scene loaded additively, or GameObjects a game script manages) | none (new): **Level**, a component that makes a GameObject one room of the game: a rectangle from its position (the bottom-left corner) Size world units right and up, a Depth and a Color, holding its children (Grids, layers, Object Layers, objects); GameObject > 2D Object > Level; Lua `WorldLevel`; see [tilemaps.md](tilemaps.md#levels-and-level-worlds) |
| none: Unity has no world of rooms (additive scene loading by trigger scripts comes closest) | none (new): **Level World**, a component on the parent of Levels that lays them out (Free, Grid, Horizontal, Vertical), works out their neighbours and, in Play with Streaming set to Neighbours, keeps the Levels around a focus active and the others inactive; GameObject > 2D Object > Level World; Lua `LevelWorld`; see [tilemaps.md](tilemaps.md#levels-and-level-worlds) |
| Avatar Mask (`.mask`; Assets > Create > Avatar Mask; Humanoid body parts and Transform paths) | none (new): Avatar Mask, a JSON `.mask` (Unity's import through Assets > Import Unity Animation...; humanoid body parts without the IK goals, hands and fingers apart, weights 0..1; transform paths with a weight and a children flag; a Default weight), set on an Animator layer or an Animation Player layer; see [animator.md](animator.md#layers-and-masks) and [animation-clips.md](animation-clips.md#avatar-masks) |
| none: Unity has no equivalent (Unreal's Layered Blend Per Bone calls it "Mesh Space Rotation Blend"; Kevin Iglesias' Spine Proxy gets the same result in Unity with an extra `B-spineProxy` bone and a script) | none (new): a layer's **Mesh Space Rotation** (Animator and Animation Player layers; `mesh_space_rotation` in a `.controller`, `meshSpaceRotation` on a player layer; Lua `setLayerMeshSpaceRotation`): the bones where the mask starts or stops keep the layer clip's rotation relative to the character, so an upper-body layer's torso faces where its clip faces over any locomotion, with no extra bone; see [animator.md](animator.md#mesh-space-rotation) |
| Skinned Mesh Renderer's Root Bone and Bones set to another character's skeleton (an outfit stitched to a character) | none (new): a Model's **Root Bone Source** (`rootBoneSource`; MCP `set_model {root_bone_source}`; Lua `model.rootBoneSource`): the model's skins use that character's bones, matched by name or humanoid slot; **Wear on Selected Character**; see [model-loading.md](model-loading.md#wear-on-skeleton) |
| none: Unity has no built-in equivalent (the Dynamic Bone and VRM Spring Bone packages) | none (new): the **Spring Bones** component (chains with Stiffness, Damping, Gravity, Drag, Angle Limit, Radius; sphere and capsule Colliders); see [animator.md](animator.md#spring-bones) |
| none: Unity has no equivalent (one state per clip and an Int parameter set from a script) | none (new): an Animator state's **Variations** (weighted clips, Avoid Repeat, Pick On, Variation Parameter; `variations` in a `.controller`); see [animator.md](animator.md#variations) |

## Scripting API (Lua and C++)

| Unity term | Old JasperEngine name |
|---|---|
| `GameObject` | `Object` |
| `CullingGroup` (`SetBoundingSpheres`, `SetBoundingDistances`, `onStateChanged`, `QueryIndices`, `EraseSwapBack`), `BoundingSphere`, `CullingGroupEvent` | `CullingGroup`, `BoundingSphere`, `CullingGroupEvent` (none before); frustum only, no occlusion; Lua indices 1-based ([docs/scripting/culling-groups.md](scripting/culling-groups.md)) |
| A per-object simulation distance (Unreal's tick significance, an entity ticking range) | the **Simulation Culling** component, `SimulationCulling` in Lua, messages `onSimulationCulled` / `onSimulationResumed` (none before) |
| `Primitive` (box, sphere, plane... meshes) | `Shape` |
| `Rigidbody2D` / `Rigidbody2DComponent` | `Body2D` / `Body2DComponent` |
| `Rigidbody` / `RigidbodyComponent` | `Body3D` / `Body3DComponent` |
| Collider (`Collider2D`, `Collider3D`, `createBoxCollider`, `getNumColliders`, `colliders`) | Shape (`Shape2D`, `Shape3D`, `createBoxShape`, `getNumShapes`, `shapes`) |
| `AudioSource` / `AudioSourceComponent` | `Sound` / `SoundComponent` |
| `Skybox` / `SkyboxComponent` | `SkyBox` / `SkyComponent` |
| `ShadowCaster2D` / `ShadowCaster2DComponent` | `Occluder2D` / `Occluder2DComponent` |
| `LineRenderer` / `LineRendererComponent` | `Lines` / `LinesComponent` |
| `ParticleSystem` / `ParticleSystemComponent` | `Particles` / `ParticlesComponent` |
| `VisualEffect` (`Play`, `Stop`, `SetFloat`, `SetVector4`, `SetGradient`, `SendEvent`, output events) | none (new): `VisualEffect` (`play`, `stop`, `setFloat`, `setColor`, `setGradient`, `onMarker` for an effect's markers), `VisualEffect.spawn` for one with no GameObject |
| `AnimationCurve`, `Keyframe`, `WrapMode`, `TangentMode` (`AnimationCurve.Linear`, `Constant`, `EaseInOut`; `Evaluate`, `AddKey`, `MoveKey`, `RemoveKey`, `SmoothTangents`; `preWrapMode`/`postWrapMode`) | none (new): `AnimationCurve.linear`, `constant`, `easeInOut`; `evaluate`, `addKey`, `moveKey`, `removeKey`, `smoothTangents` with **1-based** key indices in Lua; C++ `Curve` / `CurveKey` (`AnimationCurve` and `Keyframe` are aliases); no weighted keys |
| `new Texture2D(width, height)`, `Texture2D.SetPixel`, `SetPixels`, `GetPixel`, `GetPixels`, `Apply` (Read/Write Enabled) | none (new): `Texture.create(width, height)`, `setPixel`, `setPixels` (a flat r, g, b, a list), `getPixel`, `getPixels`, `fillRect`, `apply()`; (0, 0) bottom-left, values the stored bytes; a file texture needs Read/Write; what a Sprite shows: `sprite:getTexture()`; no mips after a write ([Lua API, Texture pixels](mcp/guide/lua-api.md)) |
| `Gradient`, `GradientColorKey`, `GradientAlphaKey`, `GradientMode` (`Evaluate`, `SetKeys`) | none (new in Lua): `Gradient:evaluate(t)` (a `Vector4`), `setKeys(colorKeys, alphaKeys)`, `mode` |
| `ParticleSystem.MinMaxCurve`, `MinMaxGradient`, `ParticleSystemCurveMode`, `ParticleSystemGradientMode` | `MinMaxCurve`, `MinMaxGradient`, `MinMaxCurveMode`, `MinMaxGradientMode` (Lua) |
| none (Effekseer's easing of a value) | `MinMaxCurve` mode Ease: start, end and an `EaseType` preset (`MinMaxCurve.ease(start, end, EaseType.QUAD_OUT)`), stored as its curve |
| none (Effekseer's Ring renderer) | Renderer Render Mode Ring (Outer and Inner Radius, Arc, Segments), drawn as a mesh particle |
| `ParticleSystem.shape.skinnedMeshRenderer`, Shape `SkinnedMeshRenderer` (Emit from Vertex, Edge, Triangle) | the same names: Shape Skinned Mesh Renderer (Vertex or Triangle) and the component's Skinned Mesh Renderer GameObject; Follow Bone (Strength, Over Lifetime) keeps a particle on its birth bone |
| none (a cap on live instances of an effect) | the effect's Max Instances, When Limited (Skip, Steal Oldest, Use Fallback) and Fallback Effect, as a Sound Event's instance limit |
| none (a particle effect between two moving objects) | the Particle System's Path (the Visual Effect path binding: Endpoints between points or GameObjects, Spline) and the curve driver Distance to Path End |
| none (Effekseer's trigger and "inherit position: always") | the effect's Triggers (`sendTrigger(name)`: Play, Pause, Stop, Stop and Clear) and a sub-emitter's Follow Parent (Rotation, Scale) |
| DOTween's ease with an `AnimationCurve` (`SetEase(curve)`) | the Tween's Ease "Curve" (`EaseType.CURVE`, `TweenComponent.curve`, `tween.curve`) |
| `LineRenderer.positionCount`, `SetPosition(index, position)`, `GetPosition`, `SetPositions`, `loop`, `useWorldSpace` (0-based indices, as Unity) | none (new): the engine had independent segments only (`addLine`, still there as `mode` Segments) |
| `LineRenderer.widthMultiplier`, `widthCurve`, `startWidth` / `endWidth`, `colorGradient`, `startColor` / `endColor`, `numCornerVertices`, `numCapVertices` | none (new): lines were 1 pixel wide (width 0 still is that hairline) |
| `LineAlignment` (`View`, `TransformZ`), `LineTextureMode` (`Stretch`, `Tile`, `DistributePerSegment`, `RepeatPerSegment`), `textureScale` | same names (`LineAlignment.TransformZ`, `LineTextureMode.Tile`; MCP `transform_z`, `tile`) |
| `TrailRenderer` (`time`, `minVertexDistance`, `emitting`, `autodestruct`, `Clear`, `AddPosition`) | `TrailRenderer` / `TrailRendererComponent` (new; `object:getTrailRenderer()`) |
| A line's `material` (Default-Line, a shader with a sprite-sheet flipbook) | the built-in line shader with `texture` (u_baseTexture), or a `lines` library shader such as `library:line_flipbook` |
| `RectTransform` / `RectTransformComponent` | `UILayout` / `UILayoutComponent` |
| `LayoutGroup` / `LayoutGroupComponent` | `Container` / `UIContainerComponent` |
| `InputField` / `InputFieldComponent` | `TextEdit` / `TextEditComponent` |
| `Tween` / `TweenComponent` | `TimedAction` / `TimedActionComponent` |
| `PositionTween`, `RotationTween`, `ScaleTween`, `ColorTween`, `AlphaTween` | `PositionAction`, `RotationAction`, `ScaleAction`, `ColorAction`, `AlphaAction` |
| `GameObject.instantiate` / `GameObject::instantiate` (Unity's `Object.Instantiate`: a prefab or a copy of a GameObject, optional parent and `instantiateInWorldSpace`, or position and rotation) | `BundleManager.createBundle`, then `PrefabManager.createPrefab` (removed) |
| `GameObject.destroy(object [, delay])`, `GameObject.destroyImmediate(object)` (Unity's `Object.Destroy`, `DestroyImmediate`; scripts get `onDisable`, then `onDestroy`) | `BundleManager.destroyBundle`, then `PrefabManager.destroyPrefab` (removed) |
| MonoBehaviour messages: `Awake` -> `init`, `Start` -> `start`, `OnEnable` -> `onEnable`, `OnDisable` -> `onDisable`, `OnDestroy` -> `onDestroy`, `OnApplicationPause/Focus/Quit` -> `onApplicationPause/Focus/Quit` (Lua methods called by name; C++ `ScriptBase` overrides), Unity's rules and order ([lua-api.md](mcp/guide/lua-api.md) 1.1) | `init` (enabled scripts only, at load) and `onDestroy` (runtime destroy only); the others none (new) |
| `Update` / `FixedUpdate` / `LateUpdate` -> `onUpdate` / `onFixedUpdate` / `onPostUpdate` registered with `RegisterEngineEvent(self, "onUpdate")` (C++ `REGISTER_ENGINE_EVENT`); what `onPostUpdate` moves is drawn that frame, and `getWorldPosition()` is current, as `transform.position` | unchanged |
| `MonoBehaviour.enabled` -> `self.enabled` (Lua, rw: fires `onEnable`/`onDisable`), `isEnabled()` / `setEnabled(bool)` (C++); `isActiveAndEnabled` -> `self.isActiveAndEnabled` / `isActiveAndEnabled()`; `gameObject` -> `self.gameObject` | none (new) |
| `GetComponent<Enemy>()`, `GetComponents`, `GetComponentInChildren`, `GetComponentsInChildren`, `GetComponentInParent` (for scripts) -> `go:getScript("Enemy")`, `getScripts`, `getScriptInChildren`, `getScriptsInChildren`, `getScriptInParent` (also on `self`); C++ `getScript<T>()` | none (new): a script property typed with the script's class |
| `GetComponent<MeshRenderer>()`, `TryGetComponent` (for engine components) -> `go:getComponent("Mesh")` (nil without one), `go:hasComponent("Mesh")`, `scene:hasComponent(entity, "Mesh")` (a component wrapper's name; also on `self`) | none (new): wrap the entity, `Mesh(scene, entity)` |
| `transform.parent`, `SetParent(p, worldPositionStays)`, `childCount`, `GetChild(i)`, `Find("a/b")` -> `go.parent`, `go:setParent(p [, worldPositionStays])`, `go.childCount`, `go:getChild(i)` (0-based), `go:findChild("a/b")`, plus `go:getChildren()`; C++ `getParent()`, `setParent`, `getChildCount()`, `getChild`, `getChildren`, `findChild` | `addChild`, `removeParent` only (no way to read the parent or the children) |
| `Vector3.Lerp` (t clamped), `Vector3.LerpUnclamped`, `Vector3.MoveTowards` (also Vector2, Vector4) -> `a:lerp(b, t)` / `Vector3.lerp(a, b, t)`, `lerpUnclamped`, `moveTowards`; C++ the same | `Vector3::lerp` unclamped, C++ only |
| `Quaternion.Euler(x, y, z)`, `Quaternion.AngleAxis(angle, axis)` -> `Quaternion.euler(x, y, z, RotationOrder.YXZ)`, `Quaternion.angleAxis(angle, axis)`; C++ `Quaternion(x, y, z, RotationOrder::YXZ)`, `Quaternion(angle, axis)` | `Quaternion(x, y, z, RotationOrder)` (from Lua it never ran: four numbers are `(w, x, y, z)`) |
| `Bounds` corners (`GetCorners` of a hand-written helper) -> `AABB:getCorners()` / `OBB:getCorners()` (8 `Vector3`) | one corner |
| `Rigidbody2D.AddForce` (always wakes the body) -> `applyForce(f, p [, wake = true])` and the other force/impulse methods | `wake` read as false when left out |
| Add Component > Scripts > a script, dragging a script onto a GameObject (Inspector or Hierarchy) -> the same: Add Component and the Script component's Add Script list the project's scripts; drops attach | Add Script added an empty C++ entry |
| `GameObject.Find`, `GameObject.FindWithTag`, `FindGameObjectsWithTag`, `Object.FindObjectOfType<T>()`, `FindObjectsOfType<T>(includeInactive)` -> `GameObject.find`, `findWithTag`, `findGameObjectsWithTag`, `findObjectOfType("T")`, `findObjectsOfType("T", includeInactive)` (every running scene) | `scene:findEntity`, `scene:findByTag` (one scene) |
| `Object.DontDestroyOnLoad(gameObject)` -> `DontDestroyOnLoad(self)` (global) or `GameObject.dontDestroyOnLoad(obj)`; C++ `ScriptBase::dontDestroyOnLoad()`; root GameObjects only, the whole hierarchy moves with its running state ([lua-api.md](mcp/guide/lua-api.md) 2.8.1) | none (new) |
| The "DontDestroyOnLoad" scene (Hierarchy in Play) -> the persistent scene `SceneManager.persistentScene`, a scene layer above the loaded scenes (Hierarchy row "DontDestroyOnLoad" in Play; MCP running scene with `persistent: true`) | none (new) |
| `SceneManager.MoveGameObjectToScene(go, scene)` -> `SceneManager.moveGameObjectToScene(obj, scene)` (C++ `SceneManager::moveGameObjectToScene`) | none (new) |
| Singleton pattern `if (instance == null) { instance = this; DontDestroyOnLoad(gameObject); } else if (instance != this) Destroy(gameObject);` -> `if GameObject.persistSingleton(self) ~= self then return end` in `init` (C++ `persistSingleton<T>()`); module tables are per instance, so no `static Instance` | none (new) |
| `UnityEvent` / C# `event` (`AddListener` / `+=`, `RemoveListener` / `-=`, `Invoke`) -> `Event()` (`addListener`, `removeListener`, `invoke`); `-=` of an engine or component event -> `UnregisterEngineEvent` / `UnregisterEvent` | none (new): no unregister from Lua |
| none: `UnityEvent` has no veto or listener order; C# `System.ComponentModel.CancelEventArgs` (`Cancel`) | none (new): `CancellableEvent()`, whose listeners get a `CancelEventArgs` first (`e:cancel()`, `e.cancelled`) and whose `invoke` returns whether one cancelled; every `Event` listener takes a `priority` (`Event.MONITOR` runs after the decision) |
| `PrefabAsset` (what a Prefab script property holds; `PrefabAsset.load("path")`) | none (new) |
| `PrefabManager` (the build's prefab registry: `findPrefab`, `getPrefabNames`, `prefabCount`) | `BundleManager` |
| `PrefabComponent` | `BundleComponent` |
| `GameObject:getRigidbody2D()`, `getRigidbody()` | `Object:getBody2D()`, `getBody3D()` |
| `AudioSource:getGameObject()` | `Sound:getObject()` |
| `Collider2DType`, `Collider3DType`, `RigidbodyMotionQuality` | `Shape2DType`, `Shape3DType`, `Body3DMotionQuality` |
| `AudioSourceState`, `AudioSourceAttenuation` | `SoundState`, `SoundAttenuation` |
| `LayoutGroupType`, `ShadowCaster2DShape` | `ContainerType`, `Occluder2DShape` |
| Legacy `Animation` component (`Play`, `CrossFade`, `Blend`, `PlayQueued`, `AnimationState`, Animation Events) | none (new): `AnimationPlayer` / `AnimationPlayerComponent` (Add Component > Animation > Animation Player; `gameObject:getAnimationPlayer()`, nil without one): `play`, `crossFade`, `blend`, `queue`, `getState` (an `AnimationState`), `onEvent` (one `AnimationEvent`), `onFinish` |
| `Animator` (`SetFloat`, `SetInteger`, `SetBool`, `SetTrigger`, `Play`, `CrossFade`, `CrossFadeInFixedTime`, `GetCurrentAnimatorStateInfo`, `IsInTransition`, `SetLayerWeight`, `SetIKPosition`, `GetBoneTransform`, `applyRootMotion`, `deltaPosition`, `OnAnimatorMove`, StateMachineBehaviour enter / exit) | none (new): `Animator` / `AnimatorComponent` (Add Component > Animation > Animator; `gameObject:getAnimator()`): `setFloat`, `setInteger`, `setBool`, `setTrigger`, `play`, `crossFade`, `crossFadeInFixedTime`, `getCurrentState` (an `AnimatorStateInfo`), `isInTransition`, `setLayerWeight`, `setIKTarget`, `getBonePosition` / `getBoneRotation`, `applyRootMotion`, `getDeltaPosition`, `onAnimatorMove`, `onStateEnter` / `onStateExit`; montages: `playMontage`, `onMontageEnded` |
| none: the old JasperEngine name, kept | `Animation` / `AnimationComponent` (Add Component > Animation > Animation) is not Unity's Animation component: it is JasperEngine's entity sequence of actions (keyframe tracks targeting scene GameObjects, tweens, sprite animations, particles, nested animations). Unity's legacy Animation component is the Animation Player |
| An Animator state's Cycle Offset (normalized), DOTween's `Goto(t)` before a tween plays | none (new): an action's Start Offset (`startOffset`, seconds of its own time) and Random Start (`randomStart`, a random point of one cycle, the same every playthrough) for each new run in Play (Inspector Action rows; MCP edit_animation `random_start`, set_properties `action.startOffset`) |
| none: Unity has no live pose-to-pose player (the closest is an Animator with a humanoid Avatar, its `Animator.speed` and layer weight) | none (new): `PoseAnimator` / `PoseAnimatorComponent` (Add Component > Animation > Pose Animator; `model:getPoseAnimator()`) plays a `.poseanim` pose animation live on a humanoid Model |
| none: Unity has no built-in vertex animation player | none (new): `VertexAnimator` / `VertexAnimatorComponent` (Add Component > Animation > Vertex Animator; `gameObject:getVertexAnimator()`, nil without one) plays a `.vat` on the GameObject and on each instance of its Instanced Mesh: `play`, `crossFade`, `blend`, `queue`, `playInstance`, `crossFadeInstance`, `playAll`, `getSocketPose`, `onEvent`, `onFinish`, `onInstanceEvent` |
| `Input.GetAxis`, `GetAxisRaw`, `GetButton`, `GetButtonDown`, `GetButtonUp` (Input Manager axes) | none (new): `Input.getAxis`, `getAxisRaw`, `getButton`, `getButtonDown`, `getButtonUp`, plus `Input.getVector` (Godot's `get_vector`) and `Engine.onButtonDown` / `onButtonUp` |
| `Input.GetKey`, `GetKeyDown`, `GetKeyUp`, `GetMouseButton`, `GetMouseButtonDown`, `GetMouseButtonUp`, `anyKey`, `anyKeyDown`, `inputString`, `mouseScrollDelta` | `Input.isKeyPressed` (held only; kept); new: `Input.getKey`, `getKeyDown`, `getKeyUp`, `getMouseButton`, `getMouseButtonDown`, `getMouseButtonUp`, `anyKey`, `anyKeyDown`, `inputString`, `mouseScrollDelta`, `mouseDelta` |
| `KeyCode.Space`, `KeyCode.LeftControl`, `KeyCode.Mouse0`, `KeyCode.JoystickButton0` | `Input.KEY_SPACE`, `Input.KEY_LEFT_CONTROL`, `Input.MOUSE_BUTTON_LEFT`, `Input.GAMEPAD_BUTTON_A`; as control names (bindings, `Input.getKeyDown("...")`): `"space"`, `"left_control"`, `"mouse_left"`, `"gamepad_a"` |
| `Touch` (`fingerId`, `phase`, `position`, `deltaPosition`, `deltaTime`, `tapCount`), `TouchPhase`, `Input.touches`, `touchCount`, `GetTouch`, `multiTouchEnabled`, `touchSupported` | `Input.getTouches()` returned `{pointer, position}` tables; now `Touch` (same fields plus `startPosition`; `pointer` kept as the old name of `fingerId`), `TouchPhase`, `Input.touches`, `touchCount`, `getTouch`, `getTouchById`, `multiTouchEnabled`, `touchSupported` |
| `Input.simulateMouseWithTouches` | `Engine.callMouseInTouchEvent` |
| Input System touch simulation (`TouchSimulation.Enable()`: the mouse acts as a finger) | none (new): Project Settings > Input > Simulate Touch From Mouse (`input.simulate_touch_from_mouse`): `Engine.callTouchInMouseEvent` at the start of Play and of desktop and web builds; the Game view's Simulate Touch is a per-user preference for testing |
| `new GameObject().AddComponent<Camera>()` (aims with its Transform rotation), `transform.LookAt(target)` | `cam = Camera(scene); cam.useTarget = false` aims with its rotation (`Camera(scene)` alone starts in target mode, looking at the origin); `cam:setTarget(x, y, z)` or `cam.target = v` turns target (look-at) mode on again |
| A camera's `transform.forward` -> `cam:getWorldForward()`, the way it looks (`getWorldDirection()` is the camera's +Z, the opposite way, as in OpenGL) | `-cam:getWorldDirection()` |
| `Camera.WorldToScreenPoint(p)`, `ScreenToWorldPoint(v)`, `ScreenPointToRay(p)` -> `cam:worldToScreenPoint(v3)` (canvas pixels from the top-left, z the distance in front), `cam:screenToWorldPoint(Vector3(x, y, distance))`, `cam:screenToRay(x, y)`: the camera's pose now, a move earlier in the frame included | `screenToRay` only, from the last update's matrices |
| Input System: on-screen controls, `InputAction`, rebinding (`PerformInteractiveRebinding`, `SaveBindingOverridesAsJson`, `LoadBindingOverridesFromJson`) | none (new): virtual sources (`Input.simulateButton`, `simulateAxis`, `addAxisDelta`, `InputActions::setSourceValue` in C++), `Input.getPressedControl`, `Input.setBindings`, `exportBindings`, `importBindings` |
| EventSystem interfaces (`IPointerDownHandler`, `IPointerUpHandler`, `IPointerClickHandler`, `IPointerEnterHandler`, `IPointerExitHandler`, `IInitializePotentialDragHandler`, `IBeginDragHandler`, `IDragHandler`, `IEndDragHandler`, `IDropHandler`, `IScrollHandler`) | none (new): script methods `onPointerDown(e)`, `onPointerUp`, `onPointerClick`, `onPointerEnter`, `onPointerExit`, `onInitializePotentialDrag`, `onBeginDrag`, `onDrag`, `onEndDrag`, `onDrop`, `onScroll` (lua-api 1.7); the legacy `UIComponent.onPointerDown(x, y)` events stay |
| `PointerEventData` (`pointerId`, `position`, `delta`, `pressPosition`, `button`, `clickCount`, `dragging`, `pointerPress`, `pointerDrag`, `useDragThreshold`, `Use()`) | none (new): `PointerEventData` (same names, `use()`; `position`, `delta` in canvas px as Unity's screen px, `uiPosition`, `uiDelta` in the Canvas Scaler's UI units) |
| `EventSystem.current.IsPointerOverGameObject([pointerId])` | none (new): `Input.isPointerOverUI([pointerId])` (component UI and HTML content) |
| Input System `OnScreenStick`, `OnScreenButton`; Joystick Pack `FixedJoystick` / `FloatingJoystick` / `VariableJoystick` / `DynamicJoystick` | none (new): On-Screen Stick (`OnScreenStick`, `mode` `FIXED` / `FLOATING` / `DYNAMIC`; Joystick Pack's Variable = Dynamic), On-Screen Button (`OnScreenButton`), Touch Area (`TouchArea`, a drag feeding `Mouse X` / `Mouse Y`); HTML `<onscreen-stick>`, `<onscreen-button>`, `<touch-area>`. They write input actions (a flat Input Manager name or `Map/Action`) instead of control paths |
| `Physics` / `Physics2D` (`ignoreLayerCollision`, `getIgnoreLayerCollision`, `getLayerCollisionMask`, `setLayerCollisionMask`, `raycast`, `raycastAll`, `ALL_LAYERS`, `DEFAULT_RAYCAST_LAYERS`, `IGNORE_RAYCAST_LAYER`) | none (new) |
| `OnCollisionEnter/Stay/Exit(Collision)`, `OnTriggerEnter/Stay/Exit(Collider)`, and the `...2D` ones -> `onCollisionEnter/Stay/Exit`, `onTriggerEnter/Stay/Exit`, `onCollisionEnter2D/Stay2D/Exit2D`, `onTriggerEnter2D/Stay2D/Exit2D` (Lua methods called by name, also on disabled scripts; C++ `ScriptBase` overrides); after the fixed step, on the main thread ([physics.md](mcp/guide/physics.md)) | global events only (`beginContact2D`, `onContactAdded3D` on Jolt's job threads) |
| `Collision` (`gameObject`, `collider`, `rigidbody`, `contactCount`, `GetContact(i)`, `contacts`, `impulse`, `relativeVelocity`), `ContactPoint` (`point`, `normal`, `separation`, `impulse`, `thisCollider`, `otherCollider`), `ContactPoint2D` -> the same names lowerCamelCase (`getContact(i)` 0-based), plus `thisCollider` / `thisRigidbody` | none (new) |
| `Collision2D.otherCollider` / `otherRigidbody` (Unity: **this** side) -> the same (this side), plus the plain `thisCollider` / `thisRigidbody`; `collider` / `rigidbody` / `gameObject` are the other side's | none (new) |
| `WheelCollider` (`motorTorque`, `brakeTorque`, `steerAngle`, `suspensionSpring` `JointSpring`, `forwardFriction` / `sidewaysFriction` `WheelFrictionCurve`, `GetGroundHit(out WheelHit)`, `GetWorldPose(out pos, out rot)`, `isGrounded`, `rpm`, `sprungMass`) | none (new): Wheel Collider (`WheelColliderComponent`, Lua `WheelCollider`: `go:getWheelCollider()`), the same names lowerCamelCase; `wc:getGroundHit()` returns the WheelHit or nil, `wc:getWorldPose()` returns position, rotation; plus `driveTransform` (the GameObject follows the pose) and a Vehicle Drivetrain (engine, gear box, differentials) Unity has none of ([physics.md](mcp/guide/physics.md), "Vehicles") |
| `AreaEffector2D` (`useColliderMask`, `colliderMask`, `useGlobalAngle`, `forceAngle`, `forceMagnitude`, `forceVariation`, `drag`, `angularDrag`, `forceTarget`), `SurfaceEffector2D` (`speed`, `speedVariation`, `forceScale`) and a collider's Used By Effector | none (new): Area Effector 2D, Surface Effector 2D and their 3D twins Area Effector (`forceDirection`, `useGlobalDirection`) and Surface Effector (`direction`), the same names lowerCamelCase; they act through every collider of their GameObject's body (no Used By Effector switch); controllers opt in with `affectedByEffectors` ([physics.md](mcp/guide/physics.md), "Launch Pads, effectors and surfaces") |
| A child GameObject's collider with its own script -> a collider of the body whose `receiver` (Inspector "Send Callbacks To") is that GameObject | none (new) |
| Colliders on child GameObjects below a Rigidbody (a compound body) -> a Rigidbody (2D) on the child with `attachToParentBody` (Inspector "Attach To Parent Body"): its colliders join the parent's body, its scripts get their callbacks, `Collider.attachedRigidbody` is the parent's | none (new) |
| `Rigidbody.MovePosition`, `MoveRotation`, `Move`, `Rigidbody2D.MovePosition`, `MoveRotation`, `MovePositionAndRotation` -> `movePosition`, `moveRotation`, `movePositionAndRotation` (interpolated; a kinematic body moves by velocity); a teleport that interpolates -> `setPosition(p, true)` / `setRotation(q, true)` (2D `setAngle(a, true)`) | none (new) |
| Mesh Collider `convex` on a moving body (one hull) -> Decompose Into Convex Hulls on the Mesh collider (V-HACD, several hulls, baked into the scene; `edit_colliders` `decompose`); a Convex Hull collider is one hull | none (new) |
| `Physics.IgnoreCollision(a, b, ignore)` / `Physics2D.IgnoreCollision` (colliders) -> `Physics.ignoreCollision(a, b [, ignore])` / `Physics2D.ignoreCollision` on bodies (GameObjects or Rigidbodies): every collider of the pair | none (new) |
| `Physics.SphereCast`, `BoxCast`, `CapsuleCast` (and `...All`), `OverlapSphere`, `OverlapBox`, `OverlapCapsule`, `CheckSphere`, `CheckBox`, `CheckCapsule`, `ClosestPoint`, `Rigidbody.SweepTest` / `SweepTestAll`, `QueryTriggerInteraction`, `Physics.queriesHitTriggers`, `queriesHitBackfaces` -> the same names lowerCamelCase; casts return the hit or nil (no `out` argument), every query takes an options table last (`ignore`, `triggers`, `hitFromInside`, `hitBackfaces`) | none (new) |
| `Physics2D.CircleCast`, `BoxCast`, `CapsuleCast` (and `...All`), `OverlapCircle`, `OverlapBox`, `OverlapCapsule`, `OverlapPoint`, `OverlapArea` (and `...All`), `Rigidbody2D.Cast`, `CapsuleDirection2D`, `Physics2D.queriesHitTriggers`, `queriesStartInColliders` -> the same names lowerCamelCase (`rigidbody2d:cast` / `castAll` return hits); `queriesStartInColliders` defaults to **false** (Unity: true), so a ray or cast from inside a collider (a player's ground check) does not hit it | none (new) |
| `Physics.OverlapSphereNonAlloc` / `OverlapBoxNonAlloc` / `OverlapCapsuleNonAlloc`, `Physics2D.OverlapPointNonAlloc` / `OverlapCircleNonAlloc` / `OverlapBoxNonAlloc` / `OverlapCapsuleNonAlloc` / `OverlapAreaNonAlloc` -> the same names lowerCamelCase, Unity's argument order after the scene; `results` gets GameObject ids (no garbage, `#results` is the count), an optional `colliders` table their collider indices ([docs/scripting/spatial-queries.md](scripting/spatial-queries.md)) | none (new) |
| `Physics.queriesHitTriggers`, `Physics2D.queriesHitTriggers` in Project Settings (Physics > Queries Hit Triggers, Physics 2D > Queries Hit Triggers) | the same rows; project.yaml `physicsQueries`, applied at Play start and in players |
| What is drawn near a point, without colliders (a loop over Renderers' `bounds`) | none (new): `MeshRaycast.overlapSphere` / `overlapBox` (+ `NonAlloc`): drawn bounds, a Terrain's trees too (`MeshOverlapHit`, `MeshRaycast.TREE` / `DETAIL`) |
| `Physics.RaycastNonAlloc` / `Physics2D.Raycast` into a reused hit (no garbage per cast) | `Physics.raycastXYZ(scene, ox, oy, oz, dx, dy, dz, maxDistance, result)` / `Physics2D.raycastXY(scene, ox, oy, dx, dy, distance, result)`: numbers in, the closest hit's fields written into the kept table `result`, returns hit |
| `Rigidbody2D.IsTouching` / `GetContacts` count (is a wheel on the ground) | `rb:isTouching([colliderIndex])`, `rb:getContactCount([colliderIndex])`: the touching contacts of the body or one collider, without the `getColliderContacts` table |
| `RaycastHit` / `RaycastHit2D` (`point`, `normal`, `distance`, `collider`, `rigidbody`, `transform`) | `RayReturn` (alias `RaycastHit`): the same fields plus `gameObject`, `body` (entity), `colliderIndex`, `hit`; `transform` is the GameObject |
| `Shader.SetGlobalFloat`, `SetGlobalInt`, `SetGlobalVector`, `SetGlobalColor`, `SetGlobalMatrix`, `SetGlobalFloatArray`, `SetGlobalVectorArray`, `SetGlobalTexture`, `GetGlobal*`, `Shader.PropertyToID` | none (new): `Shader.setGlobalFloat`, `setGlobalInt`, ..., `getGlobal*`, `Shader.propertyToID`, plus `hasGlobal`, `getGlobalNames`, `resetGlobals`; shaders read them as members of a `u_vs_globals` / `u_fs_globals` block (or a texture uniform of the name); C++ `ShaderGlobals` ([shaders guide, Global values](mcp/guide/shaders.md#global-values)) |
| A material property a global feeds (Unity: the global applies when the material does not define the property) | none (new): an explicit binding, the Inspector's link button on a shader parameter row (`shaderGlobalBindings`, Lua `material:setShaderGlobalBinding(member, global)`) |
| none: Unity has no per-scene shader property defaults (closest: `Shader.SetGlobal*`, applied when the material leaves the property undefined) | none (new): Scene > Default Shaders > <Shader> Properties, the values every object drawn with the scene's default shader inherits (Revert to Scene Default on an override); Lua `scene:setDefaultShaderUniform(ShaderType.MESH, name, value)`; `set_shader_uniform` `shader_type` |
| QuickOutline `Outline` (Outline Mode: Outline All, Outline Visible, Outline Hidden, Outline And Silhouette, Silhouette Only; Outline Color, Outline Width) | none (new): the Outline component (Add Component > Rendering > Outline): the same modes, Outline Color, Outline Width in Width Units (Pixels or World), Include Children (a model root covers its skinned meshes); Lua `Outline(scene, entity)`, MCP `outline.*` ([materials guide, Outline](mcp/guide/materials.md#outline)) |
| `Shader.EnableKeyword` (global keywords) | not supported: shader features are per material (`setShaderFeature`) |

Unchanged: `Entity`, `Scene`, `Transform`, `Camera`, `Light`, `Light2D`, `Mesh`,
`Model`, `Sprite`, `Tilemap`, `Terrain`, `Fog`, `Mirror`, `ReflectionProbe`,
`Bone`, `Points`, `Image`, `Text`, `Button`, `Panel`, `Scrollbar`, `Progressbar`,
`Polygon`, `MeshPolygon`, `InstancedMesh`, `Action`, `Animation`,
`SpriteAnimation`, the keyframe tracks, `Joint2D`/`Joint3D`, `Contact2D`/`Contact3D`
and `CollideShapeResult3D`.

Unity's `VideoPlayer` is the **Video Player** component (`VideoPlayerComponent`, Lua
`VideoPlayer`: `gameObject:getVideoPlayer()`, Add Component > Video > Video Player): `source`,
`clip`, `url`, `playOnAwake`, `isLooping`, `renderMode`, `timeUpdateMode`, `audioOutputMode`,
`prepare()`, `play()`, `isPrepared`, `frame`, `frameCount`, the events `prepareCompleted` ->
`onPrepareCompleted` (likewise `started`, `loopPointReached`, `errorReceived`, `seekCompleted`,
`frameReady`). A `VideoClip` asset is the `clip` path of a video file (.mp4, .mov, .webm); a
`RenderTexture` target is the player's own texture, used through the `video|<entity>` texture link
(`player.texture`, `player:getFramebuffer()`); `SetDirectAudioVolume(0, v)` is `directVolume`.
Not offered: `DSPTime` (the audio follows the picture) and `APIOnly` audio. See
[mcp/guide/video.md](mcp/guide/video.md).

New, with no Unity counterpart: `FluidSimulation` / `FluidSimulationComponent`
(GameObject > Effects > Fluid Simulation, Pavel Dobryakov's WebGL fluid). Unity has no
built-in fluid component; there it takes a Custom Render Texture or compute-shader
solver of your own, or a package.

## Platform services (Application, SystemInfo, Screen, Handheld)

New: the engine had none of these. Unity's members became `System`, `Screen`, `Engine` and
`Input` ones (details: [platform-services.md](mcp/guide/platform-services.md)).

| Unity term | JasperEngine |
|---|---|
| `Application.OpenURL(url)` | `System.openURL(url)` (returns whether the system took it) |
| `Application.systemLanguage` | `System.getSystemLanguage()` (`SystemLanguage.*`, same names and values); codes: `System.getLanguageCode()`, `getRegionCode()`, `getLocale()`, `getPreferredLanguages()` |
| Unity Localization `LocalizationSettings.SelectedLocale` (titles only) | `TitleArt.setLanguage(code)`, `TitleArt.getLanguage()`, `TitleArt.onLanguageChanged`; a Title Art Renderer's `language`; Project Settings > Localization (`localization.languages`, `localization.default_language`) |
| `Application.targetFrameRate` | `Engine.targetFrameRate` (Project Settings > Player > Target Frame Rate) |
| `QualitySettings.vSyncCount` | `Engine.vSyncCount` (starts from Quality > VSync) |
| `QualitySettings.terrainDetailDistanceFactor` | `Engine.foliageDistanceScale` (starts from Quality > Foliage Distance; [instancing.md](rendering/instancing.md)) |
| `BillboardRenderer` facing (camera-facing, upright) | Instanced Mesh **Billboard**, **Cylindrical Billboard** |
| `Screen.orientation`, `Screen.autorotateToPortrait` / `PortraitUpsideDown` / `LandscapeLeft` / `LandscapeRight` | `Screen.orientation`, `Screen.autorotateTo*` (`ScreenOrientation.*`) |
| `Screen.sleepTimeout`, `SleepTimeout.NeverSleep` / `SystemSetting` | `Screen.sleepTimeout`, `SleepTimeout.*` |
| `Screen.dpi`, `Screen.currentResolution.refreshRateRatio` | `Screen.dpi`, `Screen.refreshRate` |
| `Screen.width`, `Screen.height` | `Screen.width`, `Screen.height` (the view's pixels, as `System.getScreenWidth()` / `getScreenHeight()`), or `Engine.canvasWidth` / `canvasHeight` (canvas units) |
| `Input.deviceOrientation` | `Input.deviceOrientation` (`DeviceOrientation.*`) |
| `OnApplicationFocus(bool)` | the `onApplicationFocus(focused)` script method, or `RegisterEngineEvent(self, "onFocus")` |
| `OnApplicationPause(true / false)` | the `onApplicationPause(paused)` script method, or `onPause` / `onResume` engine events |
| `Application.isFocused` | `Engine.isFocused` |
| `Application.runInBackground` | always on for desktops: an unfocused game keeps running, a minimized or hidden one updates without drawing (`Engine.isVisible`, `Engine.onVisibilityChanged`) |
| `Application.lowMemory` | `Engine.onLowMemory` |
| `Application.version`, `Application.identifier`, `Application.productName` | `System.getAppVersion()`, `getAppIdentifier()`, `getAppName()` |
| Android `versionCode`, iOS `CFBundleVersion` | `System.getAppBuild()` (an integer) |
| `SystemInfo.operatingSystem`, `deviceModel`, `deviceType`, `systemMemorySize`, `processorCount` | `System.getOperatingSystem()` (Unity's format), `getDeviceModel()`, `getDeviceType()`, `getSystemMemorySize()`, `getProcessorCount()`; also `getOperatingSystemVersion()`, `getAndroidApiLevel()` |
| `Application.isEditor` | `System.isEditor()` |
| `Application.internetReachability` | `System.getInternetReachability()` (`NetworkReachability.*`) |
| `Handheld.Vibrate()` | `System.vibrate([ms])`; iOS-style feedback: `System.hapticFeedback(HapticFeedback.*)` |
| Player > Default Orientation, Allowed Orientations for Auto Rotation | Project Settings > Player > Resolution and Presentation (`player.default_orientation`, `player.allowed_orientations`; shared by Android and iOS) |
| Device Simulator (orientation, language, `SystemInfo.deviceModel`, safe area, notch overlay) | the Game view's Device menu (device or Custom..., Rotate, Language), Device Overlay and Safe Area toggles; MCP `configure_game_view {device}` |
| `Screen.safeArea` (pixels, bottom-left origin) | `Screen.safeArea` (canvas units, top-left origin); pixels: `Screen.safeAreaPixels` (top-left); insets: `Screen.safeAreaInsets` (`EdgeInsets`) |
| `Screen.cutouts` | `Screen.cutouts` (canvas units; empty on iOS) |
| Community `SafeArea` script (Crystal SafeArea, a `CanvasHelper` safe panel) | the Safe Area component (GameObject > UI > Safe Area; per-edge Left/Top/Right/Bottom) |
| A banner margin added to the safe panel | `Screen.setExtraInsets(l, t, r, b [, "pixels"])` |
| Player > Android > *Render outside safe area* | the default Android fullscreen (the game draws under the cutout; `Screen.safeArea` keeps the UI out) |
| CSS `env(safe-area-inset-*)` (`viewport-fit=cover`) | the same in HTML UI documents (live); web export `web.viewport_fit_cover` |

## UI scaling, TextMesh Pro, UI particles

New with ui-scaling-text (details: [ui.md](mcp/guide/ui.md), HTML: [html-ui.md](mcp/guide/html-ui.md)).

| Unity term | JasperEngine |
|---|---|
| `CanvasScaler` (UI Scale Mode, Reference Resolution, Screen Match Mode, Match, Scale Factor, Physical Unit, Fallback Screen DPI) | the Canvas Scaler: Project Settings > Graphics > UI Scale (`graphics.ui_scale`), a scene's Canvas Scaler (scene setting `canvas_scaler`, Lua `scene:getCanvasScaler()`: `uiScaleMode`, `referenceResolution`, `screenMatchMode`, `matchWidthOrHeight`, `scaleFactor`, `physicalUnit`, `fallbackScreenDPI`); the extra mode Follow Game Canvas (default) keeps the game canvas |
| `CanvasScaler.ScaleMode.*`, `ScreenMatchMode.*`, `CanvasScaler.Unit.*` | `UIScaleMode.*`, `ScreenMatchMode.*`, `PhysicalUnit.*` (same names) |
| A script switching `matchWidthOrHeight` between 0 and 1 by aspect (`CanvasScaleAdjuster`) | Screen Match Mode Expand |
| `RectTransformUtility.ScreenPointToLocalPointInRectangle` (screen to canvas units) | `UI.canvasToUI(scene, point)` / `UI.uiToCanvas(scene, point)` |
| Game view resolution presets (fixed resolution, custom sizes) | the Game view's resolution menu (Resolutions, Add custom...); MCP `configure_game_view {resolution}` |
| TMP Outline (Thickness, Color) | Text `outlineWidth` (UI units), `outlineColor` |
| TMP Underlay (Offset, Softness, Dilate, Color) | Text `shadowEnabled`, `shadowOffset` (UI units, right-down), `shadowSoftness`, `shadowDilate`, `shadowColor` |
| TMP `maxVisibleCharacters` | Text `visibleCharacters` |
| Text Best Fit (Min Size, Max Size), TMP Auto Size (Font Size Min, Max) | Text `autoSize`, `fontSizeMin`, `fontSizeMax` (Inspector: Text > Auto Size): the largest whole size that fits the Text's fixed box; HTML: `text-autosize: <min> <max>` |
| `TextMesh`, `TextMeshPro` (3D) | Text Mesh component (`textmesh`, GameObject > 3D Object > Text): the Text drawn in the world, sizes in text units over Pixels Per Unit |
| a World Space canvas (clickable or rich-layout world UI) | a UI Document with `renderMode: world` |
| TextMesh Pro Effect (Waves, Grow, Unfold, Bounce, Sketch; Duration, Amplitude, Character Duration Ratio, Gradient + Mix, Repeat, AutoPlay, ForWords) | Text Effect component (`TextEffect` in Lua): layers Wave (amplitude 0.3 x TMP Amplitude em), Grow, Unfold, Bounce, Shake, Gradient (spread = Character Duration Ratio, mix add/multiply), `loop`, `autoPlay`, `forWords`; HTML: CSS `text-effect` |
| Coffee `UIParticle` (particles in a canvas) | a Particle System under the UI element (GameObject > UI > Particle System, `useUnscaledTime`); HTML: `<particle-system src="....prefab">` |
| `ParticleSystem.main.useUnscaledTime` | `ParticleSystem.useUnscaledTime` |

## Coroutines, timers and time

Rules and the frame order: [lua-api.md](mcp/guide/lua-api.md) 2.13 (Time) and 2.14 (coroutines
and timers); C++ timers: [cpp-scripting.md](mcp/guide/cpp-scripting.md).

| Unity term | JasperEngine name |
|---|---|
| `StartCoroutine(IEnumerator)` / `StartCoroutine("Name")` | `self:startCoroutine(fn, ...)` / `self:startCoroutine("name", ...)` (returns a `Coroutine`; `Coroutine.start(fn)` for code that is not a script) |
| `StopCoroutine(c)` / `StopCoroutine("Name")`, `StopAllCoroutines()` | `self:stopCoroutine(co)` / `self:stopCoroutine("name")` (or `co:stop()`), `self:stopAllCoroutines()` |
| `IEnumerator Start()` | `self:startCoroutine` from `init` (or `start`, which may wait, with the script lifecycle) |
| `yield return null` | `Coroutine.nextFrame()` (or `coroutine.yield()`) |
| `yield return new WaitForSeconds(t)` | `Coroutine.wait(t)` (game time; returns the seconds that passed) |
| `yield return new WaitForSecondsRealtime(t)` | `Coroutine.waitRealtime(t)` (unscaled; unlike Unity it stops while the app or the editor's Play is paused) |
| `yield return new WaitForFixedUpdate()`, `WaitForEndOfFrame()` | `Coroutine.waitForFixedUpdate()`, `Coroutine.waitForEndOfFrame()` |
| `yield return new WaitUntil(f)`, `WaitWhile(f)` | `Coroutine.waitUntil(f [, timeout])`, `Coroutine.waitWhile(f [, timeout])` (a timeout returns false) |
| `yield return StartCoroutine(x)`, `yield return www` / `yield return request.SendWebRequest()` | `Coroutine.waitFor(self:startCoroutine(x))` (true and its results), `Coroutine.waitFor(handle)` for anything with `isDone()`; or call `self:x()` directly (Lua yields through calls) |
| `Invoke("M", t)`, `InvokeRepeating("M", t, r)`, `CancelInvoke(["M"])`, `IsInvoking(["M"])` | `self:invoke("m", t)`, `self:invokeRepeating("m", t, r)`, `self:cancelInvoke(["m" or timer])`, `self:isInvoking([...])` (also with a function; `unscaled` flag); C++ `ScriptBase::invoke(fn, t)`, `invokeRepeating`, `cancelInvoke(id)` |
| `LeanTween.delayedCall(t, fn)`, DOTween `DOVirtual.DelayedCall` | `self:invoke(fn, t)` or `Timer.after(t, fn [, {owner = self, unscaled = true}])`; repeating `Timer.every(r, fn)`; C++ `jasperengine::Timer::after` |
| `Time.deltaTime`, `unscaledDeltaTime`, `fixedDeltaTime`, `fixedUnscaledDeltaTime` | `Time.deltaTime`, `Time.unscaledDeltaTime`, `Time.fixedDeltaTime`, `Time.fixedUnscaledDeltaTime` (also `Engine.deltatime`, `Engine.unscaledDeltatime`, `Engine.updateTime`) |
| `Time.time`, `fixedTime`, `unscaledTime`, `realtimeSinceStartup`, `timeSinceLevelLoad`, `frameCount` | the same names on `Time` (`Engine.gameTime`, `Engine.frameCount`) |
| `Time.timeScale`, `maximumDeltaTime`, `captureDeltaTime`, `smoothDeltaTime`, `inFixedTimeStep` | the same names on `Time` (`Engine.timeScale`, `Engine.maxDeltatime`, `Engine.fixedDeltatime`: a fixed frame delta, not the fixed step) |
| Image (Sliced) `pixelsPerUnitMultiplier` | `image.pixelsPerUnitMultiplier`: the patch margins draw at margin / it; a port puts sprite PPU / Canvas Reference PPU x Unity's multiplier there ([mcp/guide/ui.md](mcp/guide/ui.md)) |
| RectMask2D / Mask over an Image's children | `image.clipChildren` (Clip Children, at the patch margins); an Image the editor makes clips nothing, as Unity's |
| TMP Settings > Default Font Asset | Project Settings > UI > Default Font (`ui.default_font`, Lua `UI.defaultFont`) for every Text without a font |
| Project Settings > Time > Fixed Timestep, Maximum Allowed Timestep | none (new): Project Settings > Time (`time.fixed_timestep`, `time.maximum_delta_time`), set before `init` in builds and at Play start, back to the defaults at Play stop; beyond Unity, a scene's Fixed Timestep (Inspector > Scene > Time, `fixed_timestep`, Lua `scene.fixedTimestep`) applies while it is the main scene |
| Time settings: Maximum Allowed Timestep (no fixed step dropped within it) | `Time.maximumDeltaTime`: the fixed steps a frame runs at most, whatever the time scale; `Time.maximumFixedStepsPerFrame` above 0 lowers that cap (steps past it: `Time.droppedFixedSteps`) |
| (no Unity equivalent) | Project Settings > Time > Smooth Start Frames, `Time.smoothStartFrames`: the frames after a scene load capped at the fixed step |
| A shader's `_Time` (game time: held while paused, scaled by `Time.timeScale`); the Scene view's Always Refresh | the engine-written `sceneTime` member of a shader's custom block (`frame.time` stays the wall clock); library:water runs on it, `Water.getTime(scene)`; the Scene view's Rendering > Always Refresh (water, animated tiles and the shaders on the scene clock) |
| HDRP Planar Reflection Probe (Resolution, Culling Mask, Clipping Planes) on a water surface | library:water's `PLANAR_REFLECTION` feature with the scene's Planar Reflections settings (Resolution, Layers, Shadows, Far Clip Plane, Clip Plane Offset, Max Planes) |
| HDRP Water Excluder (a boat's hull keeping the water out) | Water Excluder (`WaterExcluderComponent`): Convex Hull of the GameObject's mesh, Box or Sphere; also dry for buoyancy, `Water.sample` and the underwater fade |
| HDRP Water Deformer (Bow Wave) and Water Foam Generator behind a moving boat | Water Wake (`WaterWakeComponent`): foam and Kelvin waves in the scene's wake map (Water Wakes scene settings) |

## Camera shake and camera follow

Rules, presets and the frame order: [camera.md](mcp/guide/camera.md) (users:
[docs/camera.md](camera.md)); Lua: [lua-api.md](mcp/guide/lua-api.md) 4.9.1.

| Unity term | JasperEngine name |
|---|---|
| MilkShake `Shaker` (component) | Camera Shaker component (`camerashaker`; Lua `CameraShaker`, `go:getCameraShaker()`): on a camera a view offset, the Transform never written |
| MilkShake `Shaker.ShakeAll(preset)`, `GlobalShakers`, `addToGlobalShakers` | `CameraShake.shake(preset)` on every shaker with `global` on (default on) |
| MilkShake `shaker.Shake(preset, seed)`, `ShakeFromPoint(point, maxDistance, preset)` | `shaker:shake(preset, {seed = s})`, `shaker:shakeAt(point, radius, preset)` / `CameraShake.shakeAt` |
| MilkShake `ShakePreset` (asset), `ShakeParameters` | Shake Preset: a `.shake` file (Assets > Create > Shake Preset) or a built-in name (`CameraShake.getPresetNames()`), or a Lua table |
| MilkShake `ShakeInstance`: `Stop(fade, true)`, `Pause(fade)`, `Resume(fade)`, `StrengthScale`, `RoughnessScale`, `State`, `IsFinished` | `ShakeInstance`: `stop([fade])`, `pause([fade])`, `resume([fade])`, `strengthScale`, `roughnessScale`, `state`, `isFinished()` (plus `isValid()`) |
| EZ Camera Shake `CameraShakePresets.Bump / HandheldCamera / Vibration` | built-ins `bump`, `handheld`, `vibration` (strength = magnitude / 2) |
| Trauma shake ("Juicing Your Cameras With Math") | `CameraShake.addTrauma(x)`, `traumaPower`, `traumaDecay`, `traumaMaxOffset`, `traumaMaxAngle` |
| Cinemachine Impulse Source (`GenerateImpulse`) / Impulse Listener (gain) | `CameraShake.shake` / `shakeAt` (distance falloff only, no propagation speed) / Camera Shaker (`positionScale`, `rotationScale`; `mode` "2d") |
| Cinemachine virtual camera follow (Transposer / Framing Transposer + Composer), simple cases | Camera Follow component (`camerafollow`): `target`, `offset` (`offsetSpace`), `damping`, `lookAt`, `deadZone` (2D), bounds; Obstacle Avoidance (Cinemachine Deoccluder: `avoidObstacles`, `obstacleRadius`, `obstacleLayers`, `obstacleMinDistance`, `obstacleRecoverTime`); no blending or priorities |
| `Mathf.SmoothDamp` in a hand-written follow script | Camera Follow `damping` (the same formula, per world axis) and `maxSpeed` |
| `transform.localPosition = shake` on a child camera (MilkShake's setup) | not needed: the shake is a view offset, put the Camera Shaker on the camera itself |

## Saves and data

| Unity term | JasperEngine name |
|---|---|
| `PlayerPrefs.GetInt/SetInt/GetFloat/SetFloat/GetString/SetString/HasKey/DeleteKey/DeleteAll/Save` | `PlayerPrefs.getInt/setInt/getFloat/setFloat/getString/setString/hasKey/deleteKey/deleteAll/save` (Lua), over the same store as `UserSettings` (`getIntegerForKey`, `setStringForKey`, ... and `hasKey`, `deleteKey`, `deleteAll`, `save`; C++ `jasperengine::UserSettings`) |
| Edit > Clear All PlayerPrefs | Edit > Clear User Settings (PlayerPrefs)...; MCP `user_settings` (list, get, set, delete, clear) |
| Save slots (a game's own; Unity has none built in; Unreal `USaveGame`, `SaveGameToSlot` / `LoadGameFromSlot` / `DoesSaveGameExist` / `DeleteGameInSlot` / `AsyncSaveGameToSlot`) | `SaveGame.write(slot, table)` / `SaveGame.read(slot)` / `exists` / `delete` (Lua; versions, migrations, backups: docs/saved-data.md); Window > General > Saved Data; MCP `user_settings` `store: "saves"` |
| `JsonUtility.ToJson` / `FromJson`, Newtonsoft `JsonConvert.SerializeObject` / `DeserializeObject`, `JObject` | `Json.encode(value [, opts])` / `Json.decode(text [, opts])` (tables, not typed classes; `Json.null`, `Json.array`, `Json.object`); C++ `nlohmann::json`, `jasperengine::LuaJson` |
| `Application.persistentDataPath` | `data://` (`System.getUserDataPath()`) |
| `File.ReadAllText` / `WriteAllText` / `AppendAllText` / `Exists` / `Delete`, `Directory.CreateDirectory` / `GetFileSystemEntries` | `File.readText` / `writeText` (atomic) / `appendText` / `exists` / `remove`, `File.makeDirs` / `File.list` (return `nil, message` on failure) |
| `Resources.Load<TextAsset>(path).text`, `StreamingAssets` files | `File.readText("asset://path")` (read-only, in the APK on Android too); `Json.readFile("asset://...")` |
| ScriptableObject, `[CreateAssetMenu]`, `List<T>` fields | Data Asset: a `.dataasset` of a data class (a Lua module marked `---@dataasset`, its `properties` the fields; `type = "list", of = ...`); Assets > Create > Data Asset > <class>; a script property typed with the class; Lua `DataAsset.load/loadAll/create`; MCP `edit_data_asset`: jasper://docs/lua-api 2.4.3 |

## 2D Animation and the PSD Importer

| Unity term | JasperEngine name |
|---|---|
| Sprite Skin (`SpriteSkin`: Root Bone, Bone Transforms) | Sprite Skin (Root Bone, Bones; Lua `SpriteSkin`), [sprites.md](sprites.md) |
| Skinning Editor (Create Bone, Auto Geometry, Auto Weights, Weight Brush, Preview Pose) | Window > 2D > Skinning Editor; MCP `edit_sprite_skin` |
| A sprite's bones, mesh and weights (`SpriteBone`, sprite geometry) | the frame's skin, kept in the source's meta (`import.spriteSkin`) |
| PSD Importer (`.psd`, `.psb`): Import Mode Individual Sprites, the generated prefab, Use Layer Grouping, Character Rig | Texture importer > Import Mode: Layers (sprites + prefab, groups as parents), Character Rig |

## Debugging

| Unity term | JasperEngine name |
|---|---|
| `Debug.Log`, `Debug.LogWarning`, `Debug.LogError` | `Log.print`, `Log.warn`, `Log.error` (Lua; any values, tab-joined like `print`), C++ `Log::print/warn/error` |
| `LogType` (`Log`, `Warning`, `Error`) | `LogLevel` (`INFO`, `VERBOSE`, `DEBUG`, `WARN`, `ERROR`) |
| `Application.logMessageReceived` (`condition, stackTrace, type`) | `Log.onMessageReceived` (`RegisterEvent(self, Log.onMessageReceived, "onLog")`, handler `(message, stackTrace, level)`), C++ `Log::addListener` |
| `Application.logMessageReceivedThreaded` | C++ `Log::addListener(fn, LogDelivery::AnyThread)` |
| `Debug.isDebugBuild`, the Development Build checkbox | `Engine.isDevelopmentBuild`: the editor's Play and exports built with the Debug build type |
| IngameDebugConsole (`DebugLogManager`, `DebugLogConsole.AddCommand`, `ExecuteCommand`, the popup) | `DebugOverlay` (`showConsole`, `toggleConsole`, `addCommand`, `executeCommand`; the popup and the backquote key), Project Settings > Debug |
| Graphy (FPS, RAM, audio monitors) | the debug overlay's stats panel (`DebugOverlay.statsMode`, F3) and `DebugOverlay.getStats()` |
| Game view Stats: SetPass calls (`UnityStats.setPassCalls`) | the Game view's Stats overlay and the debug overlay's "SetPass calls", `Profiler.frameStats().setPassCalls`, `DebugOverlay.getStats().setPassCalls`, `pipelines_applied` of `get_render_stats` |
| Dynamic Batching (Player Settings), SpriteRenderer batching | Dynamic Batching (Project Settings > Graphics, on by default; `Engine.dynamicBatching`): Sprites, small meshes and UI elements, [rendering/batching.md](rendering/batching.md) |
| Game view Stats: Batches, Saved by batching | the same lines in the Game view's Stats; MCP `get_render_stats` `batching` |
| Frame Debugger: "Why this draw call can't be batched with the previous one" | the Frame Debugger's Dynamic Batch rows (hover: the reason); MCP `get_render_stats batch_breaks` |

See [mcp/guide/debugging.md](mcp/guide/debugging.md).

## Native plugins

Details: jasper://docs/native-bridge.

| Unity term | JasperEngine name |
|---|---|
| `new AndroidJavaClass("com.me.X").CallStatic<T>("m", args)` | `Native.call("X", "m", ...)` (a public static method of a class in `plugins/native/android`; the full name works too) |
| `AndroidJavaProxy` callbacks, `UnitySendMessage` / `SendMessage` from native code | `NativeCall` (`Native.callAsync`: one result) or `JasperNative.emit(plugin, event, payload)` + `Native.on(plugin, event, fn)` |
| `[DllImport("__Internal")]` functions (iOS) | Objective-C/Swift class methods `+ (id)m:(NSArray*)args` in `plugins/native/ios` or `apple` |
| `.jslib` (`mergeInto(LibraryManager.library, ...)`), `SendMessage` (Web) | `plugins/native/web/*.js` with `JasperNative.register(name, {...})`, `JasperNative.emit` |
| `Assets/Plugins/Android`, `Assets/Plugins/iOS`, `Assets/Plugins/WebGL` | `plugins/native/android`, `plugins/native/ios` (or `apple`), `plugins/native/web` |
| Native C++ plugins (desktop `DllImport`) | `JASPERENGINE_NATIVE_PLUGIN(Name)` in `plugins/native/cpp` |
| External Dependency Manager `*Dependencies.xml` (`androidPackage`, `iosPod`) | `android.gradle_dependencies` + `android.gradle_repositories`, `ios.cocoapods` (Project Settings > Native Plugins) |
| `mainTemplate.gradle`, `gradleTemplate.properties`, custom `AndroidManifest.xml` | `android.gradle_*` settings, `android.manifest_xml` / `manifest_application_xml`, `plugins/native/android/AndroidManifest.xml` (merged) |
| `PostProcessBuild` Info.plist / capabilities edits | `ios.plist_entries`, `ios.plist_xml`, `ios.frameworks`, `ios.entitlements_xml`, `ios.swift_packages` |
| `PrivacyInfo.xcprivacy` in `Assets/Plugins/iOS` (Unity copies plugin privacy manifests into the Xcode project) | `PrivacyInfo.xcprivacy` in `plugins/native/ios` (or `apple`, `macos`), merged into the app's; the game's own entries: Project Settings > Player > iOS > Privacy Manifest (`apple.privacy_*`) |
| Google Mobile Ads Unity plugin, Unity IAP | a native plugin (`plugins/native`): docs/mcp/guide/native-bridge.md section 10 has an interstitial ads example |

## UI (Selectable, Button)

Details: [mcp/guide/ui.md](mcp/guide/ui.md) (Buttons, Keyboard, gamepad and TV navigation).

| Unity term | JasperEngine name |
|---|---|
| `Button.onClick` | `button.onClick` (Lua), `REGISTER_BUTTON_EVENT(onClick, method)` (C++): released over it, or a Submit while selected |
| `Selectable.interactable` | `Button.interactable` (the stored field is `disabled`; Inspector "Interactable") |
| `Selectable.transition` (`None`, `ColorTint`, `SpriteSwap`; `Animation` not built) | `Button.transition` (`NONE`, `COLOR_TINT`, `SPRITE_SWAP`, and `COLOR_TINT_AND_SPRITE_SWAP`, the default) |
| `ColorBlock.normalColor`, `highlightedColor`, `pressedColor`, `selectedColor`, `disabledColor`, `fadeDuration` | `colorNormal`, `colorHovered` (Inspector "Highlighted Color"), `colorPressed`, `colorSelected`, `colorDisabled`, `fadeDuration` (the colours replace the image colour; Unity multiplies) |
| `SpriteState.highlightedSprite`, `pressedSprite`, `selectedSprite`, `disabledSprite` | `textureHovered`, `texturePressed`, `textureSelected`, `textureDisabled` (`textureNormal` is the image's sprite) |
| `Navigation.mode` (`None`, `Horizontal`, `Vertical`, `Automatic`, `Explicit`), `wrapAround`, `selectOnUp/Down/Left/Right`, Visualize | `navigationMode` (`NavigationMode.*`), `wrapAround`, `selectOnUp/Down/Left/Right`, the Inspector's Visualize |
| `EventSystem.firstSelectedGameObject` | the Button's **Select On Enable** (`selectOnEnable`; also a menu shown later) |
| `EventSystem.current.currentSelectedGameObject`, `SetSelectedGameObject(go)`, `Selectable.Select()` | `UI.getSelected(scene)`, `UI.setSelected(scene, go)`, `button:select()` |
| `Selectable.FindSelectableOnUp()` ... | `button:findSelectableOnUp()` ... |
| `ISelectHandler.OnSelect`, `IDeselectHandler`, `IMoveHandler` (`AxisEventData.moveDir`), `ISubmitHandler`, `ICancelHandler` | script methods `onSelect(e)`, `onDeselect(e)`, `onMove(e)` (`e.moveDir`), `onSubmit(e)`, `onCancel(e)` |
| StandaloneInputModule: Submit (Enter, keypad Enter, Space, joystick button 0), Cancel (Escape, joystick button 1), Horizontal/Vertical | the same keys and gamepad A, B, d-pad and left stick, plus Tab / Shift+Tab and Android TV's remote |
| A pointer click selects a Selectable | only while its scene has a selection (a clicked HUD button never takes Space or the arrows from the game) |
| `Slider` (`value`, `minValue`, `maxValue`, `wholeNumbers`, `direction`, `normalizedValue`, `fillRect`, `handleRect`, `interactable`, `onValueChanged`, `SetValueWithoutNotify`); GameObject > UI > Slider | the Slider component (`slider`), Lua `Slider` with the same names (`setValueWithoutNotify`), `SliderDirection.LEFT_TO_RIGHT` ...; GameObject > UI > Slider, `create_ui` type `slider`; no keyboard or gamepad navigation ([mcp/guide/ui.md](mcp/guide/ui.md)) |

## UI (Canvas Group)

| Unity term | JasperEngine name |
|---|---|
| `CanvasGroup` (`alpha`, `interactable`, `blocksRaycasts`, `ignoreParentGroups`) | Canvas Group component (`canvasgroup`); Lua `CanvasGroup(scene, entity)` with the same fields plus `renderMode` (`PER_ELEMENT` = Unity, `FLATTEN` = CSS opacity), `object:getCanvasGroup()`; see [mcp/guide/ui.md](mcp/guide/ui.md) |
| `LeanTween.alphaCanvas(cg, to, time)`, DOTween `cg.DOFade(to, time)` | `group:fadeTo(to, time [, {ease, unscaled, deactivate, onComplete}])`, `fadeIn`, `fadeOut` |
| `CanvasRenderer.GetInheritedAlpha()` | `RectTransform:getInheritedAlpha()` |
| `Selectable.IsInteractable()` | `RectTransform:isInteractable()` |
| `Graphic.raycastTarget` | `RectTransform.ignoreEvents` (inverted: `ignoreEvents = true` is `raycastTarget = false`) |
| `ColorBlock.disabledColor` | `Button.colorDisabled` (default Unity's (200, 200, 200, 128)) |
| An Animation Clip's `m_Alpha` curve on a CanvasGroup | the property track `canvasgroup.alpha` (and `interactable`, `blocksRaycasts`, `ignoreParentGroups`) |
| Unity's quirk: a parent group at alpha 0 also hides an `ignoreParentGroups` child | not copied: the child shows at its own alpha |

## Networking

Details: jasper://docs/networking.

| Unity term | JasperEngine name |
|---|---|
| `UnityWebRequest.Get` / `Post` / `Put` / `Delete` / `Head` + `SendWebRequest()` | `Http.get` / `Http.post` / `Http.put` / `Http.delete` / `Http.head` (a callback on the main thread; also `Http.patch`, `Http.request{...}`); C++ `jasperengine::Http::send` |
| `UnityWebRequest.SetRequestHeader`, `timeout`, `redirectLimit` | options `headers`, `timeout` (seconds), `redirects` |
| `DownloadHandlerBuffer.text` / `.data` | `response.body` (`response:json()`, `responseType = "json"` -> `response.data`) |
| `DownloadHandlerFile` | `Http.download(url, "data://...")` |
| `DownloadHandlerTexture`, `UnityWebRequestTexture.GetTexture` (+ `Texture2D.LoadImage`, `Sprite.Create`) | `Http.getTexture(url, cb)` -> `response.textureData`, `image:setTexture(response.url, response.textureData)` |
| `UnityWebRequest.downloadProgress` | `request.progress`, option `onProgress` |
| `UnityWebRequest.Abort()` | `request:cancel()` (`Http.cancelAll()`) |
| `UnityWebRequest.result` / `error` / `responseCode` | `response.ok` + `response.errorCode`, `response.error`, `response.status` |
| `certificateHandler` accepting every certificate | option `verifyTls = false` (a test server only) |
| `UnityWebRequest.EscapeURL` / `UnEscapeURL` | `Http.encodeUrl` / `Http.decodeUrl` |
| Player Settings > Android > *Internet Access* (Auto / Require) | Project Settings > Android > Internet Access (`android.internet_access`: `auto` / `require`) |
| Player Settings > *Allow downloads over HTTP* | Project Settings > Player > Other Settings > Allow Insecure HTTP (`player.allow_insecure_http`) |

## Input

Unity's Input System is an `.inputactions` asset here (action maps, actions, bindings,
composites, control schemes, rebinding: Window > Input Actions, `InputActions.get("Map/Action")`),
and Unity's Input Manager is that asset's **Input Manager** map: named actions with bindings (Key or
Mouse Button, Gamepad Axis, Mouse Movement) and Unity's knobs (gravity, sensitivity, dead, snap,
invert), read by `Input.getAxis` / `getButton*` by name. A project without an asset has the same
11 defaults (`Horizontal`, `Vertical`, `Fire1`..`Fire3`, `Jump`, `Mouse X`, `Mouse Y`,
`Mouse ScrollWheel`, `Submit`, `Cancel`); Project Settings > Input edits the map (and makes the
asset). Differences: several bindings of an action add up and clamp (Unity takes the largest
same-named entry); the joystick dead zone is rescaled (Unity clips); `getButton` on an axis is
true for both sides; a click or key the UI consumed does not count; an unknown name logs once and
reads 0 (Unity throws). On-screen sticks and buttons feed the same actions, so
`Input.getAxis("Horizontal")` sums keyboard, gamepad and the touch stick. See
[mcp/guide/input.md](mcp/guide/input.md).

## Audio

The project has one Audio Mixer asset (`.mixer`, JSON), chosen in Project Settings > Audio and
edited in Window > Audio > Audio Mixer or with MCP `audio_mixer`. Without one every sound plays
through an implicit Master at 0 dB. See [mcp/guide/audio.md](mcp/guide/audio.md).

| Unity term | JasperEngine name |
|---|---|
| Audio Random Container | Sound Event (`.soundevent`, Assets > Create > Sound Event); `AudioSource.event`, Lua `Audio.play` |
| Timeline Audio Track (audio clips on a timeline), Animation Events that call a method playing a sound | audio cues on the clip's Audio lane (`.anim` `audio`: sound, source or snapshot cues, placed to the sample; MCP `edit_animation {clip, audio}`); on an entity Animation, audio actions and Mixer Snapshot actions (`AudioSnapshotComponent`) |
| A music manager script (crossfades, playlists, beat sync, stingers) | The music system: Lua `Audio.playMusic`, `Audio.playStinger`, `Audio.onMusicBeat`; a Sound Event as a playlist; Project Settings > Audio > Music Group |
| `AudioSource.PlayOneShot` of a Random Container | `AudioSource:playOneShot("x.soundevent")` |
| `AudioMixer` (asset) | `.mixer` asset (Assets > Create > Audio Mixer); Lua `AudioMixer` (static: the project's mixer) |
| `AudioMixerGroup`, `AudioSource.outputAudioMixerGroup` | mixer group; `AudioSource.outputGroup` (the group's name, "" = Master); Lua `AudioMixer.getGroup(name)` -> `AudioMixerGroup` |
| `AudioMixer.SetFloat` / `GetFloat` / `ClearFloat`, exposed parameters | `AudioMixer.setFloat(name, value [, seconds [, opts]])` / `getFloat(name)` / `clearFloat(name)`; expose in the Audio Mixer window (right-click a fader or a value) or `audio_mixer` op `expose`; "Remember" keeps script values in UserSettings |
| `AudioMixerSnapshot.TransitionTo`, `AudioMixer.TransitionToSnapshots`, `FindSnapshot` | `AudioMixer.transitionTo(name, seconds [, opts])`, `AudioMixer.transitionToSnapshots(names, weights, seconds)`, snapshots by name |
| Audio Mixer update mode Normal / Unscaled Time | mixer `updateMode` "scaled" / "unscaled"; per call `{unscaled = true}` |
| Lowpass / Highpass / Echo / SFX Reverb / ParamEQ / Distortion / Flange / Pitch Shifter / Chorus / Duck Volume effects | mixer effects `lowpass`, `highpass`, `bandpass`, `echo`, `reverb`, `equalizer`, `distortion`, `flanger`, `lofi`, `bassboost`, `pitchshift`, `chorus`, `duck`, `limiter` (up to 8 per group). Pitch Shifter: `pitch` is Unity's Pitch; FFT size, Overlap and Max channels have no equivalent; a Wet Mix in dB is `wet` = 10^(dB/20) |
| Audio Low Pass Filter, Audio High Pass Filter, Audio Echo Filter, Audio Chorus Filter, Audio Distortion Filter, Audio Reverb Filter (components) | effects of the Audio Source itself: `AudioSource.effects` (up to 4, `lowpass`, `highpass`, `echo`, `chorus`, `distortion`, `reverb` and the other mixer effects but `duck` and `limiter`); Add Component keeps Unity's names and adds the effect to the GameObject's Audio Source; Lua `sound:addEffect("lowpass")` -> `AudioSourceEffect` |
| `AudioLowPassFilter.cutoffFrequency`, `lowpassResonanceQ`; `AudioHighPassFilter.cutoffFrequency`, `highpassResonanceQ` | the effect's `cutoff` and `resonance` (`effect:setParameter("cutoff", 500 [, seconds])`) |
| `AudioSource.PlayOneShot(clip, volumeScale)` | `sound:playOneShot(path [, volumeScale])` (up to `maxVoices` overlapping voices) |
| Several `AudioSource`s on one GameObject, `GetComponents<AudioSource>()` | Add Component > Audio Source again (MCP `add_component`: the further one's entity in `added[].audio_source`); Lua `AudioSource.getAll(gameObject)` / `add(gameObject)` / `remove(source)`; a further one is a hidden child entity |
| `AudioSource.PlayClipAtPoint(clip, position, volume)` | `AudioSource.playClipAtPoint(scene, path, position [, volume [, group]])` |
| AudioClip Load Type Decompress On Load / Compressed In Memory / Streaming | `AudioSource.loadType` (`AudioLoadType.DecompressOnLoad` / `CompressedInMemory` / `Streaming`, default `Auto`: streams files of 1 MiB and more): per source, not a clip import setting |
| `AudioImporter` | `.meta` section `import.audioImporter` (Inspector's Import Settings, MCP `set_audio_import_settings`) |
| AudioClip import settings | `type`, `gain_db`, `trim_head_ms`, `trim_tail_ms`, `fade_in_ms`, `fade_out_ms`, `loop_start_ms`, `loop_end_ms`, `force_to_mono`, `music` (tempo), `load_type`, and the export cook's keys; the engine plays them in Play and in exports (see [mcp/guide/sound.md](mcp/guide/sound.md)) |
| `AudioImporter.forceToMono` (Force To Mono) | Import Settings' Force To Mono, key `force_to_mono`: `off`, `on`, `auto` (mono when the file's measured stereo width `side_mid_db` is at most -18 dB); `AudioSource.channels` reads 1 |
| `AudioImporterSampleSettings` (Compression Format, Quality, Sample Rate Setting, per-platform overrides) | Import Settings' Export tabs (Default, Desktop, Mobile, Web): `compression_format` (`original`, `vorbis`), `quality` (libvorbis's quality x 100), `sample_rate_setting` (`preserve`, `optimize`, `override`), `sample_rate`, and a `platforms` block; the project's per-platform defaults in Project Settings > Audio > Import Defaults. Exports only: Play plays the source |
| `AudioSource.pitch` | `pitch` (= `speed`) |
| `AudioSource.priority`, Project Settings Real / Virtual Voices | `priority` (0..256, 128); Project Settings > Audio Max Real Voices (32) and Max Voices (256) |
| `AudioSource.ignoreListenerPause`, `AudioListener.pause`, `AudioListener.volume` | the same names (`AudioListener.volume` = `AudioSystem.globalVolume`) |
| Audio Listener (component) | Audio Listener (`audiolistener`): where 3D sounds are heard from; without one the main camera hears |
| Audio Reverb Zone | Audio Reverb Zone (`audioreverbzone`): drives a mixer group's Reverb effect by the listener's distance (no presets) |
| An ambience manager script (random one-shots round the player, area loops) | A Sound Event's `scatter` block and the Ambience Zone component (`ambiencezone`); Lua `Audio.setAmbience` |
| An occlusion plugin (Steam Audio, Resonance) | `AudioSource.occlusion`: a ray from the listener lowers the volume and the source's Low Pass cutoff |
| `AudioSettings.dspTime`, `AudioSource.PlayScheduled`, `AudioSource.time` heard | `AudioSystem.getDspTime()`, `AudioSource:playScheduled(dspTime)`, `AudioSource:getPlaybackTime()`, `AudioSystem.getOutputLatency()` |
| `AudioSource.spatialBlend` (2D / 3D slider) | `spatialBlend` (Inspector Spatial Blend, 0 = 2D .. 1 = 3D); every new Audio Source is a GameObject, 2D at 0; `sound3D` sets 0 or 1 |
| A looping `AudioSource` made for one sound (`loop = true`, then `Play`) | `Audio.play(path, {loop = true})` -> `SoundHandle` (`stop()` ends it), or an Audio Source with `looping` |
| volume fades (tweens, `DOFade`) | `sound:fadeIn(seconds)`, `fadeOut(seconds [, {pause = true}])`, `fadeTo(volume, seconds)` |

## Terrain

Details: [mcp/guide/terrain.md](mcp/guide/terrain.md) (`jasper://docs/terrain`).

| Unity term | JasperEngine name |
|---|---|
| Terrain | the Terrain component (`TerrainComponent`), Window > Terrain |
| Terrain Layer (Paint Texture) | an entry of `surfaceLayers` (up to 9); MCP `set_terrain_maps layers` |
| Splat map / control texture (`TerrainData.alphamapTextures`) | `blendMaps` (up to 3; slot i weights layers 3i..3i+2); MCP `set_terrain_maps blendmap {index}` |
| Details (Paint Details), Detail Mesh (`TerrainData.detailPrototypes`) | detail layers: `foliageLayers`, the Terrain window's "Detail layer"; MCP `edit_terrain_details` |
| detail density (`SetDetailLayer`) | a detail layer's density map, painted with Paint Density (`sculpt_terrain paint_density`) |

## Lighting, sky and post-processing

| Unity term | JasperEngine |
|---|---|
| `RenderSettings.skybox = null`, a disabled skybox | `Skybox.visible = false` (the sky stops drawing, its lighting stays) or an inactive sky entity |
| Skybox/Panoramic (Latitude Longitude, 360 degrees), `_Rotation` r | `library:panoramic_sky`, `rotation` = (r + 270) mod 360 (Unity's image centre faces Unity's +X, the engine's -Z at rotation 0; a Unity direction (x, y, z) is the engine's (-x, y, z)). Mobile: its Per-Vertex Mapping feature (`VERTEX_MAPPING`) |
| Skybox/Cubemap (or 6 Sided), `_Rotation` r | the Skybox's six faces with +X and -X swapped and each face mirrored left to right, `rotation` = -r (the engine samples the cube in its own right-handed space) |
| Post-processing Vignette: Intensity, Smoothness, Rounded; a custom vignette `smoothstep(start, end, r)` | Vignette: Intensity, Falloff Smoothness (`vignetteSmoothness`) or Radii (`vignetteStart`, `vignetteEnd`: radii where 1 is the middle of the screen's edge), Roundness |
| Color Lookup (a strip of N*N x N, green 0 at the bottom row) | Color Grading > LUT Texture; Flip Green (`lutFlipGreen`) for a strip whose green 0 is its top row |

## Layers and physics

Each physics backend has its Layer Collision Matrix (Project Settings > Physics for
Jolt, Physics 2D for Box2D), saved in `project.yaml` as the layer pairs that do not
collide (`ignoredLayerCollisions: {physics: [[8, 9]], physics2D: [...]}`). Bodies on a
disabled pair pass through each other and report no contact or trigger events. The
matrix gates first: a pair it allows still needs the colliders' category and mask bits
(`setBitsFilter`, and the 2D group index) to match. `Physics.ignoreLayerCollision` and
the `Physics2D` one change it at runtime; in the editor that lasts until Play stops.
Changing a GameObject's layer re-filters its Rigidbody (2D) before the next step.

Ray casts take a layer mask (`LayerMask.getMask(...)`, `Physics.ALL_LAYERS`):
`Physics.raycast(scene, ray [, layerMask [, options]])`,
`Physics.raycast(scene, origin, direction, maxDistance [, layerMask [, options]])` and `raycastAll`,
and the `Physics2D` ones with `Vector2` origin and direction. As in Unity, a 3D ray that starts
inside a collider does not hit it (`options.hitFromInside` reports it at 0). Without a mask they use
`DEFAULT_RAYCAST_LAYERS`, every layer but Ignore Raycast; so do the scene queries of
`Ray:intersects`. With a `Ray`, `distance` is the fraction of `ray.direction`; with an
origin, a direction and a distance it is in world units (scene units in 2D).

## 2D physics: Unity names and their JasperEngine counterparts

| Unity | JasperEngine |
|---|---|
| `WheelJoint2D`, `HingeJoint2D`, `SliderJoint2D`, `DistanceJoint2D`, `SpringJoint2D`, `FixedJoint2D`, `RelativeJoint2D`, `FrictionJoint2D`, `TargetJoint2D` | one `Joint2D` component (Hierarchy > Physics > Joint 2D) with `type` `WHEEL`, `REVOLUTE`, `PRISMATIC`, `DISTANCE`, `DISTANCE` + `enableSpring`, `WELD`, `MOTOR`, `MOTOR` + `correctionFactor = 0`, `MOUSE` |
| `connectedBody` | `bodyB` (alias `connectedBody`); the joint's own Rigidbody 2D is `bodyA` |
| `gameObject.AddComponent<WheelJoint2D>()`, `GetComponents<Joint2D>()` | `go:addJoint2D(Joint2DType.WHEEL)` (a child joint GameObject with bodyA = `go`), `go:getJoints2D()` (the joints whose bodyA is `go`) |
| `anchor`, `connectedAnchor`, `autoConfigureConnectedAnchor` | `anchorA`, `anchorB` (aliases `anchor`, `connectedAnchor`), `autoAnchors`, with `anchorSpace = LOCAL` |
| `suspension.frequency`, `suspension.dampingRatio`, `suspension.angle` | `frequency`, `dampingRatio`, `axis` (angle 90 = `(0, 1)`) |
| `useMotor`, `motor.motorSpeed`, `motor.maxMotorTorque` | `useMotor`, `motorSpeed` (deg/s), `maxMotorTorque` (`maxMotorForce` for sliders and distance) |
| `useLimits`, `limits.min/max` (hinge), `limits` (slider) | `useLimits`, `lowerAngle` / `upperAngle`, `lowerTranslation` / `upperTranslation` |
| `maxDistanceOnly`, `autoConfigureDistance`, `distance` | `rope`, `autoLength`, `length` |
| `breakForce`, `breakTorque`, `breakAction` (`JointBreakAction2D`) | `breakForce`, `breakTorque`, `breakAction` (`JointBreakAction.IGNORE` / `CALLBACK_ONLY` / `DISABLE` / `DESTROY`) |
| `OnJointBreak2D(Joint2D)` | `onJointBreak2D(self, joint)` (Lua), `onJointBreak2D(Joint2D&)` (C++ `ScriptBase`) |
| `reactionForce`, `reactionTorque`, `jointAngle`, `jointSpeed`, `jointTranslation`, `GetMotorTorque` | `reactionForce`, `reactionTorque`, `jointAngle`, `jointSpeed`, `jointTranslation`, `motorTorque` |
| `PolygonCollider2D` | a `POLYGON` collider (any number of points, concave split in convex pieces; one path per collider) |
| `EdgeCollider2D` | a `CHAIN` collider (2+ points) |
| `PhysicsMaterial2D` (`friction`, `bounciness`) | `PhysicsMaterial` (`.physicsmaterial`, Create > Physics Material 2D), shared with 3D, with `frictionCombine` / `bounceCombine` (Unity 2D's `Mean` is `geometric_mean`; the name `mean` is read as it) |
| `Rigidbody2D.sharedMaterial`, `Collider2D.sharedMaterial` | the body's `material`, the collider's `material` |
| `useAutoMass`, `mass`, `centerOfMass`, `inertia` | `useAutoMass`, `mass`, `centerOfMass` (+ `autoCenterOfMass`), `inertia` (+ `autoInertia`) |
| `drag`, `angularDrag`, `gravityScale`, `freezeRotation` | `linearDamping`, `angularDamping`, `gravityScale`, `fixedRotation` |
| `collisionDetectionMode` (`CollisionDetectionMode2D`), `sleepMode` (`RigidbodySleepMode2D`) | `collisionDetection`, `sleepingMode` (same enum names) |
| `isTrigger` (a collider) | the collider's `sensor` (`setColliderTrigger(i, b)`) |
| Physics 2D settings: Velocity / Position Iterations | the scene's `physics2DSubSteps` (Box2D 3 sub-steps) |
| Physics 2D settings: Max Rotation Speed (360), Velocity Threshold, Max Translation Speed | the scene's `physics2DMaxRotation` (45 degrees a step, Box2D's default), `physics2DBounceThreshold`, `physics2DMaxLinearSpeed`; the World foldout has Box2D's contact and joint stiffness too |
| `Rigidbody2D` that must spin past Max Rotation Speed (wheels) | `allowFastRotation` (Box2D's; Unity has no per-body switch) |
| pixels per unit of 2D physics (Unity: 1 unit = 1 m) | the scene's `physics2DPointsPerMeter` (64) |

## 3D physics: Unity names and their JasperEngine counterparts

| Unity | JasperEngine |
|---|---|
| `drag` / `linearDamping`, `angularDrag` / `angularDamping` | `linearDamping`, `angularDamping` (0.05 by default, Jolt's, where Unity has 0) |
| `isKinematic` | `isKinematic` (Lua), the `type` `KINEMATIC`; switching in Play keeps the body |
| `mass`, `automaticCenterOfMass` / `centerOfMass`, `automaticInertiaTensor` / `inertiaTensor` / `inertiaTensorRotation` | the same names, plus `automaticMass` (off when a mass is set) |
| `maxLinearVelocity`, `maxAngularVelocity`, `interpolation` (`RigidbodyInterpolation`) | the same (`RigidbodyInterpolation.SCENE` follows the scene's setting) |
| `IsSleeping()`, `Sleep()`, `WakeUp()` | `isSleeping()`, `sleep()`, `wakeUp()` |
| `Collider.isTrigger` | `setColliderTrigger(i, b)` (per collider of the Rigidbody) |
| `PhysicMaterial` / `PhysicsMaterial` (`dynamicFriction`, `bounciness`, `frictionCombine`, `bounceCombine`) | `PhysicsMaterial` (`.physicsmaterial`, Create > Physics Material), one `friction`; Unity's `Average` friction combine of 3D is `average` |
| `collider.material` / `sharedMaterial` | `setColliderFriction` (an own copy) / `setColliderMaterial` |
| `HingeJoint`, `ConfigurableJoint`, `CharacterJoint`, `SpringJoint`, `FixedJoint` | one `Joint3D` component with `type` `HINGE`, `SIXDOF` (or `PRISMATIC` for a slider), `SWINGTWIST`, `DISTANCE` + `useSpring`, `FIXED` |
| `connectedBody`, `anchor`, `connectedAnchor`, `autoConfigureConnectedAnchor`, `axis`, `secondaryAxis`, `swingAxis` | `bodyB` (alias `connectedBody`), `anchor`, `anchorB` (alias `connectedAnchor`), `autoAnchors`, `axis`, `normal`, `planeAxis` (Lua aliases of the Unity names), with `anchorSpace = LOCAL` |
| `HingeJoint.limits / spring / motor / useLimits / useSpring / useMotor`, `angle`, `velocity` | `limitsMin/Max`, `springStiffness / springDamper / springTargetPosition`, `motorTargetVelocity / motorMaxForce`, `useLimits / useSpring / useMotor`, `angle`, `velocity` |
| `CharacterJoint.lowTwistLimit / highTwistLimit / swing1Limit / swing2Limit` | `twistMinAngle / twistMaxAngle / normalHalfConeAngle / planeHalfConeAngle` (Lua aliases of the Unity names) |
| `ConfigurableJoint.xMotion ... angularZMotion` (`ConfigurableJointMotion`), drives, `targetPosition` / `targetRotation` | the same names (`JointMotion.LOCKED` / `LIMITED` / `FREE`), `useDrive` + stiffness / damping |
| `enableCollision`, `breakForce`, `breakTorque`, `OnJointBreak(float)` | the same, `breakAction`, `onJointBreak(self, force, joint)` (C++ `onJointBreak(float, Joint3D&)`) |
| Ragdoll Wizard (GameObject > 3D Object > Ragdoll...) | the same menu, `create_ragdoll` (MCP), the `Ragdoll` component (`simulated`); at run time (no Unity API) `Ragdoll.create(root [, options])` |
| `gameObject.AddComponent<HingeJoint>()`, `GetComponents<Joint>()` | `go:addJoint3D(Joint3DType.HINGE)` (a child joint GameObject with bodyA = `go`), `go:getJoints3D()` (the joints whose bodyA is `go`) |
| Physics Debugger (its Queries view), `Physics.autoSyncTransforms` | the Game view's Physics toggle, `Physics.debugDraw`; Physics > Queries, `Physics.debugDrawQueries`; transforms always sync |
| Physics settings: Default Solver Iterations / Velocity Iterations, Bounce Threshold, Sleep Threshold, Default Contact Offset | the scene's `physics3DPositionIterations` / `physics3DVelocityIterations`, `physics3DBounceThreshold`, `physics3DSleepThreshold`, `physics3DSpeculativeDistance` (Inspector > Scene > Physics > World); `physics3DCollisionSteps` has no Unity name |

In scene and prefab files the component keys follow the class names, e.g.
`rigidbody2d:`, `audiosource:`, `recttransform:`, `colliders:`, `prefabPath:`.
