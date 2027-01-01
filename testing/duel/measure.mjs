// What the moves of finished figures do, in numbers: node testing/duel/measure.mjs [--all] FILE.glb ...
//   under: how deep the weapon goes into the floor. slide: how far a foot slides while it bears on the ground, at worst in one step of the left and of the right foot,
//   if a game moves the figure at its average speed, and if it follows the recorded path. blows: how fast the far end of the weapon gets.
import { readFileSync } from 'node:fs'; import { basename } from 'node:path'; import { read, recorded, measured, legs, along } from './figure.mjs';
const root = new URL('../../', import.meta.url), book = recorded(new Uint8Array(readFileSync(new URL('library/parts/humanoid/humanoid.moves', root)))), says = JSON.parse(readFileSync(new URL('library/parts/humanoid/moves.json', root)));
const args = process.argv.slice(2), every = args[0] == '--all'; if (every) args.shift(); const cm = x => (x * 100).toFixed(1).padStart(6);
for (const file of args) {
  const f = read(new Uint8Array(readFileSync(file))), size = legs(f); console.log(`${basename(file)}   legs ${size.toFixed(3)} of the mannequin's`);
  for (const mv of f.moves) {
    if (!every && !/Sword|Chop/.test(mv.name)) continue; const r = book[mv.name], hits = mv.extras.hits ?? says.find(m => m.name == mv.name)?.beats.filter(b => b.word == 'hits').map(b => b.at) ?? [];
    const path = mv.extras.path ?? r?.path.map(([t, ...p]) => [t, ...p.map(x => x * size)]), end = path?.at(-1), even = path && [path[0], end];
    const a = measured(f, mv.name, path, hits), b = path && path.length > 1 ? measured(f, mv.name, even, []) : a;
    console.log(`  ${mv.name.padEnd(20)} under ${cm(a.under)} cm at ${a.at.toFixed(2)} s   slide, average speed ${cm(b.slide.l)} ${cm(b.slide.r)}   own path ${cm(a.slide.l)} ${cm(a.slide.r)}   blows ${a.fast.map(v => `${v.toFixed(0)} m/s`).join(', ')}`);
  }
}
