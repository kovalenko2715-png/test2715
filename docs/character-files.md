# A character's files

Everything about one character is in `studio/creatures/NAME/`. `./bloodlathe start` and `make` write these files from the answers about the picture. Change them by hand when something should look different, then build again.

| File | What it says |
|---|---|
| `brief.json` | Height, hands, and the words for the drawings |
| `source/` | The drawings |
| `source/eyes.json` | How the eyeballs look |
| `gear.json` | Hats, straps, tubes and other things that ride on a bone |
| `source/wear.json` | A robe and long hair |
| `source/fit.json` | A glass helmet, something on the back, something in the hand |
| `materials.json` | [What it is made of](#what-it-is-made-of): metal, cloth, leather, skin |
| `moves.txt` | Which ready-made moves it gets, one name a line |
| `character.json` | [How it moves by itself](movement.md) |
| `joints.json` | Only joints that were found in the wrong place: `[{"name": "thigh_l", "at": [0.09, 0.93, 0]}]`, in metres |

## brief.json

| Word | Meaning |
|---|---|
| `tall` | Height in metres, without hat and hair. Required |
| `kilos` | Weight. Guessed from the height if it is missing |
| `arms` | Whose ready-made hands. Required: `man`, `woman`, or `own` for hooves and paws |
| `feet` | `man`, `woman` or `own`. Bare feet follow `arms` by themselves |
| `wings` | `bat` or `feathers`, with `size=` and `colours=` behind it if you like. [More](creatures.md#wings) |
| `fights` | `"recorded"` leaves attacks as they were recorded, for a game that doesn't follow their [path](in-your-game.md#bones). Left out: feet stand and step, and a heavy weapon is swung heavily |
| `swings` | How heavily it swings what is in its hand, 0 to 1. 0: as quickly as with a light sword. Left out, the size and reach of the thing decide |
| `hand_percent` | Wrist to fingertip in hundredths of the height. 11 for every person |
| `kind` | `human`, `dwarf`, `goblin-big` and so on. The build then says which proportions are off |
| `spin` | Words for the first step. `--straight --unturned` if it is missing |
| `even` | For a machine whose arms or feet came out flat. [How](notes.md#machines) |
| `inside` | `flesh` or `steel`: what shows where it is [blown to pieces](creatures.md#it-comes-apart). Left out, a robot or a machine is steel |
| `triangles` | More of them, for somebody seen up close the whole game: `80000` |
| `sheets` | The words for the drawings. Explained at the top of [`sheets.mjs`](../studio/bloodlathe/skill/scripts/sheets.mjs) |

`arms` takes more words: `man broad=1.3` for an ogre, `man broad=1.2 skin claws=3.5` to lay the drawn hide over the hand and give every finger a claw 3.5 cm long.

## What it is made of

`materials.json` holds one entry for everything that looks different. Change it and run `./bloodlathe materials NAME`: some seconds, no drawing.

| Word | Meaning |
|---|---|
| `name` | For you, in the picture and in what the build says |
| `made_of` | `skin`, `hide`, `scales`, `fur`, `hair`, `feathers`, `bone` (horn, claws and shell too), `bare metal`, `rusty metal`, `painted metal` (enamel, lacquer), `cloth`, `silk`, `leather`, `wood`, `stone`, `plants`, `glass`, `wet` (slime, blood) |
| `colour` | As it is painted on the model, `#rrggbb`: the middle of it, not its brightest spot |
| `on` | Its places: `head`, `neck`, `chest`, `belly`, `hips`, `upper arms`, `forearms`, `hands`, `thighs`, `shins`, `feet`, `tail`, `wings`, `fins`. `trunk` is chest, belly and hips, `arms` and `legs` are without hands and feet, `all` is everywhere. `pack` and `tool` are what it carries |
| `shine` | `dull`, `usual` or `shiny`, for its kind |

Each spot goes to the entry whose colour and place fit best. Places lean on the bones, so a little over the edge still counts. Without the file nothing is metal and everything shines alike, and only painted seams and grain are raised.

## Eyes

`source/eyes.json`, here an old man's:

```json
{ "iris": [0.075, 0.05, 0.027], "white": [0.40, 0.35, 0.31], "iris_size": 23.0, "pupil_size": 7.5, "red": 0.3, "slit": false, "wide": 0.42, "high": 0.32 }
```

| Word | Meaning |
|---|---|
| `iris`, `white` | Red, green and blue as light, from 0 to 1. The white of a real eye is dull. Pure white makes a character stare |
| `iris_size`, `pupil_size` | In degrees. About 23 and 7.5 for a person, 26 for a goblin, 38 for a fish |
| `wide`, `high` | The widest an opening may be. `wide` is a share of the distance between the pupils, `high` a share of its own width. 0.42 and 0.34 are measured on real people. Leave both out to keep the eyes as drawn |
| `red` | 0 clear to 1 bloodshot |
| `slit` | `true` for a cat's pupil |

No eyes at all: set `"spin": "--straight --unturned --no-eyes"` and `"magenta": false` into `sheets`.

## Hats and other gear

A hat needs its own drawing. It measures itself and the skull:

```json
{"pieces": [{"name": "hat", "kind": "hat", "on": "Head", "made_of": "cloth", "paint": {"picture": "source/hat.png"}}]}
```

Other kinds are `tube`, `ring`, `box`, `shards` and `hair`. Their sizes are read off the drawings by hand, in metres on the standing body. Every word is explained in [`told.blood`](../studio/bloodlathe/loose/told.blood).

## Robes and long hair

`source/wear.json` turns them into real cloth and real locks. Draw the body without the robe and the head bald.

```json
{
  "robe": {"front": "robe-front.png", "back": "robe-back.png", "reach": 0.6, "open": [0.08, 0.2], "collar": [0.16, 0.09]},
  "hair": {"many": 400, "long": [0.25, 0.5], "wide": 0.04, "wild": 0.9, "curl": 0.8, "colour": [0.82, 0.81, 0.78]}
}
```

Only robes and coats with sleeves that open down the front work so far. They have to be [simulated in the game](in-your-game.md#robes-and-long-hair).

## Helmets, packs and tools

`source/fit.json` puts on a glass globe, one thing on the back or one tool in the hand. Each thing needs a drawing from eight sides, listed under `"pieces"` in `sheets`.

```json
{"things": [{"name": "tool", "tall": 1.35, "on": "hand", "made_of": "metal", "grip": 0.13, "triangles": 2000, "dots": 512}]}
```

`on` is `hand` or `back`. `grip` says how far up the hand holds it, from 0 to 1. `"shown": [-22, -13]` is for a lute, a sign or a shield: it stands upright with its front ahead, leaned to a side and forwards by so many degrees.
