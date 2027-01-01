#!/usr/bin/env node
// Has the photographs that `close photo` made of the painted body drawn again in fine detail. On the eight-side sheet a man is only 2 dots to the centimetre: that is why cloth, hide and metal are blurred.
//   node studio/bloodlathe/skill/scripts/close.mjs FOLDER [NAME...] [--dry]      from the root of the repo. FOLDER: studio/creatures/NAME, with brief.json and close/*-photo.png
// Without --dry on a Mac with the ChatGPT app; with it only the words, for any other image maker. The drawings come beside their photographs: close/front.png.
// A person has six more from nearer, chest-photo.png and so on, once `close closer` took them.
// Front and back first: the others go by them, and each close-up by its finished neighbours. What is there is not ordered again. brief.sheets.fine: a sentence more for these orders, such as where a pattern sits.
import { existsSync, readFileSync } from 'node:fs'; import { spawn } from 'node:child_process'; import { basename, join, resolve } from 'node:path'; import { pathToFileURL } from 'node:url'; import { steps } from './steps.mjs'
const inside = 'Work ONLY inside the Bloodlathe folder, never in a folder beside it, and save every result there.'
const flat = 'Completely even flat light, no cast shadows, no dark underside, no gloss, no rim light. No perspective. Flat plain blue backdrop #1f3fd0.', stay = 'The outlines lie EXACTLY where they are: same size, same place, same pose, every edge against the blue exactly over the old one. Do not move, shrink, enlarge, turn, tidy or complete any shape, and leave blue what is blue, the round hole of a missing arm too. What the frame cuts off stays cut off.'
const soft = `The first attached picture is a flat photograph of the paint of a 3D model on plain blue. Some of its paint is blurred, smeared, streaked or broken into flakes. Draw the same picture again with ALL of it crisp. ${stay} Every seam, strap, buckle, muscle, wound, scale and stain stays in exactly the same spot. What is blurred, streaked, flaky or in dark patches becomes real material that carries on from the clear parts beside it in one continuous surface: single threads, stitches, scales, pores, scratches and fine folds. The other attached pictures show the same creature and its materials. Same colours and same brightness as in the photograph. ${flat} No ink outlines, no text, nothing new.`
const hard = `The first attached picture is a flat photograph of the paint of a 3D model of a machine on plain blue. It is far too coarse: blurred, smeared, wavy, broken into flakes. Draw the same picture again in razor-sharp fine detail. ${stay} Inside the outline every plate, hatch, louvre, hose, ram, bolt and scratch stays in the same spot, but becomes hard and engineered: what is wavy or melted turns into flat plates with straight chamfered edges and visible thickness, thin shut lines, small bolts, crisp louvres, round rams, ribbed hoses, fine scratches, bare metal along the edges, soot and oil in the corners. Smears, flakes and patches become plates or machinery that carry on from the clear parts beside them. The other attached pictures show the same machine and its materials. Same colours and same brightness as in the photograph. ${flat} No text, no numbers, no emblems, nothing new.`
// somebody in armour: neither all cloth nor a machine
const plate = `The first attached picture is a flat photograph of the paint of a 3D model of somebody in armour on plain blue. Its paint is too coarse: blurred, smeared, streaked or broken into flakes. Draw the same picture again with ALL of it razor-sharp. ${stay} Every plate, rim, rivet, strap, buckle, emblem, wound and stain stays in exactly the same spot. The armour becomes hard plates of one thickness with crisp bevelled rims, thin dark gaps where one plate lies over the next, small round rivets, fine scratches, dirt in the corners, and rust, pits or chipped paint only where the photograph has them. Edges are worn dull and unevenly, a little here and nothing there: never a bright, even or dashed line along a rim, which looks like stitching. What is cloth, leather, fur, skin, scales, shell, horn or bone in the photograph becomes that: single threads, stitches, grain, pores, folds, growth ridges, moss. Never the texture of cloth or pebbled leather on a plate, and never plates or rivets on shell, horn or hide. Smears, flakes and patches become the material that lies round them. The other attached pictures show the same figure and its materials. Same colours and same brightness as in the photograph. ${flat} No ink outlines, no text, nothing new.`
const from = { front: 'straight in front', back: 'straight behind', left: 'its own left side, it faces the left edge', right: 'its own right side, it faces the right edge' }
const arm = 'cut off at the shoulder and the hand, in four rows: from the front, from straight above, from behind, from straight below. Bands, seams and folds run right round it in one piece, where now a line of flakes runs along its middle'
const sides = (what, aspect, wide = aspect) => Object.fromEntries(Object.entries(from).map(([n, w]) => [n, [/left|right/.test(n) ? wide : aspect, `${what} seen from ${w}`]]))
/// Which pictures a body has: whole for one without a sheet of its own for its head, such as most machines, beast for a trunk on four legs, animal for one drawn whole, else a person's.
export const kindOf = (brief, head) => brief.sheets?.beast ? 'beast' : brief.animal ? 'animal' : brief.chain ? 'chain' : head ? 'person' : 'whole'
export const LIST = {
  person: { ...sides('two pictures side by side, left the upper half without the arms, right the lower half,', '3:2'), 'arm-left': ['2:3', `its stretched-out left arm, ${arm}`], 'arm-right': ['2:3', `its stretched-out right arm, ${arm}`] },
  beast: sides('only the trunk and the four legs of it, without necks, heads and tail,', '1:1', '3:2'),
  animal: sides('the whole standing animal from nose to tail,', '1:1', '3:2'),
  whole: { ...sides('the whole standing figure without its arms, which are cut off beside the shoulders,', '2:3'),
    above: ['3:2', 'the whole figure with its arms stretched out, seen from straight above, its front towards the lower edge. Nobody ever drew its top, so most of the middle is meaningless patches in wrong colours: keep the outline, and put there what such a figure carries on top, for a machine armour plates, cooling louvres, hatches, hoses and dark machinery in the gaps, in the colours of the other pictures, meeting what lies round it'],
    arms: ['2:3', 'only its two stretched-out arms, cut off beside the shoulders, in three rows of two, the left arm in the left column and the right arm in the right one: from the front, from behind, from straight below. Bands and seams run right round in one piece'] } }
/// A person from nearer still, once the six of LIST are laid on: its shape, its words, and the finished drawings it has to meet.
export const NEARER = {
  chest: ['3:2', 'a close-up of the chest from straight in front, from the neck to the waist, the arms cut off beside the shoulders', ['front']],
  'upper-back': ['3:2', 'a close-up of the upper back from straight behind, from the neck to the waist, the arms cut off beside the shoulders', ['back']],
  belt: ['3:2', 'a close-up from straight in front, from the waist to the thighs', ['chest', 'front']],
  seat: ['3:2', 'a close-up from straight behind, from the waist to the thighs', ['upper-back', 'back']],
  knees: ['3:2', 'a close-up of both legs from straight in front, from the thighs to the shins', ['belt', 'front']],
  shoulders: ['3:2', 'a close-up of both shoulders from straight above, the front of the figure towards the lower edge, the head taken off: the round hole of the neck stays plain blue. Nobody ever drew the top of these shoulders, so in the middle of each lie blurred bands: carry on there what lies before and behind them', ['chest', 'upper-back']] }
/// The order of one picture: its shape, its words, the pictures to attach, the photograph first.
export function order(brief, folder, kind, n) {
  const s = brief.sheets, [aspect, what, beside] = LIST[kind][n] ?? NEARER[n], f = m => join(folder, 'close', m + '.png'), first = n == 'front' || n == 'back'
  const words = `${brief.machine || kind == 'whole' && s.magenta === false ? hard : brief.armour ? plate : soft} It shows ${s.who}: ${what}. ${brief.identity} ${s.fine ?? ''}`.trim()
  return { aspect, words, refs: [f(n + '-photo'), ...(beside ?? (first ? [] : ['front', 'back'])).map(f), join(folder, brief.references.master)] }
}

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const stop = t => { console.error(t); process.exit(1) }, words = process.argv.slice(2), dry = words.includes('--dry'), [folder, ...asked] = words.filter(w => w != '--dry'); if (!folder) stop('close.mjs FOLDER [NAME...] [--dry]')
  const brief = JSON.parse(readFileSync(join(folder, 'brief.json'), 'utf8')), kind = kindOf(brief, existsSync(join(folder, 'source/head.png'))), file = n => join(folder, 'close', n + '.png')
  if (words.includes('--kind')) { console.log(kind); process.exit() }
  if (!LIST[kind]) stop('Each piece of such a body has a sheet of its own already')
  const all = Object.keys({ ...LIST[kind], ...(kind == 'person' && NEARER) }).filter(n => existsSync(file(n + '-photo')) && !existsSync(file(n)) && (!asked.length || asked.includes(n))), under_way = {}
  const one = n => under_way[n] ??= (async () => {
    const o = order(brief, folder, kind, n); if (dry) { console.log(`== ${n} ${o.aspect}  ${o.refs.join(' ')}\n${o.words}\n`); return 0 }
    for (const m of all) if (m != n && o.refs.includes(file(m))) await one(m)
    const missing = o.refs.find(r => !existsSync(r)); if (missing) { console.error(`${n}: ${missing} has to come first`); return 1 }
    const c = await new Promise(done => spawn('node', ['tools/art/image.mjs', `${inside} ${o.words} ${inside}`, '--maker', 'chatgpt', '--aspect', o.aspect, '--out', file(n), ...o.refs.flatMap(r => ['--ref', r])], { stdio: ['ignore', 'ignore', 'inherit'] }).on('close', done))
    console.log(`${n}: ${c ? 'did not come' : 'drawn again'}`); steps(basename(resolve(folder))).say(c ? `The fine drawing ${n} did not come` : `Drawn again in fine detail: ${n}`, c ? [] : [resolve(file(n))]); return c ?? 1
  })()
  process.exitCode = (await Promise.all(all.map(one))).some(Boolean) ? 1 : 0
}
