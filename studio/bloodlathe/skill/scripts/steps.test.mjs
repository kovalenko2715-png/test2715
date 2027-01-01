import assert from 'node:assert/strict'; import { test } from 'node:test'; import { mkdirSync, mkdtempSync, rmSync, utimesSync, writeFileSync } from 'node:fs'; import { tmpdir } from 'node:os'; import { join } from 'node:path'; import { spawnSync } from 'node:child_process'; import { steps } from './steps.mjs'
const at = t => { const root = mkdtempSync(join(tmpdir(), 'steps-')); t.after(() => rmSync(root, { recursive: true })); return [root, steps('mo', root)] }
test('each step is told once, with its picture, and the user is to see it', async t => {
  const [root, s] = at(t); s.begin(process.pid); s.say('Drawing 1 of 4 is there: body', ['a/body.png'])
  const news = await s.watch(1, 0); assert.match(news, /1 of 4/); assert.ok(news.includes(join(root, 'a/body.png'))); assert.match(news, /show it to the user/); assert.match(news, /bloodlathe watch mo/)
  assert.match(await s.watch(0, 0), /Still at work/) })
test('a watch that waits comes back as soon as something happens', async t => { const [, s] = at(t); s.begin(process.pid); setTimeout(() => s.say('head'), 200); assert.match(await s.watch(20), /^head/) })
test('a build shows only the pictures that step left', t => {
  const [root, s] = at(t), o = join(root, 'o/trunk'); mkdirSync(o, { recursive: true }); for (const f of ['body-beside.png', 'eyes-close.png', 'body.png']) writeFileSync(join(o, f), ''); utimesSync(join(o, 'eyes-close.png'), 5, 5)
  s.begin(process.pid); s.built('spin', 100, 'o'); const news = s.news(); assert.match(news, /body-beside/); assert.doesNotMatch(news, /eyes-close|body\.png/)
  utimesSync(join(o, 'body-beside.png'), 200, 200); s.built('light', 200, 'o'); assert.doesNotMatch(s.news(), /body-beside/) })
test('make that goes on into build keeps its list, a new command begins a new one', t => {
  const [, s] = at(t); s.begin(process.pid); s.say('one'); s.begin(process.pid); assert.match(s.news(), /^one/); s.end(0, 'x.glb', 'http://here'); s.end(1); const news = s.news(); assert.match(news, /finished.*x\.glb\nhttp:\/\/here/); assert.doesNotMatch(news, /watch|code 1/)
  s.begin(process.pid); s.say('two'); assert.match(s.news(), /^two/) })
test('an end without a model, and one nobody told', async t => {
  const [, s] = at(t); s.begin(process.pid); s.end(1); assert.match(s.news(), /without a model, with code 1/)
  s.begin(spawnSync('true').pid); assert.match(await s.watch(5, 0), /stopped without a word/) })
test('run alone, a script writes no list', async t => { const [, s] = at(t); s.say('x'); s.end(0); assert.match(await s.watch(1, 0), /Nothing is being made/) })
test('a step that only begins is no news', t => { const [, s] = at(t); s.begin(process.pid); s.at('light'); assert.equal(s.news(), null); s.say('light: done'); assert.match(s.news(), /^light: done/) })
test('whoever watches hears why there is no model', t => { const [, s] = at(t); s.begin(process.pid); s.end(1, '', 'RESULT: no model. It stopped at dress'); assert.match(s.news(), /without a model, with code 1.*\nRESULT: no model/) })

test('one who cannot see the process goes by its sign of life', async t => {
  const [root, s] = at(t), beat = join(root, 'out/steps/mo.alive'), gone = spawnSync('true').pid; s.begin(gone); writeFileSync(beat, ''); assert.match(await s.watch(0, 0), /Still at work/)
  // its number belongs to another one now, but its sign is long gone
  s.begin(process.pid); utimesSync(beat, 5, 5); assert.match(await s.watch(20, 0), /stopped without a word/) })
test('a long step says which one it is and how long it has been at it', async t => { const [, s] = at(t); s.begin(process.pid); s.at('light'); assert.match(await s.watch(0, 0), /Still at work at light \(slimming it for a game\), for \d s/); s.built('light', 0, 'o'); s.news(); assert.doesNotMatch(await s.watch(0, 0), /light/) })
