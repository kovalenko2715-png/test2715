// Shows what Bloodlathe has made, in a browser on this computer: turn it, play its moves, knock it over.
//   node stage/show.mjs [NAME] [PAGE]     PAGE: legs.html, where it finds its own footing, in place of the stage. Leaves the stage running, prints its address and opens it. NOOPEN=1 only prints it.
// Whatever lies in out/figure/NAME/NAME.glb, out/beast/NAME/NAME.glb or out/prop/NAME/NAME.glb is there, the newest first, and earlier builds from out/kept as NAME-1, NAME-2. The stage goes away by itself after three hours without a visit.
// The rest of this folder is the stage itself, ready-made. Nothing here is sent anywhere: the server answers only this computer.
import { createServer } from 'node:http'; import { spawn } from 'node:child_process'; import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs'; import { dirname, extname, join, normalize } from 'node:path'; import { fileURLToPath } from 'node:url';
const here = dirname(fileURLToPath(import.meta.url)), root = dirname(here), FIRST = 4170, PORTS = 10, REST = 3 * 3600e3, MOVES = 'library/parts/humanoid/humanoid.moves';
const KINDS = { '.html': 'text/html; charset=utf-8', '.mjs': 'text/javascript', '.json': 'application/json', '.wasm': 'application/wasm' };
const list = d => { try { return readdirSync(join(root, d)) } catch { return [] } };
/// The file with the pieces it comes apart into, beside the model itself: studio/bloodlathe/explode.sh.
export const apart = file => file.replace(/\.glb$/, '-pieces.glb');
/// Everything built so far: { name, file, kilos, pieces }, the newest first. No pieces: none were cut, or they are of an older build.
export function made() {
  const all = [...list('out/figure').map(n => [n, `out/figure/${n}/${n}.glb`]), ...list('out/beast').map(n => [n, `out/beast/${n}/${n}.glb`]), ...list('out/prop').map(n => [n, `out/prop/${n}/${n}.glb`]), ...list('out/kept').filter(f => f.endsWith('.glb') && !f.endsWith('-pieces.glb')).map(f => [f.slice(0, -4), `out/kept/${f}`])].filter(([, f]) => existsSync(join(root, f)));
  return all.map(([name, file]) => { let kilos = 0; try { kilos = +JSON.parse(readFileSync(join(root, 'studio/creatures', file.startsWith('out/kept') ? name.replace(/-\d+$/, '') : name, 'character.json'), 'utf8')).kilos || 0 } catch {} const at = statSync(join(root, file)).mtimeMs; let pieces; try { if (statSync(join(root, apart(file))).mtimeMs >= at) pieces = apart(file) } catch {} return { name, file, kilos, at, pieces } }).sort((a, b) => b.at - a.at);
}
/// The file behind an address, or nothing: only the stage, the moves and what was built.
export function behind(path) {
  const p = normalize(decodeURIComponent(path)).replace(/^[/\\]+/, '') || 'index.html';
  if (p == MOVES || made().some(m => m.file == p || m.pieces == p)) return join(root, p);
  const f = join(here, p); return !p.startsWith('..') && KINDS[extname(p)] && existsSync(f) ? f : null;
}
const ours = async port => { try { return await (await fetch(`http://127.0.0.1:${port}/whose`, { signal: AbortSignal.timeout(700) })).text() == root } catch { return false } };

function serve() {
  let visit = Date.now(), port = FIRST; setInterval(() => { if (Date.now() - visit > REST) process.exit(0) }, 60e3);
  const s = createServer((q, a) => {
    visit = Date.now(); const path = q.url.split('?')[0], say = (kind, b) => { a.writeHead(200, { 'content-type': kind, 'content-length': Buffer.byteLength(b), 'cache-control': 'no-store' }); a.end(b) };
    try {
      if (path == '/whose') return say('text/plain', root);
      if (path == '/models.json') return say(KINDS['.json'], JSON.stringify(made()));
      const f = behind(path); if (!f) { a.writeHead(404); return a.end() }
      say(KINDS[extname(f)] ?? 'application/octet-stream', readFileSync(f));
    } catch { a.writeHead(400); a.end() }
  });
  s.on('error', e => { if (e.code == 'EADDRINUSE' && ++port < FIRST + PORTS) s.listen(port, '127.0.0.1'); else process.exit(1) }); s.listen(port, '127.0.0.1');
}

async function show(name, page = '') {
  const all = made(), one = name ? all.find(m => m.name == name) : all[0];
  if (!one) { console.error(name ? `${name} isn't built yet` : 'Nothing is built yet'); process.exit(1) }
  const running = async () => { const on = await Promise.all(Array.from({ length: PORTS }, (_, i) => ours(FIRST + i))); return on.indexOf(true) };
  let at = await running();
  if (at < 0) { spawn(process.execPath, [fileURLToPath(import.meta.url), '--serve'], { detached: true, stdio: 'ignore' }).unref(); for (let i = 0; i < 25 && at < 0; i++) { await new Promise(r => setTimeout(r, 200)); at = await running() } }
  if (at < 0) { console.log(`The stage can't run from here. To see ${one.name}, run this in a terminal of your own: ./bloodlathe ${page ? 'legs' : 'show'} ${one.name}`); return }
  const address = `http://localhost:${FIRST + at}/${page}#${one.name}`; console.log(`See it move, in Chrome, Edge or Safari: ${address}\nIf that address is gone: ./bloodlathe ${page ? 'legs' : 'show'} ${one.name}`);
  const opener = process.platform == 'darwin' ? 'open' : process.env.DISPLAY || process.env.WAYLAND_DISPLAY ? 'xdg-open' : '';
  if (opener && !process.env.NOOPEN) spawn(opener, [address], { detached: true, stdio: 'ignore' }).on('error', () => {}).unref();
}
if (process.argv[1] && fileURLToPath(import.meta.url) == process.argv[1]) process.argv[2] == '--serve' ? serve() : await show(process.argv[2], process.argv[3]);
