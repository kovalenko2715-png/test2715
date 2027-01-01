#!/usr/bin/env node
// Every step of a build, told as it happens, so that whoever runs it can show each one to the user instead of only the end.
//   steps.mjs begin NAME PID                      a command begins. The same PID again (make goes on into build) goes on with the same list
//   steps.mjs say NAME "what happened" [PICTURE...]
//   steps.mjs at NAME STEP                       a step of figure.sh and its like begins: prints it, and notes it for whoever watches
//   steps.mjs built NAME STEP SINCE FOLDER        a step of figure.sh and its like is done: tells it, with the pictures it left in FOLDER since that second
//   steps.mjs end NAME CODE [MODEL.glb "where to see it"]      only the first end of a run counts
//   steps.mjs watch NAME [SECONDS]                waits for the next step, prints it with its pictures and comes back. What it has told once it doesn't tell again
// The list lies in out/steps/NAME.jsonl. Without a command under way nothing is written, so the scripts can also be run alone.
import { appendFileSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs'; import { dirname, join, resolve } from 'node:path'; import { fileURLToPath, pathToFileURL } from 'node:url'
const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '../../../..')
export const DONE = { spin: 'Shaping the body from the drawings', close: 'Laying on the fine drawings', dress: 'Painting neck, tail and back', light: 'Slimming it for a game', stand: 'Giving it bones', arms: 'Giving it arms and hands', move: 'Teaching it to move', wear: 'Sewing on cloth and hair', fit: 'Putting on what it carries', join: 'Joining the parts, with bones', check: 'Trying its moves', wings: 'Giving it wings', fourarms: 'Giving it four arms', prop: 'Building it from its pieces', materials: 'Giving metal, cloth, leather and skin each their own shine', explode: 'Cutting it into the pieces it comes apart into' }
const rest = ms => new Promise(ok => setTimeout(ok, ms))
const alive = pid => { try { process.kill(pid, 0); return true } catch (e) { return e.code == 'EPERM' } }

/// The list of steps of one character. `root` is the folder that holds out/.
export function steps(name, root = ROOT) {
  const file = join(root, 'out/steps', name + '.jsonl'), told = join(root, 'out/steps', name + '.told')
  const read = () => existsSync(file) ? readFileSync(file, 'utf8').split('\n').filter(Boolean).map(l => JSON.parse(l)) : []
  const put = o => appendFileSync(file, JSON.stringify(o) + '\n')
  // whoever watches may not see the processes of the command, in a sandbox or a container, or see another one under its number. So its sign of life counts, if it gives one
  const beat = join(root, 'out/steps', name + '.alive'), lives = all => all.length > 0 && !ended(all) && (existsSync(beat) ? Date.now() - statSync(beat).mtimeMs < 20000 : alive(all[0].pid))
  const at_work = all => { const now = all.findLast(o => o.at || o.built); if (!now?.at) return ''; const s = Math.round((Date.now() - now.when) / 1000); return ` at ${now.at}${DONE[now.at] ? ` (${DONE[now.at][0].toLowerCase() + DONE[now.at].slice(1)})` : ''}, for ${s < 90 ? s + ' s' : Math.floor(s / 60) + ' min ' + s % 60 + ' s'}` }
  const ended = all => all.some(o => 'end' in o), going = all => all.length > 0 && !ended(all) && alive(all[0].pid)
  const me = {
    begin(pid) { const all = read(); if (going(all) && all[0].pid == pid) return; mkdirSync(dirname(file), { recursive: true }); writeFileSync(file, JSON.stringify({ pid }) + '\n'); writeFileSync(told, '1') },
    say(say, pictures = [], more = {}) { if (going(read())) put({ say, pictures: pictures.map(p => resolve(root, p)), ...more }) },
    // `since` counts whole seconds, so what the step before left in that same second is taken out by its own time
    built(step, since, folder) { const before = read().findLast(o => o.built)?.built ?? 0; me.say(`${DONE[step] ?? step}: done`, seen(join(root, folder), Math.max(since * 1000, before)), { built: Date.now() }) },
    at(step) { if (going(read())) put({ at: step, when: Date.now() }) },
    end(code, model, see) { if (going(read())) put({ end: code, model: model && resolve(root, model), see }) },
    /// What to print now, or nothing if nothing is new.
    news() {
      const all = read(), from = existsSync(told) ? +readFileSync(told, 'utf8') : 1, fresh = all.slice(from); if (fresh.every(o => o.at)) return null
      writeFileSync(told, String(all.length)); const last = fresh.find(o => 'end' in o), happened = fresh.filter(o => o.say), shots = happened.some(o => o.pictures.length), out = []
      for (const o of happened) out.push(o.say, ...o.pictures.map(p => '  ' + p))
      if (happened.length) out.push('', shots ? 'NOW, before anything else: look at each picture above and show it to the user in a message, the picture itself and not its path, with a line on what you see.' : 'NOW, before anything else: tell the user this in a line.')
      if (!last) out.push(`Then wait for the next step: ./bloodlathe watch ${name}`)
      else if (last.model) out.push(`${happened.length ? '\nThen: t' : 'T'}he model is finished: ${last.model}`, ...(last.see ? [last.see] : []), 'Give the user the model and the address, with a picture of it from that page if you can take one. That was the last step.')
      else out.push(last.end ? `It ended without a model, with code ${last.end}. ${last.see ? 'Tell the user why:\n' + last.see : 'The last lines of the command say why. Tell the user.'}` : 'It ended here and needs something from you. The last lines of the command say what.')
      return out.join('\n')
    },
    async watch(seconds = 100, grace = 10) {
      // begun in the same breath as the command itself? Then that one's list may still be the old one
      if (!lives(read())) await rest(Math.min(1500, grace * 150))
      const from = Date.now(); let quiet = 0
      for (;;) {
        const busy = lives(read()), news = me.news(); if (news) return news
        const waited = (Date.now() - from) / 1000, all = read()
        // a computer that just woke up needs a moment for its next sign of life
        if (!busy && all.length && !ended(all) && existsSync(beat) && quiet++ < 14) { await rest(500); continue }
        if (!busy && all.length && !ended(all)) return `It stopped without a word: the command is no longer running. See its output, tell the user, and run it again: it goes on where it stopped.`
        if (!busy && waited >= grace) return `Nothing is being made for ${name} just now, and you have seen every step. What it needs: ./bloodlathe next ${name}`
        if (waited >= seconds) return `Still at work${at_work(all)}. Nothing new in ${Math.round(waited)} s, and that is usual. Wait on: ./bloodlathe watch ${name}`
        await rest(500)
      }
    } }
  return me
}
/// The pictures worth showing that a step left in its folder or one below: the model beside its drawing, painted, its eyes, what it carries.
function seen(folder, since) {
  const look = (d, deep) => existsSync(d) ? readdirSync(d, { withFileTypes: true }).flatMap(e => e.isDirectory() ? deep ? look(join(d, e.name), false) : [] : /(-beside|-painted|-seen|^eyes-close|^fit)\.png$/.test(e.name) && statSync(join(d, e.name)).mtimeMs >= since ? [join(d, e.name)] : []) : []
  return look(folder, true).sort()
}

if (process.argv[1] && import.meta.url == pathToFileURL(process.argv[1]).href) {
  const [what, name, ...a] = process.argv.slice(2), s = steps(name)
  if (what == 'begin') s.begin(+a[0]); else if (what == 'at') { console.log(`${a[0]} ... ${DONE[a[0]] ?? ''}`); s.at(a[0]) } else if (what == 'say') s.say(a[0], a.slice(1)); else if (what == 'built') s.built(a[0], +a[1], a[2]); else if (what == 'end') s.end(+a[0], a[1], a[2])
  else if (what == 'watch') console.log(await s.watch(a[0] ? +a[0] : undefined)); else { console.error('steps.mjs begin, say, at, built, end or watch'); process.exit(1) }
}
