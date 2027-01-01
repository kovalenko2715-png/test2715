// node --test studio/bloodlathe/skill/scripts/brief.test.mjs
import test from 'node:test'; import assert from 'node:assert/strict'; import { spawnSync } from 'node:child_process'; import { mkdtempSync, readFileSync, rmSync, writeFileSync, existsSync } from 'node:fs'; import { tmpdir } from 'node:os'; import { join } from 'node:path'
import { held, written, QUESTIONS } from './brief.mjs'

const plain = { who: 'the smith', identity: 'A smith.', his: 'her', arms: 'woman', thick_arms: 1.05, hide: false, gloved: false, helm: false, machine: false, claws: 0, fingers: 4, hand_looks: 'A hand', globe: { worn: false, full: 0, water: '' }, back: { worn: false, looks: '', tall: 0, made_of: 'metal', hoses: 0 }, tool: { worn: false, looks: '', tall: 0, made_of: 'metal', grip: 0 }, hand: 'person', kind: 'human', tall: 1.7, kilos: 80, body: 'Broad', head: 'Round', ears: 'usual', eyes: { iris: '#ffffff', white: '#000000', size: 'normal', pupil: 'round', red: 0 }, barefoot: false, foot: 'A boot', hair: { kind: 'close', under_hat: 'Short and red', shortest: .1, longest: .2, wild: 0, curl: 0, colour: '#ff0000' }, robe: { worn: false, looks: '', open: 'shut', collar: 'none', sleeves: 'wrist', hem_above_floor: 0, lining: '' }, hat: { worn: false, looks: '', stiff: 'cloth' }, held: [], role: 'villager' }
const of = more => written({ ...structuredClone(plain), ...more }, { sha: 'x', line: 'a smith' })

test('somebody plain needs neither cloth nor pieces of her own', () => {
  const w = of({}); assert.equal(w.wear, null); assert.equal(w.gear, null); assert.equal(w.brief.arms, 'woman'); assert.equal(w.brief.sheets.foot, 'A boot.'); assert.deepEqual(w.eyes.iris, [1, 1, 1]); assert.match(w.brief.sheets.head, /Short and red/)
})
test('robe, long hair, bare feet and a thing in the hand', () => {
  const w = of({ tall: 2, thick_arms: .65, barefoot: true, held: ['a staff'], hair: { ...plain.hair, kind: 'long', shortest: 2, longest: 1 }, robe: { ...plain.robe, worn: true, looks: 'Blue velvet.', sleeves: 'elbow', open: 'wide', collar: 'tall' } })
  assert.equal(w.wear.robe.sleeve, .5); assert.deepEqual(w.wear.robe.open, [.08, .2]); assert.ok(w.wear.hair.long[0] < w.wear.hair.long[1]); assert.equal(w.brief.sheets.feet, 'bare'); assert.equal(w.brief.sheets.foot, undefined); assert.equal(w.brief.arms, 'woman broad=0.65'); assert.match(w.brief.sheets.off, /ROBE IS TAKEN OFF.*HAIR.*a staff/s); assert.deepEqual(w.left_out, ['a staff'])
})
test('a hat becomes a piece that measures itself', () => {
  const w = of({ hat: { worn: true, looks: 'Straw', stiff: 'cloth' } }); assert.equal(w.gear.pieces[0].kind, 'hat'); assert.match(w.brief.sheets.pieces.hat, /^Straw, level/); assert.match(w.brief.sheets.off, /On the head: Short and red\. Both ears free\./)
})
test('a fish with a globe on his head, a tank on his back and a wrench', () => {
  const w = of({ arms: 'man', thick_arms: 1.25, hide: true, claws: 3.5, fingers: 3, ears: 'none', globe: { worn: true, full: 2, water: '#2faaa8' }, back: { worn: true, looks: 'A brass tank.', tall: .7, made_of: 'metal', hoses: 2 }, tool: { worn: true, looks: 'A red wrench', tall: 1.2, made_of: 'metal', grip: .5 } })
  assert.equal(w.brief.arms, 'man broad=1.25 skin claws=3.5'); assert.equal(w.brief.sheets.fingers, 3); assert.equal(w.gear, null); assert.equal(w.fit.globe[0].full, .95); assert.equal(w.fit.hoses, 2); assert.deepEqual(w.fit.things.map(t => [t.name, t.on, t.tall]), [['pack', 'back', .7], ['tool', 'hand', 1.2]])
  assert.deepEqual(Object.keys(w.brief.sheets.pieces), ['pack', 'tool']); assert.doesNotMatch(JSON.stringify(w.brief), /ears? free|undefined/); assert.match(w.brief.sheets.off, /GLASS GLOBE.*BACK IS TAKEN OFF.*hands are empty/s); assert.equal(of({}).fit, null)
})
test('a closed helm is the head itself, and has no eyes', () => {
  const w = of({ helm: true, hide: true, gloved: true, ears: 'none', hat: { worn: true, looks: 'The helm', stiff: 'metal' }, hair: { ...plain.hair, kind: 'long' } })
  assert.match(w.brief.spin, /--no-eyes/); assert.equal(w.brief.sheets.magenta, false); assert.equal(w.gear, null); assert.equal(w.wear, null); assert.match(w.brief.sheets.head, /helmet stays on/); assert.match(w.brief.sheets.hand, /forearm in the same glove/); assert.doesNotMatch(w.brief.sheets.off, /HAT IS TAKEN OFF|bald/); assert.equal(of({}).brief.spin, undefined)
})
test('a machine has a closed head with its own lamps, and hard plates', () => {
  const w = of({ machine: true, hair: { ...plain.hair, kind: 'long' }, role: 'gun' })
  assert.match(w.brief.spin, /--no-eyes/); assert.equal(w.brief.sheets.magenta, false); assert.equal(w.wear, null); assert.match(w.brief.spin, /--plates/); assert.equal(w.brief.machine, true); assert.match(w.brief.arms, / skin metal=1$/); assert.match(w.brief.sheets.sides, /flat plates/); assert.match(w.brief.sheets.head, /lamps/); assert.doesNotMatch(w.brief.sheets.head, /No eyes show/); assert.ok(w.moves.includes('Pistol_Shoot')); assert.doesNotMatch(of({}).brief.sheets.sides, /machine/)
})
test('nonsense numbers are kept in bounds', () => {
  const w = of({ tall: 90, thick_arms: 9, kilos: NaN }); assert.equal(w.brief.tall, 4); assert.equal(w.brief.arms, 'woman broad=1.6'); assert.equal(w.brief.kilos, undefined)
})
test('every question of the form says what it asks, and every one must be answered', () => {
  for (const [k, q] of Object.entries(QUESTIONS.properties)) assert.ok(q.description, k); assert.deepEqual(QUESTIONS.required, Object.keys(QUESTIONS.properties))
})
test('the shell script of figure.sh reads the right line, and no brief is written over', t => {
  const d = mkdtempSync(join(tmpdir(), 'brief-')); t.after(() => rmSync(d, { recursive: true, force: true })); const f = join(d, 'one'); writeFileSync(join(d, 'a.json'), JSON.stringify({ ...plain, barefoot: true })); writeFileSync(join(d, 'p.png'), Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))
  const go = () => spawnSync(process.execPath, ['studio/bloodlathe/skill/scripts/brief.mjs', f, join(d, 'p.png'), 'a smith', '--answers', join(d, 'a.json')], { encoding: 'utf8' })
  assert.equal(go().status, 0); assert.ok(existsSync(join(f, 'source/eyes.json')))
  // figure.sh takes a line with two spaces in front for a setting of the figure, so those inside "sheets" need four
  const brief = readFileSync(join(f, 'brief.json'), 'utf8'); assert.match(brief, /^ {4}"feet": "bare"/m); assert.doesNotMatch(brief, /^ {2}"feet"/m); assert.equal(go().status, 1)
})
test('a move the library lacks gives way to the nearest it has, or goes', () => {
  assert.deepEqual(held(['Idle_Loop', 'Walk_Fwd_Loop', 'Bow_Shoot'], new Set(['Idle_Loop', 'Walk_Loop'])), ['Idle_Loop', 'Walk_Loop'])
})

test('a person gets real lids and a dull white, a creature keeps its eyes as they are drawn', () => {
  const eyes = { iris: '#ffffff', white: '#ffffff', size: 'normal', pupil: 'round', red: 0 }
  const man = of({ kind: 'human', eyes }).eyes; assert.deepEqual([man.wide, man.high, man.iris_size], [.42, .34, 23]); assert.deepEqual(man.white, [.42, .42, .42])
  const beast = of({ kind: 'goblin-big', eyes }).eyes; assert.equal(beast.wide, undefined); assert.equal(beast.high, undefined); assert.deepEqual(beast.white, [1, 1, 1])
})
test('armour is ordered as hard plates, and a machine is no armour', () => {
  const w = of({ armour: true }); assert.equal(w.brief.armour, true); assert.match(w.brief.sheets.sides, /armour is hard/); assert.equal(of({}).brief.armour, undefined)
  const m = of({ armour: true, machine: true }); assert.equal(m.brief.armour, undefined); assert.doesNotMatch(m.brief.sheets.sides, /armour is hard/)
})

test('what is beyond what can be made is said, and only that', () => {
  assert.deepEqual(of({}).changed, []); assert.deepEqual(of({ globe: { worn: true, full: 1, water: '#2faaa8' } }).changed, [])
  const w = of({ tall: 6, fingers: 3.4, kilos: 'heavy', eyes: { ...plain.eyes, iris: 'green' } }); assert.equal(w.brief.tall, 4); assert.match(w.changed.join('\n'), /tall: 6 is beyond what can be made, 0\.4 to 4, so it gets 4/); assert.match(w.changed.join('\n'), /fingers: 3\.4 is no whole number, so it gets 3/); assert.match(w.changed.join('\n'), /kilos: "heavy" is no number/); assert.match(w.changed.join('\n'), /eyes\.iris: "green" is no colour/); assert.equal(w.changed.length, 4) })
