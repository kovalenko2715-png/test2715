// Puts everything the page shows into one folder: node testing/duel/pack.mjs OUT NAME=LABEL ... -- KEY=LABEL=FOLDER ...
//   ONLY=WORDS in the environment leaves out all moves whose names don't have them. AFTER={"NAME": SECONDS} counts sliding feet only from there on.
//   FOLDER/NAME.glb is a body as this version of the tools leaves it. The skin is taken from the first version; of the others only the moves are kept. measured.json says what measure.mjs would, for every move.
import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'; import { fileURLToPath } from 'node:url'; import { read, recorded, measured, legs, later } from './figure.mjs';
const [out, ...rest] = process.argv.slice(2), cut = rest.indexOf('--'), names = rest.slice(0, cut).map(s => s.split('=')), versions = rest.slice(cut + 1).map(s => s.split('=')), root = new URL('../../', import.meta.url);
const book = recorded(new Uint8Array(readFileSync(new URL('library/parts/humanoid/humanoid.moves', root)))), says = JSON.parse(readFileSync(new URL('library/parts/humanoid/moves.json', root))); mkdirSync(out, { recursive: true });
/// The same file without skin and pictures.
function bare(b) {
  const n = b.readUInt32LE(12), j = JSON.parse(b.subarray(20, 20 + n)), bin = b.subarray(28 + n), used = [], views = [], keep = []; let at = 0;
  const take = i => { let k = used.indexOf(i); if (k < 0) { k = used.push(i) - 1; const a = j.accessors[i], v = j.bufferViews[a.bufferView], wide = { SCALAR: 1, VEC3: 3, VEC4: 4 }[a.type] * 4, from = (v.byteOffset ?? 0) + (a.byteOffset ?? 0), d = bin.subarray(from, from + a.count * wide); keep.push(d); views.push({ buffer: 0, byteOffset: at, byteLength: d.length }); at += d.length } return k };
  const animations = j.animations.map(a => ({ ...a, samplers: a.samplers.map(s => ({ ...s, input: take(s.input), output: take(s.output) })) })), nodes = j.nodes.map(({ mesh, skin, ...x }) => x);
  let t = JSON.stringify({ asset: j.asset, scene: 0, scenes: j.scenes, nodes, animations, accessors: used.map((i, k) => ({ ...j.accessors[i], bufferView: k, byteOffset: 0 })), bufferViews: views, buffers: [{ byteLength: at }] }); t += ' '.repeat((4 - Buffer.byteLength(t) % 4) % 4);
  const h = Buffer.alloc(20), m = Buffer.alloc(8), l = Buffer.byteLength(t); h.write('glTF'); h.writeUInt32LE(2, 4); h.writeUInt32LE(28 + l + at, 8); h.writeUInt32LE(l, 12); h.write('JSON', 16); m.writeUInt32LE(at, 0); m.write('BIN\0', 4); return Buffer.concat([h, Buffer.from(t), m, ...keep]);
}
const all = { versions: versions.map(([key, label]) => ({ key, label })), bodies: [] }, first = {}, r = (x, k = 1e4) => Math.round(x * k) / k;
for (const [name, label] of names) {
  copyFileSync(`${versions[0][2]}/${name}.glb`, `${out}/${name}.glb`); const one = { name, label, moves: [] };
  for (const [key, , folder] of versions) {
    const file = readFileSync(`${folder}/${name}.glb`), f = read(new Uint8Array(file)), size = legs(f); writeFileSync(`${out}/${name}-${key}.glb`, bare(file));
    for (const mv of f.moves) {
      if (process.env.ONLY && !new RegExp(process.env.ONLY).test(mv.name)) continue;
      const hits = mv.extras.hits ?? says.find(m => m.name == mv.name)?.beats.filter(b => b.word == 'hits').map(b => b.at) ?? [], path = mv.extras.path ?? book[mv.name]?.path.map(([t, ...p]) => [t, ...p.map(x => r(x * size))]), after = JSON.parse(process.env.AFTER ?? '{}')[mv.name] ?? 0, a = measured(f, mv.name, path, hits, 120, after), flat = path?.length > 1 ? measured(f, mv.name, [path[0], path.at(-1)], [], 120, after) : a;
      let m = one.moves.find(m => m.name == mv.name); if (!m) one.moves.push(m = { name: mv.name, loops: !!mv.extras.loop, hits, path, by: {} });
      m.by[key] = { ...(mv.extras.hits && { path, hits }), seconds: r(mv.seconds), under: r(a.under), at: r(a.at), low: a.low.filter((_, i) => i % 2 == 0).map(x => r(x, 1e3)), slide: [flat.slide.l, flat.slide.r].map(x => r(x)), kept: [a.slide.l, a.slide.r].map(x => r(x)), fast: a.fast.map(v => r(v, 10)), late: mv.extras.hits ? hits.map((h, i) => r(h - m.hits[i])) : later(first[name + mv.name] ??= a, a, hits).map(x => r(x)) };
    }
  }
  all.bodies.push(one);
}
for (const b of all.bodies) for (const m of b.moves) { const [a, ...more] = Object.values(m.by); for (const x of more) if (a.under > .001 || x.under > .001) console.log(`${b.name.padEnd(16)} ${m.name.padEnd(20)} ${(a.under * 100).toFixed(1).padStart(5)} cm under the floor, now ${(x.under * 100).toFixed(1)}   blows later by ${x.late.map(l => (l * 1000).toFixed(0) + ' ms').join(', ') || '-'}`) }
writeFileSync(`${out}/measured.json`, JSON.stringify(all)); for (const f of ['index.html', 'draw.mjs', 'figure.mjs']) copyFileSync(fileURLToPath(new URL(f, import.meta.url)), `${out}/${f}`);
