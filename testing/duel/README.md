# The duel

A test stage for movement. The same figure plays the same move twice, side by side: as the tools did it before 31 December 2026, and as they do it now. The floor is drawn in, and whatever sinks into it is red.

```sh
testing/duel/duel.sh BODIES show
```

`BODIES` holds `ostrak.glb` and `armored-warrior.glb` as the tools left them on 31 December 2026. They are checked by [their sums](bodies.sha256) and aren't in this repository. The third body, the mannequin with a pole of 1.9 m, is made here.

| File | What it does |
|---|---|
| `figure.mjs` | Reads a finished file and measures it, without the tools that made it |
| `measure.mjs` | The numbers for any finished file |
| `pack.mjs`, `index.html`, `draw.mjs` | The page |
| `clip.mjs` | A film of it, for somebody who can't open the page |

## Experiments

| | Passes when | Measured |
|---|---|---|
| Weapons that know the floor: `off_the_floor` in [`hand.blood`](../../studio/bloodlathe/loose/hand.blood) | No weapon more than 1 cm under, 120 times a second. No joint past its limit. Each blow within 1/30 s of before | Was 24.9 cm, now 0. No joint farther past its limit than in the recording. Blows on time to 1/120 s |
| Feet that stand or step: [`steps.blood`](../../studio/bloodlathe/loose/steps.blood) | A foot that stands slides at most 2 cm in every attack, if the game moves the body along the recorded path. Blows on time, no joint farther past its limit | Was up to 204 cm for the sword and 465 cm for the dash, now 0.4 cm at most, and 0.8 cm in the block. Blows on time to 1/120 s |
| Swings that show the weight: [`heavy.blood`](../../studio/bloodlathe/loose/heavy.blood) | A heavy weapon winds up longer, draws the body along and comes back slowly. At nine weights from 0 to 1 the bars above still hold, except that blows land later. A light weapon changes nothing | Ostrak's maul: the first blow of the combo at 0.56 s in place of 0.43, the whole of it 5.9 s in place of 4.3. At most 0.4 cm under the floor and 1.1 cm of slide at all nine. Sword and pole stay the same |
| Changes from one move to another: [`change.blood`](../../studio/bloodlathe/loose/change.blood) | Walk into swing, swing broken off, hit in the middle of a swing, each at 20 moments on three bodies: a planted foot slides at most 2 cm, nothing jumps | All 180 pass at 120, 60 and 30 pictures a second, the worst 2.0 cm. A plain fade of 0.2 s slides up to 118 cm. No knee jerks more than in the recorded swing itself. At 47 a second one of the 180 slides 2.6 cm. Weapon never under the floor |

The hand also turns the weapon about the upright, so that the handle goes round the body and not through it. Over `Sword_Heavy_Combo` the part of Ostrak's maul that is inside him is 3.8 %, where it was 7.1 %; at the worst moment 12 %, where it was 24 %. It isn't zero: a weapon can still brush the body.

A finished figure gets it without a new build: `loose again FIGURE.glb library/parts/humanoid/humanoid.moves OUT.glb`.

The recordings creep and skim: a foot that should stand drags along, and one that goes somewhere never leaves the floor. `loose steps FIGURE.glb library/parts/humanoid/humanoid.moves OUT.glb MOVE ...` decides for each foot when it stands and when it steps, and bends knees and hips to it. The path goes into the file with the move, `extras.path` of the animation: `[seconds, x, y, z]`, in metres from where the move began. A game sets the body to that spot at each moment. One that doesn't know of it still gets the new legs, and its feet can slide more or less than before: over the heavy combo at average speed from 2.9 to 6.2 m on a test robot, from 7.1 to 4.3 m on the mannequin. `again` comes after it, for the hips may have come down a little.

Not mended: standing idles creep up to 5 cm. They are loops, and no attack.

`loose heavy FIGURE.glb library/parts/humanoid/moves.json OUT.glb own MOVE ...` comes last. How heavy a thing is follows from its size and its reach; a number from 0 to 1 in place of `own` sets it by hand. The blows land later then, so the file says when: `extras.hits` of the animation, in seconds. Whoever deals damage at the times of `moves.json` has to read these instead.

A change can come at any moment, so no file can hold it: the game works it out while it runs, [like this](../../docs/in-your-game.md#from-one-move-to-another). `loose change FIGURE.glb library/parts/humanoid/humanoid.moves OUT.glb steps "Walk_Loop 0 1.2,Sword_Attack 0 1.5"` writes such a scene as a move of its own, only to look at it; a number of seconds in place of `steps` fades plainly. `node testing/duel/changes.mjs OUT.glb` measures it.
