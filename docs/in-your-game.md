# In your game

`out/figure/NAME/NAME.glb` is an ordinary binary glTF 2.0 file: mesh, textures, skeleton and moves in one.

| | |
|---|---|
| Units | Metres. Y is up, the soles are at 0 |
| Facing | Along +Z. Its left is +X |
| Rest pose | T-pose, arms straight out, palms down |
| Skeleton | 65 bones, named as in Quaternius's Universal Animation Library |
| Eyes | `eye-left` and `eye-right`, pieces of their own on the `Head` bone |
| Moves | Those of `moves.txt`, and its own `Stand` and `Walk` |

`NAME-full.glb` is the same character with more detail, for close-ups and films.

## Bones

`root` > `pelvis` > `spine_01` > `spine_02` > `spine_03` > `neck_01` > `Head`

| Under | Bones, each with `_l` and `_r` at the end |
|---|---|
| `spine_03` | `clavicle` > `upperarm` > `lowerarm` > `hand` |
| `hand` | `thumb`, `index`, `middle`, `ring` and `pinky`, each `_01` > `_02` > `_03` > `_04_leaf` |
| `pelvis` | `thigh` > `calf` > `foot` > `ball` > `ball_leaf` |

Other moves made for this skeleton fit as they are. For any other rig, use your engine's humanoid retargeting.

Moves run on the spot. Move the character yourself.

**Attacks bring their own path.** A swing doesn't go forward evenly: a foot is set down, the body follows, and it stops. So a move that isn't a loop says where the body is at each moment, in the `extras` of its glTF animation:

```json
{ "name": "Sword_Attack", "extras": { "loop": false, "hits": [0.43], "path": [[0, 0, 0, 0], [0.033, 0, 0, 0.012], [1.533, 0, 0, 1.42]] } }
```

Each entry is `[seconds, x, y, z]`, in metres from where the move began, for this body and with it facing +Z. While the move plays, set the character to where it began plus this, turned the way it faces, and go in a straight line between two entries:

```js
const at = (path, t) => { let i = 1; while (i < path.length - 1 && path[i][0] < t) i++; const [a, b] = [path[i - 1], path[i]], u = Math.min(1, Math.max(0, (t - a[0]) / (b[0] - a[0]))); return [1, 2, 3].map(k => a[k] + (b[k] - a[k]) * u) }
```

Then a foot that stands stays on its spot, within 2 cm at the very most, in every blow, throw and block. Not every move has a path: loops don't, and models built before paths came have none. For those take the average.

**When a blow lands** stands there too, as `hits`, in seconds: `"hits": [0.43, 1.07, 1.83, 2.57]`. Deal damage at these times. Read them from the file, not from `moves.json`: somebody with a heavy weapon winds up longer and strikes later, so the same move takes 5.9 seconds with a stone maul where a sword takes 4.3. How heavy a thing is follows from its size and its reach. `"swings": 0` in `brief.json` gives everybody the timing of the sword, 0.5 half the weight.

A game that moves an attack by its average speed, or not at all, still works. But its feet can slide more than they did before, because they no longer creep along with it. Follow the path, or put `"fights": "recorded"` into `brief.json` and build again: then attacks stay as they were recorded.

How fast each recorded one goes stands in [`moves.json`](../library/parts/humanoid/moves.json) under `goes`, for the mannequin of 1.83 m. A smaller body has to go slower, by the length of its legs, or its feet slide.

## From one move to another

Fade plainly from a walk into a swing and the feet skate, by up to a metre. [`change.blood`](../studio/bloodlathe/loose/change.blood) does it better: the body keeps the speed it had and loses it softly, a foot that stands stays, and one that stands wrong for the new move steps over, one at a time. It works at any moment, also when a blow comes in the middle of a swing, and keeps the weapon off the floor.

This can't be in the `.glb`, because nobody knows beforehand when a change comes. The game has to run it:

```
let c = Change.of(m)?                            // once for each figure
c.to(m, Going { act: walk, path: way }, 0.0)     // begins a move, this many seconds into it
c.step(m, seconds)                               // for each picture: then c.now is the pose and c.at where the body is
```

`act` is a move of the figure and `path` its [path](#bones); a walk gets one from [`moves.json`](../library/parts/humanoid/moves.json), from nothing to its `metres`. It is written in Blood, for the human skeleton, and takes about 0.06 ms for each 1/120 s on one processor core. No game has used it yet, only the tests and the films. A game in another language would have to compile it to WebAssembly, which nobody has tried, or fade as before.

## Metal, cloth and skin

Every material has the usual glTF maps, so any engine shows steel as metal and cloth as dull without your help: colour, normal map, and one picture with roughness in green and metalness in blue.

**Skin needs a word from you,** for glTF has no common way to say it. Light goes into skin, spreads, and comes out beside where it went in, red the farthest. An engine calls that subsurface scattering and has to be told where. So what light goes into is a mesh of its own, called `NAME-skin` (`body-skin`), and its material says more in its `extras`:

```json
{ "skin": 0.25, "skin_colour": [1, 0.4, 0.24], "skin_map": { "index": 7 } }
```

| | |
|---|---|
| `skin` | How much light goes in. A person's skin 0.25, thick hide 0.1, 0 for none |
| `skin_colour` | How far red, green and blue get, 1 the farthest |
| `skin_map` | A texture of the same file, on the same UVs. Red: here is skin. Green: how thin the body is here, 1 in an ear or a web, 0 where no light comes through |

| Engine | Where it goes |
|---|---|
| Godot 4 | `subsurf_scatter_enabled` with the map as its texture (red), `subsurf_scatter_strength` from `skin`, and `subsurf_scatter_skin_mode` for people |
| Unity, HDRP | A Lit material of the type Subsurface Scattering with a skin profile. Red is its subsurface mask, green its thickness map turned round (1 minus green) |
| Unreal | The shading model Subsurface Profile, with red as the opacity |
| three.js | `await gltf.parser.getDependency('texture', material.userData.skin_map.index)`. Green is the thickness of `MeshSSSNodeMaterial`, or write a shader of your own |

Who does nothing gets ordinary skin, as before. A part that is all skin keeps its name. The stage shows skin this way already.

## Robes and long hair

These are saved as parts named `cloth-`, `lining-` and `hair-`, and are meant to be simulated while the game runs. The solver is in [`engine/physics/cloth`](../engine/physics/cloth), written in Blood, and compiles to WebAssembly. Other engines need their own cloth on these parts. `NAME-bare.glb` is the character without them.

One robe costs about 3 to 6 ms a frame on one processor core. That suits a player or a boss, not a crowd.

## Rights

The hands, feet, skeleton and recorded moves are CC0. The rest of a model comes from your drawings, so the terms of your image maker apply. [THIRD-PARTY.md](../THIRD-PARTY.md).

## Blown to pieces

`NAME-pieces.glb` lies beside the model. It has the same skeleton, and for each piece one or more skinned meshes called `NN-what/material`. In any pose they lie together exactly as the whole body does.

1. In the moment of the blow, hide the model and show the pieces in the same pose. Keep that pose.
2. Give each piece a body in your physics: a box from `middle`, `axes` and `half`, carried along by its `bone`. Push it away from the blast.
3. Move all the meshes of a piece with its box, as one stiff thing.
4. Let blood spurt from each of its `wounds`, and leave it where they touch the ground.

The boxes overlap at first, as the parts of a body do. Start them at half their size and let them grow within half a second, or they push each other away much too hard.

All this stands in the scene's `extras`, in metres, in the pose the skeleton rests in:

| Word | Meaning |
|---|---|
| `inside` | `flesh`, or `steel` for a machine, which doesn't bleed |
| `pieces` | One entry for each, in the order of `NN` |
| `name`, `meshes` | What it is, and the meshes that belong to it |
| `bone`, `up` | The bone that carries it, and the number of the piece it hung on. Hold the two together for one that is torn but not blown to bits |
| `head`, `held` | `true` for a head, and for a weapon or a pack |
| `kilos` | Its weight |
| `middle`, `axes`, `half` | Its box: the middle, three directions, and half its length along each |
| `wounds` | `at`, `way` and `wide`: where it was cut, which way the cut looks, and half its width |

## Far away and in crowds

A model of 30,000 triangles is wasted on somebody ten dots high. Get the far-off versions ready beforehand, not while the game loads:

```sh
./bloodlathe far NAME              # its walk, or its swim
./bloodlathe far NAME Walk Strike  # these moves
```

They land in `far/` beside the model:

| File | For |
|---|---|
| `lighter.glb` | The middle distance. The same body with at most 6,000 triangles and smaller pictures, on the same bones, with all its moves |
| `MOVE-low.png`, `-high.png`, `-top.png` | Far away: flat cards with a snapshot on them, taken from eye level, from a wall and from a tower. Colour without light, clear where nothing is |
| `MOVE-low-facing.png` and so on | The same dots with the way each one faces, as `colour * 2 - 1`: x to the right of the camera, y up, z towards it. Light the cards with it, or leave it out |
| `far.json` | How the sheets are laid out |

**How to read a sheet.** One row for each side: the first from the front, the next ones round to the creature's own left. One frame in it for each moment, spread evenly over `seconds`; in a move that `loops` the first frame follows the last. `far.json` says for each move:

- `dots`: how wide and high a frame is on the sheet, `metres`: how wide and high to draw the card.
- `low`: where the card's lower edge lies, in metres from the spot it stands on, up the card. The figure stands in the middle of its width.
- `tilt`: from how high each sheet looks down, in radians. Take the sheet nearest to your camera.

To draw one, turn the card to the camera. Take the angle from the way the creature faces round to the camera, divide a full turn by `sides`, and round to the nearest row.

`sides=32`, `shots=8`, `dots=128` and `triangles=3000` change what comes out. A sheet can't be wider or higher than 8,192 dots.

Long hair and robes are photographed as they lie on the bones. Nothing blows them about here, so very long hair stands out more than it does in the stage.
