# Cars, ships, buildings and other things

A thing without bones isn't carved from its outline. You measure it: you look at four drawn views and write down its pieces, and Bloodlathe builds them, lays the drawings on and tells you how well the result fits. The car, the temple gate, the pirate ship and the airship in the picture on the front page are made this way, from 83 to 213 pieces each.

```sh
./bloodlathe questions prop > questions.json                                  # write answers.json
./bloodlathe start NAME PICTURE.png "what it is, in one line" answers.json
./bloodlathe orders NAME                                                      # two drawings
./bloodlathe check NAME                                                       # where each view stands, to measure by
# write studio/creatures/NAME/prop.json
./bloodlathe build NAME                                                       # seconds
```

With the ChatGPT app on a Mac, or a signed-in `codex` on Linux, `./bloodlathe make NAME PICTURE.png "what it is" prop` does everything before `prop.json`.

## The two drawings

Both go into `studio/creatures/NAME/source/`.

- **`prop.png`** has four views: front, side with the nose to the left, back, and from above with the nose to the left. Look at it before you measure. A view that is turned or in perspective gives wrong widths: have it drawn again, or go by the others.
- **`surface.png`** has four flat materials, two by two. 0 is top left, 1 top right, 2 bottom left, 3 bottom right. 0 and 1 come out matte, 2 and 3 as metal.

## The pieces

`prop.json` is a list. Everything is in metres: x to the thing's own left, y up, z forward. The origin is on the ground in the middle.

| Kind | `depth` | `rows` |
|---|---|---|
| Round, like a barrel, a mast, a hull | `[]` | From top to bottom: middle x, y and z, half the width, half the depth. At least two |
| Flat, like a board, a wall, a wing | Back and front, `[-0.28, 0.28]` | The outline seen from the front, x and y, counterclockwise and without dents. At least three corners |

| Every piece has | |
|---|---|
| `name` | One for each piece. The check calls it by that name |
| `swatch` | Its material, 0 to 3 |
| `colour` | Tints it, `[1,1,1]` for none, `[0.2,0.2,0.2]` for dark |
| `turn` | Only if it lies on its side: degrees about x, then y, then z |
| `about` | The point it turns round, the origin if left out |
| `paint` | Only if a drawing is laid on it: `front`, `side`, `back` or `top`. Without it the piece has its material |

**Lying pieces.** You measure a piece upright and turn it:

| `turn` | What was up now points | For |
|---|---|---|
| `[0,0,-90]` | to its left, along x | Wheels, axles, yards |
| `[90,0,0]` | forward, along z | Hulls, fuselages, guns, exhausts |
| `[0,90,0]` | up still, and its front looks along x | Side panels, fins, sails seen from the side |

A turned piece turns about the origin, so its numbers turn too: a wheel's `y` in `rows` becomes its place along x. With `[0,0,-90]` the point x, y, z ends up at y, -x, z. With `[90,0,0]` it ends up at x, -z, y. With `[0,90,0]` it ends up at z, y, -x.

A barrel, and a wheel 0.7 m high that stands at x 0.9:

```json
[
 {"name":"oak","swatch":0,"colour":[1,1,1],"depth":[],"rows":[[0,0.95,0,0.294,0.294],[0,0.48,0,0.360,0.360],[0,0,0,0.294,0.294]]},
 {"name":"lid","swatch":1,"colour":[1,1,1],"depth":[],"rows":[[0,0.96,0,0.26,0.26],[0,0.94,0,0.26,0.26]]},
 {"name":"tyre","swatch":1,"colour":[1,1,1],"depth":[],"turn":[0,0,-90],"rows":[[-0.35,1.02,1.4,0.35,0.35],[-0.35,0.78,1.4,0.35,0.35]]}
]
```

## Measure it

1. **Choose the size.** `brief.json` says how `long` it is in metres. `check` says how many dots that is in the side view, so you know the dots to the metre.
2. **Begin with the few large pieces:** hull or body, deck, roof. Build, and open `out/prop/NAME/fit.png`: the drawing, the prop, and where they differ. Red is too much, blue is missing.
3. **Write a small script for the rest.** Wheels, posts, ropes, steps and windows repeat. Have it write `prop.json`, and keep it beside.
4. **Then the drawings.** Give `paint` to the pieces with something drawn on them: a figurehead, a dragon, a grille, a mosaic. One view for each piece, the one that sees it best. Both sides of a ship take the same view.
5. **Show it to the user** at the first build that can be recognised, then go on.

Only shapes without dents are allowed, so put a complicated one together from several. Let pieces reach a little into each other: two faces in exactly the same place flicker. A rope has to end inside its ring.

## What the build says

- **`side: 94 % of the drawing and the prop agree`.** Ours came out between 65 and 95 %. Thin ropes and sails cost the most. A view that doesn't fit says little about the others.
- **`touches nothing: it hangs in the air`** names a piece that is held by nothing. Mend it, then build again.
- **Paint in the wrong place?** Each view is found by itself. If it is found wrongly, write `studio/creatures/NAME/views.json` with the column and row of the origin in that quarter of the sheet and the dots to the metre: `{"side":[314.0,424.9,120.6]}`.

`out/prop/NAME/NAME.glb` is for the game, `prop-full.glb` has twice as many sides. It is one stiff thing: nothing on it turns or opens yet.
