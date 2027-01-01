import assert from 'node:assert/strict'; import { test } from 'node:test'; import { LIST, NEARER, kindOf, order } from './close.mjs'
const brief = { identity: 'A captain in a red coat.', references: { master: 'source/master.png' }, sheets: { who: 'the captain' } }
test('which pictures a body has', () => { assert.equal(kindOf(brief, true), 'person'); assert.equal(kindOf(brief, false), 'whole'); assert.equal(kindOf({ sheets: { beast: {} } }, true), 'beast'); assert.equal(kindOf({ chain: 'many=4' }, false), 'chain'); assert.equal(Object.keys(LIST.person).length, 6); assert.equal(Object.keys(LIST.beast).length, 4) })
test('front and back go by the photograph and the master, the others by them too', () => {
  assert.deepEqual(order(brief, 'c', 'person', 'front').refs, ['c/close/front-photo.png', 'c/source/master.png'])
  assert.deepEqual(order(brief, 'c', 'person', 'left').refs, ['c/close/left-photo.png', 'c/close/front.png', 'c/close/back.png', 'c/source/master.png']) })
test('a machine is asked for plates, a person for cloth', () => { assert.match(order({ ...brief, machine: true }, 'c', 'person', 'back').words, /flat plates/); assert.match(order(brief, 'c', 'person', 'back').words, /single threads.*the captain/s) })
test('somebody in armour is asked for plates, and for cloth only where there is cloth', () => { const w = order({ ...brief, armour: true }, 'c', 'person', 'front').words; assert.match(w, /hard plates.*Never the texture of cloth or pebbled leather on a plate/s); assert.match(w, /worn dull and unevenly.*shell, horn/s); assert.doesNotMatch(w, /bare metal along the edges/); assert.doesNotMatch(w, /3D model of a machine/) })
test('a close-up goes by its finished neighbours, and none waits for itself', () => {
  assert.deepEqual(order(brief, 'c', 'person', 'belt').refs, ['c/close/belt-photo.png', 'c/close/chest.png', 'c/close/front.png', 'c/source/master.png'])
  const done = Object.keys(LIST.person); for (const [n, [, , beside]] of Object.entries(NEARER)) { for (const b of beside) assert.ok(done.includes(b), `${n} waits for ${b}`); done.push(n) } })
