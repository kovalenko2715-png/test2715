// Starts a Blood program in the page: its memory, the machine under it (host.mjs), its files, its clock and the panel with its controls.
// The program is an ordinary loop. Where it waits (a file, the next picture) WebAssembly's JSPI lets the page go on meanwhile.
import { host, unpacked } from './host.mjs';
import { arrives, made, waits, pictured, gate as screen } from './gate.mjs';
export const gate = (o = {}) => screen({ ...o, ahead });
const text = new TextDecoder(), make = (tag, o = {}, ...kids) => { const x = Object.assign(document.createElement(tag), o); x.append(...kids); return x };

// Files are handed over by their address. Shaders are kept, for many ways to draw begin with the same ones
const get = at => fetch(at).then(async r => r.ok ? await arrives(at, r) : null).catch(() => null).then(b => b ?? arrives(at)), shaders = new Map(), soon = new Map(), line = [], open = new Map();
// Unpacking a large picture takes a tenth of a second or two. The next two in line are unpacked while the program is at other work, no more: unpacked, one can take 40 MB and over
const unpacks = () => { for (const [at, f] of soon) { if (open.size > 1) return; if (at.endsWith('.webp') && !open.has(at)) open.set(at, f.then(async b => b && { size: b.length, dots: await unpacked(b) }).catch(() => null)) } };
const file = at => { const k = line.indexOf(at); if (k >= 0) line.splice(k, 1); if (at.endsWith('.wgsl')) { if (!shaders.has(at)) shaders.set(at, get(at).then(b => b ?? (shaders.delete(at), b))); return shaders.get(at) } const f = soon.get(at) ?? get(at); soon.delete(at); return f };
/// Big files a page knows its program will ask for: they come six at a time while the program is at other work, and wait in memory until it asks. In the order it will want them, and only what it surely wants. Answers when all have come.
export function ahead(...at) { line.push(...at); const next = async () => { for (let a; a = line.shift();) { const f = get(a); soon.set(a, f); await f } }; return Promise.all(Array.from({ length: 6 }, next)) }

// A page with two programs side by side says which `canvas` each one draws on. `more(m)` gives calls of a page's own, for a program that asks for them; it may use the same hand-over of memory `m`. A `memory` among them is the one the program works in, for a program that shares it with helpers on other cores.
/// Values that controls have from the very beginning, by their names: for what a program asks only once, right at its start. Set them before `start`.
export const begins = new Map();
export async function start(program, root = '../../', more = () => ({}), canvas = document.querySelector('canvas')) {
  const box = document.querySelector('#panel'), note = make('p', { id: 'note' }); document.body.append(note);
  const tell = t => { note.textContent = t.slice(0, 600); note.hidden = false };
  if (!WebAssembly.Suspending) return tell('This browser is too old for the engine: it lacks JSPI. Take a current Chrome or Edge.');
  if (!navigator.gpu) return tell('This browser has no WebGPU. Take a current Chrome or Edge.');
  let e, shared; const buffer = () => (shared ?? e.memory).buffer, m = {
    u32: (at, n) => new Uint32Array(buffer(), at >>> 0, n), i32: (at, n) => new Int32Array(buffer(), at >>> 0, n), f32: (at, n) => new Float32Array(buffer(), at >>> 0, n), bytes: (at, n) => new Uint8Array(buffer(), at >>> 0, n),
    text: (at, n) => text.decode(m.bytes(at, n).slice()), words: at => { const b = new Uint8Array(buffer()); at >>>= 0; return text.decode(b.slice(at, b.indexOf(0, at))) },
  };
  // the panel: "Weather/Rain" is the control Rain under the heading Weather. Every control is made the first time the program asks for it
  const controls = new Map(), heads = new Map(), rows = head => { if (!heads.has(head)) { const d = make('details', { open: true }, make('summary', { textContent: head })); heads.set(head, d); box.append(d); box.hidden = false } return heads.get(head) };
  const control = (at, n, build) => { const name = m.text(at, n); if (!controls.has(name)) { const i = name.indexOf('/'), c = { value: 0 }; rows(i < 0 ? 'Controls' : name.slice(0, i)).append(build(name.slice(i + 1), c)); if (begins.has(name)) c.set?.(begins.get(name)); controls.set(name, c) } return controls.get(name) };
  // sets controls by name, pushes buttons; answers with what is wrong, or nothing
  const set = all => { const no = []; for (const [k, v] of Object.entries(all)) controls.get(k)?.set(v) ?? (controls.has(k) || no.push(k)); return no.length ? `no such control: ${no.join(', ')}. There are: ${[...controls.keys()].join(', ')}` : '' };
  // the player's switch for flashes, `page.choice("Picture/Flashes", ["on", "off"], 0)`, is remembered for every page; the hub sets it too
  let taken, last = ''; m.unpacked = async size => { const f = open.get(last); if (!f) return; open.delete(last); unpacks(); const p = await f; if (p?.size == size) return p.dots; p?.dots.close() }; const since = performance.now(), page = {
    async page_file(at, n) { made(); last = root + m.text(at, n); const f = file(last); unpacks(); taken = await f; return taken ? taken.length : 0xFFFFFFFF },
    page_take(at, n) { m.bytes(at, n).set(taken); taken = null },
    page_waits: () => waits() ? 1 : 0,
    page_seconds: () => (performance.now() - since) / 1000,
    page_say(at, n) { const t = m.text(at, n); if (t == 'END') engine.ended = true; console.log(t); tell(t); engine.said = note.textContent },
    page_dial(at, n, low, high, first) { return control(at, n, (name, c) => { const out = make('output'), input = make('input', { type: 'range', min: low, max: high, step: (high - low) / 200 }); c.set = v => { c.value = v; input.value = v; out.textContent = (+v).toFixed(2) }; input.oninput = () => c.set(+input.value); c.set(first); return make('label', {}, make('span', { textContent: name }), input, out) }).value },
    page_turn(at, n, v) { controls.get(m.text(at, n))?.set(v) },
    page_choice(at, n, names, k, first) { return control(at, n, (name, c) => { const flashes = m.text(at, n) == 'Picture/Flashes', s = make('select', {}, ...m.text(names, k).split('\n').slice(0, -1).map((t, i) => make('option', { value: i, textContent: t.replaceAll('-', ' ') }))); c.names = [...s.options].map(o => o.textContent); c.set = v => { c.value = v; s.value = v }; s.onchange = () => { c.set(+s.value); if (flashes) localStorage.setItem('flashes', c.value ? 'off' : 'on'); s.blur() }; c.set(flashes && localStorage.getItem('flashes') == 'off' ? 1 : first); return make('label', {}, make('span', { textContent: name }), s) }).value },
    page_press(at, n) { const c = control(at, n, (name, c) => { c.set = v => { c.value = v }; return make('button', { type: 'button', textContent: name, onclick: () => { c.value = 1 } }) }), v = c.value; c.value = 0; return v },
  };
  const machine = host(canvas, m, tell), calls = { ...machine, ...page, ...more(m) }, env = {}; shared = calls.memory;
  // whatever is made late would hold a picture up in the middle of play: the gate waits until nothing more is made
  for (const k of ['host_sound', 'host_shader', 'host_pipeline', 'host_job', 'host_texture']) { const f = calls[k]; calls[k] = (...a) => { made(); return f(...a) } }
  for (const [k, f] of Object.entries(calls)) env[k] = f.constructor.name == 'AsyncFunction' ? new WebAssembly.Suspending(f) : f;
  globalThis.engine = { controls, calls, cost: machine.cost, set, get busy() { return program == 'tests' || waits() } }; // for the tools that take pictures
  const first = calls.host_end; env.host_end = () => { first(); engine.pictures = (engine.pictures ?? 0) + 1; pictured() };
  // Speed, folded away at the end of the panel, where the page has one: pictures a second, and what each pass costs the graphics chip, smoothed. The passes overlap: each is charged only what it adds after the one before has ended
  const list = make('pre', { id: 'speed' }), speed = make('details', { style: 'order:9' }, make('summary', { textContent: 'Speed' }), list); if (box) { box.append(speed); box.hidden = false } let seen = 0, when = performance.now();
  setInterval(() => { const c = machine.cost, now = performance.now(), rate = (c.pictures - seen) * 1000 / (now - when); seen = c.pictures; when = now; if (!speed.open) return;
    list.textContent = `${rate.toFixed(0)} pictures a second\n${c.ms.toFixed(1)} ms on the chip\n\n` + [...c.costs].sort((a, b) => b[1].ms - a[1].ms).map(([k, v]) => `${v.ms.toFixed(2).padStart(6)}  ${k}${v.apart ? ' *' : ''}`).join('\n') }, 1000);
  e = (await WebAssembly.instantiateStreaming(fetch(`${root}out/web/${program}.wasm`), { env })).instance.exports; e.__wasm_call_ctors?.();
  try { await WebAssembly.promising(e.start)() } catch (x) {
    const at = e.__blood_last_trap_ptr?.() >>> 0, [kind, , fn, len] = at ? m.u32(at, 4) : []; engine.failed = String(x.stack);
    const word = `The program broke off${len ? ' in ' + m.text(fn, len) : ''} (${kind ?? '?'}): ${x.message}`; tell(word); console.error(word, x);
  }
}
