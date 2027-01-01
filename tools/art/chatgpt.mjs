// ChatGPT Images, our picture maker: asks the helper program inside the ChatGPT app to make one picture with its own image tool.
// It runs on the owner's ChatGPT sign-in and needs no key. It costs no money by itself, but a part of the plan's allowance.
//   findCodex()                               where the program is, or null
//   signedIn(codex)                           true, false, or null when it doesn't say
//   await paint({ codex, prompt, images, aspect, transparent })     the picture's bytes
//   await answer({ codex, prompt, images, schema })     looks at the pictures and fills in a form (a JSON schema, every field required). Makes no picture
// Another place for the program: CODEX_BIN. Another model: ASTRA_MODEL.
import { spawn, spawnSync } from 'node:child_process';
import { copyFileSync, existsSync, lstatSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, realpathSync, rmSync, rmdirSync, statSync, writeFileSync } from 'node:fs';
import { freemem, tmpdir, totalmem } from 'node:os';
import { delimiter, dirname, extname, join, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';

const APP = '/Applications/ChatGPT.app/Contents/Resources/codex-cli/bin/codex'; // an older codex on PATH may lack the flags below, so the app's comes first
// Codex works INSIDE Bloodlathe, never beside it: the owner's rule, and Codex forgets it. So it starts in out/drawing of the main folder,
// may write nowhere else, hears the rule at the start and the end of every order, and is checked afterwards
const HERE = dirname(fileURLToPath(import.meta.url));
const ENGINE = realpathSync(dirname(spawnSync('git', ['rev-parse', '--path-format=absolute', '--git-common-dir'], { cwd: HERE, encoding: 'utf8' }).stdout?.trim() || join(HERE, '../../.git')));
const beside = () => new Set(readdirSync(dirname(ENGINE)));
const MINUTES = 15; // the longest a picture may take
// an API key lying about in the environment would be charged by the picture. Without it, it goes by the owner's sign-in
const env = () => { const { OPENAI_API_KEY, CODEX_API_KEY, ...rest } = process.env; return rest };

export function findCodex() {
  if (process.env.CODEX_BIN) return existsSync(process.env.CODEX_BIN) ? process.env.CODEX_BIN : null;
  return [APP, ...(process.env.PATH ?? '').split(delimiter).filter(Boolean).map((d) => join(d, 'codex'))].find((f) => existsSync(f)) ?? null;
}

export function signedIn(codex) {
  const r = spawnSync(codex, ['login', 'status'], { env: env(), encoding: 'utf8', timeout: 20_000 }), said = `${r.stdout ?? ''}${r.stderr ?? ''}`;
  return /not logged in/i.test(said) ? false : /logged in/i.test(said) ? true : null;
}

export const isPicture = (b) => b.subarray(1, 4).toString() === 'PNG' || b[0] === 0xff && b[1] === 0xd8 || b.subarray(8, 12).toString() === 'WEBP';
export const hasAlpha = (b) => b.subarray(1, 4).toString() !== 'PNG' ? null : b[25] === 6 || b[25] === 4;

// what it is told. The same words serve whoever makes the picture by hand
export const order = ({ prompt, images = [], aspect, transparent }) => [
  images.length ? `The attached pictures, in order: ${images.map((_, i) => `picture ${i + 1}`).join(', ')}. The words below call them the first, second and so on image, or the reference.` : '',
  prompt,
  `${aspect ? `Shape: ${aspect}, or the nearest your tool can do. ` : images.length ? 'Shape: the same as the first picture. ' : ''}As large and sharp as your tool can make it.${transparent ? ' A transparent background, with a real alpha channel.' : ''}`,
].filter(Boolean).join('\n\n');

// scripts that draw several people start all at once. Up to four paint at a time, two when less than 4 GB of memory is free. Measured on 28 December 2026: two at once took 750 MB
const free = () => { const said = process.platform == 'darwin' && /percentage: (\d+)%/.exec(spawnSync('memory_pressure', ['-Q'], { encoding: 'utf8' }).stdout ?? ''); return said ? totalmem() * said[1] / 100 : freemem() }; // on a Mac freemem leaves out what can be given back
const places = () => free() < 4 * 2 ** 30 ? [1, 2] : [1, 2, 3, 4];
async function turn() {
  for (;;) {
    for (const n of places()) {
      const slot = join(tmpdir(), `astra-paints-${n}`);
      try { mkdirSync(slot); writeFileSync(slot + '.pid', String(process.pid)); return () => { try { rmdirSync(slot) } catch { /* gone already */ } } } catch (e) { if (e.code !== 'EEXIST') throw e }
      try { if (statSync(slot + '.pid').mtimeMs >= statSync(slot).mtimeMs) process.kill(Number(readFileSync(slot + '.pid', 'utf8')), 0) } catch (e) { if (e.code === 'ESRCH') try { rmdirSync(slot) /* its owner was killed */ } catch { /* somebody else was quicker */ } }
      try { if (Date.now() - statSync(slot).mtimeMs > (MINUTES + 1) * 60_000) rmdirSync(slot) /* whoever had it never came back */ } catch { /* somebody else was quicker */ }
    }
    await new Promise((ok) => setTimeout(ok, 1000));
  }
}

export async function paint({ codex, prompt, images = [], aspect, transparent }) {
  const leave = await turn();
  try { return await once({ codex, prompt, images, aspect, transparent }) } finally { leave() }
}
async function once({ codex, prompt, images, aspect, transparent }) {
  const drawing = join(ENGINE, 'out/drawing'); mkdirSync(drawing, { recursive: true });
  const job = mkdtempSync(join(drawing, 'picture-')), before = beside(); // a folder of its own for each order: several run at once
  try {
    const given = images.map((f, i) => { const to = join(job, `given-${i + 1}${extname(f).toLowerCase()}`); copyFileSync(resolve(f), to); return to });
    const to = join(job, 'result.png');
    const text = `THE RULE THAT COMES FIRST: WORK ONLY INSIDE THE BLOODLATHE FOLDER, in ${job}. You are in it now. NEVER make, copy or change a file or folder anywhere else, and NEVER make a folder beside Bloodlathe.

Make one picture with your own image generation tool, never with code. If you have no such tool here, make nothing and say so.
Save it as ${to}. If your tool first keeps the picture somewhere else, copy that one picture, the one you have just made, to this path yourself, unchanged. Copying it is allowed and needs no question. Touch no other picture there.
Do not use git, do not start a server, leave no other files.

${order({ prompt, images, aspect, transparent })}

BEFORE YOU END, THE RULE AGAIN: everything you made must be INSIDE BLOODLATHE, in ${job}, and NOTHING beside it or anywhere else. List that folder. result.png must be there and not empty. If it is missing, copy it there now. Never say it is done while it is missing.`;
    const args = ['exec', '-m', process.env.ASTRA_MODEL || 'gpt-6.3-astra', '-C', job, '-s', 'workspace-write', '-c', 'sandbox_workspace_write.writable_roots=[]', '-c', 'sandbox_workspace_write.exclude_slash_tmp=true', '-c', 'sandbox_workspace_write.exclude_tmpdir_env_var=true', '--skip-git-repo-check', '--ephemeral', '--json', '-o', join(job, 'said.txt'), ...given.flatMap((f) => ['-i', f]), '--', text];
    let fault = '';
    const code = await new Promise((done) => {
      const run = spawn(codex, args, { env: env(), stdio: ['ignore', 'ignore', 'pipe'], timeout: MINUTES * 60_000 });
      run.stderr.on('data', (d) => { fault = (fault + d).slice(-400) }); run.on('error', (e) => { fault = e.message; done(1) }); run.on('close', done);
    });
    const strays = [...beside()].filter((f) => !before.has(f));
    if (strays.length) console.error(`LOOK: new beside Bloodlathe since this order began: ${strays.join(', ')}. If Codex made it, it broke the rule. Nothing was removed.`);
    const said = existsSync(join(job, 'said.txt')) ? readFileSync(join(job, 'said.txt'), 'utf8').trim().slice(0, 300) : '';
    if (!existsSync(to)) throw new Error(`No picture came back${code ? ` (the program ended with ${code ?? 'no answer in time'})` : ''}. ${said || fault || 'It said nothing. Is the allowance spent?'}`);
    if (!lstatSync(to).isFile() || !realpathSync(to).startsWith(ENGINE + sep)) throw new Error('The picture does not lie inside Bloodlathe');
    const bytes = readFileSync(to); if (!isPicture(bytes)) throw new Error('What came back is no picture');
    return bytes;
  } finally { rmSync(job, { recursive: true, force: true }) }
}

export async function answer({ codex, prompt, images = [], schema }) {
  const drawing = join(ENGINE, 'out/drawing'); mkdirSync(drawing, { recursive: true }); const job = mkdtempSync(join(drawing, 'answer-'));
  try {
    const given = images.map((f, i) => { const to = join(job, `given-${i + 1}${extname(f).toLowerCase()}`); copyFileSync(resolve(f), to); return to }), form = join(job, 'form.json'), said = join(job, 'said.json'); writeFileSync(form, JSON.stringify(schema));
    const args = ['exec', '-m', process.env.ASTRA_MODEL || 'gpt-6.3-astra', '-C', job, '-s', 'read-only', '--skip-git-repo-check', '--ephemeral', '--output-schema', form, '-o', said, ...given.flatMap((f) => ['-i', f]), '--', `${prompt}\n\nOnly look and answer. Run no program, change no file, make no picture.`];
    let fault = '';
    const code = await new Promise((done) => { const run = spawn(codex, args, { env: env(), stdio: ['ignore', 'ignore', 'pipe'], timeout: 5 * 60_000 }); run.stderr.on('data', (d) => { fault = (fault + d).slice(-400) }); run.on('error', (e) => { fault = e.message; done(1) }); run.on('close', done) });
    if (code || !existsSync(said)) throw new Error(`No answer came back. ${fault || 'It said nothing. Is the allowance spent?'}`);
    return JSON.parse(readFileSync(said, 'utf8'));
  } finally { rmSync(job, { recursive: true, force: true }) }
}
