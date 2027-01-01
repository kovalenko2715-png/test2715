// A finished figure, read from its .glb without any help from the tools that made it, so that what it says about a move is a second opinion.
// The same file runs in node (measure.mjs) and in the browser (index.html).
const SIZE = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16 }, KIND = { 5120: Int8Array, 5121: Uint8Array, 5122: Int16Array, 5123: Uint16Array, 5125: Uint32Array, 5126: Float32Array };
const MOST = { 5120: 127, 5121: 255, 5122: 32767, 5123: 65535 };

/// Column by column, as glTF has them.
export const times = (a, b, o = new Float32Array(16)) => { for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++) o[c * 4 + r] = a[r] * b[c * 4] + a[r + 4] * b[c * 4 + 1] + a[r + 8] * b[c * 4 + 2] + a[r + 12] * b[c * 4 + 3]; return o };
const placed = (q, p, s) => { const [x, y, z, w] = q; return new Float32Array([(1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0, 2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z + x * w) * s[1], 0, 2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0, p[0], p[1], p[2], 1]) };
const slerp = (a, b, u) => { let d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], s = 1; if (d < 0) { d = -d; s = -1 } let x = 1 - u, y = u; if (d < 0.9995) { const t = Math.acos(d), n = Math.sin(t); x = Math.sin(x * t) / n; y = Math.sin(y * t) / n } const o = [0, 1, 2, 3].map(i => a[i] * x + b[i] * y * s), l = Math.hypot(...o); return o.map(v => v / l) };

export function read(file) {
  const v = new DataView(file.buffer ?? file, file.byteOffset ?? 0), n = v.getUint32(12, true), base = (file.byteOffset ?? 0) + 28 + n, buf = file.buffer ?? file;
  const j = JSON.parse(new TextDecoder().decode(new Uint8Array(buf, (file.byteOffset ?? 0) + 20, n)));
  const list = i => {
    const a = j.accessors[i], b = j.bufferViews[a.bufferView], wide = SIZE[a.type], T = KIND[a.componentType], from = base + (b.byteOffset ?? 0) + (a.byteOffset ?? 0), step = b.byteStride ?? wide * T.BYTES_PER_ELEMENT;
    const o = new T(a.count * wide), d = new DataView(buf), get = { 5120: 'getInt8', 5121: 'getUint8', 5122: 'getInt16', 5123: 'getUint16', 5125: 'getUint32', 5126: 'getFloat32' }[a.componentType];
    for (let k = 0; k < a.count; k++) for (let e = 0; e < wide; e++) o[k * wide + e] = d[get](from + k * step + e * T.BYTES_PER_ELEMENT, true);
    return a.normalized ? Float32Array.from(o, x => x / MOST[a.componentType]) : o;
  };
  const up = j.nodes.map(() => -1); j.nodes.forEach((x, i) => x.children?.forEach(c => up[c] = i));
  const order = [], seen = new Set(), visit = i => { if (seen.has(i)) return; if (up[i] >= 0) visit(up[i]); seen.add(i); order.push(i) }; j.nodes.forEach((_, i) => visit(i));
  const nodes = j.nodes.map(x => ({ name: x.name, turn: x.rotation ?? [0, 0, 0, 1], at: x.translation ?? [0, 0, 0], size: x.scale ?? [1, 1, 1], fixed: x.matrix && new Float32Array(x.matrix) }));
  const skins = (j.skins ?? []).map(s => { const m = list(s.inverseBindMatrices); return { joints: s.joints, undo: s.joints.map((_, i) => m.slice(i * 16, i * 16 + 16)) } });
  const parts = []; j.nodes.forEach((x, i) => x.mesh != null && j.meshes[x.mesh].primitives.forEach(p => parts.push({ name: x.name ?? '', on: nodes[up[i]]?.name ?? '', node: i, skin: x.skin ?? -1, material: j.materials?.[p.material] ?? {}, order: list(p.indices), ...Object.fromEntries(Object.entries(p.attributes).map(([k, a]) => [k, list(a)])), wide: p.attributes.COLOR_0 != null ? SIZE[j.accessors[p.attributes.COLOR_0].type] : 0 })));
  const moves = (j.animations ?? []).map(a => { const tracks = a.channels.map(c => ({ node: c.target.node, what: c.target.path, times: list(a.samplers[c.sampler].input), keys: list(a.samplers[c.sampler].output) })); return { name: a.name, extras: a.extras ?? {}, seconds: Math.max(...tracks.map(t => t.times[t.times.length - 1])), tracks } });
  const picture = i => { const t = j.textures?.[i]; if (!t) return null; const im = j.images[t.source], b = j.bufferViews[im.bufferView]; return new Blob([new Uint8Array(buf, base + (b.byteOffset ?? 0), b.byteLength)], { type: im.mimeType }) };
  return { nodes, up, order, skins, parts, moves, picture, bone: name => nodes.findIndex(n => n.name == name) };
}

/// Where every node is at this moment of a move. A move stays at its end.
export function pose(f, move, t) {
  const now = f.nodes.map(n => ({ turn: n.turn, at: n.at, size: n.size }));
  for (const k of move?.tracks ?? []) {
    let a = 0, z = k.times.length - 1; while (a + 1 < z) { const m = (a + z) >> 1; k.times[m] <= t ? a = m : z = m }
    const gap = k.times[z] - k.times[a], u = gap > 0 ? Math.min(1, Math.max(0, (t - k.times[a]) / gap)) : 0, w = k.what == 'rotation' ? 4 : 3, x = k.keys.subarray(a * w, a * w + w), y = k.keys.subarray(z * w, z * w + w);
    if (k.what == 'rotation') now[k.node].turn = slerp(x, y, u); else now[k.node][k.what == 'translation' ? 'at' : 'size'] = [0, 1, 2].map(i => x[i] + (y[i] - x[i]) * u);
  }
  const all = []; for (const i of f.order) { const own = f.nodes[i].fixed ?? placed(now[i].turn, now[i].at, now[i].size); all[i] = f.up[i] < 0 ? own : times(all[f.up[i]], own) }
  return all;
}
export const skinned = (f, all, s) => f.skins[s].joints.map((n, i) => times(all[n], f.skins[s].undo[i]));

/// Some points of a part, or all, where they are now: [x, y, z, x, y, z, ...].
export function spots(f, all, part, which) {
  const P = part.POSITION, n = which?.length ?? P.length / 3, o = new Float32Array(n * 3), ms = part.skin >= 0 ? skinned(f, all, part.skin) : null;
  for (let k = 0; k < n; k++) {
    const i = which ? which[k] : k, x = P[i * 3], y = P[i * 3 + 1], z = P[i * 3 + 2];
    const add = (m, w) => { for (let e = 0; e < 3; e++) o[k * 3 + e] += w * (m[e] * x + m[e + 4] * y + m[e + 8] * z + m[e + 12]) };
    if (ms) for (let h = 0; h < 4; h++) { const w = part.WEIGHTS_0[i * 4 + h]; if (w > 0) add(ms[part.JOINTS_0[i * 4 + h]], w) } else add(all[part.node], 1);
  }
  return o;
}

/// The recorded moves: { NAME: { seconds, loops, path: [[t, x, y, z], ...] } }, how far the whole body goes for the 1.83 m mannequin. Same file as engine/play/moves/library.blood reads.
export function recorded(b) {
  const d = new DataView(b.buffer, b.byteOffset, b.byteLength); let at = 8;
  const byte = () => d.getUint8(at++), two = () => (at += 2, d.getUint16(at - 2, true)), real = () => (at += 4, d.getFloat32(at - 4, true)), word = () => { const n = byte(); at += n; return new TextDecoder().decode(b.subarray(at - n, at)) };
  const when = (step, n) => { if (!step) return [0]; const o = []; for (let i = 0; i + 1 < n; i += step) o.push(i / 30); return [...o, (n - 1) / 30] };
  for (let n = byte(); n--;) { word(); at += 16 } at += 12; for (let n = byte(); n--;) word();
  const out = {};
  for (let n = two(); n--;) {
    const name = word(); byte(); const loops = byte() == 1, many = two();
    for (let k = byte(); k--;) { byte(); const w = when(byte(), many).length; at += 8 * w }
    const w = when(byte(), many).length; at += 12 * w;
    out[name] = { loops, seconds: (many - 1) / 30, path: when(byte(), many).map(t => [t, real(), real(), real()]) };
  }
  return out;
}
/// Where a path is by then.
export function along(path, t) { let i = 0; while (i + 1 < path.length && path[i + 1][0] <= t) i++; const a = path[i], b = path[Math.min(i + 1, path.length - 1)], u = b[0] > a[0] ? Math.min(1, (t - a[0]) / (b[0] - a[0])) : 0; return [1, 2, 3].map(e => a[e] + (b[e] - a[e]) * u) }

const RIG_LEG = 0.82979;
/// How long its legs are against the mannequin's: a path grows and shrinks with them.
export function legs(f) { const all = pose(f, null, 0), p = n => all[f.bone(n)].slice(12, 15), far = (a, b) => Math.hypot(...a.map((x, i) => x - b[i])); return (far(p('thigh_l'), p('calf_l')) + far(p('calf_l'), p('foot_l'))) / RIG_LEG }
export const isTool = p => p.skin < 0 && (/^hand_/.test(p.on) || /^(tool|maul|pole|sword)/.test(p.name));

/// The points of a foot that can touch the ground: whatever lies in its lowest 3 cm at rest.
export function soles(f) {
  const out = { l: [], r: [] }, rest = pose(f, null, 0);
  for (const p of f.parts) { if (p.skin < 0) continue; const at = spots(f, rest, p); for (const s of ['l', 'r']) {
    const mine = new Set(f.skins[p.skin].joints.map((n, i) => [f.nodes[n].name, i]).filter(([n]) => n == 'foot_' + s || n == 'ball_' + s || n == 'ball_leaf_' + s).map(([, i]) => i)), pick = [];
    for (let i = 0; i < at.length / 3; i++) { let e = 0; for (let h = 1; h < 4; h++) if (p.WEIGHTS_0[i * 4 + h] > p.WEIGHTS_0[i * 4 + e]) e = h; if (at[i * 3 + 1] < 0.03 && mine.has(p.JOINTS_0[i * 4 + e])) pick.push(i) }
    const thin = Math.ceil(pick.length / 160); if (pick.length) out[s].push([p, pick.filter((_, i) => i % thin == 0)]);
  } }
  return out;
}

/// What a move does: under: how deep the weapon goes into the floor and when. low: its height through the move. slide: how far each foot slides while it bears on the ground, at worst in one step.
/// speed: how fast the far end of the weapon is. fast: the fastest near each of `hits`. path: how the game moves it, metres of this body. after: feet count from this second on.
export function measured(f, name, path, hits = [], rate = 120, after = 0) {
  const mv = f.moves.find(m => m.name == name), tool = f.parts.filter(isTool), feet = soles(f), n = Math.round(mv.seconds * rate), NEAR = 0.012;
  const o = { name, seconds: mv.seconds, under: 0, at: 0, low: [], slide: { l: 0, r: 0 }, slid: [], fast: [], tip: [] };
  const run = { l: 0, r: 0 }, was = { l: null, r: null }; let far = null;
  if (tool.length) { // the point farthest from the fist
    let most = -1; const all = pose(f, null, 0), hand = all[f.up[tool[0].node]]; tool.forEach((p, k) => { const at = spots(f, all, p); for (let i = 0; i < at.length / 3; i++) { const d = Math.hypot(at[i * 3] - hand[12], at[i * 3 + 1] - hand[13], at[i * 3 + 2] - hand[14]); if (d > most) { most = d; far = [k, i] } } });
  }
  for (let i = 0; i <= n; i++) {
    const t = mv.seconds * i / n, all = pose(f, mv, t), go = path ? along(path, t) : [0, 0, 0]; let low = 9;
    for (const p of tool) { const at = spots(f, all, p); for (let k = 1; k < at.length; k += 3) low = Math.min(low, at[k]) }
    if (tool.length) { o.low.push(low); if (-low > o.under) { o.under = -low; o.at = t } o.tip.push([...spots(f, all, tool[far[0]], [far[1]])]) }
    for (const s of ['l', 'r']) {
      const at = feet[s].flatMap(([p, w]) => [...spots(f, all, p, w)]), now = []; for (let k = 0; k < at.length; k += 3) now.push([at[k] + go[0], at[k + 1], at[k + 2] + go[2]]);
      const w = was[s]; let sum = 0, many = 0; if (w) for (let k = 0; k < now.length; k++) if (now[k][1] < NEAR && w[k][1] < NEAR) { sum += Math.hypot(now[k][0] - w[k][0], now[k][2] - w[k][2]); many++ }
      if (many > 2 && t >= after) { run[s] += sum / many; o.slide[s] = Math.max(o.slide[s], run[s]); o.slid.push([s, t, sum / many * rate]) } else run[s] = 0;
      was[s] = now;
    }
  }
  o.speed = o.tip.map((x, i) => i ? Math.hypot(...x.map((y, e) => y - o.tip[i - 1][e])) * rate : 0); delete o.tip;
  o.fast = hits.map(h => Math.max(0, ...o.speed.slice(Math.round((h - .1) * rate), Math.round((h + .17) * rate))));
  return o;
}

/// How many seconds later than in `a` each blow comes in `b`: the shift at which the speed of the weapon fits best.
export const later = (a, b, hits, rate = 120) => hits.map(h => { let best = Infinity, by = 0; for (let l = -24; l <= 24; l++) { let e = 0; for (let i = Math.round((h - .1) * rate); i < (h + .17) * rate; i++) e += ((a.speed[i] ?? 0) - (b.speed[i + l] ?? 0)) ** 2; if (e < best) { best = e; by = l } } return by / rate });
