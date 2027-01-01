# Movement

Every character gets two kinds of moves in the same file.

## Ready-made moves

84 recorded moves by Quaternius come along: walking, talking, farming, swords, spells, swimming, sitting. Write the names you want into `studio/creatures/NAME/moves.txt`, one a line:

```text
Idle_Loop
Walk_Loop
Sword_Attack
```

Then `./bloodlathe build NAME stand arms move`. A name that ends in `_Loop` repeats. To see them all with a short description:

```sh
node -p 'require("./library/parts/humanoid/moves.json").map(m => m.name + ": " + m.says).join("\n")'
```

## Moves of its own

`character.json` says who it is, and the build works out how such a body stands and walks. A plain one is written the first time:

```json
{
  "name": "fish-engineer",
  "kilos": 125.0,
  "pace": 1.25,
  "moves": [
    {"name": "Stand", "loops": true, "steps": [{"stand": 4}]},
    {"name": "Walk", "loops": true, "steps": [{"walk": 0.96}]}
  ]
}
```

Everything has a default for a strong person at ease, so write only what is special. Then run `./bloodlathe build NAME move`, which takes seconds.

| Somebody says | Change |
|---|---|
| heavier, lighter | `kilos` |
| small and quick, a slow giant | `pace`: 1 for a person's legs, 2 for legs a quarter as long, 0.9 for a goblin of 3 m |
| slower, more tired | Lower `quick` of the joints. `springs` 8 to 9 in `walk` sinks into each step |
| looser, floppier | `damp` 0.3 and `holds` 0.1 to 0.5 |
| bent, proud | `turn` of `spine_01` to `spine_03`, `neck_01` and `Head`. `stoop` in `walk` |
| limps | `left` and `right` in `walk` that differ: `takes`, `share`, `lift`, `tip`, `stamp` |
| restless | `sways` |

Every word is explained in [`sheet.blood`](../studio/bloodlathe/perform/sheet.blood).

## What is tested

`seen.txt` holds the result. The build ends with 2 if something is wrong.

- **Skin:** feet in or above the floor, hands inside the body, torn skin.
- **Joints:** no knee, elbow, hip or neck past its limit.
- **Balance:** a walk and a stop at nine weights, from 8 % lighter to 8 % heavier.
- **Falls:** eight pushes and blows, on open ground and against a log, a crate and a wall.

The tests don't see a dull pose. Look at the model.

## Not yet

No faces, no moving jaws. Only two legs.
