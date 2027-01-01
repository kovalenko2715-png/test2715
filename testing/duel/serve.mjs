// Shows a folder in the browser, to this computer only: node testing/duel/serve.mjs FOLDER [PORT]
import { createServer } from 'node:http'; import { readFileSync } from 'node:fs'; import { extname, join, normalize } from 'node:path';
const KINDS = { '.html': 'text/html; charset=utf-8', '.mjs': 'text/javascript', '.json': 'application/json' };
export const serve = (folder, port = 4190) => new Promise(done => { const s = createServer((q, a) => { try { const p = normalize(decodeURIComponent(q.url.split('?')[0])), b = readFileSync(join(folder, p == '/' ? 'index.html' : p)); a.writeHead(200, { 'content-type': KINDS[extname(p)] ?? (p == '/' ? KINDS['.html'] : 'application/octet-stream'), 'cache-control': 'no-store' }); a.end(b) } catch { a.writeHead(404); a.end() } }).listen(port, '127.0.0.1', () => done(s)) });
if (process.argv[1]?.endsWith('serve.mjs')) { const s = await serve(process.argv[2], +(process.argv[3] ?? 4190)); console.log(`http://localhost:${s.address().port}`) }
