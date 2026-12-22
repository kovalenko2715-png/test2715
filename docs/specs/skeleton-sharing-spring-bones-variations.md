# Skeleton sharing, Spring Bones and state variations

Wave: follow-ups to S21. Owner stream: animation. Status: implemented.

Three animation features that a character pipeline needs and that JasperEngine lacks today: outfits that wear a
character's skeleton, secondary motion on bone chains, and random clip variations on Animator states. Line numbers
below are of `main` at `6c6a4a6423`.

## 1. Goal

1. **Wear on Skeleton.** A skinned outfit, helmet or pair of hands is a second model on the same character. Today it
   needs its own animation, or the parts must be merged into one file. With a **Root Bone Source** on its Model, the
   outfit's skin is bound to the character's bones: one animation evaluation moves the character and everything it
   wears, and whatever moves the character's bones (an Animator, an Animation Player, a Pose Animator, a ragdoll,
   Spring Bones) moves the outfit too. A mismatch is reported, never silently distorted.
2. **Spring Bones.** Hair, tails, ears, cloth flaps and antennae swing after the animation, with no clip and no
   script. One **Spring Bones** component holds chains of bones with Unity-style settings (Stiffness, Damping,
   Gravity, Drag, an Angle Limit and Colliders). It is stable at any frame rate, deterministic under replay, free
   when off, and an agent can tune it with numbers instead of watching.
3. **Random Variations.** An idle that picks one of four fidgets, a hit reaction that never plays the same clip
   twice in a row: an Animator state holds a weighted list of clips and picks one, deterministically from a seed, so
   tests and replays agree. Today that needs one state per clip and an Int parameter set from Lua.

## 2. Scope

### In scope

| Part | Content |
|---|---|
| A | Model **Root Bone Source**: joint remap by name, then by humanoid slot; own bones kept and saved as authored; bind-pose check; all bone drivers; prefabs; Inspector field, Matched row and **Wear on Selected Character**; `set_model` / `get_model_info`; Lua |
| B | **Spring Bones** component: chains, colliders, the late pass, sub-steps, reset, Ragdoll pause, Animator culling, Device Tier row, presets, gizmos and collider handles, Inspector; `add_component {preset, chain_roots}`; `sample_animation_pose {simulate_seconds, impulse}`; Lua `SpringBones` |
| C | Animator state **Variations**: weighted clips, Avoid Repeat, Pick On, seeded generator, chosen clip's length for normalized and exit time, Variation Parameter, state info, validator; Animator window list and node label; `edit_animator_controller`, `get_animator`, `control_animator {seed}`; Lua |

### Out of scope

- Wear on Skeleton for a source moved only by a Vertex Animator in Bones mode: that driver moves no bone GameObject
  (it samples a bone texture on the GPU, `engine/core/subsystem/RenderSystem.cpp:18544`). The outfit stays in its
  bind pose there, and `set_model` says so (R10).
- Copying the source's world bone transforms onto the outfit's own bones every frame (the classic "bone merge"):
  remapping the joints is cheaper and gives the same picture (D1).
- Spring Bones: separate yaw and pitch ranges, friction and bounce at the limit, squash, a base spring, wind zones.
  The Angle Limit is one cone.
- Spring Bones collisions with physics colliders: only the component's own spheres and capsules.
- Variations on blend-tree states: **clip variations only** in this version. A state whose Motion is a Blend Tree
  ignores its Variations, and the validator says so (R54).
- Tag-scored selection (picking by stance or held item before the random pick).

### Reversals of earlier decisions

- `docs/specs/pose-hand-shapes.md` lists "extra-bone and tail springs (a Lua jiggle script stays the way)" as out of
  scope. Spring Bones now cover tail and extra-bone springs; that spec gets a Deviations entry naming this one.

## 3. Current state

Verified by reading the code; nothing below was run.

### Skins and bones

- `ModelSkinBinding` (`engine/core/component/ModelComponent.h:21-31`) holds a skin's mesh, its joint entities, its
  inverse bind matrices and two runtime flags (`animatorDriven`, `animatorWritesJoints`). `ModelComponent::skinBindings`
  (`:55`) is runtime only, rebuilt from the glTF on every load by `MeshSystem::buildGLTFSkinBindings`
  (`engine/core/subsystem/MeshSystem.cpp:4046-4083`, called at `:7230`). The joints are always the model's own nodes;
  nothing lets a skin use another model's skeleton. The only `rootBone` field is the 2D `SpriteSkinComponent`
  (`engine/core/component/SpriteSkinComponent.h:30`).
- **The palette** is `inverse(mesh world) * joint world * inverse bind`, built from joint Transforms by
  `RenderSystem::updateSkinBindingBones` (`RenderSystem.cpp:19311-19357`) for every binding the Animator does not
  drive. Skinned bounds are the union of each bone's box through its palette matrix (`updateMeshWorldBounds`,
  `:19436`), so bounds and culling follow whatever bones the palette uses.
- **The Animator writes palettes itself.** `AnimatorSystem::writePose` (`engine/core/subsystem/AnimatorSystem.cpp:531-614`)
  writes bone Transforms only where the write mask allows (Write Bones Exposed leaves most bones unwritten), then
  writes the palette of every rig skin straight from `instance.rigWorld()`. A rig skin is a skin of a model on or
  under the Animator's GameObject whose mesh and every joint are under it (`engine/core/animation/AnimatorRig.cpp:150-170`).
  `AnimatorRig::stillValid` (`:75-90`) does not look at skin joints, so a changed joint list is not noticed.
- **Other drivers write Transforms**: the Animation Player (`engine/core/subsystem/ActionSystemPlayers.cpp:1721`),
  the Pose Animator (`PoseAnimatorSystem.cpp:225-256`), a simulated Ragdoll (`PhysicsSystemRagdoll.cpp`, which pauses
  the other drivers and parks the Animator's skins through `AnimatorSystem::parkSkins`, `:310-364`).
- **Entity references** reflected with `ops::Entity` are remapped by prefab instantiation and duplication for free
  (`editor/project/ProjectPrefabRefs.cpp:185`); the runtime cloner remaps them by hand
  (`engine/core/registry/EntityCloner.cpp:699`). Model YAML is hand-written (`editor/StreamComponents.cpp:1127-1230`).
- **Humanoid maps** come from `pose::buildModelRig` (`engine/core/pose/ModelRig.h:150`).
- **Agents and scripts**: `set_model` and `get_model_info` (`editor/mcp/tools/WorldTools.cpp:6464-6600, 7289-7310`);
  Lua `Model` (`engine/core/script/binding/GameObjectClassesLua.cpp:3190`). Neither knows of a shared skeleton.

### Secondary motion

- Nothing springs bones. Jiggle exists only on Lattice deformers (`engine/core/subsystem/LatticeSystem.cpp:415-531`,
  with a teleport and long-frame reset at `:28-30`). The Pose Animator's follow-through is baked, humanoid head and
  torso only (`engine/core/pose/PoseSecondary.h`). The pose hand-shapes spec leaves tail springs to a Lua script.
- **Frame order**: systems update in registration order (`engine/core/Scene.cpp:75-135`): the Animation Player, the
  Animator (its IK inside), the Pose Animator, ..., the Lattice, the Vertex Animator, then `RenderSystem`
  (`:111`), which propagates world matrices and builds palettes. A Ragdoll writes its bones in the fixed step and
  physics interpolation, before the scenes update (`engine/core/Engine.cpp:3014`).
- **Animator culling** is decided in `AnimatorSystem::prepare` (`:448-462`): Cull Update Transforms stops sampling,
  Cull Completely skips the Animator.
- **Device Tiers** are `DeviceOverride` rows (`engine/core/device/DeviceSettings.h:19-38`, append only) read through
  `QualityResolver` (`engine/core/device/QualityResolver.h`); Bloom is an on/off row (`QualityResolver.cpp:278`).
- **Bone-attached capsules** already exist for Capsule Shadow Casters: shapes by bone name, resolved under the
  GameObject (`engine/core/component/CapsuleShadowCasterComponent.h:33-62`), with Scene-view handles whose drag is one
  undo step (`editor/render/SceneRender.cpp:2237-2244`).
- `add_component` (`editor/mcp/tools/ComponentTools.cpp:918`) has no per-component options;
  `sample_animation_pose` (`editor/mcp/tools/AnimatorTools.cpp:1681-1788`) reads the Animator's rig pose only.

### Animator states

- A state has one `MotionDef` (`engine/core/animation/ControllerDef.h:130-152`); `CompiledState` copies it
  (`engine/core/animation/CompiledController.h:88-110`). Nothing in the controller is random, and the Animator
  instance has no generator (`engine/core/animation/AnimatorInstance.h`).
- The run's normalized time is relative to `run.length`, the state's motion length, set every update in
  `AnimatorInstance::advanceLayer` (`AnimatorInstance.cpp:1235-1251`); exit times read the normalized time
  (`exitTimeReached`, `:1112`). Sampling, events and loop rules resolve leaves from `s.motion` in four places
  (`:1217`, `:1245`, `:1311`, `:1815`). A state is entered through `enterNode` (`:1028`), `play` (`:652`) and
  `crossFade` (`:675`).
- Sound Events already pick randomly: `SoundEventClip {clip, weight}`, `avoidRepeat`, the keys `clips`, `weight`
  (written when not 1) and `avoid_repeat`, and a splitmix64 / xorshift64* generator
  (`engine/core/audio/SoundEvent.h:26-109`, `SoundEventLibrary.cpp:126-148`).
- The validator is `anim::validateController` (`engine/core/animation/AnimatorAssetIO.cpp:1894-2030`), findings
  `{path, message}`. The Animator window's state Inspector is `drawStateInspector` (`editor/window/AnimatorWindow.cpp:1976`);
  edits stage one undo step through `stage`. `edit_animator_controller`'s state fields are `applyStateFields`
  (`editor/mcp/tools/AnimatorTools.cpp:734-779`) and `checkOpFields` (`:813-867`).

## 4. Reference

Ideas only; nothing is copied.

| Concept | Take | Do not take |
|---|---|---|
| Unity `SkinnedMeshRenderer.rootBone` and `bones` (manual: Skinned Mesh Renderer), the common "stitch the outfit's bones to the character's" workflow | The name Root Bone, binding a skin to bones of another hierarchy, keeping the skin's own bind poses | Per-frame copying of transforms |
| Bone merge (Valve Developer Community: "EF_BONEMERGE") | Match bones by name, bounds and culling from the parent | Copying parent world transforms every frame |
| Dynamic Bone and VRM Spring Bone (public documentation) | The vocabulary: Root, Stiffness, Damping, Gravity, Drag (Dynamic Bone's Inert), sphere and capsule colliders, Verlet particles toward the animated pose | Any code; per-bone curves |
| Unity Animator (manual: Animation State) | State, Motion, normalized time, exit time | |
| JasperEngine Sound Events | `clips` / `weight` / `avoid_repeat`, the weighted pick and its generator | |

## 5. Requirements

### Part A: Wear on Skeleton

**Functional**

- **R1.** `ModelComponent` gains `Entity rootBoneSource = NULL_ENTITY` (UI **Root Bone Source**). The source is a
  GameObject with a Model. A source without a Model, the model itself, or a source that wears this model (a cycle)
  is refused by the editor, MCP and Lua with a message naming why, and ignored at runtime with one warning.
- **R2.** **Matching.** After the wearer and the source have loaded, every joint of each of the wearer's skins is
  matched to a bone of the source: first by exact GameObject name, then by name ignoring case and a namespace prefix
  (`mixamorig:Hips` = `Hips`), then, only when both models have a humanoid map, by humanoid slot. The source's bones
  are its model's own GameObjects: the file's nodes, its bone map and its skins' joints.
- **R3.** Each matched joint of the wearer's skins points at the source's bone; the skin keeps its own inverse bind
  matrices. An unmatched joint keeps the wearer's own GameObject and is listed.
- **R4.** Wearing changes nothing that is saved: the wearer's own GameObjects keep their active flags and
  Transforms, and a scene saved while wearing is byte-identical to one saved without the wear's runtime state.
  The matched own bones are simply no longer what the skins read. In Play, each own GameObject under a matched own
  bone that is not itself matched (a cape, skirt or hair bone, a prop) follows its matched parent: the parent's
  local pose is replaced at runtime by the pose of the source bone it matched, so its children move with the
  character and Spring Bones on them work. Clearing the field (or the source being destroyed) restores the
  wearer's own joints; the outfit then looks as before.
- **R4a.** **Chains.** A source that itself wears another model is followed to the end of the chain (a cape on a
  coat on a character binds to the character's animated bones). A cycle of Root Bone Sources is refused with an
  error naming the GameObjects in order (`"A" -> "B" -> "A"`).
- **R5.** The binding is redone, with no user action, when the wearer or the source reloads its model, when the
  source's bones change (hierarchy revision), on scene load, on prefab instantiation, on duplication and on Play.
- **R6.** **Every driver.** The outfit follows the source when the source's bones are moved by an Animator (Write
  Bones All or Exposed, the outfit under the Animator's GameObject or anywhere else), an Animation Player, a Pose
  Animator, a simulated Ragdoll, Spring Bones (Part B), a script writing bone Transforms, or the Scene view. With an
  Animator, an outfit under the Animator's GameObject is one of its rig skins; an outfit elsewhere has the joints it
  wears added to the Animator's write mask, so Write Bones Exposed still moves it.
- **R7.** **Bounds and culling** of the outfit come from the bones it wears (the palette), so they follow the source.
  An outfit adds no pose evaluation of its own.
- **R8.** **Bind-pose check.** For each matched joint that is also a joint of a source skin, the bind position and
  rotation of the two skins (the inverse of each inverse bind matrix, each in its own mesh space) are compared. The
  largest distance and angle and the bone they occur at are reported; above 1 cm or 5 degrees the result carries a
  warning that the outfit was authored on another rest pose and will distort.
- **R9.** **Prefabs.** The reference remaps with a prefab instance and with duplication like any GameObject field,
  and an override of it in an instance is kept.
- **R10.** **Vertex Animator in Bones mode** on the source: the wear result warns that this driver moves no bone, so
  the outfit stays in its bind pose.

**Editor**

- **R11.** Inspector > Model, under Skeleton: **Root Bone Source** object field (pick or drop a GameObject; clear),
  one undo step. Under it, when set, a read-only row **Matched Bones 52/54**, with a tooltip listing the unmatched
  joints and the bind-pose warning when there is one.
- **R12.** **Wear on Selected Character** in the Model component's context menu and the Hierarchy's GameObject menu:
  with two or more GameObjects with a Model selected, the character is the one that has an Animator (else the one
  selected last) and every other selected model gets it as Root Bone Source, as one undo step named "Wear on
  <character>". Disabled with a reason otherwise.

**Agents and Lua**

- **R13.** `set_model` gains `root_bone_source` (a GameObject reference, or null to clear), one undo step like its
  other fields. The result gains `wear: {source, matched, unmatched: [names], by_humanoid, bind_pose: {max_distance,
  max_angle_deg, worst_bone}}` and, when bones are unmatched, `next` saying to rename the bones or give both models
  a humanoid map; with a bind-pose warning, `warnings`.
- **R14.** `get_model_info` shows `root_bone_source` and the same `wear` block.
- **R15.** Lua: `model.rootBoneSource` (a GameObject or nil; refused sources log an error and change nothing) and
  `model:getUnmatchedBones()` (a table of names).

**Data**

- **R16.** The scene key is `rootBoneSource`, written only when set. Old scenes load unchanged; no version bump.
  Reflection, `RuntimeFields.gen.inc` and the runtime cloner carry it.

### Part B: Spring Bones

**Functional**

- **R17.** A **Spring Bones** component (Add Component > Animation > Spring Bones), on a model's GameObject or any
  ancestor of its bones. Fields: **Enabled**; **Chains** (list); **Colliders** (list); **Teleport Distance** (metres,
  default 1).
- **R18.** A chain: **Name**, **Root Bone** (a bone name, resolved under the GameObject like a Capsule Shadow
  Caster's bones), **Stiffness** (0..1, default 0.1), **Damping** (0..1, default 0.2), **Gravity** (m/s², default
  (0, -9.81, 0)), **Drag** (0..1, default 0.4), **Angle Limit** (degrees 0..180, default 60; 180 is no limit),
  **Radius** (metres, the bones' collision radius, default 0.02), **Enabled**. The chain is the root bone and every
  bone under it; the root follows the animation and every bone below it is simulated. A leaf bone gets a virtual tip
  one parent-to-leaf length further, so it turns too.
- **R19.** A collider: **Shape** (Sphere or Capsule), **Bone** (by name, empty: the GameObject), **Offset**,
  **Radius**, **Length** and **Direction** (capsule), in the bone's space and scaled with it. Every collider pushes
  every chain's bones out.
- **R20.** **Simulation.** Verlet particles at the bones' heads: each step, Drag carries a particle with the chain
  root's movement (`1 - drag` of it), Damping removes velocity, Gravity accelerates, Stiffness pulls toward where the
  animation puts the bone relative to its simulated parent, the bone length is kept, the Angle Limit cone (around the
  animated direction from the parent) clamps, and colliders push out. Bones then rotate so each aims at its child's
  particle; positions and scale stay the animation's.
- **R21.** **One late pass.** Spring Bones run once per frame after every other bone driver (Animation Player,
  Animator with its IK, Pose Animator, Lattice, Vertex Animator, Ragdoll, scripts' update) and before world matrices
  and palettes are built. They read the bones' local pose as the drivers left it; a bone no driver wrote this frame
  is taken at its last animated pose, never at the spring's own output.
- **R22.** **Skins.** Every skin with a simulated joint shows the result, whoever writes its palette: an Animator's
  rig skin (whose palette the Animator writes), an outfit wearing the bones (Part A), or a skin built from Transforms.
  With an Animator in Write Bones Exposed, the chains' bones and their ancestors are added to its write mask.
- **R23.** **Stable at any frame rate.** A fixed sub-step of 1/60 s with an accumulator, at most 4 sub-steps a frame
  (the rest dropped), positions interpolated between the last two steps for display.
- **R24.** **Deterministic.** The same sequence of frame times and animated poses gives the same bones bit for bit;
  no wall clock, no random.
- **R25.** **Reset.** A chain resets to the animated pose (no velocity) when the chain root moves more than Teleport
  Distance in one frame, when a frame is longer than 0.25 s, when the component or the chain is enabled, after a
  Ragdoll pause or culling, and on `reset()`.
- **R26.** **Ragdoll.** While a Ragdoll on the GameObject or one of its ancestors is simulated, Spring Bones do
  nothing (the ragdoll owns the bones); they reset when it stops.
- **R27.** **Culling.** Spring Bones follow the Animator on the GameObject or its nearest ancestor: when it culls
  (Cull Update Transforms or Cull Completely while unseen, or Simulation Culling), the chains are not simulated and
  reset when it resumes. Without an Animator they always run.
- **R28.** **Device Tiers.** A Device Tier row **Spring Bones** (Off kind, key `spring_bones`) turns them off on a
  tier; off, the bones show the animation as if the component were disabled.
- **R29.** **Presets.** Hair, Tail, Cloth, Antenna: named sets of chain settings (stiffness, damping, gravity, drag,
  angle limit), applied to new chains and from the Inspector.
- **R30.** **Impulse.** `addImpulse(velocity)` adds a world velocity (m/s) to every simulated particle once.

**Platform and performance**

- **R31.** CPU only, on the main thread, no allocation per frame after the chains bind. Works the same on every
  backend and export target.
- **R32.** Disabled (component, tier, culled, paused) costs one check per component per frame and touches no bone.
- **R33.** Budget: 2 µs per bone per sub-step on a desktop core with 4 colliders; a 30-bone character at 60 fps is
  under 0.1 ms. Measured by `SpringBonesBench`, printed, enforced only with `JASPER_TEST_PERF_SLACK`.

**Editor**

- **R34.** Inspector: Enabled, Teleport Distance, a **Chains** list (add, remove, reorder; per chain the fields of R18
  and a **Preset** menu), a **Colliders** list (add, remove; fields of R19), and **Reset**. Every edit is one undo
  step. A root bone not found under the GameObject shows a warning on its row.
- **R35.** Gizmos > Animation > **Spring Bones**: for selected components, each chain's bones as lines, each bone's
  Angle Limit as a cone, each collider as a wire sphere or capsule. Off: nothing is drawn or kept.
- **R36.** Scene view handles on a selected Spring Bones' colliders: centre (move) and radius, a drag is one undo
  step, as the Capsule Shadow Caster's handles.

**Agents and Lua**

- **R37.** No new create tool. `add_component` gains `preset` (`hair`, `tail`, `cloth`, `antenna`) and `chain_roots`
  (bone names) for `spring_bones`: one chain per root with the preset's settings. Without `chain_roots`, chains are
  found by name under the GameObject (a bone whose name contains hair, ponytail, tail, ear, skirt, cape, cloth,
  antenna, braid or tassel, whose parent's does not). The result lists `spring_bones.chains [{name, root, bones}]`.
  A root not found fails the call, naming the missing bone and the nearest bone names; nothing is added.
  `preset` or `chain_roots` with another component fails naming `spring_bones`.
- **R38.** `sample_animation_pose` gains `simulate_seconds` (0..30) and `impulse` ([x, y, z] m/s). With them, the
  entity's Spring Bones (on the entity or under it) are simulated offline from the evaluated pose (the Animator's, or
  the current Transforms without an Animator), held still, for that long at 60 Hz, after the impulse. The scene is
  unchanged. The result gains `spring_bones.chains [{name, root, bones, max_deflection_deg, final_deflection_deg,
  at_limit, settled, settle_seconds}]` and, when a chain does not settle, `next` suggesting more Damping or Stiffness
  for it. A chain settles when, for the last 0.25 s, each bone stays within 0.5 degrees of its final deflection;
  `settle_seconds` is the first time from which it always does.
- **R39.** Lua `SpringBones` (`go:getComponent("SpringBones")` style, as the other components): `enabled`,
  `reset()`, `chainCount`, `getChain(index or name)` → a table of the chain's fields, `setChain(index or name, table)`
  (only the given fields change; an unknown chain logs an error), `addImpulse(Vector3)`.

**Data**

- **R40.** The component's key is `SpringBonesComponent` (MCP `spring_bones`), its fields reflected; a new component,
  so nothing to migrate.

### Part C: Random Variations on Animator states

**Functional**

- **R41.** `StateDef` gains `variations` (a list of `{clip, weight}`, weight 0..100, default 1), `avoidRepeat`
  (default true), `pickOn` (`StateEnter` default, or `EachLoop`) and `variationParameter` (an Int parameter, empty:
  none). With a non-empty list on a state whose Motion is a clip or empty, the state plays one of the variation clips
  in place of its Motion.
- **R42.** **The pick.** The same weighted pick as Sound Events: total the weights of the clips with weight above
  0, leaving out the clip picked last in this state when Avoid Repeat is on and more than one clip has a weight above
  0; draw `u` in [0, 1) and walk the cumulative weights.
- **R43.** **When.** On every entry into the state (default state, transition, `play`, `crossFade`); with Each Loop,
  also each time a looping state's normalized time crosses a whole number. A non-looping state picks on entry only.
- **R44.** **Time.** The state's length is the chosen clip's: normalized time, exit-time transitions, transition
  durations in normalized time, events and root motion are measured against the chosen clip. At an Each Loop re-pick
  the time already past the loop carries over in seconds: in that update the old clip plays to its end (its
  events and root motion up to the loop) and the new clip from its start, so each clip end fires once and the
  unplayed part of neither clip counts.
- **R45.** **Seeded generator.** Each Animator has a generator (splitmix64 seeding, xorshift64* draws, as Sound
  Events). Its seed defaults to a hash (FNV-1a 64) of the controller path and the names from the Animator's GameObject up to
  its scene root, each with its place among its siblings, so the same scene plays the same sequence in the editor and
  in a player, and two NPCs differ even when they share a name (prefab instances). `setSeed` restarts it
  and clears the last picks. Replays with the same seed and frame times pick the same variations.
- **R46.** **Variation Parameter.** When set, the chosen index (0-based) is written into that Int parameter at each
  pick, before transitions are evaluated in the same update.
- **R47.** **State info** (`StateInfo`, Lua `AnimatorStateInfo`, MCP) gains `variation` (index, -1 without
  variations) and `variationClip` (the chosen clip's path). Its `length` is the chosen clip's.
- **R48.** No variations: no generator draws, no allocation, the state plays exactly as before.

**Editor**

- **R49.** Animator window, state Inspector, under Motion: a **Variations** list (clip field with drop target, Weight
  slider 0..10 with typed values up to 100, remove, drag to reorder, Add), **Avoid Repeat**, **Pick On** (State Enter,
  Each Loop) and **Variation Parameter** (a combo of the Int parameters). Each edit is one undo step through `stage`.
  With variations, the Motion field shows "Variations replace the Motion" and is disabled; on a Blend Tree state the
  list is shown disabled with the reason.
- **R50.** During preview (and Play) the state's node shows the clip in play and its place, "Idle_Look (2/4)", in
  its subtitle.

**Agents and Lua**

- **R51.** `edit_animator_controller` `add_state` / `set_state` accept `variations: [{clip, weight}]` (replaces the
  list; `[]` clears), `avoid_repeat`, `pick_on` (`state_enter`, `each_loop`) and `variation_parameter` (an Int
  parameter or ""). Errors name the field: a weight outside 0..100, a non-Int or unknown parameter, a Blend Tree state.
  `get_animator {controller}` shows them on the state.
- **R52.** `get_animator {entity}` live layers show `variation: {index, clip, count}` for a state with variations.
  `control_animator` accepts `seed` (an integer), applied before its other fields.
- **R53.** Lua: `AnimatorStateInfo.variation` and `.variationClip`; `animator:setRandomSeed(n)`.
- **R54.** **Validator** findings (Problems strip, `get_animator` diagnostics, `check --anims`): "variations: the
  weights add up to 0, so the state plays its Motion"; a variation clip that is empty or does not load (the same
  message as a Motion clip); "variations are ignored on a Blend Tree state (clip variations only)"; a Variation
  Parameter that is unknown or not an Int.
- **R55.** Renaming a parameter renames `variation_parameter`; removing it clears it. Moving a clip rewrites
  variation references; the variation clips count as the controller's dependencies.

**Data**

- **R56.** State keys: `variations` (`[{"clip": <ref>, "weight": 2}]`, weight written when not 1), `avoid_repeat`
  (written when false), `pick_on` (written when `each_loop`), `variation_parameter` (written when set). All optional,
  no version bump; an older editor keeps them as unknown keys. Old controllers re-save byte for byte.

## 6. Design decisions

- **D1. Remap, do not copy.** The wearer's `ModelSkinBinding::joints` point at the source's bone entities; nothing
  copies transforms each frame. Every driver that moves the source's bones then moves the outfit through the same
  palette code (`RenderSystem::updateSkinBindingBones`, or the Animator's rig skins), at no extra cost. The wearer
  keeps `ownJoints` (runtime) to restore on clear.
- **D2. The remap runs in `MeshSystem`.** After a model load (`buildGLTFSkinBindings`) and in `MeshSystem::update`
  when a wear is stale (the source's model or the scene's hierarchy revision changed, or the field changed). A scene
  counter `wearRevision` is bumped on every apply; `AnimatorRig::stillValid` compares it, so the Animator rebinds its
  rig skins and write mask.
- **D3. Matching is one pure function**, `anim::matchWear(scene, wearer, source) -> WearMatch`, shared by the
  runtime, `set_model`, `get_model_info`, the Inspector and Lua.
- **D4. Spring Bones run in `SpringBonesSystem`**, registered right before `RenderSystem`, so world matrices and
  palettes see the result in the same frame. The kernel (`engine/core/animation/SpringBones.h`) is pure (arrays in,
  arrays out) and shared with the MCP simulation.
- **D5. Animator-driven palettes are patched.** For a skin whose palette the Animator wrote, the system rewrites the
  palette entries of the simulated joints from the springs' world matrices (the same formula); other skins rebuild
  from the Transforms the system wrote.
- **D6. A driver's frame is told from the spring's own output** by remembering what the spring wrote: a bone whose
  local rotation still equals it was not written this frame, and its last animated rotation is used.
- **D7. Root Bone and collider bones are names**, as Capsule Shadow Casters', so a prefab, a duplicate and a model
  reimport keep them.
- **D8. Variations replace the Motion** rather than add to it, so the list is the whole choice and the Motion stays
  what an older editor plays.
- **D9. A variation is a clip slot.** Each variation clip is compiled to a clip slot like a Motion clip, so clip
  overrides, humanoid retargeting, Mirror and Foot IK apply unchanged. The run holds the chosen index; one helper
  `runMotion(run)` replaces the four reads of `s.motion`.
- **D10. API sketch.**

```cpp
// ModelComponent
Entity rootBoneSource = NULL_ENTITY;
// ModelSkinBinding (runtime)
std::vector<Entity> ownJoints;      // the wearer's own joints while it wears a source

// engine/core/animation/ModelWear.h
struct WearMatch { Entity source; int matched, total, byHumanoid; std::vector<std::string> unmatched;
                   float bindDistance, bindAngleDeg; std::string worstBone; std::string error; };
WearMatch matchWear(Scene* scene, Entity wearer, Entity source);

// engine/core/component/SpringBonesComponent.h
struct SpringBoneChain { std::string name, rootBone; float stiffness = 0.1f, damping = 0.2f; Vector3 gravity{0,-9.81f,0};
                         float drag = 0.4f, angleLimit = 60.0f, radius = 0.02f; bool enabled = true; };
struct SpringBoneCollider { SpringColliderShape shape; std::string bone; Vector3 offset; float radius = 0.05f, length = 0.0f;
                            CapsuleDirection direction = CapsuleDirection::Y_AXIS; };

// StateDef
std::vector<StateVariationDef> variations; bool avoidRepeat = true;
VariationPickOn pickOn = VariationPickOn::StateEnter; std::string variationParameter;
```

```lua
model.rootBoneSource = character
local missing = model:getUnmatchedBones()
local springs = go:getComponent("SpringBones")
springs:setChain("Tail", {stiffness = 0.3, damping = 0.4})
springs:addImpulse(Vector3(0, 0, 2))
animator:setRandomSeed(7)
print(animator:getCurrentState().variation)
```

```json
{"entity": "Coat", "root_bone_source": "Hero"}
{"entity": "Hero", "component": "spring_bones", "values": {"spring_bones": {"preset": "tail", "chain_roots": ["Tail1"]}}}
{"entity": "Hero", "simulate_seconds": 3, "impulse": [0, 0, 2]}
{"op": "set_state", "state": "Idle", "variations": [{"clip": "anims/idle_a.anim"}, {"clip": "anims/idle_b.anim", "weight": 2}], "pick_on": "each_loop"}
```

## 7. Acceptance criteria

Unit tests are in `engine/tests/core/animation/` (core) and `editor/tests/animation/` (editor); MCP tests in
`tools/mcp/tests/test_animator.py` (CI, the pose-animation fixture: Hero with Mixamo names, Robot with Blender names).

| # | Requirements | Verification |
|---|---|---|
| AC1 | R2, R3 | `ModelWear.MatchesByNameThenKey`: exact, case and namespace matches, the unmatched joint listed. The humanoid route: `test_animator.py::test_wear_on_skeleton` (the Robot wears the Hero: `by_humanoid` 15 or more, its twist bones unmatched) |
| AC2 | R3, R4, R4a, R5 | `ModelWear.RemapsJointsAndRestoresOnClear`: the joints are the source's bones, every own bone still active, the scene's rig revision bumped once and not again while nothing changes (an unrelated hierarchy edit included); clearing restores the joints. `SpringBonesWearProject.WearingChangesNothingSaved`: the encoded scene is identical before and after wearing. `ModelWear.ChainsResolveToTheAnimatedBonesAndCyclesAreNamed`, `ModelWear.UnmatchedBonesFollowTheirMatchedParentInPlay` (with Spring Bones on the followed tail) |
| AC3 | R6, R7 | `ModelWear.OutfitFollowsTheSource`: a leaned source spine gives the outfit the source skin's palette entries (1e-5) through `cpuskin::computeSkinMatrices`; without the wear they differ (the red control in the same test) |
| AC4 | R6 | `ModelWear.AnimatorWritesTheJointsAnOutfitWears`: an Animator in Write Bones Exposed leaves the spine unwritten until an outfit outside its GameObject wears it, then writes it |
| AC5 | R8 | `ModelWear.ReportsBindPoseMismatch`: a joint bound 5 cm off reports 0.05 m at that bone with the warning. MCP: the A-pose Robot on the T-pose Hero warns |
| AC6 | R9, R16 | `ModelWear.CloneRemapsTheSource` (the runtime cloner); `test_wear_on_skeleton`: a duplicated character's outfit wears the copy; `ModelWearEdit.RootBoneSourceIsWrittenOnlyWhenSet`; `check_stream_keys.py` |
| AC7 | R1, R11, R12, R13, R14 | `test_wear_on_skeleton`: `set_model {root_bone_source}` returns `wear` (43/43 on the same rig), `next` for unmatched joints, the refusals (itself, no Model, a cycle), one undo step, `get_model_info` echoes, null clears. `SpringBonesWearProject.WearOnSelectedCharacterIsOneUndoStep`. Inspector screenshot |
| AC8 | R15 | `ModelWear.LuaFieldAndUnmatchedBones` |
| AC9 | R20, R23, R24 | `SpringBones.KernelIsDeterministic`, `SubStepsMatchAcrossFrameRates`, `GravitySagsAndSettles`, `AngleLimitHolds`, `CollidersPushOut`, `TeleportAndLongFramesReset` |
| AC10 | R21, R22, D5, D6 | `SpringBonesSystem.WritesTheBonesAndKeepsTheirTarget` (no drift over 600 frames on bones no driver writes), `SpringBonesSystem.PatchesThePaletteAnAnimatorWrites` |
| AC11 | R25, R26, R27, R28 | `SpringBonesSystem.PausesUnderRagdollCullingAndTheDeviceTier`; the teleport and long frame in AC9 |
| AC12 | R31, R32, R33 | `SpringBonesBench.ThirtyBonesNoAllocation` (0 allocations on the updating thread over 600 frames once bound; the time per bone printed, enforced with `JASPER_TEST_PERF_SLACK`) |
| AC13 | R34, R35, R36 | `SpringBonesEdit.RowsLabelsAndAddComponent`, `SpringBonesWearProject.ChainsAndCollidersEditsAreOneUndoStep` (a chains edit and a colliders edit, the handle drag's command, one undo step each); `SceneRenderGizmos.SpringHandlesArePickedOnlyWithTheGizmoOn`; screenshot with the gizmo on |
| AC14 | R37 | `test_spring_bones`: `add_component {values: {spring_bones: {preset: "tail", chain_roots}}}` makes the chain (10 bones) with the preset's values; a missing root fails naming the nearest bone and adds nothing; `preset` on another component fails |
| AC15 | R38 | `test_spring_bones`: `simulate_seconds` with an impulse gives the deflection and a settle time under the run, the scene unchanged; with no damping and no stiffness the chain does not settle and `next` names damping. `SpringBonesSystem.OfflineSimulationReportsDeflectionAndSettling`, `SpringBonesSystem.OfflineSimulationInPlayStartsFromTheAnimatedPose` |
| AC16 | R39 | `SpringBonesSystem.LuaHandleImpulseAndReset`; the `lua run` block of `docs/mcp/guide/lua-api.md` 4.9.6 (`tools/lua_api/tests/test_lua_api.py`) |
| AC17 | R41, R42, R43, R45 | `AnimatorVariations.PicksAreSeededAndWeighted` (1000 entries within 3 % of the weights, a seed replays), `AvoidRepeatNeverRepeats`, `EachLoopRepicks`, `EachLoopPickPlaysTheTailAndStartsTheNewClip` (end events once per clip end, root motion across loops of a 1 s and a 3 s clip), `SameNamedSiblingsGetTheirOwnSeed` |
| AC18 | R44 | `AnimatorVariations.ExitTimeUsesTheChosenClip`: the Motion lasts 1 s, the chosen clip 3 s, exit time 1 fires at 3 s |
| AC19 | R46, R47, R48 | `AnimatorVariations.WritesTheParameterAndStateInfo`, `NoVariationsDrawNothing`; the existing Animator tests unedited |
| AC20 | R54, R55, R56 | `AnimatorVariationsIO.KeysAreWrittenOnlyWhenSet` (old files byte for byte, moves, parameter removal, clamped weights), `AnimatorVariationsIO.ValidatorFindings` |
| AC21 | R49, R50 | `AnimatorWindow.VariationsListEditsAreUndoable` (Add Variation and Avoid Repeat one step each, the Motion disabled, the node's subtitle in preview); screenshot |
| AC22 | R51, R52, R53 | `test_animator.py::test_variations` (the fields, the errors, the live variation and the Variation Parameter, a seed replaying the picks); `AnimatorVariations.LuaReadsTheVariationAndSetsTheSeed` |
| AC23 | Whole | `tools/check-changed`; `tool_budget.py --check`; `gen_tool_docs.py` output; the three eval cases in `tools/mcp/eval/cases.py` |

## 8. Dependencies and conflicts

- **Depends on** S21 (Animator, rig, write mask), S56 (Device Tiers), S57's Capsule Shadow Caster handles (the
  pattern for collider handles), S37 (the Sound Event pick it mirrors). All on `main`.
- **Merge hotspots:** `engine/core/Scene.cpp` system list, `RenderSystem.cpp` palette code, `AnimatorSystem.cpp`,
  `AnimatorRig.cpp`, `AnimatorInstance.cpp`, `AnimatorAssetIO.cpp`, `editor/window/AnimatorWindow.cpp`,
  `editor/window/InspectorWindow.cpp`, `ComponentTools.cpp`, `WorldTools.cpp`, `AnimatorTools.cpp`,
  `DeviceSettings.h` (append-only enum), `editor/Catalog.h`, `RuntimeFields.gen.inc`, `docs/specs/README.md`.

## 9. Risks and defaults

| Risk | Default |
|---|---|
| An outfit modelled on another rest pose distorts | Reported (R8); not corrected. Re-export the outfit on the character's rest pose |
| The outfit's own Animator keeps running on bones nobody sees | Its cost stays; the Inspector's Matched row tooltip says to remove it. No automatic disabling of components |
| The outfit's own matched bones stay active while unseen | They cost their Transforms only; nothing evaluates them unless the outfit keeps its own driver (the row above) |
| Spring Bones fight IK on the same bones | They run after IK and win on the simulated bones; put IK chains outside spring chains |
| Long chains with many colliders cost more than the budget on mobile | The Device Tier row turns them off; R33 measures the cost per bone |
| The source GameObject is destroyed and a new GameObject later gets its id | The wear keeps the source's creation serial: the outfit takes its own bones back when the source is destroyed and wears nothing until the field is cleared and set again (`ModelWear.DestroyedSourceIsLostEvenWhenItsIdIsReused`) |
| The source is deactivated | The outfit keeps the bones' last pose (they no longer move); the Matched row's tooltip and the model guide say so |
| A fast character (over the Teleport Distance per frame) resets its chains every frame at a low frame rate | R25 as written: raise Teleport Distance for such characters |
| A chain's root bone is missing | A note under the component names it (the rows are drawn by reflection, with no per-row warning) |
| Each Loop re-picks with clips of different lengths make the loop point jump | The seconds past the loop carry over (R44); a clip's own loop pose still has to match the others' |

## Deviations

- **R4: no deactivation.** The first version deactivated the matched own bones, which a save then stored; the
  review rejected that (S63, saving must not change with runtime state). The bones stay as authored; the follow
  of unmatched children is a Play-time pass at the start of the Spring Bones system (it runs only in Play), so the
  edit scene is never written to.
- **R5: the rig revision is per scene.** A wear change bumps `Scene::bumpRigInputsRevision`, which rig caches of
  that scene compare; a hierarchy change that leaves the wear's chain and names as they were only rebuilds the
  follow list, not the match.
- **R37: where preset and chain_roots go.** They are keys of `add_component`'s `values` for the component
  (`values: {spring_bones: {preset, chain_roots}}`), read and removed before the properties are set, not
  parameters of the tool: two more parameters put the default tool listing over its budget (`core`, 99,000
  characters). The animator guide documents them; the result and errors are as R37 says.
- **R38: the default time.** `impulse` without `simulate_seconds` simulates 2 seconds.
