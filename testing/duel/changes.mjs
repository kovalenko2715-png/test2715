// What happens where one move becomes another, in numbers: node testing/duel/changes.mjs FILE.glb ...    of files that `loose change` wrote; a scene there is a move called "Walk_Loop 0.4 1.1,Sword_Attack 0 1.5".
//   slide: how far a foot slides in one stand from the first change on, in cm. jolt: how far a joint at worst gets in 1/60 s from where it was going, around the change, in cm;
//   own: the same for the two moves undisturbed. under: how deep the weapon goes into the floor from the change on. hangs: how high the lower foot is at most, in cm. RATE=60 looks only at the pictures of a game that draws 60 a second.
import { readFileSync } from 'node:fs'; import { basename } from 'node:path'; import { read, pose, spots, along, isTool, soles } from './figure.mjs';
const BONES = ['pelvis', 'spine_03', 'Head', 'upperarm_l', 'upperarm_r', 'lowerarm_l', 'lowerarm_r', 'hand_l', 'hand_r', 'calf_l', 'calf_r', 'foot_l', 'foot_r', 'ball_l', 'ball_r'], H = 1 / 60, RATE = +(process.env.RATE ?? 120);
export function changed(f, mv) {
  const parts = mv.name.split(',').map(s => s.split(' ')).map(([n, a, b]) => ({ n, a: +a, b: +b })), at = []; let sum = 0; for (const p of parts.slice(0, -1)) at.push(sum += p.b - p.a);
  const ids = BONES.map(b => f.bone(b)), place = (m, t, path) => { const all = pose(f, m, t), go = path ? along(path, t) : [0, 0, 0]; return ids.map(i => [all[i][12] + go[0], all[i][13], all[i][14] + go[2]]) };
  const bend = (m, t, path) => { if (t < H || t > m.seconds - H) return 0; const [a, b, c] = [t - H, t, t + H].map(t => place(m, t, path)); return Math.max(...b.map((p, i) => Math.hypot(...p.map((x, e) => a[i][e] - 2 * x + c[i][e])))) };
  let jolt = 0, own = 0; at.forEach((t0, k) => { for (let t = t0 - H; t <= t0 + 2 * H; t += H / 2) jolt = Math.max(jolt, bend(mv, t, mv.extras.path)); const [p, q] = [parts[k], parts[k + 1]], [x, y] = [p, q].map(p => f.moves.find(m => m.name == p.n)); if (x) for (let t = Math.max(H, p.b - 3 * H); t < p.b; t += H / 2) own = Math.max(own, bend(x, t, x.extras.path)); if (y) for (let t = q.a; t < Math.min(q.b, q.a + 3 * H); t += H / 2) own = Math.max(own, bend(y, t, y.extras.path)) });
  const feet = soles(f), run = { l: 0, r: 0 }, was = {}, slide = { l: 0, r: 0 }, tool = f.parts.filter(isTool); let under = 0, hangs = 0, when = 0;
  for (let t = at[0]; t <= mv.seconds; t += 1 / RATE) {
    const all = pose(f, mv, t), go = along(mv.extras.path, t); let low = 9;
    for (const s of ['l', 'r']) { const p = feet[s].flatMap(([p, w]) => [...spots(f, all, p, w)]), now = []; for (let k = 0; k < p.length; k += 3) { now.push([p[k] + go[0], p[k + 1], p[k + 2] + go[2]]); low = Math.min(low, p[k + 1]) } const w = was[s]; let d = 0, n = 0; if (w) for (let k = 0; k < now.length; k++) if (now[k][1] < .012 && w[k][1] < .012) { d += Math.hypot(now[k][0] - w[k][0], now[k][2] - w[k][2]); n++ } if (n > 2) { run[s] += d / n; if (run[s] > slide[s]) { slide[s] = run[s]; if (run[s] == Math.max(slide.l, slide.r)) when = t - at[0] } } else run[s] = 0; was[s] = now }
    hangs = Math.max(hangs, low); for (const p of tool) { const q = spots(f, all, p); for (let k = 1; k < q.length; k += 3) under = Math.max(under, -q[k]) }
  }
  return { slide: Math.max(slide.l, slide.r) * 100, when, jolt: jolt * 100, own: own * 100, under: under * 100, hangs: hangs * 100 };
}
for (const file of process.argv.slice(2)) { const f = read(new Uint8Array(readFileSync(file))), sum = {}; for (const mv of f.moves.filter(m => m.name.includes(','))) { const r = changed(f, mv); console.log(`${basename(file)} ${mv.name.padEnd(48)} slide ${r.slide.toFixed(1).padStart(5)} at ${r.when.toFixed(2)}  jolt ${r.jolt.toFixed(1).padStart(5)} own ${r.own.toFixed(1).padStart(5)}  under ${r.under.toFixed(1)}  hangs ${r.hangs.toFixed(1)}`) } }
