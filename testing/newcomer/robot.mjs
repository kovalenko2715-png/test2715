// A stand-in for the image maker: draws a plain robot from eight sides, so that a whole build can be tried on any computer without one.
//   node testing/newcomer/robot.mjs [NAME]     then ./bloodlathe build NAME
// Writes studio/creatures/NAME/brief.json and source/body.png. It tests the tools, and says nothing about how well a real drawing comes out.
import { existsSync, mkdirSync, writeFileSync } from 'node:fs'; import { crc32, deflateSync } from 'node:zlib';
const name = process.argv[2] ?? 'test-robot', me = `studio/creatures/${name}`, W = 2048, H = 1024, CELL = 512, DOTS = 225; // dots to the metre
if (!/^[a-z0-9-]+$/.test(name)) { console.error('A name of small letters, digits and hyphens'); process.exit(1) }
if (existsSync(me)) { console.error(`${me} is there already. Take another name, or remove it`); process.exit(1) }
// egg-shaped parts: middle and half size in metres, colour. x is to the right as you see it from the front, y up, z towards you
const both = (at, size, colour) => [1, -1].map(s => [[at[0] * s, at[1], at[2]], size, colour]);
const STEEL = [96, 118, 150], DARK = [52, 56, 66], BRASS = [176, 138, 62];
const PARTS = [
  [[0, 1.62, 0], [0.11, 0.15, 0.13], STEEL], [[0, 1.63, 0.09], [0.08, 0.03, 0.06], DARK], [[0, 1.46, 0], [0.06, 0.09, 0.06], DARK],
  [[0, 1.22, 0], [0.2, 0.24, 0.14], STEEL], [[0, 1.27, 0.1], [0.07, 0.07, 0.06], BRASS], [[0, 0.96, 0], [0.17, 0.15, 0.12], DARK],
  ...both([0.2, 1.37, 0], [0.09, 0.08, 0.09], BRASS), ...both([0.38, 1.37, 0], [0.2, 0.05, 0.05], STEEL), ...both([0.62, 1.37, 0], [0.17, 0.045, 0.045], DARK), ...both([0.8, 1.37, 0], [0.1, 0.03, 0.045], STEEL),
  ...both([0.11, 0.7, 0], [0.085, 0.27, 0.095], STEEL), ...both([0.12, 0.47, 0.02], [0.07, 0.07, 0.08], BRASS), ...both([0.12, 0.27, 0], [0.07, 0.25, 0.08], STEEL), ...both([0.12, 0.05, 0.05], [0.07, 0.05, 0.15], DARK),
];
const rows = Buffer.alloc(H * (1 + W * 3)); // each row begins with a nought: no filter
for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
  const k = Math.floor(y / CELL) * 4 + Math.floor(x / CELL), a = k * Math.PI / 4, c = Math.cos(a), s = Math.sin(a);
  const u = (x % CELL - CELL / 2 + 0.5) / DOTS, v = (CELL - 60 - y % CELL - 0.5) / DOTS;
  let near = -Infinity, colour = [214, 102, 4];
  for (const [[px, py, pz], [rx, ry, rz], tint] of PARTS) {
    // the ray that looks through this dot, in the robot's own directions: from = u * (c, -s), along = (s, c)
    const ox = (u * c - px) / rx, oy = (v - py) / ry, oz = (-u * s - pz) / rz, dx = s / rx, dz = c / rz;
    const A = dx * dx + dz * dz, B = ox * dx + oz * dz, C = ox * ox + oy * oy + oz * oz - 1, D = B * B - A * C; if (D < 0) continue;
    const t = (-B + Math.sqrt(D)) / A; if (t <= near) continue; near = t;
    const n = [(ox + t * dx) / rx, oy / ry, (oz + t * dz) / rz], light = 0.72 + 0.28 * n[1] / Math.hypot(...n); colour = tint.map(q => Math.round(q * light));
  }
  rows.set(colour, y * (1 + W * 3) + 1 + x * 3);
}
const part = (kind, b) => { const d = Buffer.concat([Buffer.from(kind), b]), size = Buffer.alloc(4), sum = Buffer.alloc(4); size.writeUInt32BE(b.length); sum.writeUInt32BE(crc32(d)); return Buffer.concat([size, d, sum]) };
const head = Buffer.alloc(13); head.writeUInt32BE(W, 0); head.writeUInt32BE(H, 4); head.set([8, 2], 8);
mkdirSync(`${me}/source`, { recursive: true });
writeFileSync(`${me}/source/body.png`, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), part('IHDR', head), part('IDAT', deflateSync(rows)), part('IEND', Buffer.alloc(0))]));
writeFileSync(`${me}/brief.json`, JSON.stringify({ tall: 1.77, kilos: 90, arms: 'own', feet: 'own', spin: '--straight --unturned --no-eyes' }, null, 2) + '\n');
console.log(`Drawn: ${me}/source/body.png. Now: ./bloodlathe build ${name}`);
