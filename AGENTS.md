# Bloodlathe, for agents

Bloodlathe is for AI game design in the Blood language. You turn one picture into a painted 3D character or creature that walks, ready for a game. You run the commands, get the drawings made, and look at every picture. Only you can see whether it looks right.

Run everything from the root of this repository. `./bloodlathe next NAME` always says what a character needs now.

## Quick first

**Get a model in front of the user as soon as you can.** A good one in minutes beats a perfect one much later.

- **The first pass is the quick one:** a few drawings and a build of one to three minutes. Give it to the user at once.
- **Nothing the checks say stops you.** They make remarks. Don't have a drawing made again because of a number. Do it only if it is plainly the wrong thing, or if the user asks.
- **Show every step, as it happens.** The user wants to watch it come about, not only get the end. Each drawing and each stage of the build goes to them the moment it is there: [how](#show-every-step). Say in a line what you see, and go on. Don't wait for an answer unless the user has to make a drawing.
- **Then ask what the user wants:** leave it so, change one thing, or the [finer pass](#6-only-if-the-user-wants-more), which takes much longer. Don't start that one by yourself.
- **Newer isn't always better.** Earlier builds stay in `out/kept/`. If the new one looks worse, say so and go back.

## Show every step

`make`, `build`, `better`, `sharpen` and `wings` run for minutes and don't show the user anything themselves. **You do that.** Start the command in the background, then run this beside it, again and again:

```sh
./bloodlathe watch NAME
```

It waits until the next step is done, prints what happened and which pictures to look at, and comes back. Then, each time:

1. Look at every picture it names.
2. **Send the user the picture itself,** in a message they see right away, with a line on what you see. A path isn't a picture, and neither is a description. If you can't send pictures, open them on the user's screen or give links, and say so once.
3. Run it again, until it says that was the last step. If it says "Still at work", just run it again.

- Don't collect the steps for one message at the end, and don't start the command in the foreground: then you see nothing until it is over.
- If something stops, or a drawing comes out wrong, tell the user then, not at the end.
- If another agent runs the command for you, pass this section on to it. The pictures have to reach the user, not only you.
- Drawings you make yourself in step 3 you show the same way, one by one.

## 1. Set up, once

```sh
./bloodlathe setup
```

It needs git, curl, Node 22 and Clang 16 or newer: [what to install on a Mac, on Linux and on Windows](README.md#system-requirements-and-setup). **On Windows everything runs inside Ubuntu in WSL,** in the Linux home folder, never in PowerShell or under `/mnt/c`.

Then you need a picture. If the user hasn't given you one, ask for it now.

## 2. Begin a character

`NAME` is small letters, digits and hyphens. The picture has to be a PNG of the whole figure.

**First, the skeleton.** A skeleton we have brings its moves along, so look at them all before anything is drawn:

```sh
./bloodlathe skeletons
```

It lists them and names a picture that shows them side by side. Open that picture beside the user's. **Does one of these come close? Then use it.** Count legs, necks and heads first, then compare how it stands and how it is built. A minotaur is a `person`, a bear a `wolf`, a rhino a `bull`, an ostrich a `velociraptor`. Tell the user in a line which one you picked and why. If none comes close, say so, take the nearest and look hard at how it moves.

The skeleton says which `BODY` it is:

| `BODY` | For |
|---|---|
| `person`, or none | People, robots, monsters that stand upright |
| `animal` | Four legs and one head: a wolf, horse, bull, stag, lion or griffin, with wings if you like. Dinosaurs too, also those on two legs: a tyrannosaur, a raptor |
| `fish` | Whatever swims: a shark, a whale, a dolphin, a fish |
| `beast` | Four legs with one or many long necks: a hydra, a long-necked dragon or dinosaur. With wings if you like |
| `snake` | A long body without legs: a snake, a worm, an eel |
| `crawler` | One body with 4 to 12 legs round it: a spider, a crab, a walking machine |
| `chain` | A long body of segments, each with a pair of legs: a centipede, of shell or steel |
| `prop` | A thing without bones: a car, a ship, a house, a chest. You measure it yourself from four drawings, so follow [Cars, ships, buildings](docs/props.md) in place of steps 3 to 6 |

[More about creatures](docs/creatures.md). No arms like tentacles and nothing that drives on bones yet, no second head on a person, and no flat rays such as a manta: say so, and offer the nearest body.

**Wings** aren't drawn. The questions ask whether it has some, `bat` or `feathers`, and the build puts them on. `./bloodlathe wings NAME bat` gives them to one that is finished. [More](docs/creatures.md#wings).

**Four arms** aren't drawn either. Draw a person with two, and when it is finished `./bloodlathe fourarms NAME on` adds a second pair with weapons in every hand. [More](docs/creatures.md#four-arms).

**On a Mac with the ChatGPT app, or on Linux with the `codex` program installed and signed in,** one command does steps 2 to 5. Run it in the background, and [show every step](#show-every-step) as it comes:

```sh
./bloodlathe make NAME PICTURE.png "who it is, in one line" BODY    # in the background
./bloodlathe watch NAME                                             # beside it, until the last step
```

Leave `BODY` out here and ChatGPT looks at the skeletons and picks the closest by itself.

**Everywhere else,** look at the picture and answer the questions about it yourself. They come as a JSON schema, and every field needs an answer. The first is the skeleton you picked:

```sh
./bloodlathe questions BODY > questions.json
# write answers.json
./bloodlathe start NAME PICTURE.png "who it is, in one line" answers.json
```

Your answers go straight into the words for the drawings. Write plain, exact English. LEFT and RIGHT are always the character's own. An answer that can't be made as it is gets the nearest that can, and `start` prints each such change under `CHANGED`: read them, and begin again with better answers if one is wrong, before anything is drawn.

**You choose what it is made of.** One of the questions is `materials`: steel, painted metal, cloth, leather, skin, fur, scales and so on, each with its colour and its places. The build finds each on the finished model and lets it shine as that stuff does, and light goes into the skin. [How to choose well](#what-it-is-made-of).

### Only to test with: fast

The user wants something that moves, to try a game or an idea with, and how it looks matters little? Then no picture is needed and there are no questions, only one drawing:

```sh
./bloodlathe fast NAME "who it is, with build, clothes and colours"    # in the background: a minute to draw, half a minute at most to build
./bloodlathe watch NAME                                                # beside it
```

- **Your words are the whole design.** Say build, clothes, colours, helmet and shoes in plain English, from top to toe. With a picture after the words, it is drawn like that one.
- More words, if you need them: `tall=2.1`, `kilos=130`, `arms=woman`, `moves=` with `sword`, `brawler`, `bow`, `gun`, `caster`, `sneak`, `farmer`, `villager` or `undead`.
- **A face that is seen?** Put `face` behind the words: a second drawing, just of the head, and about a minute and a half more. Without it the face is soft, with a rough edge at the jaw.
- Without the ChatGPT app it stops with the drawing it needs: `./bloodlathe orders NAME`, then `./bloodlathe build NAME`.
- Only for a person's body. Hands and forearms are the ready-made ones, and nothing is held or worn loose. `better` and `sharpen` don't work on it. For a fine one begin anew with `make`.

## 3. Get the drawings

```sh
./bloodlathe orders NAME
```

This prints, for each drawing the quick first model needs, usually four or five, its name, its aspect ratio, the pictures to attach and the words. Use your image tool. Attach the pictures in the order given, send the words unchanged, and save the result as `studio/creatures/NAME/source/SHEET.png`.

- A drawing whose attached pictures don't exist yet has to wait for them. Each `-normal` comes after its own sheet. Everything else can be made at the same time.
- **No image tool?** Give the user the words, the pictures to attach and the file name, one drawing at a time, and wait.

Show each drawing to the user as it comes. [What a good one looks like](docs/drawings.md#look-at-each-drawing).

## 4. Build

```sh
./bloodlathe build NAME    # in the background
./bloodlathe watch NAME    # beside it, until the last step
```

One to three minutes. [Show every step](#show-every-step): the body beside its drawing comes first. It always leaves a model if it can: without a head drawing that fits it uses the head on the body, and if the bones don't come you still get the painted figure. Exit code 0 means there is a model. 1 means there is none, and the last lines say why.

**Exit code 0 doesn't mean it is a good one.** The last thing every build prints begins with `RESULT:`, and `./bloodlathe result NAME` says it again:

| `RESULT:` | It means | `result` ends with |
|---|---|---|
| `good` | No check found a fault. Whether it looks right, only your eyes can say | 0 |
| `faults` | There is a model, and something about it isn't right: each fault with its step, and what to do | 2 |
| `no bones` | A painted figure that can't move, and why | 2 |
| `unfinished` | The model is there, its pieces aren't right | 3 |
| `no model` | It stopped: at which step, why, and what to do | 1 |
| `not known` | Built before there were results, or broken off | 4 |

Show the user a model with faults all the same, **and tell them the faults in your own words.** Don't call it finished or ready for a game. For a program: `./bloodlathe result NAME --json`, or `result.json` beside the model.

**The last step cuts it into the pieces it comes apart into** when something blows it up, [from its own body](docs/creatures.md#it-comes-apart), and checks them. A creature isn't finished without them. If they didn't pass, the build says `NOT FINISHED` and ends with 3: show the user the model all the same, tell them, mend what the lines above name, and run `./bloodlathe explode NAME`. That command also gives them to a character built before, in seconds and without a drawing.

### What it is made of

Every build ends by laying the materials on, and so does this, in seconds and without a drawing. You can do it again as often as you like:

```sh
./bloodlathe materials NAME              # asks, if nobody has said it yet. Without the ChatGPT app it prints the question for you to answer
./bloodlathe materials NAME FILE.json    # takes your answer
```

```json
{ "materials": [
  { "name": "the breastplate", "made_of": "bare metal", "colour": "#77787a", "on": ["chest", "belly"], "shine": "usual" },
  { "name": "her face and arms", "made_of": "skin", "colour": "#b57a58", "on": ["head", "neck", "arms", "hands"], "shine": "usual" } ] }
```

- **Look at `materials-seen.png` each time,** and show it to the user. Above it is as painted, below each material has a colour of its own. The build says which is which.
- **Something in the wrong colour there?** Take its `colour` from the painted model and not from the first picture, and name its places exactly. Two that look alike, brown leather on brown hide, are told apart by their places alone.
- **A `fast` one isn't asked.** Say it yourself afterwards, from its one drawing.
- It stands in `studio/creatures/NAME/materials.json`. Change a line there and run the first command again. [All the words](docs/character-files.md#what-it-is-made-of).

## 5. Deliver

The build ends by leaving the character open in the stage, a page in the browser where it plays its moves and can be knocked over. **Give the user that address and the `.glb` right away:** `out/figure/NAME/NAME.glb`, or `out/beast/NAME/NAME.glb` for an animal, fish, beast, snake, crawler or chain. Beside it lies `NAME-pieces.glb`, [for a game to blow it up](docs/in-your-game.md#blown-to-pieces): tell the user to try Meteor on that page. A beast's file also says [what each head can do in a fight](docs/creatures.md#it-knows-how-to-fight), so tell the user it can attack without recorded moves. `./bloodlathe show NAME` opens it again. An animal, beast, snake, crawler or chain can also find its own way over rocks: `./bloodlathe legs NAME`.

Say in a line what you would improve, and ask whether they want more. If one drawing is plainly wrong, [order that one again](docs/drawings.md#when-a-drawing-is-wrong) and build again.

## 6. Only if the user wants more

```sh
./bloodlathe better NAME      # the rest of the drawings, then a careful build of about 6 minutes
./bloodlathe sharpen NAME     # after that: drawn again in fine detail, sharp close up
./bloodlathe closer NAME      # after that, a person only: chest, back, belt and knees from twice as near
```

All of them in the background, with `./bloodlathe watch NAME` beside them.

`better` adds hands, feet and the twins the quick pass left out, shapes everything more finely, tests its falls and also writes `NAME-full.glb` with about four times the detail. `sharpen` photographs the painted body and has it drawn again, [for cloth, hide and metal that stay sharp](docs/drawings.md#sharp-cloth-hide-and-metal). `closer` does it [once more from twice as near](docs/drawings.md#closer-still), for a hero or somebody in armour. With the ChatGPT app or a signed-in `codex` all three do all of it by themselves. Everywhere else they print the words for the drawings that are missing: make them, then run the same command again.

Show the new one beside the first. `./bloodlathe next NAME` lists the pictures to look at. What looks wrong, and how to mend it: [Troubleshooting](docs/troubleshooting.md).

## 7. Ready for a game

```sh
./bloodlathe far NAME
```

The last step for anything that goes into a game, once the user is happy with it. It writes a light body for the middle distance and snapshots of its walk from all sides for far away, so that hundreds can be on the screen at once. It takes seconds, and [this is how a game uses them](docs/in-your-game.md#far-away-and-in-crowds). Run it again after the model has changed.

## Rules

- Never paint eyes on the skin, except on a `fast` one. The drawings have empty magenta sockets, and real eyeballs go in.
- Hands and bare feet come ready-made. Don't shape them.
- Settings of one character live in `studio/creatures/NAME/`. Don't change the tools for one character.
- `out/` can be deleted. All of it is built again, except the earlier builds in `out/kept/`.

## Changing the code

The tools are written in Blood, which is newer than what you were trained on. Run `blood show --docs NAME` before you write any, and `blood check` when you are done. [What lives where](docs/how-it-works.md#where-the-code-is). Read the [working notes](docs/notes.md) first: they say what was tried and what failed.
