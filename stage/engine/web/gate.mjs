// The loading screen, the same for every game: nobody is let in before the game is ready to be played.
//   const { start, ahead, gate } = await import('.../engine/web/page.mjs');
//   gate({ files: [...], needs: () => share, opens: () => {...} }); start('NAME', root);
// It opens when all of this is true:
//   1. every one of `files` has arrived. Name all that the game can ever ask for: a file that comes later holds a picture up in the middle of play;
//   2. `needs()` answers 1: what the program itself has still to build, from 0 to 1;
//   3. the program has asked for no file and made no sound, shader, picture or way to draw for a number of pictures in a row;
//   4. pictures come evenly.
// The program asks `page.waits()`, holds its clock while that is true, and loads as fast as it can. Where something never comes to rest the gate opens after a while all the same, and says so in the console: nobody is locked out.
// The screen is the page's own `#wait`, or a plain one. A <progress> and an element with `data-say` in it are used, and made where they are missing.
const CALM = 20, EVEN = 12, PATIENCE = 4000, STUCK = 25000, MANY = 120, clock = () => Date.now(); // not performance.now: a film (tools/keep film) stops that one
const GUESS = { glb: 8e6, bin: 5e6, webp: 2e5, wav: 1e5, moves: 1.5e6 }, files = new Map(); // address: [bytes here, bytes in all]
let count = 0, up = null;

/// Whether the loading screen stands.
export const waits = () => !!up;
/// The program has made something.
export const made = () => { count++; if (globalThis.engine) engine.made = count };
/// A file's bytes as they arrive, counted for the bar. Without an answer: it won't come.
export async function arrives(at, r) {
  if (!r) { files.delete(at); return null }
  const known = +r.headers.get('content-length') || 0, f = files.get(at); if (!f || !r.body) { const b = new Uint8Array(await r.arrayBuffer()); files.set(at, [b.length, b.length]); return b }
  // a packed file says how long it is packed, so what has come may be more
  const parts = []; if (known) f[1] = known; for (const from = r.body.getReader(); ;) { const { done, value } = await from.read(); if (done) break; parts.push(value); f[0] += value.length; f[1] = Math.max(f[1], f[0]) }
  const all = new Uint8Array(f[0]); let n = 0; for (const p of parts) { all.set(p, n); n += p.length } f[1] = f[0]; return all;
}
/// How ready it is, 0 to 1, and whether to open. Apart from the page, so that it can be tested. `g`: { calm, gaps, since, restless, seen, moved }
export function judge(g, now, { here, built, count }) {
  const sum = here + built + count; if (sum != g.seen) { g.seen = sum; g.moved = now }
  if (here < 1 || built < 1) { g.calm = 0; g.gaps = []; g.count = count; g.since = 0; g.whole = 0; g.at = now; return now - g.moved > STUCK ? 'stuck' : '' }
  g.whole ||= now; if (count != g.count) { g.count = count; g.calm = 0; g.gaps = []; g.since = 0; g.at = now; return now - g.whole > STUCK && ++g.restless > MANY ? 'stuck' : '' }
  g.since ||= now; g.calm++; g.gaps.push(now - g.at); g.at = now; const waited = now - g.since;
  if (g.calm < CALM && !(g.calm > 3 && waited > PATIENCE / 2)) return '';
  const late = g.gaps.slice(-EVEN), usual = [...late].sort((a, b) => a - b)[late.length >> 1];
  return Math.max(...late) <= Math.max(25, usual * 1.7) || waited > PATIENCE ? 'open' : '';
}
/// A picture is done.
export const pictured = () => up?.picture();

/// Puts the loading screen up. Returns when it has opened. `files` are fetched by whoever calls `ahead`, so page.mjs hands that over.
export function gate({ files: list = [], needs = () => 1, opens = () => {}, ahead } = {}) {
  let box = document.querySelector('#wait'); const make = (tag, o) => Object.assign(document.createElement(tag), o);
  if (!box) { box = make('div', { id: 'wait' }); box.style.cssText = 'position:fixed;inset:0;display:grid;place-content:center;justify-items:center;gap:14px;background:#0c0e10;color:#e6e4dc;z-index:9;font:16px/1.4 system-ui,sans-serif'; document.body.append(box) }
  const bar = box.querySelector('progress') ?? box.appendChild(make('progress', { style: 'width:min(420px,76vw);justify-self:center;margin-top:14px' })), say = box.querySelector('[data-say]') ?? box.appendChild(make('p', { style: 'margin:0' }));
  // over every button of the page; only the note that says what went wrong lies higher
  document.head.prepend(make('style', { textContent: '#wait{z-index:9!important}body:has(#wait) #note{z-index:10}#wait progress{accent-color:#e9bd6b;color-scheme:dark;width:min(420px,76vw)}' }));
  bar.max = 100; bar.value = 0; bar.setAttribute('aria-label', 'Loading'); for (const at of list) files.set(at, [0, GUESS[at.split('.').pop()] ?? 3e4]);
  return new Promise(done => {
    const g = { calm: 0, gaps: [], since: 0, restless: 0, seen: -1, first: 0, moved: clock(), count: 0, at: clock() }; let arrived = !list.length, most = 0;
    const share = () => { let a = 0, b = 0; for (const [x, y] of files.values()) { a += x; b += y } return arrived ? 1 : Math.min(.99, b ? a / b : 0) }, built = () => { if (!globalThis.engine?.pictures) return 0; const n = +needs(); return n >= 1 ? 1 : Math.max(0, Math.min(.99, n || 0)) };
    const shows = () => { // until the program knows how far it is, the bar goes by what it has made
      if (globalThis.engine?.failed || globalThis.engine?.cost?.lost) { say.textContent = 'It could not start on this device. The reason is below.'; bar.hidden = true; return }
      const here = share(), b = built(); if (here < 1) g.first = count; most = Math.max(most, here * 70 + (here < 1 ? 0 : Math.max(b, .9 - .9 * Math.exp(-(count - g.first) / 100))) * 22 + Math.min(1, g.calm / CALM) * 8 * (here == 1 && b == 1)); bar.value = most; say.textContent = `${here < 1 ? 'Loading' : b < 1 ? 'Building the world' : 'Nearly ready'}, ${Math.floor(most)} %`;
      // no picture at all comes from a program that broke off or a browser that can't: the note beneath says why
      const note = document.querySelector('#note')?.textContent; // what the program says of its own accord is no fault
      if (!globalThis.engine?.pictures && note && note != globalThis.engine?.said) say.textContent = 'It could not start. The reason is below.';
    }, tick = setInterval(shows, 100);
    up = { picture() {
      const how = judge(g, clock(), { here: share(), built: built(), count }); if (!how) return;
      if (how == 'stuck') console.warn(`the loading screen opened though something never came to rest: files ${share().toFixed(2)}, built ${built().toFixed(2)}, made ${count}`);
      clearInterval(tick); up = null; box.remove(); opens(); done();
    } };
    shows(); (ahead ? ahead(...list) : Promise.resolve()).then(() => { arrived = true });
  });
}
