# How it works

An image maker is good at drawing one character from several sides. It is bad at 3D. Bloodlathe takes the drawings and does the rest with ordinary code, so the same drawings always give the same model.

```mermaid
flowchart TB
  subgraph you [Your agent]
    A[Looks at the picture and<br>answers a fixed list of questions]
  end
  subgraph maker [An image maker]
    B[Body, head, foot, hat<br>from eight sides]
    C[A twin of each: which way<br>every spot faces]
    B --> C
  end
  subgraph lathe [Bloodlathe, ordinary code]
    D[Measures the drawings]
    E[Carves the body, presses in<br>the relief, lays on the paint,<br>puts in the eyes]
    F[Thins it, adds hats and straps]
    G[Bones, ready-made hands, moves]
    H[Tests joints, feet, falls]
    M[Tells metal, cloth, leather<br>and skin apart]
    P[Cuts it into the pieces<br>it comes apart into]
    D --> E --> F --> G --> H --> M --> P
  end
  A -->|the words for<br>each drawing| B
  C --> D
  P --> I([NAME.glb and<br>NAME-pieces.glb])
```

## The steps

`./bloodlathe build NAME` runs them quickly, for a first model: from the body and head drawings alone, with larger cubes and without the long tests. `./bloodlathe better NAME` runs them with care, from all drawings. `./bloodlathe build NAME arms move` runs only those two. Everything lands in `out/figure/NAME/`.

| Step | What it does | What to look at |
|---|---|---|
| `spin` | Measures the drawings, carves one closed body from the outlines, presses in the relief, makes the paint as fine as the head's drawing and the first picture, lays it on and puts in the eyeballs. This is most of the time | `eyes-close.png`, `head-painted.png`, `head-beside.png` (bare shape), `report.txt` |
| `light` | Adds hats and straps, then thins the body and saves the lost relief as textures | `game.glb`, `full.glb` |
| `stand` | Finds the joints, fits the skeleton, ties skin to bone, adds the recorded moves | |
| `arms` | Sets in the ready-made forearms and hands, and feet if the character is barefoot. Keeps the file small | `NAME.glb`, `NAME-full.glb` |
| `move` | Works out a stand and a walk from the character's weight, then tests every move | `seen.txt` |
| `wear` | Robes and long hair, if there are any | `worn.txt` |
| `fit` | Glass helmets, packs and tools, if there are any | `gear-seen.png` |
| wings | Last of all, if `brief.json` has `"wings"`. [What they are](creatures.md#wings) | `wings.txt` |
| four arms | Last of all, if `brief.json` has `"four_arms"`. [What they are](creatures.md#four-arms) | `fourarms.txt` |
| `materials` | After all that, for every body with bones: lays on [what it is made of](character-files.md#what-it-is-made-of), says where light goes into the skin, and raises painted seams and grain in the normal map | `materials-seen.png`, `materials.txt` |
| `explode` | The end of every build, of every body with bones: cuts the finished model into [the pieces it comes apart into](creatures.md#it-comes-apart), and checks them | `NAME-pieces.glb` |

`NAME.glb` is for games: at most 33,000 triangles and 6 MB, or 36,000 and 7 MB with a pack or tools. `NAME-full.glb`, from `better`, has about four times the detail.

## Why it is built this way

- **One drawing owns each spot of skin.** Two drawings of a face never match to the pixel. Averaging them shows every nostril twice.
- **Eyes are never painted on.** The drawings have empty magenta sockets. Each eye is a ball of its own under real lids, so it can turn.
- **Hands and bare feet come ready-made.** They are the hardest part to draw the same way twice. They take on the character's own size and skin colour, and scales or claws if it has any.
- **Relief comes from a second drawing.** Each sheet gets a twin, a normal map, that says which way every spot faces. Without it a face comes out smooth. It is used twice: for the body as a whole, and once more on the finished skin, so that the edge of a plate comes out as hard as it was drawn.
- **Materials are found, not drawn.** Somebody who sees the picture says what is there, which colour it has and where. Colour and place then find it on the finished model, so it needs no further drawing and works on every body.
- **Checks make remarks.** They say what doesn't fit and go on, for a model with a fault is worth more than none. Only the pieces have to pass: without them the model is still there, but the build says it isn't finished and ends with 3.
- **The code says whether there is a model, the result says whether it is a good one.** A build with a fault still ends with 0. What its checks found is gathered in `result.json` beside the model, and `./bloodlathe result NAME` ends with 0 only if that is nothing. Every step prints `STEP ...` when it begins, and that is how a fault finds its step.
- **The pieces are cut, not drawn.** They come from the finished model and its skeleton, so they fit every body and need no list for each kind.

## Where the code is

| Folder | What it is |
|---|---|
| `studio/bloodlathe/figure.sh` | The build, step by step |
| `studio/bloodlathe/skill/scripts/` | The brief, the words for the drawings, and `steps.mjs`, which tells each step of a build as it is done, and `result.mjs`, which says what came of it |
| `studio/bloodlathe/spin/` | Drawings to body, paint and eyes |
| `studio/bloodlathe/light/`, `loose/` | Thinning, hats, straps and tools, and feet that stand still in a fight |
| `studio/bloodlathe/weight/`, `arms/`, `perform/` | Skeleton, hands and feet, movement and its checks |
| `studio/bloodlathe/wear/` | Robes and long hair |
| `studio/bloodlathe/stuff/` | Metal, cloth, leather and skin, the skin map, and the grain in the normal map |
| `studio/bloodlathe/explode/` | The pieces a body comes apart into, and the raw flesh that closes them |
| `studio/bloodlathe/parts/` | The ready-made hands and feet |
| `library/parts/humanoid/` | The skeleton of a person and the recorded moves |
| `library/parts/animals/`, `library/parts/fish/` | The skeletons and moves of animals, dinosaurs and fish |
| `library/parts/skeletons.jpg`, `skeletons.json` | Every skeleton there is, to pick from |
| `engine/`, `studio/motion/` | Models, physics and cloth that the steps share |
