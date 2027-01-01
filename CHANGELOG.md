# Changelog

Newest first.

**1 January 2027**

- **Small bodies with large heads get their arms.** A kobold or a goblin with short arms stopped with `couldn't find a whole arm`, and one with long ears could get its arm bones in the ears. Now the real arms are found. If they are too short for the ready-made hands it keeps the ones you drew, with stiff fingers, and says so. Your drawings are fine: build again
- **A first model is there even if no arm is found.** That stopped the build before anything was written. Now the painted figure is left, as for every other fault in the bones
- **Setup says all that is missing at once,** with how to get it, before it installs anything. Without `sudo` it now works too on Ubuntu and Debian: `sh tools/blood/clang-here.sh` puts Clang into your home folder. [How](README.md#linux)
- **No answer is changed in silence.** 7.4 necks became 7, and a second thing on the same segment was dropped or stacked on the first. Now whatever can't be made as you answered it is listed under `CHANGED`, before anything is drawn
- **Long steps show that they are alive.** A build says which step it is at, and once a minute that it still is. `watch` says so too, and no longer takes a build for dead that runs where it can't see it, as in some agents' sandboxes
- **A build says whether its model is a good one.** It still ends with 0 as soon as there is a model, also one with faults. Now its last lines begin with `RESULT:` and say `good`, or which faults there are and what to do. `./bloodlathe result NAME` says it again and ends with 0 only if it is good, and `--json` is for programs. [More](AGENTS.md#4-build)
- **`next` knows what went wrong.** After a build that stopped it gives the reason and a way out, in place of only telling you to build again
- **When something stops, it says why.** Some steps ended with only `blood failure: model.Bad`. Now every one names the reason, and the file or picture it is about
- **Steel shines, cloth doesn't.** Your agent now says what each thing is made of, 18 stuffs from bare metal to fur, and every build finds them on the model and gives each its own shine. Look at `materials-seen.png`, and change it in seconds without a drawing: `./bloodlathe materials NAME`. It works on creatures you have already. [How](AGENTS.md#what-it-is-made-of)
- **Skin that light goes into.** What is skin is a mesh of its own, with a map that says where and how thin, for subsurface scattering in your engine. The stage shows it. [Godot, Unity, Unreal, three.js](docs/in-your-game.md#metal-cloth-and-skin)
- **Much sharper from the same drawings.** The body comes from eight small drawings, with under 2 dots to the centimetre, so it looked soft beside its own head. Now it takes its fine detail, scratches, pores and hard rims, from your first picture and from the drawing of the head, and keeps it in a larger picture. No drawing more, and the build takes about as long. A quick model is some 2 MB larger. Build yours again
- **Finer grain.** Cloth looked like sacking and leather like pebbles from close by. The grain is now as fine as the real thing, worn in some places and rough in others, and skin no longer looks wet
- **Normal maps you can see.** Quick and `fast` models were nearly smooth. Painted seams and cracks are raised now, and leather, cloth, hide and metal get a grain of their own. `./bloodlathe materials NAME` adds it to an older one
- **Blue and violet hydras and snakes build.** The questions ask for an orange backdrop for them, but necks, tails, fins and mouths were only read on blue, so the build stopped. Orange and green work now as blue does. Your drawings are fine: build again
- **Stings and claws stay out of the floor.** A crab or scorpion that reared up to strike pushed its tail into the ground, and its pincers when it lunged. Both are held clear now. Build yours again, no new drawing needed
- **Four arms keep their weapons apart on big bodies too.** On tall or broad fighters a shield could stand in the body while walking, and blades crossed in the heavy combo. A hand that gets stuck now finds another way round. Run `./bloodlathe fourarms NAME on` again
- **No crumbs when it is blown up.** A second pair of arms could leave its shoulder rings flying about as pieces of their own, and a leg that was stuck into a body or a claw left a stump in the air. They stay now on what they touch. For one you have: `./bloodlathe explode NAME`, some seconds and no drawing
- **A worm with a great mouth keeps it off the floor.** Where the head reaches lower than the body, as a mouth that opens like a flower does, it went into the ground while the worm crawled or struck. Now it carries its head just high enough. Build yours again, no new drawing needed
- **Long centipedes no longer fail a check they pass.** With more than about 12 segments, the check said the feet slide by metres. They slide by about a centimetre: the check was wrong, not the walk
- **Every head gets its two eyes.** A hydra or a snake with large eyes on a slim head came out with one, and then the build stopped. Now both are found, and made to fit if they are too large for the head. A side drawn without its eye gets the other one, mirrored, and a head drawn without eyes is built without. Your drawings are fine: build again

**31 December 2026**

- **Crisp armour and weapons.** Rims, rivets, straps and blades come out as hard as they were drawn, and skin stays as soft. The quick first model gains most: it lost nearly all of this before. Bracers and wrist straps now stay whole where the ready-made hand begins. Build yours again, no new drawing needed
- **Blow it up, and it comes apart.** Hit any creature with a meteor in the stage and it falls into its own pieces, a hydra into all its heads, with raw flesh where it was cut. Every build now makes these pieces and checks them. One you have already: `./bloodlathe explode NAME`, some seconds and no drawing. [More](docs/creatures.md#it-comes-apart)
- **One pair of horns.** A bull or a stag could end up with two, one behind the other, where its horns were drawn larger on the body than on the head. Now only the finely drawn ones stay. Horns and ears also move with the head, and stay on it when it is blown up. Build yours again, no new drawing needed
- **Wings on a humped back.** On an animal with a hump they could grow out of its sides. Now they always start at the top of the back
- **From one move to the next without skating.** A walk goes over into a swing, or a blow breaks a swing off, at any moment, and feet that stand stay where they are. For games in Blood, and not in the model file. New, so tell us how it went. [How](docs/in-your-game.md#from-one-move-to-another)
- **A heavy weapon is swung heavily.** It winds up longer, draws the body along and comes back slowly, so blows land later. The model file says when: read `hits` there, not in `moves.json`. `"swings": 0` in `brief.json` keeps the old timing. [How](docs/in-your-game.md#bones)
- **Feet stand or step in a fight** in place of sliding, up to a metre before. The model file now says where the body goes during an attack, and a game has to follow it, or feet can slide more than before. `"fights": "recorded"` in `brief.json` keeps the old attacks. Build yours again. [How](docs/in-your-game.md#bones)
- **Weapons stay out of the floor.** Whatever a character holds is kept above the ground in every move, by its real shape, and its handle goes round the body in place of through it. Build yours again
- **Four arms.** `./bloodlathe fourarms NAME on` gives a finished person a second pair, two swords, a shield and a mace, and lets it fight with all of them. No drawing needed. [More](docs/creatures.md#four-arms)
- **A model to test with, in about a minute.** `./bloodlathe fast NAME "who it is"` needs no picture and no answers: one drawing, and somebody who walks, runs and jumps. For trying out a game, not for looking at closely. [More](AGENTS.md#only-to-test-with-fast)
- **Linux and, as an experiment, Windows.** [What you need and how to set it up](README.md#system-requirements-and-setup), for each system. New, so tell us how it went
- **See every step.** `./bloodlathe watch NAME`, beside a build, says each time something is finished and which pictures to show, so nobody waits in the dark
- **Animals bite.** A wolf, a T. rex or a shark is now drawn with its mouth open. The build gives it a jaw and teeth, shuts its mouth, and lets it snap when it attacks. [More](docs/creatures.md#animal-four-legs-one-head)
- **Better dinosaurs, sharks and other animals.** The first ones from freshly made drawings showed what was wrong: a second pair of eyes, one arm in the middle in place of two, and belly colour on the back. All three are mended. Build yours again
- **Closer still.** `./bloodlathe closer NAME`, after `sharpen`, has a person's chest, back, belt, knees and shoulders drawn once more from twice as near. New, so tell us how it went. [More](docs/drawings.md#closer-still)
- **Armour is hard.** Somebody in plate armour is now ordered as plates, rims and rivets. Before, `sharpen` asked for threads and pores
- **Sharpened models build faster:** thinning one takes a third of the time, with the same result to the byte
- **Tear it, behead it, let it fly.** On the page where creatures walk by themselves, a centipede tears in two and both halves walk on, a hydra loses heads and grows them again, and a winged animal takes off and lands: `./bloodlathe legs NAME`. [More](docs/creatures.md#it-finds-its-own-footing)
- **The working notes are here:** what went wrong on real characters, why, and what cured it. [Read them](docs/notes.md)
- **Ready for far away.** `./bloodlathe far NAME` makes a light body and snapshots of the walk from 16 sides, so that a game can show crowds. No graphics chip needed. [More](docs/in-your-game.md#far-away-and-in-crowds)
- **The closest skeleton first.** Your agent now sees every skeleton there is in one picture and asks itself which one comes close to yours, before anything is drawn: `./bloodlathe skeletons`. With ChatGPT, `make` picks by itself
- **Sharks, whales, dolphins and fish.** `BODY` is `fish`, and they swim. New, so tell us how it went. [More](docs/creatures.md#fish-whatever-swims)
- **Dinosaurs.** `animal` takes six of them now, on four legs or on two, with walk, run, attack and death. New, so tell us how it went. [More](docs/creatures.md#dinosaurs)
- **Snakes.** One picture in, and it slithers, lies in a coil, strikes and hisses: `BODY` is `snake`. It also crawls over rocks by itself: `./bloodlathe legs NAME`. New, so tell us how it went. [More](docs/creatures.md#snake-a-long-body-without-legs)
- **People, animals and wings build on older Macs again.** Two tools stopped with an error where Apple's compiler is older than version 18. If yours did, pull and build again
- **A move the library doesn't have no longer costs a character its bones.** It is left out with a remark
- **Bare arms have no gap at the elbow.** With a vest or a T-shirt the forearm could hang below the upper arm. Now it always joins, and it no longer sticks out beside a cuff or a wrapping
- **Animals find their own footing.** A wolf, a stag or a griffin walks and gallops over hills, steps and stones: the body leans with the slope and every foot comes down on what lies there: `./bloodlathe legs NAME`. [More](docs/creatures.md#it-finds-its-own-footing)

**30 December 2026**

- **Clean paint on backs.** No drawing looks down on a body, so its top came out smeared. Now it is painted patch by patch from the creature's own drawings: scales, fur and rust go on over the back
- **Hard legs stay hard.** A plate over the knee of a spider or a centipede keeps its shape when the leg bends
- **Hydras, centipedes and spiders build on a Mac again.** One of their tools looked for a file in the wrong place. If yours stopped there, pull and build again
- **Pincers as large as in the picture,** and a spider keeps its own fangs
- **Creatures find their own footing.** Spiders, crabs, centipedes and hydras walk over rocks with no recorded move, and carry on when they lose a leg: `./bloodlathe legs NAME`. [More](docs/creatures.md#it-finds-its-own-footing)
- **Animals.** One picture of a wolf, a stag or a griffin in, and it walks, gallops, eats and attacks: `BODY` is `animal`. It gets the bones and moves of the nearest of twelve free animals. [More](docs/creatures.md#animal-four-legs-one-head)
- **Spiders, crabs and walking machines:** `BODY` is `crawler`, one body with 4 to 12 legs that walk without sliding. New, so tell us how it went. [More](docs/creatures.md#crawler-one-body-4-to-12-legs-round-it)
- **Wings fold better,** and animals can have them too
- **Things held to be seen:** a lute, a sign or a shield stands upright in the hand, front ahead. The minotaur needed code of its own for that, now it is one line. [More](docs/character-files.md#helmets-packs-and-tools)
- **No doubled triangles** where pieces were joined: hats and sleeves no longer flicker there
- **A quick first model:** four or five drawings, then one to three minutes of building. `./bloodlathe better NAME` makes the careful one
- **Checks only make remarks.** Nothing they say stops a build
- **Wings** for any finished body, bat or feathered: `./bloodlathe wings NAME bat`
- **Cars, ships and buildings** with a command of their own: `BODY` is `prop`
- `./bloodlathe sharpen`, for textures that stay sharp close up
- Beasts know how to attack: what each head can do stands in the file
- Hydras, long-necked beasts and centipedes
- A finished model opens in the stage, a page in your browser
- First version: one picture in, a walking 3D character out
