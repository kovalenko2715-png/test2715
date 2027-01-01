<p align="center"><img src="models.jpg" alt="Ten 3D models: a minotaur with a lute, a brass robot, a lava giant, a captain in a feathered hat, a deep-sea creature, an astronaut, a race car, a temple gate, a pirate ship and an airship"></p>

<h1 align="center">Bloodlathe</h1>

<p align="center"><b>AI game design in the <a href="https://github.com/anomalyco/blood">Blood</a> language.</b><br>One picture in, a walking 3D character or creature out, ready for your game. Built to be run by your coding agent.</p>

<p align="center"><a href="#system-requirements-and-setup">Requirements and setup</a> · <a href="AGENTS.md">For agents</a> · <a href="docs/how-it-works.md">How it works</a> · <a href="docs/in-your-game.md">In your game</a> · <a href="docs/troubleshooting.md">Troubleshooting</a> · <a href="#coming-up">Coming up</a> · <a href="#changelog">Changelog</a></p>

> [!IMPORTANT]
> **This is an early trial and it changes fast.** Things will break, probably because I broke them. Fork it, split off your own branch and do whatever you want with it. If you need it to stay still, stay on a commit that works for you.

<p align="center"><a href="film.mp4"><img src="film.webp" width="640" alt="Characters fall over, a hive queen crawls, a lava giant and a pirate ship turn. Click for the whole film, one minute with sound"></a></p>

<p align="center"><a href="film.mp4">▶ Watch the film</a> (1 minute, with sound)</p>

You say what should be in your game, and your agent makes it. Bloodlathe is the part that makes its characters, creatures and props: shaped, painted, on bones and moving. The tools are written in Blood, so your agent can read them, change them and build new ones beside them. Only the stage, the page that shows a finished model, comes ready-built, without its full source.

## Get started

**We suggest [Codex](https://openai.com/codex/).** It also makes [the drawings](#the-drawings), on your ChatGPT plan. **Claude Code or another agent?** Just ask it to set Bloodlathe up for you.

Either way, give it a picture of your character and paste this:

```text
Set up Bloodlathe from https://github.com/Sstobo/bloodlathe, read its AGENTS.md, and turn this picture into a 3D character.
```

Or set it up yourself, on a [Mac](#mac), on [Linux](#linux) or, as an experiment, on [Windows](#windows-experimental).

Then [AGENTS.md](AGENTS.md) takes you from picture to character: people, monsters, [animals, dinosaurs, sharks, hydras, snakes and centipedes](docs/creatures.md), and [cars, ships and buildings](docs/props.md). When it is done, it stands in the stage, a page in your browser: turn it, play its moves, hit it with a meteor. Beasts also come out [knowing how to attack](docs/creatures.md#it-knows-how-to-fight). The file itself is a `.glb`, which any glTF viewer opens.

## How it works

<p align="center"><img src="fish-engineer.jpg" alt="A picture of a fish man in a glass diving helmet, the eight drawings made from it, and the finished 3D model"></p>

<p align="center"><sub>The picture, the drawings made from it, and the finished model. Magenta marks where the eyes go in.</sub></p>

```mermaid
flowchart LR
  A([Your<br>picture]) --> B[<b>Your agent</b><br>describes it]
  B --> C[<b>Image maker</b><br>draws it from<br>eight sides]
  C --> D[<b>Bloodlathe</b><br>carves, paints,<br>adds bones]
  D --> E([character<br>.glb])
```

An image maker is good at drawing one character from many sides, and bad at 3D. So it only draws. Ordinary code does the 3D, the way a lathe cuts a shape from its outline.

- **No 3D AI model and no graphics card.** The same drawings give the same model, on a Mac or a small Linux machine.
- **Ready to move.** The `.glb` has bones and recorded moves, plus a walk worked out from the character's own weight.
- **Only to test with?** `./bloodlathe fast NAME "who it is"` makes a model that moves from a line of words and one drawing, in a minute or two.
- **Quick first.** Four or five drawings and a build of one to three minutes give you a model that moves. A finer pass comes after, only if you want it.

<p align="center"><img src="turtle-gladiator.jpg" width="820" alt="A snapping turtle as a gladiator, in rusty iron armour and with a spiked maul, whole and from close by: wrinkled hide, rivets, scratches and rust"></p>

<p align="center"><sub>A turtle gladiator after all the finer passes, as he stands in the stage. Iron, hide and shell each have their own shine.</sub></p>

[Every step](docs/how-it-works.md)

## System requirements and setup

| | |
|---|---|
| **Mac** | Apple silicon, M1 or newer, with macOS 15 or newer |
| **Linux** | Ubuntu 24.04 or newer, or Debian 13, on ARM, or on Intel or AMD: Core from 2013 on (4th generation), or any Ryzen |
| **Windows** | **Experimental.** Windows 11, or Windows 10 version 2004 or newer, with Ubuntu inside it through WSL 2. It doesn't run in Windows itself |
| **Memory** | 8 GB for the quick first model, 16 GB for the finer passes. On Windows, WSL gets half of what the PC has unless you change that |
| **Disk** | About 5 GB free |
| **Graphics card** | None needed to build. The page that shows the model wants a current Chrome, Edge or Safari |
| **Tools** | [Node](https://nodejs.org) 22 or newer, and Clang 16 or newer. The steps below install them |
| **A coding agent** | Codex is our suggestion. Claude Code or any other that can run commands and look at pictures works too. It answers questions about your picture and judges the results |
| **An image maker** | One that takes your picture as a reference and follows long instructions. 4 or 5 pictures for a quick character. The finer passes take about 6 more each. [What it must be able to do](docs/drawings.md#which-image-maker) |

### Let your agent do it

On any of the three, paste this into your agent. If something in the steps doesn't fit your computer, it can usually work it out:

```text
Set up https://github.com/Sstobo/bloodlathe on this computer. Follow "System requirements and setup" in its README for my system. On Windows, do everything inside Ubuntu in WSL. Tell me when I have to do something myself, and fix what goes wrong. Then read AGENTS.md and ask me for a picture.
```

### Mac

Install [Node](https://nodejs.org), and Apple's compiler with `xcode-select --install`. Then:

```sh
git clone https://github.com/Sstobo/bloodlathe && cd bloodlathe
./bloodlathe setup
```

### Linux

On Ubuntu 26.04:

```sh
sudo apt update && sudo apt install -y git curl clang lld nodejs
git clone https://github.com/Sstobo/bloodlathe && cd bloodlathe
./bloodlathe setup
```

The Node that comes with Ubuntu 24.04 and Debian 13 is too old. There, run this after the first line:

```sh
curl -fsSL https://deb.nodesource.com/setup_24.x | sudo -E bash - && sudo apt install -y nodejs
```

**Without `sudo`,** on Ubuntu and Debian: `sh tools/blood/clang-here.sh` puts Clang into your home folder, 400 MB of it. Node has a ready-made archive that runs from there too. `git`, `curl` and `perl` have to be there already. `./bloodlathe setup` lists everything that is missing.

Other distributions should work with the same programs from their own package manager. Nobody has tried them yet.

### Windows (experimental)

These are the suggested steps:

1. Open PowerShell as administrator, run `wsl --install`, and restart the PC.
2. Open **Ubuntu** from the Start menu and choose a name and a password.
3. In that Ubuntu window, follow the [Linux](#linux) steps. Stay in the Linux home folder, where the window opens, not under `/mnt/c`: a copy made by Git for Windows can break the scripts.
4. Run your coding agent inside Ubuntu too.
5. When a model is done, open the address it prints, `http://localhost:4170`, in Chrome or Edge on Windows, and leave the Ubuntu window open. To get at the files, run `explorer.exe out` in the `bloodlathe` folder.

### The drawings

Bloodlathe can order the drawings by itself on your ChatGPT plan, without an API key:

- **Mac:** install the ChatGPT app and sign in.
- **Linux and WSL (not tried with a real drawing yet):** install [Codex](https://learn.chatgpt.com/docs/codex/cli) with `curl -fsSL https://chatgpt.com/codex/install.sh | sh`, run `codex` and sign in with ChatGPT. On Windows this has to happen inside Ubuntu, because the ChatGPT app for Windows isn't found from there.

With any other image maker, your agent gets the exact words for each drawing.

### What has been tried

| | Setup and a build | Drawings ordered by itself |
|---|---|---|
| Mac | Yes, with real characters | Yes |
| Linux | Yes, from nothing on Ubuntu 26.04 and 24.04 and Debian 13, with a simple test drawing. On Ubuntu 24.04 also with a real character | Not yet |
| Windows, in WSL | Yes, from nothing on one Windows Server machine with Ubuntu 26.04, with a simple test drawing. Not yet on somebody's own Windows 10 or 11 PC | Not yet |

Something doesn't work? [Tell us in an issue](https://github.com/Sstobo/bloodlathe/issues), with your system and the last lines it printed.

## Docs

| | |
|---|---|
| [AGENTS.md](AGENTS.md) | From picture to character, step by step |
| [How it works](docs/how-it-works.md) | What each step does and what it leaves behind |
| [Working notes](docs/notes.md) | What went wrong on real characters, why, and what cured it |
| [Drawings](docs/drawings.md) | Which image maker, which drawings, and how to tell a good one |
| [A character's files](docs/character-files.md) | Hats, robes, hair, tools, hands, eyes |
| [Creatures](docs/creatures.md) | Animals, hydras, snakes, centipedes, wings and other bodies that aren't a person's |
| [Movement](docs/movement.md) | Ready-made moves, and a walk of its own |
| [Props](docs/props.md) | Barrels, chests and other things without bones |
| [In your game](docs/in-your-game.md) | What is in the `.glb`, bones and moves |
| [Troubleshooting](docs/troubleshooting.md) | What goes wrong, and what to do |

## Blood

[Blood](https://github.com/anomalyco/blood) is the language under all of this. `setup` installs it. The tools are Blood programs, and so are the parts a game can take over as they are:

| | |
|---|---|
| [`testing/limbs`](testing/limbs) | Bodies on any number of legs that walk live, on any ground |
| [`testing/limbs/heads`](testing/limbs/heads) | One attack brain for any beast with heads |
| [`testing/limbs/slither`](testing/limbs/slither) | Any snake, slithering by the grip of its belly |
| [`engine/physics/cloth`](engine/physics/cloth) | Robes and long hair |
| [`engine/play/moves`](engine/play/moves) | Moves, necks, and a walk worked out from the body's weight |

They draw nothing, and compile to native code or to WebAssembly for the browser. The models themselves are plain `.glb` files for any engine.

## Coming up

Next, and it may change:

- **Fights seen live.** The stage in your browser plays every move on the spot. It should follow the path of an attack and go smoothly from one move to the next, as a game can now.
- **The picture at the top, made again with nothing but this repository.** The deep-sea creature's eyes and the lava giant's feet still needed a few lines of code of their own.

Not tried enough yet: image makers other than ChatGPT, and `sharpen` with freshly made drawings. If you try them, tell us in an issue how it went.

## Changelog

The latest big things. [Everything that changed](CHANGELOG.md), newest first.

- **Crisp armour and weapons.** Rims, rivets, straps and blades come out as hard as they were drawn, and skin stays as soft. The quick first model gains most: it lost nearly all of this before. Build yours again, no new drawing needed
- **Steel shines, cloth doesn't, and light goes into skin.** Your agent says what everything is made of, and every build gives each its own shine, its own grain and a normal map you can see. For one you have: `./bloodlathe materials NAME`. [How](AGENTS.md#what-it-is-made-of)
- **Much sharper from the same drawings.** The body takes its fine detail from your first picture and from the drawing of its head. Build yours again, no new drawing needed. [A turtle gladiator, close up](#how-it-works)
- **Blow it up, and it comes apart** into its own heads, limbs and chunks, whatever it is. Every build makes the pieces. For one you have: `./bloodlathe explode NAME`. [More](docs/creatures.md#it-comes-apart)
- **Fights that fit the fighter.** What a character holds stays above the floor and goes round the body, feet stand or step in place of sliding, and a heavy weapon is swung heavily. A game can go from one move to the next without skating. Build yours again. [What a game has to do](docs/in-your-game.md#bones)

  <a href="fight-preview.mp4"><img src="fight-preview.webp" width="480" alt="The same hammer blow twice, side by side. Left, as it was: the hammer sinks into the floor. Right, as it is now: it stays above the floor"></a><br><sub>Left: before. Right: now. <a href="fight-preview.mp4">▶ Watch it</a> (8 seconds, no sound). Recorded move by <a href="https://quaternius.com">Quaternius</a>, CC0.</sub>
- **A model to test with, in about a minute.** `./bloodlathe fast NAME "who it is"` needs no picture, only your words and one drawing. [More](AGENTS.md#only-to-test-with-fast)
- **Linux and, as an experiment, Windows.** [What you need and how to set it up](#system-requirements-and-setup)
- **Dinosaurs, sharks, fish and snakes,** each with moves of its own. [More](docs/creatures.md)
- **Animals bite.** They get a jaw and teeth, and snap when they attack. [More](docs/creatures.md#animal-four-legs-one-head)
- **Closer still.** `./bloodlathe closer NAME` has a person's chest, back, belt, knees and shoulders drawn from twice as near. [More](docs/drawings.md#closer-still)
- **Ready for crowds.** `./bloodlathe far NAME` makes a light body and snapshots for far away. [More](docs/in-your-game.md#far-away-and-in-crowds)

## Issues and licence

Bugs and ideas are welcome as issues, and changes as pull requests. Bloodlathe is made here, in this repository.

[MIT](LICENSE). What comes from others keeps its own licence: [THIRD-PARTY.md](THIRD-PARTY.md).
