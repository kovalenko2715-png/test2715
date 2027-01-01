// The one door to a picture maker. We send words, and pictures to go by; a picture comes back. Headless Codex (ChatGPT Images) is how this project generates images.
//   node tools/art/image.mjs "WORDS" --out FILE.png [--ref PICTURE]... [--aspect 3:2] [--transparent] [--maker chatgpt|google] [--size 2K] [--dry]
// One call, one picture. It never overwrites: a taken name becomes FILE-2.png. The words stay beside it, as FILE.words.txt. How to word one: docs/drawings.md
//   chatgpt   the ChatGPT app on this Mac, on the owner's plan. No key. The plan's allowance is small, so few and good ones. About 1536 x 1024
//   google    Nano Banana 3. Costs the owner money, so it sends nothing without --paid, which stands for their yes: 1K $0.034, 2K $0.05, 4K $0.11, 8K $0.34 for one picture (Google's price page, read 27 December 2026: aistudio.google.com/docs/pricing).
//             The key: a line GEMINI_API_KEY=... in .env.local at the top of this repository, which git skips. Its pictures carry an unseen mark, SynthID. At most 14 pictures to go by
//             Tried on 27 December 2026: Google took the key and the address, then refused, because the credits were used up. No picture has come from it yet
//   --orders  alone: today's orders from every worktree, numbered. They are written down in out/picture-orders.tsv of the main folder
//   --dry     shows what would be sent, and sends nothing
import { spawnSync } from 'node:child_process'; import { appendFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'; import { dirname, extname, join, resolve } from 'node:path'; import { fileURLToPath } from 'node:url'; import { parseArgs } from 'node:util';
import { findCodex, hasAlpha, isPicture, order, paint } from './chatgpt.mjs';
const TYPES = { '.png': 'image/png', '.jpg': 'image/jpeg', '.jpeg': 'image/jpeg', '.webp': 'image/webp' }, SIZES = ['1K', '2K', '4K', '8K'], stop = t => { console.error(t); process.exit(1) };
const { values: o, positionals: [words] } = parseArgs({ allowPositionals: true, options: { out: { type: 'string' }, ref: { type: 'string', multiple: true, default: [] }, aspect: { type: 'string' }, transparent: { type: 'boolean', default: false }, maker: { type: 'string', default: 'chatgpt' }, size: { type: 'string', default: '2K' }, dry: { type: 'boolean', default: false }, paid: { type: 'boolean', default: false }, orders: { type: 'boolean', default: false } } });
const main = dirname(spawnSync('git', ['rev-parse', '--path-format=absolute', '--git-common-dir'], { cwd: dirname(fileURLToPath(import.meta.url)), encoding: 'utf8' }).stdout.trim()), book = join(main, 'out/picture-orders.tsv');
const day = d => new Date(d).toLocaleDateString('sv'), lines = () => existsSync(book) ? readFileSync(book, 'utf8').split('\n').filter(l => l && day(l.split('\t')[0]) == day(Date.now())) : [];
if (o.orders) { const all = lines(), sent = all.filter(l => l.split('\t')[1] == 'sent'); console.log(`${sent.length} ordered today, ${all.filter(l => l.split('\t')[1] == 'came').length} came`); for (const l of all) console.log(l.replace(main + '/', '')); process.exit() }
const note = (what, more) => { try { mkdirSync(dirname(book), { recursive: true }); appendFileSync(book, [new Date().toISOString(), what, o.maker, resolve(o.out), more.replace(/\s+/g, ' ').slice(0, 160)].join('\t') + '\n') } catch { /* the book must never cost a picture */ } };
if (!words || !o.out || extname(o.out) != '.png') stop('node tools/art/image.mjs "WORDS" --out FILE.png ...   more at the top of this file');
if (!['chatgpt', 'google'].includes(o.maker)) stop('--maker chatgpt or google'); if (!SIZES.includes(o.size)) stop('--size ' + SIZES.join(', '));
for (const f of o.ref) if (!existsSync(f) || !TYPES[extname(f).toLowerCase()]) stop(`${f}: not there, or no PNG, JPEG or WebP`); if (o.ref.length > 14) stop('At most 14 pictures to go by');

const key = () => { const f = join(dirname(fileURLToPath(import.meta.url)), '../../.env.local'); try { process.loadEnvFile(f) } catch { } return process.env.GEMINI_API_KEY || stop('No key yet. The owner puts the line GEMINI_API_KEY=... into .env.local at the top of the repository') };
const body = () => ({ model: 'gemini-nano-banana-3', input: [{ type: 'text', text: words }, ...o.ref.map(f => ({ type: 'image', mime_type: TYPES[extname(f).toLowerCase()], data: readFileSync(f).toString('base64') }))], response_format: { type: 'image', mime_type: 'image/png', image_size: o.size, background: o.transparent ? 'transparent' : 'opaque', ...(o.aspect && { aspect_ratio: o.aspect }) } });
async function google() {
  const k = key(), r = await fetch('https://generativelanguage.googleapis.com/v1beta/interactions', { method: 'POST', headers: { 'Content-Type': 'application/json', 'x-goog-api-key': k, 'Api-Revision': '2026-05-20' }, body: JSON.stringify(body()), signal: AbortSignal.timeout(300_000) }), j = await r.json().catch(() => ({}));
  if (!r.ok) throw new Error(`Google said ${r.status}: ${String(j.error?.message ?? 'nothing more').replaceAll(k, '[key]')}`);
  const all = [j.output_image, ...(j.steps ?? []).filter(s => s.type == 'model_output').flatMap(s => s.content ?? [])].filter(Boolean), p = all.find(c => c.data);
  if (!p) throw new Error('No picture came back. ' + all.map(c => c.text).filter(Boolean).join(' ').slice(0, 300)); return Buffer.from(p.data, 'base64');
}
if (o.dry) { console.log(o.maker == 'google' ? JSON.stringify(body(), (k, v) => k == 'data' ? `(${v.length} letters)` : v, 1) : order({ prompt: words, images: o.ref, ...o })); process.exit() }
if (o.maker == 'google' && !o.paid) stop('This costs the owner money. Ask first, then add --paid');
const codex = o.maker == 'chatgpt' && (findCodex() ?? stop("Neither the ChatGPT app nor codex is on this computer"));
note('sent', words); console.error(`Order ${lines().filter(l => l.split('\t')[1] == 'sent').length} of today is out`);
try {
  const bytes = o.maker == 'google' ? await google() : await paint({ codex, prompt: words, images: o.ref, aspect: o.aspect, transparent: o.transparent }); if (!isPicture(bytes)) throw new Error('What came back is no picture');
  const base = resolve(o.out).slice(0, -4); mkdirSync(dirname(base), { recursive: true }); let to = base; for (let n = 2; existsSync(to + '.png'); n++) to = `${base}-${n}`;
  writeFileSync(to + '.png', bytes, { flag: 'wx' }); writeFileSync(to + '.words.txt', `${words}\n${o.ref.map(f => `\nWent along: ${f}`).join('')}\nMaker: ${o.maker}\n`);
  note('came', to + '.png'); console.log(`${to}.png${o.transparent && !hasAlpha(bytes) ? '   (no transparent background came back)' : ''}`);
} catch (e) { note('failed', e.message); stop(e.message) }
