// node --test studio/bloodlathe/skill/scripts/fast.test.mjs
import test from 'node:test'; import assert from 'node:assert/strict'; import { spawnSync } from 'node:child_process'; import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'; import { tmpdir } from 'node:os'; import { join } from 'node:path'
import { fast, told } from './fast.mjs'
const run = (f, ...a) => spawnSync(process.execPath, ['studio/bloodlathe/skill/scripts/' + f, ...a], { encoding: 'utf8' })

test('words alone are enough, and say whose arms and which backdrop', () => {
  const b = fast('an old woman in a blue apron.', { tall: '1.6' }).brief; assert.match(fast('a blue and green lizard').brief.sheets.backdrop, /orange/); assert.equal(b.arms, 'woman'); assert.equal(b.tall, 1.6); assert.match(b.sheets.backdrop, /green/); assert.equal(b.references, undefined); assert.equal(b.fast, true)
  const k = fast('a knight', { moves: 'sword' }); assert.equal(k.brief.arms, 'man'); assert.equal(k.brief.sheets.backdrop, undefined); assert.ok(k.moves.includes('Sword_Attack'))
})
test('a word it does not know is refused', () => {
  assert.deepEqual(told(['me.png', 'tall=2.1', 'moves=sword']), { picture: 'me.png', tall: '2.1', moves: 'sword' }); assert.throws(() => told(['size=3'])); assert.throws(() => told(['tall=high']))
})
test('one drawing is ordered, of the whole body, and it speaks of a picture only if there is one', t => {
  const d = mkdtempSync(join(tmpdir(), 'fast-')); t.after(() => rmSync(d, { recursive: true, force: true })); writeFileSync(join(d, 'p.png'), Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))
  assert.equal(run('fast.mjs', join(d, 'a'), 'a tired miller').status, 0); assert.equal(run('fast.mjs', join(d, 'a'), 'a tired miller.').status, 0); assert.equal(run('fast.mjs', join(d, 'a'), 'a merry miller').status, 1); assert.equal(run('fast.mjs', join(d, 'a'), 'a tired miller', 'tall=2').status, 1)
  const a = run('sheets.mjs', join(d, 'a'), 'quick', '--dry').stdout; assert.deepEqual(a.match(/^== \S+/gm), ['== body']); assert.match(a, /a tired miller/); assert.match(a, /plainly painted/); assert.doesNotMatch(a, /FF00FF/); assert.doesNotMatch(a, /attached|first picture|undefined/)
  assert.equal(run('fast.mjs', join(d, 'b'), 'a tired miller', join(d, 'p.png')).status, 0); const b = run('sheets.mjs', join(d, 'b'), 'quick', '--dry').stdout; assert.match(b, /master\.png/); assert.match(b, /attached picture/)
  assert.equal(run('fast.mjs', join(d, 'c'), 'a miller in blue').status, 0); const c = run('sheets.mjs', join(d, 'c'), 'quick', '--dry').stdout; assert.match(c, /clear green between/); assert.doesNotMatch(c, /blue between|blue backdrop/)
  // with its face: a second drawing after the first, large enough for sockets
  assert.equal(run('fast.mjs', join(d, 'e'), 'a tired miller', 'face').status, 0); const e = run('sheets.mjs', join(d, 'e'), 'quick', '--dry').stdout; assert.deepEqual(e.match(/^== \S+/gm), ['== body', '== head']); assert.match(e.split('== head')[1], /source\/body\.png[^]*FF00FF/); assert.doesNotMatch(e.split('== head')[1], /undefined|Exactly two arms|null/)
  // figure.sh reads these with two spaces in front
  assert.match(readFileSync(join(d, 'a/brief.json'), 'utf8'), /^ {2}"fast": true/m)
})
