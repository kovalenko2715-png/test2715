// node --test studio/bloodlathe/skill/scripts/materials.test.mjs
import test from 'node:test'; import assert from 'node:assert/strict'; import { spawnSync } from 'node:child_process'; import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'; import { tmpdir } from 'node:os'; import { join } from 'node:path'
import { PLACES, STUFFS, chosen, question, taken } from './materials.mjs'

const steel = { name: 'the breastplate', made_of: 'bare metal', colour: '#77787A', on: ['chest'], shine: 'shiny' }
test('the question knows the same stuffs and places as the tool that lays them on', () => {
  const told = readFileSync('studio/bloodlathe/stuff/told.blood', 'utf8'), grain = readFileSync('studio/bloodlathe/stuff/grain.blood', 'utf8')
  assert.deepEqual([...told.matchAll(/Stuff \{ name: "([^"]+)"/g)].map(m => m[1]), STUFFS)
  assert.deepEqual([...told.match(/PLACES: \[str; \d+\] = \[([^\]]+)\]/)[1].matchAll(/"([^"]+)"/g)].map(m => m[1]), PLACES)
  for (const s of STUFFS) if (s != 'glass' && s != 'wet') assert.ok(grain.includes(`"${s}" => Grain`), s)
  assert.deepEqual(question().items.required, Object.keys(question().items.properties))
})
test('entries are taken as they are, and what was left out is filled in', () => {
  assert.deepEqual(chosen([steel]).materials, [{ ...steel, colour: '#77787a' }])
  assert.deepEqual(chosen([{ made_of: 'skin', colour: '#b57a58' }]).materials, [{ name: 'skin', made_of: 'skin', colour: '#b57a58', on: ['all'], shine: 'usual' }])
  assert.deepEqual(chosen([{ ...steel, on: [] }]).materials[0].on, ['all']); assert.equal(chosen([]), undefined); assert.equal(chosen(undefined), undefined)
})
test('what nobody could lay on is refused, and says which entry it is', () => {
  for (const [bad, why] of [[{ made_of: 'rubber' }, /entry 1 \(the breastplate\): made_of is one of skin.*"rubber"/], [{ colour: 'grey' }, /#rrggbb/], [{ on: ['elbow'] }, /"elbow"/], [{ on: 'chest' }, /list of places/]]) assert.throws(() => chosen([{ ...steel, ...bad }]), why)
  assert.throws(() => chosen({}), /list/); assert.throws(() => taken(['wood'], 'answers.json')); assert.equal(taken(['wood'], null), undefined)
})
test('a file is taken into the folder, and a wrong one leaves what was there', t => {
  const d = mkdtempSync(join(tmpdir(), 'stuff-')), f = join(d, 'a.json'); t.after(() => rmSync(d, { recursive: true, force: true }))
  const go = a => { writeFileSync(f, JSON.stringify(a)); return spawnSync(process.execPath, ['studio/bloodlathe/skill/scripts/materials.mjs', d, f], { encoding: 'utf8' }) }
  assert.equal(go({ materials: [{ ...steel, made_of: 'tin' }] }).status, 1); assert.ok(!existsSync(join(d, 'materials.json')))
  assert.equal(go({ materials: [steel] }).status, 0); const was = readFileSync(join(d, 'materials.json'), 'utf8'); assert.equal(go({ materials: [] }).status, 1); assert.equal(readFileSync(join(d, 'materials.json'), 'utf8'), was)
  assert.match(spawnSync(process.execPath, ['studio/bloodlathe/skill/scripts/materials.mjs', '--ask'], { encoding: 'utf8' }).stdout, /bare metal/)
})
