#!/usr/bin/env node
// The brief of a fast one: a model to test with, from a line of words and ONE drawing (./bloodlathe fast). Nobody is asked anything and no picture is needed first.
//   node studio/bloodlathe/skill/scripts/fast.mjs FOLDER "who it is" [PICTURE.png] [tall=1.8] [kilos=80] [arms=man|woman] [moves=sword] [face]
// The words go into the order as they are, so the more they say about build, clothes and colours, the better. PICTURE: it is drawn after that one instead of being thought up.
// Into FOLDER: brief.json with "fast", moves.txt, and source/master.png if there is a picture. sheets.mjs then orders the body alone, and figure.sh shapes everything from it, head and all.
// face: the head is drawn too, large and with sockets, for one whose face is seen. A second drawing, and about a minute and a half more. The same words again change nothing, other ones are refused: they would want another drawing.
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'; import { createHash } from 'node:crypto'; import { basename, join } from 'node:path'; import { pathToFileURL } from 'node:url'; import { EVERYDAY, MOVES, held } from './brief.mjs'

const HERS = /\b(woman|girl|lady|queen|princess|priestess|witch|sorceress|huntress|mother|grandmother|she|her)\b/i
// its own colour would be taken for the blue backdrop. Green then, for skin and leather are too near to orange: an old miller in a blue apron lost her face and both arms to it
const BLUE = /\b(blue|violet|purple|indigo|navy|azure|cobalt|teal|turquoise|lapis|sapphire)\b/i, GREEN = /\b(green|emerald|olive|moss|jade|lime)\b/i
const KNOWN = { tall: /^\d+(\.\d+)?$/, kilos: /^\d+(\.\d+)?$/, arms: /^(man|woman)$/, moves: new RegExp(`^(${Object.keys(MOVES).join('|')})$`) }

// what can be made
const LIMITS = { tall: [.4, 4], kilos: [3, 2000] }, kept = (k, x) => Math.min(LIMITS[k][1], Math.max(LIMITS[k][0], +x))
/** From a line of words to files: { brief, moves }. Touches nothing. sha: of the picture, if there is one. */
export function fast(line, { tall = 1.8, kilos, arms, moves, face } = {}, sha) {
  const who = line.trim().replace(/[.\s]+$/, '')
  return {
    brief: { identity: who + '.', line: who, fast: true, tall: kept('tall', tall), ...(kilos && { kilos: kept('kilos', kilos) }), hand_percent: 11, arms: arms ?? (HERS.test(who) ? 'woman' : 'man'), figure: 'the sole character',
      ...(sha && { references: { master: 'source/master.png', master_sha256: sha } }),
      sheets: { ...(BLUE.test(who) && { backdrop: GREEN.test(who) ? 'orange #d06a10' : 'green #00a03c' }), who, off: 'Everything worn lies CLOSE to the body: no cape, no cloak, no loose robe, no wide hat, nothing on the back, and hair lies close to the skull. Exactly two arms and two legs. Nothing in the hands, no weapons, no props.', ...(face && { head: 'The whole neck, bare or in what it wears, cut off straight and level at its bottom, no shoulders. A closed helmet stays on in every view, and then no eyes show anywhere.' }) },
      written_by: 'studio/bloodlathe/skill/scripts/fast.mjs, from the line alone' },
    moves: [...EVERYDAY, 'Sprint_Loop', 'Jump_Start', 'Jump_Loop', 'Jump_Land', ...(MOVES[moves] ?? [])] }
}

/** The words behind the line: { picture, tall, kilos, arms, moves, face }. Throws at one it doesn't know. */
export function told(words) {
  const out = {}
  for (const w of words) { const [, k, v] = /^(\w+)=(.*)$/.exec(w) ?? []; if (!k && /\.png$/i.test(w) && !out.picture) out.picture = w; else if (w == 'face') out.face = true; else if (KNOWN[k]?.test(v)) out[k] = v; else throw new Error(`PICTURE.png, face, tall=1.8, kilos=80, arms=man|woman or moves=${Object.keys(MOVES).join('|')}, not ${w}`) }
  return out
}

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const stop = t => { console.error(t); process.exit(1) }, [folder, line, ...words] = process.argv.slice(2)
  if (!folder || !line?.trim()) stop('fast.mjs FOLDER "who it is" [PICTURE.png] [tall=1.8] [kilos=80] [arms=man|woman] [moves=sword] [face]')
  let t; try { t = told(words) } catch (e) { stop(e.message) }
  const asked = words.map(x => x == t.picture ? basename(x) : x).join(' ')
  if (existsSync(join(folder, 'brief.json'))) {
    const was = JSON.parse(readFileSync(join(folder, 'brief.json'), 'utf8')), name = basename(folder); if (!was.fast) stop(`${name} is there already, and not a fast one. Take another name`)
    if (was.line != fast(line).brief.line || was.asked != asked) stop(`${name} is there already, from other words. Take another name, or build it again: ./bloodlathe build ${name}`)
    process.exit(0)
  }
  if (t.picture && (!existsSync(t.picture) || readFileSync(t.picture).subarray(1, 4).toString() != 'PNG')) stop('The picture has to be a PNG. On a Mac: sips -s format png IN --out OUT.png')
  const w = fast(line, t, t.picture && createHash('sha256').update(readFileSync(t.picture)).digest('hex')), put = (f, x) => writeFileSync(join(folder, f), (typeof x == 'string' ? x : JSON.stringify(x, null, 2)) + '\n')
  mkdirSync(join(folder, 'source'), { recursive: true }); if (t.picture) copyFileSync(t.picture, join(folder, 'source/master.png'))
  for (const k in LIMITS) if (t[k] && w.brief[k] != +t[k]) console.log(`CHANGED: ${k}=${t[k]} is beyond what can be made, ${LIMITS[k].join(' to ')}, so it gets ${w.brief[k]}`)
  put('moves.txt', held(w.moves).join('\n')); put('brief.json', { ...w.brief, asked })
}
