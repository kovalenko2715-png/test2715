#!/usr/bin/env node
// Writes the brief for a body that isn't a person's, from one picture and one line of text.
//   beast   a body on four legs with one or many long necks: a hydra, a long-necked dragon or dinosaur. Built by beast.sh
//   animal  an animal on four legs with one head: a wolf, a horse, a bull, a stag, a lion, a griffin, a dinosaur, that one also on two legs. Built by animal.sh on one of the free skeletons in library/parts/animals, with its moves
//   fish    whatever swims: a shark, a whale, a dolphin, a fish. Built by animal.sh too, on the skeletons in library/parts/fish
//   crawler one body with four to twelve legs round it: a spider, a crab, a walking machine. Built by pieces.sh
//   chain   a long body of many segments alike, each with a pair of legs: a centipede, of shell or steel. Built by pieces.sh
//   snake   a long body without legs: a snake, a worm, an eel. Built by snake.sh
//   prop    a thing without bones: a car, a ship, a house, a chest. Measured from its four views and built by prop.sh
//   node studio/bloodlathe/skill/scripts/bodies.mjs KIND FOLDER PICTURE.png "what it is" [--answers FILE] | KIND --ask
// As brief.mjs does it for people: the ChatGPT app answers, or whoever sees the picture. The sentences round the answers are those that drew the hydra and the Hive Queen.
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'; import { createHash } from 'node:crypto'; import { join } from 'node:path'; import { pathToFileURL } from 'node:url'; import { SHEET, named, picked, question, tell_changed } from './skeletons.mjs'; import { put as lay, taken, question as materials } from './materials.mjs'

const text = description => ({ type: 'string', description }), one = (description, ...of) => ({ type: 'string', enum: of, description }), number = description => ({ type: 'number', description }), whole = description => ({ type: 'integer', description }), group = (description, properties) => ({ type: 'object', description, properties, required: Object.keys(properties), additionalProperties: false }), which = description => ({ type: 'array', items: { type: 'integer' }, description })
const COMMON = shape => ({
  shape: one('Which kind of body this form is for', shape), ...(shape != 'prop' && { skeleton: question() }), who: text('How to call it in an order to a painter, a few words with "the": "the hydra"'),
  identity: text('One or two sentences: what it is, its build, colours, what makes it special'), alone: text('What else is in the picture and doesn\'t belong to it: "Not the knight at the bottom, not the green venom". Empty if nothing'),
  backdrop: one('The colour behind the drawings. blue, but orange if the creature itself is blue or violet', 'blue', 'orange'), ...(shape != 'prop' && { materials: materials() }) })
const jaws = () => ({ type: 'boolean', description: 'Does it bite, or has it long jaws? true for a wolf, a lion, a crocodile, a T. rex, a shark: then its mouth is drawn OPEN and without teeth, and the build cuts the jaw free, sets teeth in and lets it bite and shut its mouth. false for whatever grazes, has a beak or a tiny mouth: a horse, a cow, a griffin, a trout' })
const EVERY = 'For a painter who draws this part alone and sees the same picture: shape, proportions, surface, colours from top to bottom, small things on it.'
export const ANIMALS = named('animal'), FISH = named('fish');
// these go on their hind legs and carry their hands
export const ON_TWO = ['trex', 'velociraptor', 'parasaurolophus'];
export const FORMS = {
  beast: group('A body on four legs with one or many long necks', { ...COMMON('beast'),
    tall: number('How high the back stands, in metres, necks not counted'), kilos: number('Weight in kilos that fits'), necks: whole('How many necks, 1 to 9'), does: one('What its heads do in a fight. bite and spit for one that breathes fire or spits venom', 'bite', 'bite and spit', 'spit'), wings: one('Its wings. They come ready-made and need no drawing: bat for skin between long fingers, as a dragon has them, feathers for a bird\'s', 'none', 'bat', 'feathers'),
    trunk: text(`${EVERY} The body with its four legs, without necks, heads and tail. Say how thick the legs are, and how many toes and what claws the feet have. NO WINGS: if it has some, the body is drawn without them, its back smooth and closed where they grow`),
    head: text(`${EVERY} One head: skull, snout, brows, nostrils, jaw, the inside of the mouth, the tongue. Nothing about teeth or eyes. End with "No fin and no crest on it." if they belong to the neck`),
    neck: text(`${EVERY} One neck. Begin with how many times as long as thick it is, "About eight times as long as it is thick.". Back, sides and underside. End with "NO FIN on it." if there is one`),
    tail: text(`${EVERY} The tail, likewise. If the picture hides it, choose one that fits`),
    fin: text(`${EVERY} The fin, sail or crest along the back of a neck, flat from its side: how many times as long as high, its spines. Empty if there is none`),
    eyes: group('The eyeballs', { iris: text('Colour of the iris as #rrggbb, as in even light'), white: text('Colour of the rest of the ball as #rrggbb'), pupil: one('Its shape', 'round', 'slit') }) }),
  animal: group('An animal on four legs with one head, or a dinosaur on two', { ...COMMON('animal'),
    tall: number('How high its back stands over the ground, in metres, neck and head not counted. A wolf 0.75, a horse 1.5'), kilos: number('Weight in kilos that fits'),
    wings: one('Its wings. They come ready-made and need no drawing: bat for skin between long fingers, as a dragon has them, feathers for a bird\'s', 'none', 'bat', 'feathers'),
    wing_colours: text('The colours of its wings, two as #rrggbb,#rrggbb: the small feathers over the bones, then the long feathers; of skin, over the bones, then between them. Empty if it has none, or if they should take the colours of its back'),
    body: text(`${EVERY} The whole animal: chest, back, belly, legs, feet with the number of toes or hooves, neck, mane, tail. Saddle, armour and harness too if it wears them. NO WINGS: if it has some, it is drawn without them, its back smooth and closed where they grow. Nothing about the way it stands`),
    head: text(`${EVERY} The head with the front half of the neck: skull, snout, nose, ears, horns or antlers, cheeks, mane, and if it bites the inside of the mouth and the tongue. Nothing about teeth or eyes`), jaws: jaws(),
    eyes: group('The eyeballs', { iris: text('Colour of the iris as #rrggbb, as in even light'), white: text('Colour of the rest of the ball as #rrggbb. Most animals show little white: a dark brown fits'), pupil: one('Its shape', 'round', 'slit') }) }),
  fish: group('One that swims: a shark, a whale, a dolphin, a fish', { ...COMMON('fish'),
    long: number('How long it is from snout to tip of the tail fin, in metres. A trout 0.4, a dolphin 2.5, a shark 4, a whale 15'), kilos: number('Weight in kilos that fits'),
    body: text(`${EVERY} The whole animal from snout to tail fin: head and mouth, gills or blowhole, back, belly, every fin with its place and shape, scales or smooth skin and the pattern on it. Nothing about teeth or eyes, nor about how it swims`), jaws: jaws(),
    eyes: group('The eyeballs', { iris: text('Colour of the iris as #rrggbb, as in even light'), white: text('Colour of the rest of the ball as #rrggbb. A shark\'s is black'), pupil: one('Its shape', 'round', 'slit') }) }),
  chain: group('A long body of many segments alike, each with one pair of legs', { ...COMMON('chain'),
    many: whole('How many segments the body has, head and tail not counted, 4 to 20. 12 looks long'), thin: number('How much thinner the last segment is than the first: 0 the same, 0.4 usual'),
    segment: text(`${EVERY} One middle segment without legs or anything riding on it. Begin with "A squat barrel lying level, about as long from front to back as it is high, and a third wider than high.", changed to fit`),
    skull: text(`${EVERY} The head without its pincers and feelers: shell, face, eyes as they are painted, mouth, cheeks`),
    leg: text(`${EVERY} One leg stretched out into one straight vertical line, from top to bottom: ball joint, upper leg, knee, lower leg, ankle, and the last part down to its point. About eight times as long as thick`), leg_long: number('How long a leg is, in heights of the first segment. 2.25 is usual'),
    knee: number('How far down the leg the knee is, 0 to 1. 0.34 is usual'), ankle: number('How far down the ankle is. 0.65 is usual'),
    claw: text(`${EVERY} One of the two pincers beside the head, hanging straight down: joint, upper arm, blade to its point. Empty if it has none`), claw_long: number('How long a pincer is, joint to point, in heights of the first segment. 1.8 is huge, 1 usual, 0 if it has none'),
    tail: text(`${EVERY} The tail end behind the last segment, three times as long as high, with its sting if it has one. Empty if the last segment is the end`),
    tank: text(`${EVERY} A thing that stands upright on some segments' backs, such as a glass tank or a spike, on a flat foot. Empty if there is none`), tanks: which('On which segments, 0 the first behind the head'),
    pod: text(`${EVERY} A second such thing, such as a rocket pod. Empty if there is none`), pods: which('On which segments. Never one that has the first thing') }),
  crawler: group('One body with 4 to 12 legs round it, all alike', { ...COMMON('crawler'),
    legs: whole('How many legs it has, an even number from 4 to 12. Pincers are not legs'),
    segment: text(`${EVERY} The whole body with its head, without legs, pincers and feelers: front part, waist, hind part, shell or hair, eyes as they are painted, mouth with its fangs or small jaws. Say how long it is compared to its height, and how wide`),
    leg: text(`${EVERY} One leg stretched out into one straight vertical line, from top to bottom: hip, upper leg, knee, lower leg, ankle, and the last part down to its point. About eight times as long as thick`), leg_long: number('How long a leg is when stretched, in heights of the body. 2.6 suits a spider, 1.8 a crab'),
    knee: number('How far down the leg the knee is, 0 to 1. 0.36 is usual'), ankle: number('How far down the ankle is. 0.68 is usual'),
    claw: text(`${EVERY} One of its two big pincers, as a crab or a scorpion has them, hanging straight down: joint, upper arm, blade to its point. Empty if it has none. A spider's fangs and small jaws are no pincers: they belong to the body`), claw_long: number('How long a pincer is, joint to point, in heights of the body, measured in the picture. 0 if it has none'),
    tail: text(`${EVERY} A tail or sting behind the body, three times as long as high. Empty if it has none`) }),
  snake: group('A long body without legs, with one head', { ...COMMON('snake'),
    long: number('How long it is from snout to tip of the tail, in metres. A big python 5, a monster 15'), slim: number('How many times as long as it is thick at its thickest, all of it, 10 to 60. 14 is a fat viper or a worm, 25 a python, 45 a thin whip snake'), kilos: number('Weight in kilos that fits. A python of 5 metres 70'),
    does: one('What its head does in a fight. bite and spit for one that spits venom or breathes fire', 'bite', 'bite and spit', 'spit'),
    head: text(`${EVERY} The head: skull, snout, brows, nostrils, jaw, the inside of the mouth, the tongue, a hood or horns if it has them. Nothing about teeth or eyes`),
    middle: text(`${EVERY} The middle of its body, as a straight piece: back, sides and belly from above to below, its scales and the pattern on them, and how often the pattern comes again`),
    tail: text(`${EVERY} The last third of its body, from where it is as thick as the middle down to its tip, with a rattle or sting if it has one`),
    eyes: group('The eyeballs', { iris: text('Colour of the iris as #rrggbb, as in even light'), white: text('Colour of the rest of the ball as #rrggbb'), pupil: one('Its shape', 'round', 'slit') }) }),
  prop: group('A thing without bones: a vehicle, a ship, a building, furniture', { ...COMMON('prop'),
    front: text('What points forward, for a painter who has to draw it straight from the front: "the bow with its figurehead"'), long: number('Its length from front to back in metres, as large as it would really be'),
    parts: text('Everything on it that has to be in all views: decks, wheels, masts, ropes, lamps, windows, trim, each with its count and place. Both sides alike unless the picture shows otherwise, then say how'),
    materials: { type: 'array', items: { type: 'string' }, description: 'Its four main materials, each with colour, grain and wear, as a flat sample would show them: first two MATTE ones such as wood, cloth, stone, lacquer, then two of METAL. If it has fewer, a second shade of one' },
    gilded: { type: 'boolean', description: 'Does it have gold ornaments that should shine as metal where the drawings are laid on it' } }) }

const rgb = h => { const m = /^#?([0-9a-f]{6})$/i.exec(h) ?? (() => { throw Error(`not a colour like #a0b0c0: ${h}`) })(); return [0, 2, 4].map(i => +(parseInt(m[1].slice(i, i + 2), 16) / 255).toFixed(3)) }
const dot = s => s.trim().replace(/([^.!?"])$/, '$1.'), only = l => [...new Set(l)]
const eyes = e => ({ iris: rgb(e.iris), white: rgb(e.white), iris_size: e.pupil == 'slit' ? 38 : 26, pupil_size: e.pupil == 'slit' ? 13 : 11, red: .2, ...(e.pupil == 'slit' ? { slit: true } : {}) });
/// The brief, and the eyes if it has eyeballs. An answer that can't be used as it is isn't bent in silence: `changed` says what became of it.
export function written(a, { sha, line }) {
  const changed = [], round_ = (name, x) => { const n = Math.round(x); if (Number.isFinite(n) && n != x) changed.push(`${name}: ${x} is no whole number, so it gets ${n}`); return n };
  return { ...brief_of(a, { sha, line, changed, round_ }), changed };
}
function brief_of(a, { sha, line, changed, round_ }) {
  const front = 'Its left and right half are exactly alike.', cut = 'cut off flat', base = { identity: a.identity, line, figure: `${a.who} alone. ${a.alone}`.trim(), references: { master: 'source/master.png', master_sha256: sha } };
  const off = a.alone.trim() ? ' ' + dot(a.alone) : '', back = a.backdrop == 'orange' ? { backdrop: 'orange #d06a10' } : {}, plain = a.backdrop == 'orange' ? ' Nothing on it is orange, copper or red.' : '';
  if (a.shape == 'beast') {
    const necks = round_('necks', a.necks); if (!(necks > 0 && necks < 10) || !(a.tall > 0)) throw Error('A beast has 1 to 9 necks and a height');
    const parts = Object.fromEntries(['trunk', 'head', 'neck', 'tail', 'fin'].filter(n => a[n].trim()).map(n => [n, dot(a[n]) + (n == 'trunk' ? off + (a.wings != 'none' ? ' ITS WINGS ARE TAKEN OFF and nowhere in the picture: the back is smooth and closed.' : '') : '') + plain]));
    return { brief: { ...base, tall: a.tall, kilos: a.kilos, necks, ...(a.wings != 'none' && { wings: a.wings }), ...(a.does != 'bite' && { attack: { parts: [{ does: a.does.split(' and ') }] } }), sheets: { who: a.who, beast: parts, ...back } }, eyes: eyes(a.eyes) };
  }
  if (a.shape == 'fish') {
    const like = a.skeleton.closest; if (!FISH.includes(like) || !(a.long > 0)) throw Error('A fish has a length, and a skeleton like one of: ' + FISH.join(', '));
    return { brief: { ...base, animal: like, swims: true, ...(a.jaws && { jaws: true }), long: a.long, kilos: a.kilos, spin: '--straight --unturned --level', sheets: { who: a.who, body: dot(a.body) + off + plain, ...back } }, eyes: eyes(a.eyes) };
  }
  if (a.shape == 'animal') {
    // answers from before there was a picture of the skeletons say `like`
    a = { ...a, like: a.skeleton?.closest ?? a.like }; if (!ANIMALS.includes(a.like) || !(a.tall > 0)) throw Error('An animal has a height, and bones like one of: ' + ANIMALS.join(', '));
    const dyed = /^#[0-9a-f]{6},#[0-9a-f]{6}$/i.test((a.wing_colours ?? '').replaceAll(' ', '')); if (a.wings != 'none' && a.wing_colours?.trim() && !dyed) changed.push(`wing_colours: "${a.wing_colours}" aren't two colours like #a0b0c0,#304050, so its wings take the colours of its back`);
    const bare = a.wings != 'none' ? ' ITS WINGS ARE TAKEN OFF and nowhere in the picture: the back is smooth and closed.' : '';
    return { brief: { ...base, animal: a.like, ...(ON_TWO.includes(a.like) && { on_two: true }), ...(a.jaws && { jaws: true }), tall: a.tall, kilos: a.kilos, spin: '--straight --unturned --level --beast', ...(a.wings != 'none' && { wings: a.wings + (dyed ? ' colours=' + a.wing_colours.replaceAll(' ', '') : '') }), sheets: { who: a.who, body: dot(a.body) + off + bare + plain, head: dot(a.head) + plain, ...back } }, eyes: eyes(a.eyes) };
  }
  if (a.shape == 'snake') {
    if (!(a.long > 0) || !(a.slim >= 10 && a.slim <= 60)) throw Error('A snake has a length in metres, and is 10 to 60 times as long as thick');
    return { brief: { ...base, snake: `long=${a.long} slim=${a.slim}`, kilos: a.kilos, ...(a.does != 'bite' && { attack: { parts: [{ does: a.does.split(' and ') }] } }), sheets: { who: a.who, beast: { head: dot(a.head) + plain, middle: dot(a.middle) + off + plain, tail: dot(a.tail) + plain }, ...back } }, eyes: eyes(a.eyes) };
  }
  if (a.shape == 'prop') {
    if (a.materials.length != 4 || !(a.long > 0)) throw Error('A prop has four materials and a length');
    return { brief: { ...base, rigid: true, long: a.long, ...(a.gilded && { gilded: true }), sheets: { who: a.who, magenta: false, ...back, prop: { front: a.front, parts: dot(a.parts) + off + plain, materials: a.materials } } }, eyes: null };
  }
  const round = a.shape == 'crawler' ? round_('legs', a.legs) : 0; if (a.shape == 'crawler' && !(round >= 4) || round && (round < 4 || round > 12 || round % 2)) throw Error('A crawler has 4, 6, 8, 10 or 12 legs')
  if (a.shape == 'crawler') a = { many: 1, thin: 0, skull: '', tank: '', tanks: [], pod: '', pods: [], ...a };
  const many = round ? 1 : round_('many', a.many); if (!round && !(many > 3 && many < 21)) throw Error('A chain has 4 to 20 segments'); if (!(a.knee > .1 && a.ankle > a.knee + .1 && a.ankle < .95)) throw Error('The knee has to be above the ankle, both between 0 and 1');
  if (a.claw.trim() && !(a.claw_long > .1 && a.claw_long < 4)) throw Error('Say how long its pincers are, in heights of the body: claw_long')
  // what rides on its back: each thing on segments it has, and only one on each
  for (const [it, where] of [['tank', 'tanks'], ['pod', 'pods']]) {
    const asked = only(a[where]), fits = asked.filter(k => Number.isInteger(k) && k >= 0 && k < many && !(it == 'pod' && a.tank.trim() && a.tanks.includes(k))); if (!a[it].trim()) { if (asked.length) changed.push(`${where}: nothing is said under ${it}, so nothing stands on ${asked.join(', ')}`); continue }
    for (const k of asked) if (!fits.includes(k)) changed.push(`${where}: ${k} is left out, ${k >= 0 && k < many && Number.isInteger(k) ? 'for a tank stands there already' : `for the segments are counted from 0 to ${many - 1}`}`);
    if (!fits.length) changed.push(`${it}: it has no segment to stand on, so it isn't made`); a = { ...a, [where]: fits };
  }
  const of = `of ${a.who} of the attached picture`, pieces = {
    segment: round ? `ONLY THE BODY WITH ITS HEAD ${of}: all its legs, pincers and feelers are taken off. It lies level, its head pointing at the viewer in the front view. ${dot(a.segment)} Where each leg was there is one round socket in its flank, closed with a flat cap, ${round / 2} on each side.${off}${plain}` : `ONE SINGLE MIDDLE BODY SEGMENT ${of}, taken out of its body, without legs and without anything riding on it.${off} It lies level, its axis pointing at the viewer in the front view. ${dot(a.segment)} In the middle of each flank one round socket where a leg was, closed with a flat cap. Its front and its back end are each ${cut} and closed.${plain} ${front}`,
    skull: !round && `ONLY THE HEAD ${of}, without pincers, without feelers, without any legs and without body. ${dot(a.skull)} Its back end is ${cut} and closed. Its front is its face.${plain} ${front}`,
    leg: `ONLY ONE LEG ${of}, taken off and stretched out into one straight vertical line, hanging straight down like a pole, no bend at any joint. ${dot(a.leg)} It ends in a point at the very bottom. In the front view its outer side faces the viewer.${plain}`,
    claw: a.claw.trim() && `ONLY ONE of the two pincers beside the head ${of}, taken off. It hangs straight down, its joint at the top, its point at the very bottom. ${dot(a.claw)} In the front view its smooth outer edge faces the viewer, and in exact profile it curves in one gentle bow, its tip towards the back.${plain}`,
    tail: a.tail.trim() && `ONLY THE TAIL END ${of}, taken off, without legs. It lies level and its thick end points at the viewer in the front view, ${cut} there and closed. ${dot(a.tail)}${plain} ${front}`,
    tank: a.tank.trim() && a.tanks.length && `ONLY ONE of the things on the back ${of}, taken off, standing upright on a flat round foot. ${dot(a.tank)}${plain}`,
    pod: a.pod.trim() && a.pods.length && `ONLY ONE of the things on the back ${of}, taken off, standing upright on a flat round foot. ${dot(a.pod)}${plain}` };
  const rides = (name, list) => pieces[name] ? ` ${name}s=${list.join()}` : '';
  return { brief: { ...base, tall: 1, sheets: { who: a.who, magenta: false, pieces: Object.fromEntries(Object.entries(pieces).filter(p => p[1])), ...back }, chain: `${round ? `round=${round}` : `many=${many} thin=${a.thin}`} leg=${a.leg_long} knee=${a.knee} ankle=${a.ankle}${pieces.claw ? ` claw=${a.claw_long}` : ''}${rides('tank', a.tanks)}${rides('pod', a.pods)}` }, eyes: null };
}

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const stop = t => { console.error(t); process.exit(1) }, [kind, ...words] = process.argv.slice(2), form = FORMS[kind] ?? stop('animal, fish, beast, snake, crawler, chain or prop?'); if (words.includes('--ask')) { console.log(JSON.stringify(form, null, 1)); process.exit() }
  const k = words.indexOf('--answers'), from = k < 0 ? null : words[k + 1], [folder, picture, line] = words.filter((w, i) => k < 0 || i != k && i != k + 1);
  if (!folder || !picture || !line) stop('bodies.mjs animal|fish|beast|snake|crawler|chain|prop FOLDER PICTURE.png "one line" [--answers FILE] | bodies.mjs animal|fish|beast|snake|crawler|chain|prop --ask');
  if (existsSync(join(folder, 'brief.json'))) stop(`${folder} has a brief already. Take another name, or remove it first`);
  if (!existsSync(picture) || readFileSync(picture).subarray(1, 4).toString() != 'PNG') stop('The picture has to be a PNG. On a Mac: sips -s format png IN --out OUT.png');
  let a; if (from) a = JSON.parse(readFileSync(from, 'utf8')); else {
    const { answer, findCodex } = await import('../../../../tools/art/chatgpt.mjs');
    a = await answer({ codex: findCodex() ?? stop("Neither the ChatGPT app nor codex is on this computer. Somebody who sees the picture can fill in the answers: --ask, then --answers FILE"), images: kind == 'prop' ? [picture] : [picture, SHEET], schema: kind == 'prop' ? form : { ...form, properties: { ...form.properties, skeleton: question(named(kind)) } },
      prompt: `The ${kind == 'prop' ? 'attached' : 'first attached'} picture shows ${kind == 'prop' ? 'a thing' : 'a creature'} for a game.${kind == 'prop' ? '' : ' The second one shows every skeleton we have, for the question about it.'} Its owner says about it: "${line}". Look closely and answer every question of the form. ${kind == 'prop' ? 'We measure it from four drawn views' : 'We build it in 3D from parts that are each drawn once'}: your words go straight into orders to a painter who sees the same picture, so write plain, exact English about what is there. Where the picture hides something, choose what fits best. The owner's line wins over the picture.` });
  }
  const missing = form.required.filter(q => a[q] == null && !['jaws', 'materials'].includes(q) && !(q == 'skeleton' && (a.like || !['animal', 'fish'].includes(kind)))); if (missing.length) stop('Without an answer: ' + missing.join(', '));
  let w, bones, stuffs; try { stuffs = kind == 'prop' ? undefined : taken(a.materials, from); bones = kind == 'prop' ? '' : picked(a.skeleton, kind); w = written(a, { sha: createHash('sha256').update(readFileSync(picture)).digest('hex'), line }) } catch (e) { stop(e.message) }
  const put = (f, x) => writeFileSync(join(folder, f), JSON.stringify(x, null, 2) + '\n'); mkdirSync(join(folder, 'source'), { recursive: true }); copyFileSync(picture, join(folder, 'source/master.png'));
  put('answers.json', a); if (w.eyes) put('source/eyes.json', w.eyes); put('brief.json', w.brief); if (stuffs) lay(folder, stuffs); console.log(`${folder}: the brief is written`); if (bones) console.log(bones); tell_changed(w.changed, folder);
}
