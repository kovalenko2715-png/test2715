# Working notes

What was learned while making characters with this, for the agent that has to mend one or change a tool. You don't need it for a first model. Every note comes from something that went wrong on a real character.

**The rule above all others:** when something goes wrong on one character, mend the tool or add a word to that character's files. Never write code for one character. The next one then has it from the start.

- [Shape](#shape) · [Paint](#paint) · [Eyes](#eyes) · [Mouths](#mouths) · [Hands and feet](#hands-and-feet) · [Machines](#machines) · [Things that are worn](#things-that-are-worn) · [Robes and hair](#robes-and-hair)
- [Skin on bones](#skin-on-bones) · [Movement](#movement) · [Beasts](#beasts-with-necks) · [Chains](#chains-and-other-hard-pieces) · [Snakes](#snakes) · [Symptoms](#symptoms-and-where-to-look) · [Tried, and worse](#tried-and-worse) · [Still weak](#still-weak)

## Shape

- **One drawing owns each spot of skin,** for shape and for paint. Two drawings of a face never line up to the dot. An average shows every nostril twice.
- **The slanted sides are the least true.** An image maker rarely turns a head by exactly 45°. `--straight` lets the front, back and profiles rule, and is the first thing to try on a doubled nose.
- **A normal map is what gives relief.** An outline can't say that a chest is hollow or a plate has a rim. Without its twin one dragoon had three mouths and a centipede's plates were a smooth lump.
- **Softness comes from the drawing, not from the texture.** Eight sides on one sheet leave a person under 2 dots to the centimetre, his head on its own sheet has 5 times as many, and every later step keeps nearly all of it. A larger texture alone changes nothing. So `grow.blood` in `spin` finds for each spot of the small drawing the place in the finer ones that would look the same if it were drawn as small, and takes the fine detail from there. An example under 2.5 times as fine teaches nothing.
- **A grain too fine for the texture has to fade, not grow.** Made as large as a few dots, the weave of a shirt became a sack.
- **Tried against the small step where two drawings meet, as in a belt:** reading patch by patch how far one drawing has slipped against the other, and letting each give way by half. At 2 dots to the centimetre the patches agree on nothing, and the step stayed.
- **The stage needs some ten pictures before it is sharp.** One taken after three looks soft, and says nothing about the model.
- **Cubes round every edge off, whatever their size.** The quick build's are 2 cm on a person, and plates, rims and straps drowned in them. So the last word on the shape isn't the solid's: `crisp.blood` in `spin` turns each small triangle of the finished skin the way the twin looks there, and the points go where those triangles meet. That takes two seconds.
- **From the twin only what is narrow.** Over wide patches its colours drift, and the solid is right. And a hard edge is drawn two or three dots wide: it is drawn together to a line, on a finer grid than the dots, or it would run in stairs.
- **A ready-made arm stays inside its sleeve in every direction,** not only by its girth: a strapped or dented sleeve is never round, and the arm hung out below it as a flap. The sleeve itself is cut straight through with its own paint up to the edge.
- **No sheet shows the top.** A game camera looks down on exactly that. The build looks at each body from above and lays patches of its own drawings there. Look at the model from up there yourself. The patches come from the upper part of a drawing only: a T. rex once had its pale belly on its back.
- **Two thin arms before a chest look like one** in both profiles, and the front hides them against the body. On two legs, that lump is taken off and set in twice, left and right.
- **Fine tips get lost.** Fingertips, a long nose, horns: what both profiles show standing out in the middle is kept from the slanted sides. Thin rods are measured by themselves.
- **Horns are never drawn the same size twice.** What the body sheet had of them stood beside those of the head sheet: a bull with four horns. `shed` in `spin` takes away whatever hangs on the body by its old head alone. What also touches the back or the neck stays.
- **A bone near a spot needn't be the one it moves with.** A bull's horn beside its mane was given to the neck, a wolf's mane to its ears. A horn is found by the way over the skin from the muzzle: it ends by itself, and it leaves the head before the neck does (`horns` in `weight`).
- **When you compare a model with its drawing,** line up each view first by a small shift. Three pixels off look like a wrong shape. Then score body, head, hands and feet apart: one number for all hides a bad hand.
- **If front and side disagree about the far arm,** believe the front.

## Paint

- **Dots to the centimetre decide sharpness.** On the body sheet a person has about 2, on the head sheet far more. A larger texture adds nothing. `./bloodlathe sharpen` has it drawn again at about 10.
- **The game model gets its triangles and its texture where people look.** Face and hands have a `care` ball each in `light`. On one head that took it from 7 to 16 dots a centimetre on the same sheet.
- **Dark isn't always deep.** The shade between arm and chest looks like a crease. That is why the relief comes from directions and not from brightness.
- **Without relief everything is plastic.** The normal map of a quick model leaned 3° on average, that of a sharpened one 9 to 22°: light slid over cloth and hide as over one smooth shell. A model from `fast` has no twin at all. So painted seams and cracks are raised now, and each stuff gets its own grain, made in the space of the body so that no edge of the sheet shows (`stuff`). A finely drawn sheet keeps its own relief and gets a third of it.
- **Painted steel is too dark to be metal.** A painter puts the shadows in, and metal shows nothing but its colour. So it is brightened by a quarter and kept at 0.85.
- **Two stuffs of one colour** are told apart by their places alone. On one turtle the rusty iron came out as `#65534b` and the brown hide as `#655041`.
- **What an arm hides in a side view** has no drawing. It takes the nearest cloth at the same height, never the colour of the arm.

## Eyes

- **Sockets are empty and magenta in every sheet that shapes or paints.** An eye that is painted on stays on, and then there are two.
- **A stare** comes from white above the iris. An opening is about 0.42 of the distance between the pupils wide, and a third of that high.
- **The socket seen from the side never falls on the one seen from the front.** The straight side that shows the eye widest owns it.
- **On an animal it depends.** The front of a long body is drawn at another size than its side, so a T. rex and a shark each got four eyes. Heights and widths are compared as shares of each outline now, and whoever shows the eye wider keeps it: the profile of a shark, the front of a wolf.
- **Two cheeks are two eyes.** Large sockets on a slim head lie so near to each other that they were taken for one seen twice. Which way each looks tells them apart. And a ball that reaches past the middle of such a head comes out through the brow, so the opening is made smaller first.
- **Ragged lids** have too few triangles. White slivers mean the lid lies too close to the ball.

## Mouths

- **Draw a mouth that bites open, and never twice.** From an open one the build can shut it. A shut one hides gums, tongue and where the jaw ends, and two drawings of one head never line up.
- **No teeth in the drawing.** Drawn teeth melt into the lips. The build sets real ones along both edges of the mouth.
- **The jaw's hinge lies behind the corner of the mouth,** about a third of the mouth's length. It is read from the finished head's own outline seen from its left, so there has to be backdrop between the jaws in profile.
- **A free jaw comes out as a spike.** The front drawing shows its breadth only against the cheeks behind it. So the build gives it that breadth, with a round tip.
- **What lies behind a cut neck belongs to the body's sheet.** The flat face of the cut once lay on the neck as a grey patch, and the rim of the head, drawn out over the shoulder, as a fan of streaks. Neither is painted now.
- **Nothing shows the underside of a chin.** Its paint is drawn out there, and you see it when the head lifts in an attack.

## Hands and feet

- **They come ready-made, forearm included.** A drawn hand set onto a drawn arm always showed: a thin wrist, a step in colour, or a palm that was upside down.
- **A hand is 11 % of the height** from wrist to fingertip, for men and women. The drawn hand only gives colour, scales and claws.
- **Half of every turn of the palm belongs to the forearm.** Turn the hand bone alone and the wrist wrings like a sweet wrapper.
- **The join is where the sleeve ends.** Sleeve ends are found by the change of colour together with the change of width. `cut=` in `arms` moves it.

## Machines

The questions ask whether it is one. Then every plate goes with its strongest bone, so nothing bends but the joints.

- **Arms that came out flat,** or one foot with a spike and the other without: no drawing shows an arm from above. Put `"even": "mid=0.05 arms=0.74 legs=1.6 feet=0.30"` into `brief.json`, in metres of the body as it was shaped. `mid` is its middle, `arms` from where outwards there is only arm, `legs` and `feet` the height below which there are only those. Arms become as deep as they are high, legs as deep as in the profile.
- **Aerials and gun barrels** are measured as straight rods from the front and one profile. `report.txt` names each.
- **`"triangles": 80000`** is for somebody seen up close the whole game.

## Things that are worn

- **What is hard hangs on one bone.** `stiff` keeps the skin under it from bending through it.
- **Draw the body without it.** A hat, a pack, a globe or a tool has a drawing of its own.
- **Look from eight sides,** at `gear-seen.png`. From the front alone, a lute hid behind a hip and three lanterns lay in one place.
- **The skin of a sole belongs to the foot alone.** Weights found by themselves hung a quarter of it on the shin, so a foot that stood still was sheared over the floor whenever the knee moved: up to 3.5 cm. `loose steps` puts that right.
- **Recorded feet creep and skim.** In a swing a foot that should stand drags along, and one that goes somewhere never leaves the floor. For each foot it is decided when it stands and when it steps, and knees and hips follow.
- **A change between moves isn't a fade.** Two poses mixed put both feet where neither stands. What is left of the old pose dies away like a weight on a spring, and each foot either stands or steps.
- **A maul isn't swung like a sword.** The recordings were made with a light blade. Somebody with a heavy thing winds up longer, is drawn along by it and needs time to get it back. The blow itself stays about as quick: slow blows look weak, not heavy.
- **A long tool stays off the floor in every move.** Wrist, arm and back share the work, each as much as it is good for, and the handle is turned round the body in place of through it. It is measured on the real shape, 120 times a second. A weapon can still brush the body. What is still in the floor is said.

## Robes and hair

- **Real cloth and real locks, worked out in the game.** A program that doesn't step them shows the figure bare and bald.
- **Cloth has to feel the skin that is drawn.** At first it felt a tube round every bone, and the check asked the same tubes. The check found nothing while half a coat had gone through a backside.
- **Each spot remembers which side of a leg it was on,** or legs slip through the front.
- **Try one move cut hard into the next.** That is where cloth fails, not in the moves themselves.
- **Hair is never just thinned.** Loose locks become flat ribbons with painted hairs. A dense beard becomes one solid shape with the strands in its textures. Light it as one mass, or single strips go black.

## Skin on bones

- **The skull goes with the head bone alone.** If the back of the head stretches, something tied it to the chest.
- **Bones fade in and out.** Where a spot can follow four bones and a fifth takes over, the fourth has to have faded to nothing by then, or skin tears into long smears.
- **Stiff gear passes into soft skin over 10 cm or more.**
- **Compare before and after the skeleton,** whole figure, front and back. A wrung wrist shows only there. Then a bowed head, a raised arm and a bent knee, on both files: their joints are found separately.
- A kobold's arms are shorter than its ears, and the point furthest from the crotch is a horn. So everything that stands out to the side is tried, and the one that grows out lowest is the arm. What hangs down there is a sheath or a rag.

## Movement

- **Try a recorded move on the closest skeleton first.** Then change only what misses. Work a move out from scratch only where the body is unlike any we have.
- **A floor is not in a recorded move.** Every move is posed 120 times a second on the real skin and the hips are lifted where a foot stood in the floor. A ready-made walk had stood one man 25 mm deep.
- **Feet slide when the speed doesn't fit the legs.** Move a body at the speed its own walk has. [Where to find it](in-your-game.md#bones)
- **Size sets the clock.** The time of a step goes with the square root of leg length. At a person's rhythm a goblin of 0.7 m fell over its own steps.
- **Knees never turn round.** One set of limits holds for every body on the human skeleton. A limb past it is swivelled while hand and foot stay in place.
- **In the air the middle of the body flies a plain arc.** Not the hips: the middle of all its weight. If arms and legs swing, the hips have to give way.
- **A blow has four parts:** a gather, a fast drive, a hard stop, a slow return. Big weight shows in the gather and the return. More frames don't give weight.
- **Heads, tails and horns come late.** The trunk leads, the ends follow and settle.

## Beasts with necks

- **Everything there are several of is drawn once,** straight and by itself: one neck, one head, one tail.
- **A neck has links that never change length.** A head is only told where to go and where to look. The neck finds its own curve.
- **The front of a long body is drawn larger than its side,** which cut the tops off flat. Every side is now levelled first.
- **Feet come from the trunk's own sheet.** A single foot, drawn large and set on all four legs, fitted worse.
- **The mouth is drawn open and without teeth.** The teeth go in afterwards.
- **What the heads do in a fight** is in the finished file under `extras.attack`. [More](creatures.md#it-knows-how-to-fight)

## Chains and other hard pieces

- **Each piece is drawn by itself, and its twin decides.** Without one a tail was a wedge.
- **Every piece hangs on one bone,** so a game can cut, throw or tear away each.
- **Slanted sides made skull and tail worse:** 72 to 82 % of the outline right, against 92 to 96 % without them.
- **Glass without a twin gets a face** from its own reflections.

## Snakes

- **Never carve a coil.** The turns melt into each other, although the outline looks right. The snake is drawn straight, in rows from above, from the side and from below, and the build lays it in turns.
- **The bones run along the whole length.** A move is a path, and the body goes along it by the distance covered, so it never slides sideways.
- **A strike takes its length from the upper turn** and gives it back afterwards.

## Symptoms, and where to look

What a user sees is in [Troubleshooting](troubleshooting.md). These come from the tools:

| You see | Look here |
|---|---|
| Dots and blocks of light on the skin | The directions belong to other points: something renumbered the points in between |
| The thinned model falls apart, with more triangles than ordered | Long splinters can't be thinned. Build pieces from even triangles, and leave out skin nobody can see |
| A short scratch with sharp edges on a smooth spot | A splinter owned by another drawing. `no_splinters` in `spin` gives small patches to their neighbours |
| A hanging part turns black where it swings out | It was shaded where it hid at rest. Call it `:loose` in `light` |
| Holes when you lay a model over its drawing, at armpit and crotch | Deep shade is as dark as the backdrop. Ignore them |
| Joints move a little after new paint | They are found anew each time. Give them in [`joints.json`](character-files.md) once the moves are tuned |

## Tried, and worse

So that nobody has to try it again without a new idea:

- **All eight outlines at once,** each with a full say. The slanted ones are never turned quite as one body would be.
- **Averaging drawings,** for shape or for paint.
- **Carving hands** from a drawing.
- **For a robe that bunches between the legs:** starting it as sewn and moving the body into the pose, keeping it out of the gap between the legs, or a leash on every spot. All three gathered more cloth than before.
- **A sheet of guide poses** to work a move out from. Good for the idea of a gesture. The measures drift from pose to pose, so never stretch a bone to meet them.

## Still weak

- Faces don't move, and jaws only on beasts and snakes.
- Skin at the lower back stretches under stiff gear in a deep bend.
- Ready-made hands and feet are smooth.
- The crowns of a beast's heads are blurred from straight above, and its teeth are plain cones.
- Measures of straps, tubes and boxes are read off the drawings by hand.
- Only robes and coats have been cut. No trousers, no skirts.
- No wings on chains and crawlers, and no flat rays such as a manta.
