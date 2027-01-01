#!/usr/bin/env node
// Writes everything figure.sh and sheets.mjs want to know about a new figure, from one picture and one line of text.
//   node studio/bloodlathe/skill/scripts/brief.mjs FOLDER PICTURE.png "who it is, in one line"      from the root of the repo
//   --answers FILE   takes the answers from there and asks nobody: whoever can see the picture may fill them in. --ask prints the questions as JSON, for that
// Codex (the ChatGPT app on a Mac) looks at the picture and answers a fixed list of questions, QUESTIONS below. Words go into the orders as they are; choices become numbers here, in `written`.
// Into FOLDER: source/master.png, brief.json, moves.txt, source/eyes.json; source/wear.json if there is a loose robe or long hair, gear.json if there is a hat, source/fit.json for a glass globe, something on the back or a tool in the hand; materials.json, what each surface is made of (materials.mjs); answers.json, what was answered.
// A brief that is there is never written over. What we can't make yet is left out and said aloud.
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'; import { createHash } from 'node:crypto'; import { join } from 'node:path'; import { pathToFileURL } from 'node:url'; import { SHEET, named, picked, question, tell_changed } from './skeletons.mjs'; import { put as lay, taken, question as materials } from './materials.mjs'

const text = description => ({ type: 'string', description }), one = (description, ...of) => ({ type: 'string', enum: of, description }), yes = description => ({ type: 'boolean', description }), number = description => ({ type: 'number', description }), whole = description => ({ type: 'integer', description }), group = (description, properties) => ({ type: 'object', description, properties, required: Object.keys(properties), additionalProperties: false })
// what a choice comes to. Taken from the figures that turned out well
const HAND = { person: 11, long: 12, huge: 14 }, SLEEVE = { elbow: .5, forearm: .75, wrist: .88, hand: 1 }, OPEN = { shut: [.01, .03], ajar: [.04, .09], wide: [.08, .2] }, COLLAR = { none: [0, 0], low: [.06, .03], tall: [.16, .09] }, IRIS = { small: 18, normal: 23, large: 28 }
// the white of a real eye lies in the shadow of its lids and is no brighter than the skin. Pure white stares
const dim = c => { const m = Math.max(...c); return m > .42 ? c.map(v => +(v * .42 / m).toFixed(3)) : c }
export const EVERYDAY = ['Idle_Loop', 'Idle_Talking_Loop', 'Walk_Fwd_Loop', 'Jog_Fwd_Loop'], MOVES = {
  villager: ['Idle_LookAround_Loop', 'Walk_Carry_Loop', 'Interact'], farmer: ['Walk_Carry_Loop', 'Mining_Loop', 'Farm_PlantSeed', 'Farm_ScatteringSeeds', 'Farm_Watering', 'Farm_Harvest'],
  caster: ['Sprint_Loop', 'Spell_Simple_Idle_Loop', 'Spell_Simple_Shoot', 'Spell_Double_Enter', 'Spell_Double_Idle_Loop', 'Spell_Double_Shoot_Loop', 'Jump_Start', 'Jump_Loop', 'Jump_Land'],
  sword: ['Sprint_Loop', 'Sword_Idle', 'Sword_Attack', 'Sword_Block', 'Sword_Heavy_Combo', 'Roll', 'Jump_Start', 'Jump_Loop', 'Jump_Land'], bow: ['Sprint_Loop', 'Bow_Notch', 'Bow_Aim_Neutral', 'Bow_Shoot', 'Roll', 'Jump_Start', 'Jump_Loop', 'Jump_Land'],
  brawler: ['Sprint_Loop', 'Punch_Cross', 'Punch_Jab', 'Melee_Hook', 'Kick', 'Walk_Carry_Loop'], gun: ['Sprint_Loop', 'Pistol_Idle_Loop', 'Pistol_Aim_Neutral', 'Pistol_Shoot', 'Pistol_Reload', 'Punch_Cross', 'Hit_Chest'], sneak: ['Sprint_Loop', 'Crouch_Idle_Loop', 'Crouch_Fwd_Loop', 'Sword_Light_A', 'Roll', 'Jump_Start', 'Jump_Loop', 'Jump_Land'], undead: ['Zombie_Idle_Loop', 'Zombie_Walk_Fwd_Loop', 'Zombie_Scratch', 'Zombie_Bite'] }

// the free editions of the moves lack some of these: the nearest one they have, else none
export const NEAR = { Walk_Fwd_Loop: 'Walk_Loop', Mining_Loop: 'TreeChopping_Loop' }
export const held = (names, have = new Set(JSON.parse(readFileSync('library/parts/humanoid/moves.json', 'utf8')).map(m => m.name))) => [...new Set(names.map(n => have.has(n) ? n : NEAR[n]).filter(n => have.has(n)))]

export const QUESTIONS = group('One two-legged figure', {
  skeleton: question(),
  who: text('How to call the figure in an order to a painter, a few words with "the": "the old wizard"'),
  identity: text('One or two sentences: age, build, face, clothes, colours, what makes it special'),
  his: one('Which word fits', 'his', 'her', 'its'),
  machine: yes('Is it a robot or another machine, all of hard parts, and not a living being or somebody in armour'),
  armour: yes('Is it a living being that wears armour of hard plates over most of its body. No for a machine, for mail or leather alone, and for a single breastplate'),
  arms: one('Whose hands and forearms fit, a man\'s or a woman\'s, also for a creature that has fingers, whatever covers them. "own" only for hooves and paws without fingers', 'man', 'woman', 'own'),
  hide: yes('Are the hands covered in scales, fur, warts, a pattern, gloves or gauntlets, so that plain skin would be wrong'),
  gloved: yes('Are the hands in gloves or gauntlets'),
  claws: number('How long the claws are, in centimetres on the finished figure. 0 for ordinary nails'),
  fingers: whole('How many fingers one hand has besides the thumb'),
  hand_looks: text('The hand for a painter, bare, or in its glove or gauntlet if it wears one: skin, scales, webbing, claws, metal, colours, what is on its back and what in its palm'),
  thick_arms: number('How thick forearms and hands are beside a usual person\'s: 1 as usual, 0.7 starved, 1.3 an ogre\'s'),
  hand: one('How long the hand is', ...Object.keys(HAND)),
  kind: one('Whose proportions. "other" if neither', 'human', 'dwarf', 'goblin-tiny', 'goblin-medium', 'goblin-big', 'goblin-huge', 'other'),
  tall: number('Height in metres, without hat and hair. The line of text wins over the picture'),
  kilos: number('Weight in kilos that fits height and build'),
  body: text('For a painter who draws the body from all sides: build and what is special about it, then everything worn CLOSE to the body, garment by garment, with colours, where each ends, and which mark, patch, buckle or button is on the figure\'s own LEFT or RIGHT. Nothing about the loose robe, long hair, hat, or things held. If a loose robe or cloak is worn over bare skin, say so: "wears ONLY ..., everything else is bare skin"'),
  head: text('The head alone, for a painter: face, age, wrinkles, nose, lips, brows, beard close to the skin, ears. Nothing about hats or long hair'),
  helm: yes('Does a helmet or mask that stays on hide the eyes completely? The head of a machine always counts as one. Then it counts as the head itself: describe it under head, with whatever of the face shows below it, answer none for ears, and no to hat'),
  ears: one('wide only if they stick out to the sides like a goblin\'s, none if there are no outer ears; fins are no ears', 'usual', 'wide', 'none'),
  eyes: group('The eyeballs', { iris: text('Colour of the iris as #rrggbb, as in even light'), white: text('Colour of the white as #rrggbb'), size: one('Size of the iris', ...Object.keys(IRIS)), pupil: one('"none" for blind or blank eyes', 'round', 'slit', 'none'), red: number('0 clear to 1 bloodshot') }),
  barefoot: yes('Are the feet bare, and like a person\'s'),
  foot: text('One shoe, boot, paw or foot alone, for a painter: material, colour, sole, laces, how high it goes'),
  hair: group('Hair of the scalp, not the beard', { kind: one('"close" lies on the skull or is hidden by the hat; "long" hangs, stands or blows free of the head, longer than half a head; "none" is bald', 'none', 'close', 'long'), under_hat: text('How the hair, or the bald skull, looks lying close to the skull, for a painter. Guess it where a hat hides it'), shortest: number('Shortest locks, in heights of the head from chin to crown'), longest: number('Longest locks, in the same'), wild: number('0 hangs down, 1 stands off on all sides'), curl: number('0 straight, 1 wavy'), colour: text('#rrggbb, as in even light') }),
  robe: group('ONE loose outer garment with sleeves and an opening all the way down the front: robe, coat, gown. Close-fitting jackets, waistcoats, dresses and capes without sleeves are not meant', { worn: yes('Is there one'), looks: text('For a painter: cut, cloth, colours, patterns, borders, collar, sleeves, where the hem ends. Empty if there is none'), open: one('How it hangs in front', ...Object.keys(OPEN)), collar: one('tall stands up behind the head', ...Object.keys(COLLAR)), sleeves: one('Where the sleeves end on a straight arm', ...Object.keys(SLEEVE)), hem_above_floor: number('Metres between hem and floor'), lining: text('Colour of the inside as #rrggbb, as in even light') }),
  hat: group('A hat, cap or helmet that is about the same from all sides. A see-through globe is not a hat', { worn: yes('Is there one'), looks: text('For a painter: shape, material, colours, brim, crown. Empty if there is none'), stiff: one('What it is made of', 'cloth', 'leather', 'metal') }),
  globe: group('A see-through ball of glass around the whole head', { worn: yes('Is there one'), full: number('How full of water it is: 0 only air, 1 to the top'), water: text('Colour of the water as #rrggbb, as in even light') }),
  wings: one('Wings that grow on its back. They come ready-made and need no drawing: bat for skin between long fingers, feathers for an angel\'s or a bird\'s', 'none', 'bat', 'feathers'),
  back: group('ONE thing carried on the back, or one device that several parts make up: pack, tank, basket, quiver, shield. No capes', { worn: yes('Is there one'), looks: text('For a painter who draws it alone: shape, material, colours, parts, which part is on the figure\'s own LEFT or RIGHT. Without straps. Empty if there is none'), tall: number('Its height in metres'), made_of: one('What most of it is made of', 'cloth', 'leather', 'metal'), hoses: number('How many hoses lead from it to the globe, 0 to 2') }),
  tool: group('ONE stiff tool or weapon that is held in a hand, leant on or stands beside the figure', { worn: yes('Is there one'), looks: text('For a painter who draws it alone, standing upright on the lower end of its handle: shape, material, colours, what is at its top. Empty if there is none'), tall: number('Its length in metres'), made_of: one('What most of it is made of', 'cloth', 'leather', 'metal'), grip: number('How far up the hand holds it, 0 at its lower end, 1 at its top') }),
  materials: materials(),
  held: { type: 'array', items: { type: 'string' }, description: 'Everything else that isn\'t part of the body or worn close, and that no answer above holds: further weapons and bags, capes, jewellery that dangles, animals, magic effects. Each in a few words' },
  role: one('What it mostly does', ...Object.keys(MOVES))
})

// a machine: plates and joints have to read as hard and closed, and nothing may shine beyond its own edge, or the outline can't be cut out
const MACHINE = 'It is a machine of hard metal: flat plates with straight crisp edges and clear steps between them, round parts truly round. Dark joints between the plates are closed and solid, no gap to see through. No smoke, no sparks, no light rays.'

// armour on somebody: a painter who isn't told makes soft lumps of it
const ARMOUR = 'The armour is hard: smooth plates of one thickness with straight crisp rims and clear steps where one lies over the next, round parts truly round, no dents that change the outline. Between the plates it is closed, dark and solid, no gap to see through.'

const light = (hex, else_) => { const m = /^#?([0-9a-f]{6})$/i.exec(hex ?? ''); return m ? [0, 2, 4].map(i => { const x = parseInt(m[1].slice(i, i + 2), 16) / 255; return +(x <= .04045 ? x / 12.92 : ((x + .055) / 1.055) ** 2.4).toFixed(3) }) : else_ }
const within = (x, low, high, else_) => Number.isFinite(x) ? +Math.min(high, Math.max(low, x)).toFixed(3) : else_
const sentence = t => { const s = String(t ?? '').trim(); return s && !/[.!]$/.test(s) ? s + '.' : s }

/** From answers to files: { brief, wear, gear, eyes, moves, left_out }. Asks nobody and touches nothing. */
export function written(a, { sha, line }) {
  const changed = [], near = (name, x, low, high, else_) => { const v = within(x, low, high, else_); if (!Number.isFinite(x)) changed.push(`${name}: ${JSON.stringify(x)} is no number, so it gets ${v ?? 'what fits its height'}`); else if (Math.abs(v - x) > .001) changed.push(`${name}: ${x} is beyond what can be made, ${low} to ${+high.toFixed(2)}, so it gets ${v}`); return v }, lit = (name, hex, else_) => { if (!light(hex)) changed.push(`${name}: "${hex ?? ''}" is no colour like #a0b0c0, so it gets a usual one`); return light(hex, else_) }
  const tall = near('tall', a.tall, .4, 4, 1.75), size = tall / 2, his = a.his ?? 'its', HIS = his.toUpperCase(), he = { his: 'he', her: 'she', its: 'it' }[his], HE = he.toUpperCase(), long = a.hair.kind == 'long' && !a.helm && !a.machine, robe = a.robe.worn && !!a.robe.looks, machine = !!a.machine, armour = !!a.armour && !machine, winged = ['bat', 'feathers'].includes(a.wings), person = ['human', 'dwarf'].includes(a.kind) && !machine, helm = machine || !!a.helm, hat = !helm && a.hat.worn && !!a.hat.looks, globe = a.globe.worn, back = a.back.worn && !!a.back.looks, tool = a.tool.worn && !!a.tool.looks, plain = t => t.trim().replace(/[.\s]+$/, ''), ears = a.ears == 'none' ? '' : ' Both ears free.', bare = a.barefoot && a.arms != 'own', thick = near('thick_arms', a.thick_arms, .6, 1.6, 1), claws = a.claws > .5 ? near('claws', a.claws, 1, 15, 0) : 0, hide = a.hide || claws > 0, fingers = Math.round(near('fingers', a.fingers, 1, 8, 4)); if (Number.isFinite(a.fingers) && a.fingers >= 1 && a.fingers <= 8 && fingers != a.fingers) changed.push(`fingers: ${a.fingers} is no whole number, so it gets ${fingers}`)
  const off = [robe && `${HIS} LOOSE OUTER ROBE IS TAKEN OFF and nowhere in the picture, neck and arms are free of it.`, hat && `THE HAT IS TAKEN OFF and nowhere in the picture.`, globe && `THE GLASS GLOBE AND ITS COLLAR ARE TAKEN OFF and nowhere in the picture: no glass, no water, no bubbles, the head stands free in the air.`,
    long ? `ALL THE HAIR OF ${HIS} HEAD IS TAKEN OFF${robe || hat ? ' TOO' : ''}: ${he} is completely bald, a smooth bare skull in ${his} own skin colour${ears && ', both ears free'}. Brows and beard stay, lying close to the skin.` : (hat || globe) && `On the head: ${sentence(a.hair.under_hat)}${ears}`,
    back && `WHAT ${HE} CARRIES ON ${HIS} BACK IS TAKEN OFF, with all its hoses and straps: the back is free.`, tool && 'The tool is gone, both hands are empty.',
    winged && `ITS WINGS ARE TAKEN OFF and nowhere in the picture: the back is closed.`, a.held.length ? `Also taken off and nowhere in the picture: ${a.held.join('; ')}.` : 'Nothing in the hands, no props.'].filter(Boolean).join(' ')
  const brief = {
    identity: a.identity, line, tall, kilos: near('kilos', a.kilos, 3, 2000, undefined), ...(a.kind != 'other' && { kind: a.kind }), ...(machine && { machine: true }), ...(armour && { armour: true }), ...(winged && { wings: a.wings }), ...(helm && { spin: `--straight --unturned --no-eyes${machine ? ' --plates' : ''}` }), hand_percent: HAND[a.hand] ?? 11, arms: a.arms == 'own' ? 'own' : a.arms + (Math.abs(thick - 1) >= .1 ? ` broad=${thick}` : '') + (hide || machine ? ' skin' : '') + (machine ? ' metal=1' : '') + (claws ? ` claws=${claws}` : ''), figure: 'the sole character',
    references: { master: 'source/master.png', master_sha256: sha },
    sheets: { who: a.who, sides: sentence(a.body) + (machine ? ` ${MACHINE}` : armour ? ` ${ARMOUR}` : ''), off, head: `${sentence(a.head)} ${long || hat || globe || helm ? '' : sentence(a.hair.under_hat)}${machine ? `Its lamps, visor and eye lights are hard flat glass set into the shell, painted in their own colours, without any glow around them. ${MACHINE}` : helm ? 'The helmet stays on in every view. No eyes show anywhere: where the openings for them are, it is closed, dark and solid.' : ''} The whole ${helm ? '' : 'bare '}neck, cut off straight and level at its bottom, no shoulders, no clothes.`.replace(/ +/g, ' '),
      ...((a.arms == 'own' || hide) && { hand: `${sentence(a.hand_looks)} With a third of the ${a.gloved ? 'forearm in the same glove or gauntlet' : 'bare forearm'}.`, ...(fingers != 4 && { fingers }) }), ...(bare ? { feet: 'bare' } : { foot: sentence(a.foot) }), ...(a.ears == 'wide' && !helm && { ears: 'wide' }), ...(helm && { magenta: false }), ...(robe && { flats: { robe: a.robe.looks.replace(/[.\s]+$/, '') } }), ...((hat || back || tool) && { pieces: { ...(hat && { hat: `${plain(a.hat.looks)}, level, closed at the top, seen from exactly the height of its lower rim.` }),
        ...(back && { pack: `What ${he} carries on ${his} back, by itself, standing upright, its front view the way ${he} faces, so that in the front view one sees only the flat side that lies against ${his} back, and in the straight back view what others see behind ${his} back: ${plain(a.back.looks)}. No straps and no loose hoses.` }),
        ...(tool && { tool: `By itself, standing exactly upright on the lower end of its handle: ${plain(a.tool.looks)}. In the front view its broad side shows.` }) } }) },
    written_by: 'studio/bloodlathe/skill/scripts/brief.mjs, from the picture and the line, see answers.json' }
  const lock = (name, x, else_) => +(near(name, x, .2, 4, else_) * tall / 8).toFixed(3), wear = {}
  if (robe) wear.robe = { front: 'robe-front.png', back: 'robe-back.png', sleeve: SLEEVE[a.robe.sleeves] ?? .88, floor: near('robe.hem_above_floor', a.robe.hem_above_floor, .02, tall * .55, .02), open: OPEN[a.robe.open].map(x => +(x * size).toFixed(3)), neck: +(.17 * size / 2).toFixed(3), collar: COLLAR[a.robe.collar].map(x => +(x * size).toFixed(3)), lining: lit('robe.lining', a.robe.lining, [.03, .006, .045]) }
  if (long) { const pair = [lock('hair.shortest', a.hair.shortest, 1), lock('hair.longest', a.hair.longest, 2)].sort((x, y) => x - y); wear.hair = { many: 400, long: pair, wide: +(.04 * size).toFixed(3), wild: near('hair.wild', a.hair.wild, 0, 1, .2), curl: near('hair.curl', a.hair.curl, 0, 1, .4), colour: lit('hair.colour', a.hair.colour, [.3, .25, .2]) } }
  const fit = globe || back || tool ? { globe: globe ? [{ water: lit('globe.water', a.globe.water, [.03, .4, .38]), full: Math.min(.95, near('globe.full', a.globe.full, 0, 1, .93)) }] : [], hoses: globe && back ? Math.round(near('back.hoses', a.back.hoses, 0, 2, 0)) : 0,
    things: [back && { name: 'pack', tall: near('back.tall', a.back.tall, .05, tall * 1.2, .5), on: 'back', made_of: a.back.made_of, triangles: 2500, dots: 1024 }, tool && { name: 'tool', tall: near('tool.tall', a.tool.tall, .05, tall * 1.5, 1), on: 'hand', made_of: a.tool.made_of, grip: near('tool.grip', a.tool.grip, .05, .95, .5), ...(a.role == 'gun' && { aims: true }), triangles: 2000, dots: 512 }].filter(Boolean) } : null
  const sees = !helm && a.eyes, iris = sees ? lit('eyes.iris', a.eyes.iris, [.16, .08, .03]) : light(a.eyes.iris, [.16, .08, .03])
  return { brief, fit, changed, wear: Object.keys(wear).length ? wear : null, gear: hat ? { pieces: [{ name: 'hat', kind: 'hat', on: 'Head', made_of: a.hat.stiff, rough: a.hat.stiff == 'metal' ? .4 : .9, triangles: 8000, dots: 1024, paint: { picture: 'source/hat.png' } }] } : null,
    eyes: { iris, white: person ? dim(light(a.eyes.white, [.40, .35, .31])) : light(a.eyes.white, [.78, .75, .68]), iris_size: a.eyes.pupil == 'none' ? 14 : IRIS[a.eyes.size] ?? 23, pupil_size: a.eyes.pupil == 'none' ? 0 : person ? 7.5 : 8.5, red: within(a.eyes.red, 0, 1, .2), slit: a.eyes.pupil == 'slit', ...(person && { wide: .42, high: .34 }) }, moves: [...EVERYDAY, ...(MOVES[a.role] ?? [])], left_out: a.held }
}

const mine = process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href
if (mine) {
  const stop = t => { console.error(t); process.exit(1) }, words = process.argv.slice(2); if (words.includes('--ask')) { console.log(JSON.stringify(QUESTIONS, null, 1)); process.exit() }
  const k = words.indexOf('--answers'), from = k < 0 ? null : words[k + 1], [folder, picture, line] = words.filter((w, i) => k < 0 || i != k && i != k + 1)
  if (!folder || !picture || !line) stop('brief.mjs FOLDER PICTURE.png "one line" [--answers FILE] | brief.mjs --ask')
  if (existsSync(join(folder, 'brief.json'))) stop(`${folder} has a brief already. Take another name, or remove it first`)
  if (!existsSync(picture) || readFileSync(picture).subarray(1, 4).toString() != 'PNG') stop('The picture has to be a PNG. On a Mac: sips -s format png IN --out OUT.png')
  let a; const began = Date.now()
  if (from) a = JSON.parse(readFileSync(from, 'utf8')); else {
    const { answer, findCodex } = await import('../../../../tools/art/chatgpt.mjs')
    a = await answer({ codex: findCodex() ?? stop("Neither the ChatGPT app nor codex is on this computer. Somebody who sees the picture can fill in the answers: --ask, then --answers FILE"), images: [picture, SHEET], schema: { ...QUESTIONS, properties: { ...QUESTIONS.properties, skeleton: question(named('')) } },
      prompt: `The first attached picture shows a figure for a game. The second one shows every skeleton we have, for the question about it. Its owner says about it: "${line}". Look closely and answer every question of the form. We build a 3D figure from your answers: the words go straight into orders to a painter who sees the same picture, so write plain, exact English about what is there. LEFT and RIGHT are always the figure's own. Where the picture hides something, choose what fits best. The owner's line wins over the picture.` })
  }
  const missing = QUESTIONS.required.filter(q => a[q] == null && !['wings', 'skeleton', 'armour', 'materials'].includes(q)); if (missing.length) stop('Without an answer: ' + missing.join(', '))
  let bones, stuffs; try { bones = picked(a.skeleton, ''); stuffs = taken(a.materials, from) } catch (e) { stop(e.message) }
  const w = written(a, { sha: createHash('sha256').update(readFileSync(picture)).digest('hex'), line }), put = (f, x) => writeFileSync(join(folder, f), (typeof x == 'string' ? x : JSON.stringify(x, null, 2)) + '\n')
  mkdirSync(join(folder, 'source'), { recursive: true }); copyFileSync(picture, join(folder, 'source/master.png'))
  put('answers.json', a); put('source/eyes.json', w.eyes); put('moves.txt', held(w.moves).join('\n')); if (w.wear) put('source/wear.json', w.wear); if (w.gear) put('gear.json', w.gear); if (w.fit) put('source/fit.json', w.fit); put('brief.json', w.brief); if (stuffs) lay(folder, stuffs)
  console.log(`${folder}: the brief is written, ${from ? 'from ' + from : Math.round((Date.now() - began) / 1000) + ' s'}`); if (bones) console.log(bones); tell_changed(w.changed, folder); if (w.left_out.length) console.log(`Left out, we can't make these yet: ${w.left_out.join('; ')}`)
}
