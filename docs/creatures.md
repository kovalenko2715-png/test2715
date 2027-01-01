# Creatures

Bodies that aren't a person's. The steps are the same as in [AGENTS.md](../AGENTS.md), with one word more at the beginning. `./bloodlathe skeletons` shows every skeleton there is: pick the one that comes closest. Everything a body has several of is drawn and shaped **once**, straight and by itself, and used as often as needed. So five heads cost one drawing.

## `animal`: four legs, one head

A wolf, a horse, a bull, a stag, a lion, a griffin, or a [dinosaur](#dinosaurs). It gets the bones and all the moves of the free animal nearest to it.

```sh
./bloodlathe make NAME PICTURE.png "a griffin with a golden coat" animal
```

- **Drawings:** `body` and `head` from eight sides, and a `-normal` of each. The tail is drawn held straight out behind, because a hanging one grows into the hind legs.
- **Whose bones?** The skeleton you pick in the questions, `"animal"` in `brief.json`: alpaca, bull, cow, deer, donkey, fox, horse, horse_white, husky, shibainu, stag, wolf, or a dinosaur. Paws go with the wolf, hooves with the horse, the bull or the stag.
- **Moves:** Idle, Walk, Gallop, Eating, jumping, being hit, Death and Attack. Animals with hooves have `Attack_Headbutt` and `Attack_Kick` in place of `Attack`.
- **Its size** is `"tall"`, the height of its back in metres.
- **With wings** it gets `Hover` and `Fly` too: a griffin, or a horse that flies.
- Every leg, the back, the neck and the tail are found in the shape by themselves. If one isn't, the last lines of the build say which, and you still get the painted figure.
- **Does it bite?** The questions ask (`"jaws"`). If it does, its head is drawn with its mouth open and without teeth. The build gives it a jaw and teeth and shuts its mouth again; it opens in the attack and snaps when the bite lands. One drawing is enough: a shut mouth hides what is inside, an open one shows both.
- Weak spots: an animal much fatter or longer in the leg than the free one moves less well.

### Dinosaurs

Also `animal`. Six of the skeletons are dinosaurs:

| `"animal"` | For |
|---|---|
| `triceratops` | Horns or a frill, low and heavy |
| `stegosaurus` | A high back and a low head, plates or armour |
| `apatosaurus` | A giant with a long neck and a long tail |
| `trex` | A huge hunter on two legs |
| `velociraptor` | A small quick one on two legs |
| `parasaurolophus` | A plant eater on two legs |

They have Idle, Walk, Gallop, Jump, Attack and Death. Those on two legs are drawn on two legs, with their arms clear of the chest, and don't find their own footing with `./bloodlathe legs` yet. Their two thin arms come from the side view and are set in left and right. Tried with ChatGPT's drawings on a tyrannosaur.

## `fish`: whatever swims

A shark, a whale, a dolphin, or a fish that is tall and flat, slim or round.

```sh
./bloodlathe make NAME PICTURE.png "an old scarred shark" fish
```

- **Drawings:** only `body`, whole and from eight sides, and its `-normal`. It is drawn stretched out straight, fins open.
- **Whose bones?** `shark`, `dolphin`, `whale`, `fish-finned`, `fish-slim` or `fish-striped`. Sharks and fish beat their tail sideways, dolphins and whales up and down.
- **Its size** is `"long"`, from snout to tail in metres.
- **Moves:** `Swim`, and only that one.
- Weak spots: fins at its sides come out ragged if they lie flat, because no drawing looks down on them: the words ask for fins that slant down. It has no `sharpen` yet, and flat rays such as a manta don't work. Tried with ChatGPT's drawings on a shark.

The animals, dinosaurs, fish and their moves are by [Quaternius](https://quaternius.com), free for any use (CC0).

## `beast`: four legs and long necks

A hydra, or anything on four legs with 1 to 9 long necks.

```sh
./bloodlathe make NAME PICTURE.png "a swamp hydra with five heads" beast
```

- **Drawings:** `trunk` and `head` from eight sides, `neck` and `tail` as three rows (from above, from the side, from below), a flat `fin` if it has one, and a `-normal` of each but the fin.
- **The head is drawn with its mouth open and without teeth.** Bloodlathe sets the teeth in.
- **Moves:** Idle, Walk, Charge, Strike, Frenzy and Roar. Necks and tail are moved by physics, then saved in the file.
- **Don't draw one without its `-normal`.** Without them a head came out with four eyes.
- Weak spots: the crowns of the heads are blurred from straight above, and teeth are plain cones. Only one such beast has been made so far.

`"necks"` and `"tall"`, the height of the back in metres, are in `studio/creatures/NAME/brief.json`.

### It knows how to fight

Every beast's `.glb` says what it can strike with, so one brain can make any of them fight, with no recorded attacks and no code of its own. Each head picks the nearest prey that no other head has taken, rears back, strikes and draws back, and its neck bends to wherever the head goes.

Bones say most of it. They are always called the same: `Neck1_0`, `Neck1_1` and on to `Head1` and `Jaw1`, the same for every other neck, `Tail0` and on, and `FrontLeft`, `FrontRight`, `BackLeft` and `BackRight`, each with `Thigh`, `Shin` and `Foot`. What bones can't say stands in the file's scene, under `extras.attack`:

```json
{ "kilos": 9000, "parts": [
  { "from": "Neck1_0", "to": "Head1", "jaw": "Jaw1", "gape": 0.8, "kilos": 146, "does": ["bite", "spit"] }
] }
```

| | |
|---|---|
| `kilos` | The weight of the whole beast, and in each part the weight of that part |
| `from`, `to` | The first and the last bone of a part that strikes |
| `jaw`, `gape` | The bone that opens, and how much farther than in the file, in radians. Left out where there is no jaw |
| `does` | One or more of `bite`, `spit`, `sting`, `grab`, `whip` |

You don't write any of this. It is worked out from the shape and the brief, and every head bites unless you say otherwise. To change it, put only what is different into `brief.json`, then run `./bloodlathe build NAME join check`:

```json
"attack": { "parts": [ { "does": ["bite", "spit"] }, { "from": "Neck2_0", "kilos": 200 } ] }
```

A part without `from` goes for all heads. The build says NOT GOOD if a bone or a value is missing. Then it lets the beast fight for half a minute, without a picture, and says NOT GOOD if a head never strikes or the beast can't keep on its feet.

The brain is [`testing/limbs/heads`](../testing/limbs/heads), written in Blood. It draws nothing, so any game can use it: give it the prey, step it, and read where every bone is and who was bitten. So far it uses necks with heads. The format has room for tails, tentacles and claws. A model without `attack` loads and fights with guessed weights.

## `snake`: a long body without legs

A snake, a worm or an eel, from thin as a whip to fat as a viper.

```sh
./bloodlathe make NAME PICTURE.png "a black river python with orange rings" snake
```

- **Drawings:** `head` from eight sides, mouth open and without teeth, as for a `beast`. `middle`, a straight length of its body, and `tail`, its last third, each as three rows: from above, from the side, from below.
- **`middle` is used again and again** until the body is long enough, each length running over into the next. So it has to be equally thick from end to end, with its tail end on the LEFT.
- **Moves:** Walk and Charge slither, Idle lies in a coil and looks about, Strike and Roar rise out of the coil. The slithering is worked out from how its belly grips the ground, so it doesn't skate.
- **It bites, or spits,** as [every beast does](#it-knows-how-to-fight). The same brain reads it, but no fight has been tried with one yet.

Its size is one line of `brief.json`: `"snake": "long=5 slim=25"`, metres from snout to tail and how many times as long as thick, 10 to 60. After a change `./bloodlathe build NAME join check` takes seconds.

`./bloodlathe legs NAME` lets it slither over rocks by itself. For your game that is [`testing/limbs/slither`](../testing/limbs/slither): give it a finished snake's file and a way to go, step it, and read where every bone is.

## `chain`: a long body of segments

A centipede of shell or steel, with 4 to 20 segments.

```sh
./bloodlathe make NAME PICTURE.png "a cyborg centipede" chain
```

- **Drawings:** `segment`, `skull` and `leg`, and where it has them `claw`, `tail`, and `tank` and `pod`, two things that ride on its back. A `-normal` of each but the last two.
- **Moves:** Idle, Walk, Charge and Strike.
- **Every piece hangs on a bone of its own,** `Segment3`, `Leg3L`, `Tank4`, so a game can move, blow off or tear away each.
- **Green lamps shine by themselves.** Other colours don't yet.
- It has no eyeballs: its eyes are drawn on the skull.
- A blue or violet creature needs an orange backdrop. The questions ask for that.
- Weak spots: all segments are the same piece, and so are all legs. Only one such body has been made so far.

Counts and sizes are in one line of `brief.json`, in heights of a segment:

```json
"chain": "many=12 thin=0.42 leg=2.25 knee=0.36 ankle=0.62 tanks=1,3,4 pods=2"
```

Change it, then `./bloodlathe build NAME join check` takes seconds. `ONLY="tail" ./bloodlathe build NAME spin` shapes only that piece again.

## `crawler`: one body, 4 to 12 legs round it

A spider, a crab, a beetle, a walking machine.

```sh
./bloodlathe make NAME PICTURE.png "a rusty war spider" crawler
```

- **Drawings:** `segment`, which here is the whole body with its head, `leg`, and where it has them `claw` and `tail`. One leg is drawn, straight, and used for all. A `-normal` of each.
- **Moves:** Idle, Walk, Charge and Strike, for which it rears up and lifts its front legs. The legs go in two halves that take turns, as a spider's do, and no foot slides.
- **Every leg has three bones,** `Leg0L`, `Leg0LShin`, `Leg0LBlade` for the first on the left, so a game can take it off or [walk it live](#it-finds-its-own-footing).
- Weak spots: all legs are the same, and its eyes are painted on. Only one has been made from fresh drawings so far.

Sizes are in one line of `brief.json`, in heights of the body: `"chain": "round=8 leg=2.6 knee=0.36 ankle=0.68 claw=0.9"`. After a change `./bloodlathe build NAME join check` takes seconds.

## It finds its own footing

A `beast`, a `chain`, a `crawler` and a `snake` can also go without any recorded move. Every foot looks for a place to stand, over rocks, steps and logs, and when a leg comes off the others spread into the gap.

```sh
./bloodlathe legs NAME
```

An `animal` keeps its recorded moves and fits them to the ground: the body leans with the hill, every foot comes down on what lies under it, and knees and hocks bend for it. Its legs don't come off.

This opens a yard in the browser. Click the ground to send it there, its body to shove it, a leg to take it off.

- **A `chain` tears in two.** The button cuts its longest part somewhere in the middle. Both halves walk on: the one with the head goes where you send it, the others run in circles. Cut legs stay cut.
- **A `beast` loses its heads.** Click a neck or press the button. The stump grows a new head after a while.
- **An `animal` with wings flies.** Built wings bring the moves `Hover` and `Fly` for it. Press the button to take off and again to land.

**Heal** puts back what a chain, crawler or beast has lost.

**An animal in your game:** [`engine/play/moves/fours.blood`](../engine/play/moves/fours.blood) changes any pose of its moves to fit any ground, and [`testing/limbs/walker/animal.blood`](../testing/limbs/walker/animal.blood) steers a whole animal: stand, walk, gallop, strike.

**The others in your game:** [`testing/limbs/walker`](../testing/limbs/walker) measures a finished `chain` or `crawler` from its own file and says where every bone is while [`testing/limbs`](../testing/limbs) walks it. A `beast` has [its own brain](#it-knows-how-to-fight) for that. Both are written in Blood and draw nothing. [`torn.blood`](../testing/limbs/walker/torn.blood) is the tearing: `whole()`, `tears(k)`, and `part` for how each piece stands. The build lets every `chain` and `crawler` walk over rubble for half a minute, without a picture, takes off two legs on the way, and says NOT GOOD if it can't.

## Four arms

For a person or a monster on two legs, finished and with empty hands. A `fast` one will do.

```sh
./bloodlathe fourarms NAME on
./bloodlathe fourarms NAME on enamel=#e8e0cc trim=#b0603a
./bloodlathe fourarms NAME none
```

It takes seconds and no drawing. The word goes into `brief.json` as `"four_arms": "on"`, so every later build keeps them. The body with two arms stays beside it as `NAME-twoarmed.glb`.

- **Draw the figure with two arms.** The second pair is the first once more, sleeves and hands and all, lower on the ribs. Nobody draws it.
- **A plate joins each lower arm to the ribs.** It is made to the shape of the body, swells into a dome over the joint and bends with the spine, so the arm's inner end never shows. `enamel=` and `trim=` colour it too.
- **All four hands are armed:** a sword in each upper one, a round shield lower left, a mace lower right. `enamel=` colours the shield, `trim=` the metal on it and on the hilts.
- **To fight, build it with `moves=sword`.** `Sword_Idle`, `Sword_Attack`, `Sword_Block` and `Sword_Heavy_Combo` keep their names, lengths and footwork. The recorded sword arm leads, and the other three strike when the turning body carries them forward. In every other move it carries its weapons.
- **Weapons stay out of everything.** They and the arms give way to the body, to each other and to the floor, spread over the moments before and after. On a slim knight nothing met anything in any move. A bulky body has less room, and then a shield may graze a belt or a weapon a leg: `fourarms.txt` says where and how deep.
- **Bones:** `upperarm_low_l`, `lowerarm_low_l`, `hand_low_l`, and the same with `_r`. The fists stay closed.
- Weak spots: a body that already holds a tool is refused, no wings on the same body yet, robes and capes don't make room for the arms, and the weapons are always these four.

## Wings

For a person, a monster on two legs, an `animal` or a `beast`. Not for a `snake`, a `chain` or a `crawler` yet.

```sh
./bloodlathe wings NAME bat
./bloodlathe wings NAME feathers size=0.8 colours=#8a5a40,#2a1a14
./bloodlathe wings NAME none
```

It takes seconds. The word goes into `brief.json` as `"wings": "bat"`, so every later build keeps them. The body without them stays beside it as `NAME-wingless.glb`.

- **Nobody draws them.** `bat` is skin between an arm and three long fingers, for dragons, gargoyles and demons. `feathers` is 29 long feathers a wing under rows of small ones, for angels and birds.
- **Size and place come from the body,** its skeleton and its back. `size=0.8` makes them smaller.
- **Colours come from its skin.** `colours=` sets them: over the bones or on the small feathers first, then between the bones or on the long feathers.
- **They are folded in every move it has,** and it gets two more: `Hover` and `Fly`. Both are loops. In the file it hangs just high enough that no wingtip meets the ground, and your game moves it from there.
- **The beat isn't made up.** It is one beat of a flyer worked out by physics, whose wings push air and follow a measured bat.
- **Bones:** `LeftWingArm`, `LeftWingFore`, then `LeftWingFinger1` to `3`, each with a `LeftWingTip1` to `3`, and `LeftWingFlank`. Or `LeftWingHand` and `LeftWingFeather1` to `12`, each for two or three long feathers. The same with `Right`.
- **It is checked:** nothing goes through the ground, the loops close, the skin doesn't tear, and folded wings stay out of the body.
- Weak spots: a pack on the back sits between the wings, long hair and robes don't make room for them, and the body doesn't take off or land by itself.

## It comes apart

Every build ends by cutting the finished model into the pieces it falls into when something blows it up: a hydra into all its heads, lengths of neck and tail, legs and lumps of its body. They are its own skin and paint, closed with raw flesh. In the stage, choose Meteor.

One built before this existed gets them in some seconds, without a drawing:

```sh
./bloodlathe explode NAME
```

- **The skeleton and the size decide, nobody lists the pieces.** So it works for any number of heads, arms, legs and wings.
- **Heads stay whole,** with jaw, teeth, eyes and horns. So does what it holds or carries.
- **Chunks have a smallest size,** which grows with the creature. What would be smaller stays with its neighbour. There are at most 52, and mostly 12 to 40.
- **Machines are steel and cable inside** and don't bleed. A robot or a mech is known by its words. `"inside": "steel"` or `"flesh"` in `brief.json` sets it.
- **They are checked:** every head there and whole, every cut closed, no slivers, nothing hanging loose, no skin lost. If something isn't right the build ends with 3 and says what.
- It adds one to three seconds to a build and a file of 0.5 to 10 MB. The model itself stays as it is.
- Weak spots: robes, coats and fins are torn and not closed, since there is nothing inside them. Each piece is stiff. A `prop` has no bones and doesn't come apart.

[In your game](in-your-game.md#blown-to-pieces).
