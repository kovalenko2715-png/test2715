# Troubleshooting

`./bloodlathe next NAME` says what a character needs now, and if the last build stopped or found faults, why and what to do. `./bloodlathe result NAME` says only that, and all a build printed is in `out/steps/NAME.log`. `out/figure/NAME/spin.log` and `report.txt` say what the first step saw.

`./bloodlathe watch NAME` says what a running build has just done, and which pictures show it.

## It stops

| It says | Do this |
|---|---|
| `NOT GOOD: drawn again it would come out better` | A remark, and the build goes on. The sides of that drawing don't fit one shape. If it shows in the model, [order that one again](drawings.md#when-a-drawing-is-wrong) |
| `no empty eye sockets` | The eyes were drawn, or the magenta is not `#FF00FF`. The quick model keeps them painted on. `better` needs the sheet drawn again |
| `its bones did not come` | You have the painted figure, but it can't move. The lines above say why, most often arms that aren't stretched out in `body.png` |
| `Before it can go on, this is missing` | All that is missing, each with how to get it. You may not install programs? `sh tools/blood/clang-here.sh` puts Clang into your home folder, on Ubuntu and Debian |
| `There is no ready-made Blood for MINGW…` | You are in Windows itself. [Do it inside Ubuntu in WSL](../README.md#windows-experimental) |
| `Node 22 or newer, and here is …` | The Node of your Linux is too old: [how to get a newer one](../README.md#linux) |
| `The picture has to be a PNG` | Convert it. On a Mac: `sips -s format png IN --out OUT.png` |
| `blood failure: model.Bad`, and nothing more | Your copy is from before 1 January 2027. Pull, and run it again: now it says the reason |
| `has a brief already` | The name is taken. Use another, or remove `studio/creatures/NAME/` |
| A line in `seen.txt` with NOT GOOD, WRONG or "falls" | [What is tested](movement.md#what-is-tested) |

## It looks wrong

| You see | Why, and what to do |
|---|---|
| Doubled or splintered nose, lips or eyes | The views don't quite match. Set `"spin": "--straight"` in `brief.json` and build again. That lets the drawings be turned a little to fit |
| A second socket on the temple | A side view shows an eye it should not. Order the head again |
| A stare | Too much white, or the opening is too tall. Set `wide` and `high` in [`eyes.json`](character-files.md#eyes) |
| Two eyes in one socket | An eye was painted on. Order the sheet again with empty sockets |
| A dark streak of brow on the temple | Try `"spin": "--straight --unturned --temples"`, and look at both sides afterwards |
| Coarse hands, feet or folds | It is the quick first model. `./bloodlathe better NAME` |
| Blurred clothes, sharp face | The body sheet has too few dots. `./bloodlathe sharpen NAME`, after `better`: [why, and how](drawings.md#sharp-cloth-hide-and-metal). Still too soft on a person: [`./bloodlathe closer NAME`](drawings.md#closer-still) |
| Armour looks like cloth or soft lumps | `"armour": true` in `brief.json`, then delete `close/` and [sharpen again](drawings.md#closer-still) |
| Everything shines alike, metal looks like plastic | Nobody said what it is made of. `./bloodlathe materials NAME` |
| Cloth shines, or skin looks like steel | It was taken for something else: look at `materials-seen.png`, mend the colour or the places in [`materials.json`](character-files.md#what-it-is-made-of), then `./bloodlathe materials NAME` |
| Smooth, puffy face | The `head-normal.png` twin is missing or shows light and shadow instead of directions |
| Seam or colour step at the wrist | The end of the sleeve was found in the wrong place. Set it: `"arms": "man cut=0.3"` |
| Hands too small or too large | Set `hand_percent` in `brief.json` |
| A skirt's hips or knees bend in the wrong place | Give the joints in `joints.json` |
| Hat too high, too low or tilted | Set `tip` in `gear.json`, in degrees |
| A blow does damage before the weapon arrives | The weapon is heavy, so the move takes longer. Read its [`hits`](in-your-game.md#bones) from the file, or set `"swings": 0` in `brief.json` |
| It ends with `NOT FINISHED` and code 3 | The model is there, but [its pieces](creatures.md#it-comes-apart) didn't pass their check. The lines above say what is wrong. After mending it: `./bloodlathe explode NAME` |
| It is thrown over whole and doesn't come apart | It was built before there were pieces, or changed since: `./bloodlathe explode NAME`. In the stage a meteor always does it, the others only now and then |
| Feet slide in your game | While walking: its speed doesn't fit its legs. In an attack: the game has to follow the [path of the move](in-your-game.md#bones) |

## Known limits

- Close-fitting clothes are part of the skin.
- Ready-made hands are smooth. An old man's hands get his colour, not his wrinkles.
- Skin at the lower back can stretch under stiff gear in a deep bend.
- The brow can show twice at the temple, where the front and side drawings meet.
- No faces that move.

More of what is weak, and why: [Working notes](notes.md#still-weak).
