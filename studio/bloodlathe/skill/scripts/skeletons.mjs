#!/usr/bin/env node
// Every skeleton we have, for whoever has to say which one comes closest to a picture. It is the first question about any creature: a skeleton that fits brings its moves along.
//   node studio/bloodlathe/skill/scripts/skeletons.mjs                          lists them. library/parts/skeletons.jpg shows them all
//   … choose PICTURE.png "what it is"      the ChatGPT app looks at both pictures and says the body to build: person, animal, fish, beast, snake, crawler, chain or prop
//   … kind FOLDER                          the body a brief was written for
// The list is library/parts/skeletons.json: name, body ("" for a person's), for what, and its moves.
import { readFileSync } from 'node:fs'; import { join } from 'node:path'; import { pathToFileURL } from 'node:url'
/// Says which answers couldn't be used as they were, and what became of them.
export const tell_changed = (changed, folder) => { if (changed.length) console.log(`CHANGED, because it can't be made as it was answered:\n${changed.map(c => '  ' + c).join('\n')}\nIf that isn't what is wanted: remove ${folder}, mend the answers and begin again, before anything is drawn`) }
export const SHEET = 'library/parts/skeletons.jpg', SKELETONS = JSON.parse(readFileSync(new URL('../../../../library/parts/skeletons.json', import.meta.url), 'utf8'))
export const named = kind => SKELETONS.filter(s => s.body == kind).map(s => s.name)
const text = SKELETONS.map(s => `${s.name}: ${s.for}`).join('. ')
/// The question every form begins with. `names`: which ones may be chosen
export const question = (names = SKELETONS.map(s => s.name)) => ({ type: 'object', additionalProperties: false, required: ['closest', 'close', 'why'],
  description: `Which of our skeletons comes closest to this one? Look at ${SHEET}, which shows them all, beside the picture. Count legs, necks and heads first, then compare how it stands, its build and what it does`, properties: {
    closest: { type: 'string', enum: names, description: text }, close: { type: 'string', enum: ['close', 'roughly', 'none'], description: 'close: same legs, stance and build. roughly: the same legs, but built differently. none: it has other limbs than any of them' }, why: { type: 'string', description: 'In one short sentence: what fits, and what does not' } } })
/// Throws if the skeleton belongs to another body than the form that was filled in, and else says what was picked.
export function picked(s, kind) {
  if (!s) return ''
  const it = SKELETONS.find(k => k.name == s.closest); if (!it) throw Error(`There is no skeleton "${s.closest}": ${SKELETONS.map(k => k.name).join(', ')}`)
  if (it.body != kind) throw Error(`The skeleton you picked, ${it.name}, belongs to another body. Answer its questions in place of these: ./bloodlathe questions${it.body && ' ' + it.body}`)
  return s.close == 'none' ? `None of our skeletons comes close. It gets the nearest, ${it.name}, so look hard at how it moves: ${s.why}` : `Skeleton: ${it.name}, ${s.close == 'close' ? 'a close fit' : 'a rough fit'}. ${s.why}`
}
export const kind_of = b => b.animal ? b.swims ? 'fish' : 'animal' : b.snake ? 'snake' : b.rigid ? 'prop' : b.chain ? /round=/.test(b.chain) ? 'crawler' : 'chain' : b.sheets?.beast ? 'beast' : 'person'

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const [what, picture, line] = process.argv.slice(2), stop = t => { console.error(t); process.exit(1) }
  if (what == 'kind') console.log(kind_of(JSON.parse(readFileSync(join(picture, 'brief.json'), 'utf8'))))
  else if (what == 'choose') {
    const { answer, findCodex } = await import('../../../../tools/art/chatgpt.mjs'), codex = findCodex() ?? stop("Neither the ChatGPT app nor codex is on this computer. Look at " + SHEET + ' yourself and name the body')
    const form = { type: 'object', additionalProperties: false, required: ['alive', 'skeleton'], properties: { alive: { type: 'boolean', description: 'false for a thing without any bones or joints that walk: a car, a ship, a house, a chest. A walking machine or a robot is true' }, skeleton: question() } }
    const a = await answer({ codex, images: [picture, SHEET], schema: form, prompt: `The first attached picture shows something for a game. Its owner says about it: "${line}". The second picture shows every skeleton we can give it, each with its name below. Do any of these come close? Pick the closest. The owner's line wins over the picture.` })
    const it = SKELETONS.find(s => s.name == a.skeleton.closest); if (a.alive) console.error(picked(a.skeleton, it.body)); console.log(a.alive ? it.body || 'person' : 'prop')
  } else if (what) stop('skeletons.mjs | skeletons.mjs choose PICTURE.png "what it is" | skeletons.mjs kind FOLDER')
  else {
    for (const s of SKELETONS) console.log(`${s.name.padEnd(17)}${(s.body || '(no BODY)').padEnd(11)}${s.for}\n${' '.repeat(28)}${s.moves}`)
    console.log(`\nThe picture of them all: ${SHEET}\nLook at it beside the picture you were given. Does one of these come close? Then use it: the second column is the BODY for ./bloodlathe questions and make.\nTell the user which one you picked and why, in a line.`)
  }
}
