#!/usr/bin/env node
// What came of the last build, in one place that people and programs can both read: out/figure/NAME/result.json, or out/beast, out/prop.
// A command ends with 0 as soon as there is a model, also one with faults, because a model with a fault is worth more than none. So whether it is a good one stands here.
//   result.mjs begin FOLDER                                   a build begins: what stood there no longer holds
//   result.mjs note NAME FOLDER CODE LOG COMMAND [PIECES]     a command is over, with CODE. PIECES is the code of the step that cuts the pieces. Writes result.json and tells it
//   result.mjs tell NAME FOLDER [--json]                      tells it again. Ends with 0 good, 1 no model, 2 faults or no bones, 3 its pieces aren't right, 4 nothing is known
//   result.mjs next NAME FOLDER                               what ./bloodlathe next has to say about it, and nothing if there is nothing. Ends with 1 if there is no use in looking further
//   result.mjs warn NAME FOLDER                               one line before something is made from a model with faults
import { existsSync, readFileSync, readdirSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs'; import { join } from 'node:path'; import { pathToFileURL } from 'node:url'
import { DONE } from './steps.mjs'

// how a check says that something isn't good, in every tool there is
const BAD = [/NOT GOOD/, /^WRONG\b/, /^\s+not right: /, /^no jaw: /, /^too heavy: /, /^its feet drag in its attacks/, /kg: falls after/, /^once more without the drawing of the head/, /^couldn't find /]
const plain = s => s.replace(/\s+NOT GOOD\b/, ' NOT GOOD').replace(/^WRONG\s+/, '').replace(/^\s*not right: /, '').trim()

/// The log of a command, taken apart: which steps it went through, and what each said that isn't good.
export function read(log) {
  const steps = [], faults = [], lasts = { '': [] }; let step = ''
  for (const line of log.split('\n')) {
    const begins = /^([a-z]+) \.\.\. /.exec(line); if (begins && DONE[begins[1]]) { step = begins[1]; if (!steps.includes(step)) steps.push(step); lasts[step] = []; continue }
    if (!line.trim()) continue
    lasts[step].push(line.trim())
    if (BAD.some(b => b.test(line)) && !faults.some(f => f.step == step && f.says == plain(line))) faults.push({ step, says: plain(line) })
  }
  return { steps, faults, step, last: s => lasts[s]?.slice(-5) ?? [] }
}

// what to do about it: the first that fits. `sheet` is a drawing that may have to be made again
const ADVICE = [
  [/no piece called eye-|no empty eye socket/, n => `An eye wasn't found. Look at studio/creatures/${n}/source/, the drawing with the head: BOTH eyes have to be empty openings of flat magenta #FF00FF, in the front view and each in its own side view. If one isn't: ./bloodlathe orders ${n} head`],
  [/couldn't find (a whole arm|an arm|the place where an arm|a pair of legs|a place where the legs|skin at the crotch|a head|two legs|four legs|a back)/, (n, k) => `Its bones need a body whose limbs can be told apart. Look at body-beside.png and at source/body.png: ${/arm/.test(k) ? 'both arms stretched out, free of the body, and not very short' : /head/.test(k) ? 'the head clear of everything else' : 'the legs apart, with air between them'}. If the drawing isn't like that: ./bloodlathe orders ${n} body. If it is, another drawing won't help: a body like this is more than it can do yet. Tell the user`],
  [/arms are too short for ready-made hands/, n => `Nothing has to be done: it moves. For hands with fingers that bend, its arms have to be drawn longer: ./bloodlathe orders ${n} body`],
  [/is broken, or no ordinary PNG|picture is (broken|of a kind)|is too large, with/, n => `Save that picture again as an ordinary PNG: the one of that name in studio/creatures/${n}/source/`],
  [/can't read or write .*\.png/, n => `A drawing is missing: ./bloodlathe orders ${n}`],
  [/^no jaw: /, n => `It won't bite. If it should, its mouth has to stand clearly open in the left profile: look at that drawing, and order it again only if it doesn't. If it shouldn't bite, take "jaws" out of studio/creatures/${n}/brief.json`],
  [/too heavy: /, () => 'It works, but it costs a game more than it should: fewer segments, legs or things on its back make it lighter'],
  [/sides don't fit one shape/, n => `Only if it looks wrong in the model: ./bloodlathe orders ${n} and the name of that drawing, then build again`],
  [/without the drawing of the head/, n => `The drawing of the head didn't fit, so it has the head of its body. Look at studio/creatures/${n}/source/head.png`],
  [/lowest|slide|in the floor|feet drag|loop closes|falls|mm of |walk: /, () => 'This is in how it moves. No new drawing mends it, and building again gives the same: tell the user, and look at that move in the stage. docs/movement.md says what can be set'] ]
const PIECES = 'The model itself can be used. Only when something blows it up it may look wrong: tell the user'
const advice = (name, says) => { const a = ADVICE.find(([p]) => p.test(says)); return a && a[1](name, says) }
const age = f => existsSync(f) ? statSync(f).mtimeMs : 0

/// The result of a command. `before` is the one from the command before: what a step said that wasn't done again still holds.
export function result({ name, folder, code, log, command, pieces, before, when = new Date().toISOString() }) {
  const r = read(log), model = join(folder, name + '.glb'), there = (code == 0 || code == 2) && existsSync(model), anew = r.steps.some(s => s == 'spin' || s == 'prop')
  const kept = anew || !before ? [] : (before.faults ?? []).filter(f => !r.steps.includes(f.step)), faults = [...kept, ...r.faults]
  const bones = there && readFileSync(model).includes('"skins"'), prop = r.steps.includes('prop') || before?.prop === true, cut = join(folder, name + '-pieces.glb')
  const body = r.steps.filter(s => s != 'explode').at(-1) ?? ''
  // it ended with a remark, but none of the lines is one we know
  if (there && (code == 2) && !r.faults.length) faults.push({ step: body, says: 'a check said no: see the log' })
  if (pieces && !faults.some(f => f.step == 'explode')) faults.push({ step: 'explode', says: r.last('explode').at(-1) ?? 'there are no pieces' })
  const known = [...new Set([...(anew ? [] : before?.steps ?? []), ...r.steps])], status = !there ? 'no-model' : !prop && !bones ? 'no-bones' : pieces ? 'unfinished' : faults.length ? 'faults' : known.some(s => s == 'spin' || s == 'prop') ? 'good' : 'unknown'
  // without bones the pieces are no news: what matters is why there are none
  const why = there && (bones || prop) || !there && (code == 0 || code == 2) ? null : { step: body, says: r.last(body) }, left = why ? faults.filter(f => f.step != 'explode') : faults
  const todo = [...new Set([...(why?.says ?? []).map(s => advice(name, s)), ...left.map(f => f.step == 'explode' ? PIECES : advice(name, f.says))].filter(Boolean))]
  return { name, status, command, exit: !there ? code : pieces ? 3 : 0, model: there ? model : null, earlier_model: !there && existsSync(model) ? model : null, pieces: !pieces && existsSync(cut) && age(cut) >= age(model) ? cut : null, ...(prop && { prop }), steps: known, ...(why && { stopped: why }), faults: left, todo, when }
}
const STEP = s => DONE[s] ? `${s} (${DONE[s][0].toLowerCase() + DONE[s].slice(1)})` : 'its start'
const few = (l, most) => l.length > most ? [...l.slice(0, most), `and ${l.length - most} more: ./bloodlathe result NAME --json`] : l
/// In words. The first line says it all.
export function told(r, log) {
  const n = r.faults.length, faults = few(r.faults.map(f => `  ${f.step || 'start'}: ${f.says}`), 8).map(l => l.replace('NAME', r.name)), todo = r.todo.length ? ['What to do:', ...r.todo.map(t => '  ' + t)] : []
  const head = { good: 'RESULT: good. No check found a fault. Whether it looks right, only your eyes can say',
    unknown: 'RESULT: not known. What was just done is fine, but the model is from before results were kept. Build it again to have it checked',
    faults: `RESULT: faults. There is a model, and the checks found ${n} ${n == 1 ? 'thing' : 'things'} wrong with it. Show it to the user all the same, and say what is wrong:`,
    unfinished: `RESULT: unfinished. There is a model, but the pieces it comes apart into aren't right:`,
    'no-bones': 'RESULT: no bones. There is a painted figure that can\'t move. Tell the user:',
    'no-model': !r.stopped ? 'RESULT: no model yet. Those steps alone don\'t make one' : `RESULT: no model. It stopped at ${STEP(r.stopped?.step)}:` }[r.status]
  return [head, ...(r.stopped ? r.stopped.says.map(s => '  ' + s) : []), ...faults.filter(f => !r.stopped?.says.some(s => f.endsWith(': ' + s))), ...todo, ...(r.stopped ? [`All it said: ${log}`] : []), ...(r.earlier_model ? [`${r.earlier_model} is from an earlier build, not from this one`] : [])].join('\n')
}

/// The result that lies there, or nothing if none does or the model has been changed past it. `stale`: something in the character's folder is newer.
export function lying(name, folder, root = '.') {
  const f = join(folder, 'result.json'); if (!existsSync(f)) return null
  const r = JSON.parse(readFileSync(f, 'utf8')); if (r.model && age(r.model) > age(f)) return null
  const newest = d => existsSync(d) ? Math.max(0, ...readdirSync(d, { withFileTypes: true }).map(e => e.isDirectory() ? newest(join(d, e.name)) : ['character.json', 'materials.json'].includes(e.name) ? 0 : age(join(d, e.name)))) : 0
  return { ...r, stale: newest(join(root, 'studio/creatures', name)) > age(f) }
}
export const CODES = { good: 0, 'no-model': 1, faults: 2, 'no-bones': 2, unfinished: 3, unknown: 4 }

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const [what, ...a] = process.argv.slice(2)
  if (what == 'begin') { const f = join(a[0], 'result.json'), old = join(a[0], 'result-before.json'); rmSync(old, { force: true }); if (existsSync(f)) renameSync(f, old); process.exit() }
  const [name, folder] = a, log = `out/steps/${name}.log`
  if (what == 'note') {
    const old = join(folder, 'result-before.json'), before = existsSync(old) ? JSON.parse(readFileSync(old, 'utf8')) : null
    const r = result({ name, folder, code: +a[2], log: existsSync(a[3]) ? readFileSync(a[3], 'utf8') : '', command: a[4], pieces: +(a[5] ?? 0), before })
    if (existsSync(folder)) { writeFileSync(join(folder, 'result.json'), JSON.stringify(r, null, 2) + '\n'); rmSync(old, { force: true }) }
    console.log(told(r, a[3])); process.exit()
  }
  const r = lying(name, folder)
  if (what == 'tell') {
    if (!r) { console.log(a[2] == '--json' ? JSON.stringify({ name, status: 'unknown' }) : `RESULT: not known. Nothing is recorded about ${name}: it was never built, was broken off, or was built before results were kept. ./bloodlathe next ${name}`); process.exit(4) }
    console.log(a[2] == '--json' ? JSON.stringify(r, null, 2) : told(r, log) + (r.stale ? `\nIts drawings or settings have changed since. Build it again: ./bloodlathe build ${name}` : '')); process.exit(CODES[r.status])
  }
  if (what == 'next') {
    if (!r || r.stale || ['good', 'unknown'].includes(r.status) || r.status == 'no-model' && !r.stopped) process.exit()
    console.log(told(r, log)); if (r.status == 'no-model' && r.stopped) { console.log(`When that is mended: ./bloodlathe build ${name}. Without a change it will stop there again`); process.exit(1) }
    process.exit()
  }
  if (what == 'warn') { if (r && !['good', 'unknown'].includes(r.status)) console.log(`Mind: this model has faults that will be in this too. ./bloodlathe result ${name} says which`); process.exit() }
  console.error('result.mjs begin, note, tell, next or warn'); process.exit(1)
}
