# Animator

The Animator is Unity's Mecanim for JasperEngine: a component that plays an **Animator
Controller** (a `.controller` asset) on a GameObject's hierarchy. It is built on the engine's
Animation Clips (`.anim` files and model clips such as `models/hero.gltf#Walk`, see
`docs/animation-clips.md`) and on the humanoid maps of the Pose Animation system (`.humanoid`,
see `docs/pose-animation.md`).

| | Animation Player | Animator |
|---|---|---|
| What it plays | a list of clips, by name | a state machine of clips and blend trees |
| Control | `play`, `crossFade`, `blend`, `queue` | parameters (float, int, bool, trigger) that drive transitions |
| Layers, masks, additive | yes (clip layers with weights, Avatar Masks, override or additive) | yes (per state machine layer) |
| Montages, IK | no | yes |
| Root motion | yes (base layer) | yes |
| Retargeting | by bone names | humanoid clips play on any humanoid |

The Animation Player stays the simple path. A GameObject with both works: the Animator runs after
the player and owns the bones its clips animate. **Create Animator Controller from Animation
Player** (the Animator's **New from Player** button, the Animation Player's **Create Animator
Controller from Clips**, or `edit_animator_controller {from_player}`) makes a controller with a
state per clip of a player, its layers as controller layers.

A **disabled** Animation Player beside an Animator hands over to it: its `play`, `crossFade`,
`stop`, `setFloat` / `setBool` / `setTrigger`..., state reads and `onStateEnter` / `onStateExit`
go to the Animator (the Inspector says so on the player). Create Animator Controller from Clips
sets that up: it adds the Animator playing the new controller and disables the player in one undo
step. Scenes and prefabs made before the Animator joined the engine, whose Animation Player named
a controller, load the same way (the player's controller moved to an Animator).

## Getting started

1. Assets > Create > Animator Controller (or the Project window's Create menu). Double-click it to
   open it in Window > Animation > Animator.
2. Select the character and Add Component > Animation > Animator; drop the controller on its
   Controller field (or press **New Controller** in the component).
3. In the Animator window, drag clips (`.anim` files, or a model to pick one of its clips) from
   the Project window onto the graph: each becomes a state. The first state is the layer's
   default (orange). Right-click a state > Make Transition, then click the target state.
4. Add parameters in the Parameters tab, select a transition and give it conditions in the
   Inspector (Speed Greater 0.1, a trigger Jump...). A trigger stays set until a transition that
   tests it is taken, however late (Unity's rule): a Jump set while no transition can take it
   fires when one first can. `setTrigger(name, maxAge)` from Lua resets it when no transition took
   it within `maxAge` seconds; `setTrigger(name, 0)` lets only the Animator's next update take it
   (a one-frame intent, dropped when nothing could take it then); a negative `maxAge` is the same
   as none. `getBool(name)` is true while it waits.
5. Press **Preview** in the Animator window to run the controller in edit mode (the scene comes
   back when it stops), or press Play. While playing, the window shows the active state's
   progress, the transition's on its arrow, and the parameters: edit them there to test.

## The Animator window

- **Layers** tab: add, rename, reorder (right-click), delete; select a layer to set its weight,
  blending (Override, Additive), Avatar Mask and montage slot in the Inspector.
- **Parameters** tab: add (Float, Int, Bool, Trigger), rename (Enter; conditions and blend trees
  follow), default values; in Play and Preview the live values (triggers as buttons).
- **Graph**: pan with the middle mouse (or Alt + drag), zoom with the wheel, box select or Shift /
  Ctrl click to select several, drag to move (grid snap; several move and Delete removes them as
  one undo step; the Inspector shows the one clicked last, or after a box select the first state;
  Esc while dragging puts them back). Entry is green, Any State cyan, Exit red, the default state orange,
  sub-state machines blue (double-click to enter, the breadcrumb or (Up) to go back).
  Right-click: Create State (Empty, From Clip, From New Blend Tree), Create Sub-State Machine,
  Make Transition, Make Transition from Any State, Set as Layer Default State, Delete (Del).
- **Inspector**: a selected state (motion, speed and multiplier, cycle offset, motion time, loop,
  tag, additive reference), transition (exit time, fixed duration, duration, offset, interruption
  source, ordered interruption, can transition to self, mute, conditions; in Preview a Blend
  slider shows the transition at any point), layer, or blend tree.
- Every edit is one undo step (Edit > Undo), named after what it did.

## Variations

A state can play one of several clips, picked at random: an idle with four fidgets, a hit reaction
that does not play the same clip twice in a row. In the state's Inspector, **Variations** lists the
clips with a **Weight** each (how often it is picked against the others; 0 never), **Avoid Repeat**
(on by default: the clip picked last is left out while another can play), **Pick On** (**State
Enter**, or **Each Loop**: a looping state picks again at each loop) and **Variation Parameter**
(an Int parameter that receives the picked index, 0 for the first clip, so transitions and scripts
can read it). Add clips with **Add Variation** or by dropping `.anim` files on it, reorder them by
dragging the grip, remove them with the cross; every edit is one undo step.

- The variations replace the state's Motion clip while the list is not empty (the first one added
  starts from it). They are clips only: a Blend Tree state ignores them, and the validator says so.
- Normalized time, exit times, transition durations, events and root motion follow the chosen
  clip: an exit time of 1 is the end of whichever clip plays. At an Each Loop pick, the time past
  the loop carries over in seconds.
- The pick is the Sound Events' (weights, Avoid Repeat) from a generator of the Animator's own.
  Its seed comes from the controller and the GameObject's place in the scene (its names and its
  place among its siblings), so a scene plays the same picks in the editor and in a player, and
  two instances of one prefab pick apart.
  `animator:setRandomSeed(n)` (Lua) or `control_animator {seed}` (MCP) restarts it: the same seed
  and the same frames replay the same picks.
- `play` on the state that is already playing is a seek: it keeps the clip. Entering the state
  again (from another state, or `crossFade`) picks again.
- In Preview and Play the state's node shows the clip in play and its place, "Idle_Look (2/4)".
- `animator:getCurrentState()` has `variation` (the index, -1 without variations) and
  `variationClip`.
- The validator (Problems strip, `check --anims`) reports weights that add up to 0 (the state
  then plays its Motion), a variation without a clip or whose clip does not load, variations on a
  Blend Tree state, and a Variation Parameter that is not an Int.

## Blend trees

A state's motion can be a blend tree: **1D** (one parameter, children at thresholds), **2D Simple
Directional** (one child per direction, optionally one at the centre), **2D Freeform
Directional** and **2D Freeform Cartesian** (any positions, gradient band interpolation), or
**Direct** (each child weighted by its own parameter). The Inspector shows each child's weight
for the current parameters, a weight graph (1D) or the sample diagram (2D) with the parameter
point (drag it while previewing), and **Compute Thresholds / Positions** from each clip's root
motion speed and direction. Children may be nested trees; a tree has at most 32 children.

## Layers and masks

The first layer always weighs 1. Further layers override (blend over the layers below by their
weight) or add (an additive layer adds each clip's difference from its reference pose: the first
frame, the rest pose, or a time). An **Avatar Mask** (`.mask`, Assets > Create > Avatar Mask)
limits a layer: each GameObject under the masked one gets a weight from 0 to 1, the first rule
that applies: its transform path entry (or the nearest parent's entry that includes children),
else its humanoid body part (click the parts on the figure: head, body, arms, hands, fingers, legs,
root; a part can weigh a fraction), else the mask's **Default**. **Root Hierarchy** also gives the
root part the GameObject and what lies between it and the hips. Animation Player layers use the
same masks. The **Preview Model** builds the transform tree and figure from a model or prefab.

An Override layer whose current state has no motion (an Empty state waiting for a one-shot) does not
leave the layers below alone: at its weight it holds the bones its mask covers in the model's rest
pose. Give such a layer weight 0 while it has nothing to play (`setLayerWeight(layer, 0)`, or a
weight of 0 in the controller and a fade in when the one-shot starts), or give its idle state the
base layer's clip.

### Mesh Space Rotation

An upper-body layer over locomotion (an attack, a reload, a wave masked from the spine up) blends
each bone in its parent's space, so the spine inherits the run's hip twist and a sword swing lands
off to the side. Turn on **Mesh Space Rotation** on the layer (the Inspector of a selected layer,
under Mask): the bones where the mask starts or stops keep the rotation the layer's clip gives them
relative to the character, not to their parent. The torso faces where the attack faces and the legs
keep facing where the run faces. It needs no extra bone, export or script: it works for every clip
and rig, and a rig's `B-spineProxy` bone (Unity's Spine Proxy) is not needed. Unreal calls it Mesh
Space Rotation Blend.

| Without (Compare on): the torso turns with the run's hips, the attack swings off to the side | With: the torso faces where the attack faces (green), the legs keep running to the side; red is where it would face without |
|---|---|
| ![Without Mesh Space Rotation](img/animator/mesh-space-rotation-before.png) | ![With Mesh Space Rotation](img/animator/mesh-space-rotation-after.png) |

A run on the base layer, an attack on an Upper Body layer masked from `B-spine`, Gizmos > Animation >
Torso Direction on. The layer's Inspector, and the Problems strip warning about a second layer with
the option off:

![The layer Inspector with Mesh Space Rotation on, Applies at: B-spine, and the Problems strip's warning with Fix](img/animator/mesh-space-rotation-inspector.png)

- It is off by default. It applies to Override layers above the base layer; on the base layer and
  on Additive layers the checkbox is disabled (a value set in the file is kept and ignored).
- In Preview or Play, the line under it names the GameObjects it applies at ("Applies at: B-spine"
  for a mask from the spine, "Applies at: B-thigh.L, B-thigh.R" for a mask with Body on and the legs
  off); otherwise it says "Applies where the mask starts or stops".
- When a bound Animator has an Override layer above 0 with weight whose mask starts inside the
  torso (at a torso bone under one it leaves out: a humanoid's Hips, Spine, Chest or Upper Chest;
  on a generic rig, bones named like them, such as `B-hips` and `B-spine`) and the option is off, the Animator's Inspector and the Animator window's Problems strip warn:
  "Layer 'Upper Body': the mask starts at Spine, so the torso follows the base layer's hips. Turn on
  Mesh Space Rotation to keep this layer's direction." **Fix** turns the option on (one undo step);
  a click on the warning in the strip selects the layer. Nothing is ever turned on by itself; the
  option on, or the layer Additive, clears the warning.
- **Compare** in the Animator window's toolbar, while previewing, shows the pose without the option
  while it is on. It is never saved and turns off when Preview stops.
- Gizmos > Animation > **Torso Direction** shows it on the selected Animator (see
  [Seeing IK and root motion](#seeing-ik-and-root-motion)).
- From Lua, `animator:setLayerMeshSpaceRotation("Upper Body", true)` turns it on for that Animator
  only, until its controller loads again; `getLayerMeshSpaceRotation` reads it.
- Animation Player layers have the same option, in its Inspector's Layers table
  ([Layers and masks](animation-clips.md#layers-and-masks)), and give the same pose as an Animator
  with the same rig, clips, mask and weight.

Limits:

- Only rotation: translation stays local. A crouch or a lunge the attack makes with its hips'
  position is not carried over.
- A hip spin past 180 degrees in the upper-body clip turns the torso a full turn over still legs.
- It applies where the mask starts, and where it stops right under its start (the legs under the
  hips of a mask with Body on, the spine under the hips of a lower-body mask). Bones the mask
  leaves out further down follow their parent, as in Unity: fingers left out of an arm mask follow
  the hand.
- A path mask that is on from the GameObject down (not a body-part one) starts at the first node
  under it, often `Armature`, so legs it leaves out follow the layer's hips: start the mask at the
  hips to keep the base's legs.
- Inside the mask, fractional weights blend locally; only the bones where the weight rises, and
  where it drops right under a rise, get the rotation relative to the character.
- The chain above a boundary bone is assumed to have uniform scale.
- The warning may show on a layer where local blending is what you want: it only proposes. Leave
  the option off (or make the layer Additive).

## Montages

An **Animation Montage** (`.montage`) is a one-shot clip played on a layer whose **slot** it names
(Default: the base layer): attacks, emotes, reactions. It blends in and out with eases, is cut
into **sections** (each plays on into its next one, or ends the montage; a section that names
itself loops) and has its own events. Play it from Lua (`animator:playMontage("anim/wave.montage")`)
or MCP (`control_animator {montage}`); a second montage on the same slot interrupts the first
(`onMontageEnded(path, true)`).

## Events

Clip events (the Animation window's events lane) fire for the clip with the highest weight of each
layer (**Event Mode** Leader Only, the default) or for every playing clip (All), once per crossing.
They call the Animator's `onEvent` subscribers and, with **Send Events To Scripts**, the method of
the same name on the GameObject's scripts. State changes call `onStateEnter` / `onStateExit`.

## Order of a frame

Each update does these steps, every list in the order of the scene's Animator components:

1. **Prepare**, on the main thread: controllers and clips load and bind, culling is decided, IK reads
   its targets.
2. **The wave**, on worker threads: each Animator advances its states and evaluates its pose, then
   writes its bones, morph weights, lattice points and skin matrices, and the
   [property tracks](animation-clips.md#property-tracks) that can run there: a component value on a
   GameObject no other Animator writes. No Lua runs, and no callback.
3. **Property tracks that wait for the main thread**, with this frame's values:
   1. the values of every Animator: Lua fields, and the component values that could not run in the
      wave (a GameObject two Animators write, sprite frames, shader parameters and uniforms, a 2D
      rigidbody's `enabled`, a Text Mesh's `receiveFog`);
   2. then **GameObject Active** and a script's `enabled` of every Animator, where
      `onEnable` / `onDisable` run.
4. **Callbacks**, Animator by Animator, on the main thread: root motion (`onAnimatorMove`),
   `onStateEnter` / `onStateExit`, `onMontageEnded`, events (`onEvent`, then the scripts' methods of
   that name), the clips' audio cues, then the state callbacks of an Animation Player on the same
   GameObject.

So any callback reads this frame's value of any Animator's property, and an `onEnable` that a track
caused never interrupts another Animator's values. A callback that removes an Animator stops what
that Animator had left to do this frame.

Two Animators may key a property of one GameObject: both play on the main thread, and the later
Animator's value stays. (Bones are different: the later Animator reports a bind error and drives
nothing.) The result never depends on the worker threads.

## Root motion

With **Apply Root Motion** the clips' movement of their root bone (the clip's `root_motion.bone`,
else the Animator's **Root Motion Bone**, the humanoid hips, or the shallowest moving bone) moves
the GameObject instead of the bone: through its Character Controller when it has one, else its
Transform. The pose keeps the vertical motion (a jump stays in the pose) unless the clip bakes it.
A script setting `onAnimatorMove` takes the motion over. A `.anim` keeps its Root Motion settings
in the file; a model's clips keep theirs in the model's Inspector Animation tab (saved as
`<model>.clips`, see `docs/animation-clips.md`), where each clip's Wrap Mode is set too.

Each clip has Unity's **Root Transform** options, per part (Rotation, Position (Y), Position (XZ)):

- **Bake Into Pose**: that part of the motion stays in the pose instead of moving the GameObject.
- **Based Upon**: what the root follows. **Original** is the root bone. **Body Orientation** (Rotation)
  is the heading of the hips and shoulders line, **Center of Mass** (Y, XZ) the body's centre of
  mass, **Feet** (Y) the lower foot. At the clip's start the pose is aligned on it: Body
  Orientation turns the body to face the GameObject's forward, Feet and Center of Mass stand where
  the model's rest pose has them. These three need a humanoid rig whose bones are under the root
  bone; without one the Console warns once and the part acts as Original.
- **Offset**: degrees (Rotation) or metres (Position (Y)) added to the pose, and to its motion.

With Apply Root Motion **off**, a clip with Root Transform settings (a `root_motion` block) plays in
place: its unbaked motion is removed from the pose and moves nothing, as in Unity. A clip without
one plays as it always did.

The **Animation Player** has **Apply Root Motion** too (Lua `AnimationPlayer.applyRootMotion`): the
clips of its base layer move the GameObject by their weight, with the same clip settings. Clips that
play through the humanoid path (a humanoid `.anim` or a Retarget entry) keep their root motion on the
Animator; the Console says so once.

### Changes

- Clips with a `root_motion` block on an Animator (or Animation Player) with Apply Root Motion off
  now play in place, as in Unity: before, their root bone kept its drift in the pose. Animators and
  Animation Players saved before keep the drift: they load with **Legacy Root Drift** ticked
  (Lua `legacyRootDrift`), which shows in their Inspector until it is unticked.

## IK

The IK list runs after the layers and montages: **Two Bone** (upper, middle and end bone reach a
target, the middle bends toward a pole), **FABRIK** (a chain of 2 to 16 bones), **Look At** (up
to 4 bones turn toward a target within a clamp angle), **Foot IK** (a raycast below each foot:
the pelvis drops, the ankle meets the ground and turns to its slope) and **Foot Lock** (a planted
foot stays put). Bones are paths or humanoid slots (`left_hand`); targets are GameObjects, or set
from scripts (`setIKTarget`). Each constraint has a weight and an optional weight parameter.

- **Soften** (Two Bone, Foot IK, Foot Lock; 0 to 1, default 0): the part of the reach over which the
  end eases toward full extension. At 0 the leg has a hard limit at 0.999 of its reach: just before
  it the knee turns 2 to 3 degrees per mm of target, then it stops dead. Softened, the knee keeps
  moving, and the end stops short of the target from that part of the reach on. Try 0.03. It is off
  by default because it changes where feet land.
- **Hinge Axis** (the same; default zero, auto): the middle bone's local axis it only bends about.
  A positive turn straightens the joint, so the sign picks the side. A straight limb has no bend
  plane of its own, and the axis gives it one; the bone's twist survives. Auto bends toward the
  pole, else the current bend. An axis along a bone counts as auto. Under non-uniform scale on the
  chain only the side is kept, and like auto the solve can stop short of the target (it is then
  not reached).
- **Twist** (the same; degrees): turns the chain about the line from its first bone to the target.
- **Aim Offset** (Look At; default none): the eyes or the muzzle, from the last bone in its local
  space: their forward ray is what ends on the target.

**Look At** walks its bones from the first: each measures the turn again from where the ones before
it left the head and takes its share of it (its weight over what the remaining bones weigh), and
the last with a weight takes the rest. With the clamp out of the way and weight 1 the aim ends
within 0.1 degree of the target, also on a chain that leans. The clamp applies to the last bone's
turn from the animated pose.

**Foot IK** puts the centre of the sole on the ground: on a slope the ankle stands higher than **Foot
Height** (Foot Height / cos(slope)) because the foot turns to the slope, up to **Max Foot Angle**;
on a steeper slope the foot stops turning and the centre of the sole stays on the plane. The foot
keeps its animated rotation turned to the ground, whatever the knee's bend does to the shin. The
height stops growing past the steeper of 60 degrees and Max Foot Angle. **Foot Lock** holds the
ankle the same way: the foot keeps the rotation it came with, the animation's or Foot IK's.

A script reads the outcome of the last solve with `isIKReached(name)`: the end within 1 mm of its
target (a Look At: its aim within 0.1 degree, a Foot IK: on ground it found), measured on the final
pose in world space, so a partial weight, a soft limit, a clamp or a target out of reach is not
reached. It is false while a constraint does not solve: weight 0, disabled, culled.

## Spring Bones

**Spring Bones** (Add Component > Animation > Spring Bones) swing hair, tails, ears, skirts and
antennae after the animation, with no clip and no script. Put it on the model's GameObject (or any
GameObject above the bones) and give it **Chains**: each chain is a **Root Bone** (a bone's name, found
under the GameObject) and every bone under it. The root follows the animation; the bones below swing.

| Field | Meaning |
|---|---|
| Stiffness | 0..1: how strongly the bones return to the animated pose (0 loose, 1 rigid) |
| Damping | 0..1: how fast the swing dies out (0 never, 1 no swing) |
| Gravity | m/s², world: (0, -9.81, 0) is Earth's |
| Drag | 0..1: how much the bones trail behind when the character moves (0 they move with it) |
| Angle Limit | degrees a bone may swing from its animated direction (180: none) |
| Radius | the bones' thickness against the colliders |

**Colliders** (spheres and capsules on bones, sized with the bone's scale, a capsule's Length between
its caps' centres) keep every chain out: the head, the body, the legs under a skirt. **Teleport
Distance** resets a chain whose root jumps farther than that in one frame.

- **Find Chains** adds a chain for each bone named like hair, a ponytail, a tail, an ear, a skirt, a cape,
  cloth, an antenna, a braid or a tassel (not one under another), with the preset its name suggests;
  **Apply Preset** sets Hair, Tail, Cloth or Antenna on every chain. Each is one undo step, like every
  field. A Root Bone that is not under the GameObject is shown in red.
- **When.** One late pass a frame, after everything else that moves bones (the Animation Player, the
  Animator and its IK, the Pose Animator, ragdolls, scripts' `update`), with fixed 1/60 s steps (at most
  4 a frame) blended for display, so the swing is the same at 30 and 144 fps and replays the same.
  A frame longer than 0.25 s, a teleport, or enabling it resets the chains to the animated pose.
- **It holds** (the bones show the animation) while the component is off, a Ragdoll above it is
  simulated, the Animator above it culls (its Culling Mode), or the Device Tier's **Spring Bones** cell
  is Off. It runs in Play; in edit mode the bones keep the pose the scene saves.
- **Skins.** Every skin on the bones shows the swing: an Animator's own skins, outfits wearing the
  character's skeleton (Wear on Skeleton), and Write Bones Exposed (the chains' bones are written).
- **See it.** Gizmos > Animation > **Spring Bones** draws the selected component's chains, each bone's
  Angle Limit cone and the colliders. In Play the Inspector says why it holds and has **Reset**.
- **Tune it with numbers.** `sample_animation_pose {entity, simulate_seconds: 3, impulse: [0, 0, 2]}`
  simulates from the pose (edit mode: the Animator's evaluated pose; the scene is unchanged) and gives
  each chain's `max_deflection_deg`, `at_limit` and `settle_seconds`; a chain that does not settle gets
  a `next` suggesting more Damping.
- Lua: `SpringBones(scene, entity)` (`enabled`, `reset()`, `getChain`/`setChain`, `addImpulse(Vector3)`).
- Cost: a few dozen floats per bone, CPU only, on every target; nothing when off.

## Seeing IK and root motion

While the game plays, or an Animator previews in edit mode, the Animator's Inspector shows
**IK (live)**: per constraint its **Weight** (the one the last solve ran with), **Reach Error** (mm
from the end to the target; a Look At: from the target to its aim ray), its **State** (Reached or
Out of Reach, On Target or Clamped, Grounded or No Ground, Locked or Free, Off) and, for Foot IK, the
**Pelvis Offset** of the stack, for a locked Foot Lock its **Lock Drift** (mm from where the foot
locked to where the clip has the foot now: the slide the lock hides). Under it, with root motion,
**Root Motion (live)**: **Speed**, **Yaw** (deg/s), and when the Animator has a Foot IK or Foot Lock,
**Foot Speed** (how fast the planted foot moves against the root: the speed to move at for no slide)
and **Slide** (the planted foot's speed in the world), in orange over 100 mm/s. Contact comes only
from those constraints (Foot Lock's contact, Foot IK's ground with the animated ankle within 2 cm of
its planted height): without them there is no slide reading, never a guess. These are the numbers
`get_animator` reports; the same code makes both.

The Scene view's **Gizmos > Animation** draws them for every Animator, Torso Direction for the
selected one (all off, saved with the workspace; nothing is computed while they are off):

- **IK**: the target as a cross, green when reached and red when not, with a line to the end; the
  chain in cyan; a pole as a diamond with a dashed line to the middle bone; Foot IK's ray in yellow,
  its hit green with the ground normal, a miss white; a locked foot as an orange pin, with a line to
  where the clip has the foot when it drifts.
- **Root Motion**: the root's last 2 seconds in red, and in green where its speed and turn lead in 1 s.
- **Foot Trails**: each Foot IK and Foot Lock foot's last 2 seconds: green planted, yellow to red as
  a planted foot slides faster, dim white in the air.
- **Torso Direction**: for the selected Animator only, at each bone where a layer's Mesh Space
  Rotation applies, the way the character's front points at that bone: green with the option, red
  where it would point without it (from the next update after it turns on). Its recording runs
  only while the gizmo draws that Animator.

## Humanoids and retargeting

A model whose bones map to the 22 humanoid slots is a humanoid (the Animator's Avatar section
shows it; **Configure Avatar...** opens the Avatar Configuration window: the body, finger, eye and
jaw mapping, twist corrections and a retargeted test clip, saved in the model's `.humanoid` file;
the Model Inspector's **Rig** foldout opens it too and sets the model's **Animation Type**).
A clip made on another humanoid model plays **retargeted**: each slot's rotation is moved from the
source rig's frames to the target's (a slot the target lacks folds into the next one it has), the
fingers, eyes and jaw follow, and the hips' movement is scaled by the rigs' sizes, so a Mixamo
walk plays on a Rigify robot. Set **Retarget** to Off to bind by bone path only. **Humanoid clips**
(`.anim` version 2, from **Convert to Humanoid Clip...**, **Bake to Humanoid Clip** or a model
whose Animation Type is Humanoid) play on any humanoid Animator.

A state's **Mirror** swaps left and right, **Foot IK** makes the feet reach the clip's foot goals
(no sliding when the legs are longer or shorter), and **Retarget** retargets its clips even when
the Animator's Retarget is Off; a blend tree child's Mirror flips its state's. They play the
state's clips through the humanoid path, so they need a humanoid avatar. The Animation Player's
Retarget, Mirror and Foot IK entries go through the very same path: one clip with the same options
gives the same pose on both. (The **Foot IK** IK constraint below is another thing: it grounds the
feet on colliders after every layer.)

## Performance

The Animator evaluates its characters in parallel (the job system), keeps poses in SIMD-friendly
arrays and writes skin matrices directly. Lua-field and active tracks run on the main thread
([Order of a frame](#order-of-a-frame)): a clip that keys them on many characters costs main-thread
time, a plain component value does not. **Culling Mode** Cull Update Transforms skips writing
the pose of characters no camera sees (time, states, events and root motion go on) and casts no
Foot IK rays for them; Cull Completely stops them. A layer of weight 0 is not sampled: its states'
time and events go on, and raising the weight shows the right pose in that frame (a running
transition or montage on the layer is still sampled, so interrupting it blends from the right
pose). **Write Bones: Exposed** writes only the bones listed (and bones with attachments) to their
GameObjects: the skins still follow every bone. With `Engine.asyncLoading` on, `.anim` files of 64 KB
and up parse on the thread pool where the platform has threads (smaller ones, and every one on the web
without threads, in the call); an Animator's first bind waits for all its clips, so its time starts as
it does without async loading, some frames later for a large clip. The
budget: 200 humanoids per frame (see `docs/perf/animator.md`).

Under Exposed, the Scene view's skeleton overlay draws the evaluated pose, so bones follow the mesh even though
their Transforms stay at rest; the Inspector says `Not written to this GameObject (Write Bones: Exposed)` on such a
bone. A bone whose parent is no bone draws as a root marker.

What it costs right now: Window > Analysis > Profiler shows the Animator under the **Animation**
band of CPU Usage, and its monitors `Animators`, `Animators sampled`, `Animators culled`,
`Anim Prepare ms`, `Anim Wave ms`, `Anim Finalize ms` and `Clip memory` (`get_frame_times {monitors}`
for agents). Prepare and Finalize are main thread time; Wave is the wall time of the parallel update.
`Animation.Clips` in Jobs & Memory counts the clips loaded now.

## Files

`.controller` and `.mask` are JSON version 2, `.montage` version 1 (`"format":
"jasperengine.controller"`, `"version"`, a `guid`), written in a canonical order with unknown keys
kept. They are assets with GUIDs: references follow renames and moves, and renaming a clip
rewrites the controllers and montages that use it.

Version 1 files load converted: the Animator's earlier masks (true / false body parts, exact
paths) and the controllers and masks of the Animation Player's former controller support (flat
states and transitions, `humanoid` and `transforms` masks), which share the version 1 header and
are told apart by their members. The Inspector notes a converted file; the next edit saves it as
version 2, keeping every member (what the engine does not read is written back as it was).
`jasperengine-editor check --anims` reports them too.

## Importing from Unity

The runtime never reads Unity's YAML. The editor imports it: **Assets > Import Unity Animation...**
(a `.anim`, `.controller` or `.mask` into the current folder), a drop of one into the Project window
(it asks first), or MCP `create: {unity: "<absolute path>"}` on `edit_animation`,
`edit_animator_controller` and `edit_avatar_mask`. Each import is one undo step and the Console (or
the result's `unity` report) lists what did not map. Nothing is written into the Unity project.
The menu and the drop ask first, with **Mirror X (convert Unity's left-handed 3D)** on for an `.anim` or a
`.controller`: turn it off for a 2D rig (MCP: `mirror_x: false`). A controller applies it to every clip
it brings in. A clip already imported beside it from the same Unity file is reused as it is: the
report says which mirror its keys match (`mirror_x`, null when it changed since), and a note says
when that is not this import's (delete the clip, or import into another folder, to get it again).

- **Clips** keep their position, rotation, Euler and scale curves, Transform, GameObject
  `m_IsActive`, renderer material, Light, Camera and AudioSource float curves, keys with their
  slopes and tangent modes, Loop Time, Start and Stop, and events (Unity's one parameter). Unity's
  left-handed X is mirrored (`mirror_x: false` keeps the values). A clip with Bake Into Pose set
  gets a `root_motion` block with those flags, its Based Upon and its offsets. Humanoid muscle curves are not imported: a clip of
  only muscle curves is refused (use the clip of its model, which plays through the humanoid path).
  Object reference curves (sprite swaps) and script fields are reported.
- **Controllers** keep parameters, layers (weight, blending, mask), state machines with sub-state
  machines, states (speed, cycle offset, their parameters, mirror, foot IK, tag), every kind of
  transition with its conditions (Solo mutes the others, as in Unity) and 1D, 2D and Direct blend
  trees. Their `.anim` motions and masks are found through the Unity project's GUIDs (the folder
  above with `Assets/` and `ProjectSettings/`) and imported beside the controller; a later import
  reuses them. A clip inside a model (`Hero.fbx`) is reported with its name: bring the model in and
  set the state's clip to `<model>#<clip>`. Synced layers and state machine behaviours are reported.
- **Masks** keep their humanoid body parts (the arm part also weighs the hand) and their transform
  list: a listed transform with weight moves, the others do not, as in Unity.
