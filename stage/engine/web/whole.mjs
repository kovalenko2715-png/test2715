// For a page whose models tools/open-models.mjs took apart: from now on whoever fetches NAME.glb gets it put together again from NAME.json and its pictures, and whoever fetches NAME.bin gets it unpacked from NAME.bin.json. `came(bytes)` hears of every part that has arrived.
const unpacked = b => new Response(new Blob([Uint8Array.from(atob(JSON.parse(new TextDecoder().decode(b)).gzip), c => c.charCodeAt(0))]).stream().pipeThrough(new DecompressionStream('gzip')));
export function whole(came = () => {}) {
  const plain = globalThis.fetch.bind(globalThis), get = async at => { const r = await plain(at); if (!r.ok) throw Error(`${at}: ${r.status}`); const b = new Uint8Array(await r.arrayBuffer()); came(b.length); return b };
  globalThis.fetch = async (at, ...more) => {
    if (String(at).endsWith('.bin')) return unpacked(await get(`${at}.json`));
    if (!String(at).endsWith('.glb')) return plain(at, ...more);
    const stem = String(at).slice(0, -4), m = JSON.parse(new TextDecoder().decode(await get(`${stem}.json`))), parts = await Promise.all(m.pictures.map(async p => ({ at: p.at, bytes: await get(stem.slice(0, stem.lastIndexOf('/') + 1) + p.name) })));
    const text = new TextEncoder().encode(JSON.stringify(m.gltf)), long = Math.ceil(text.length / 4) * 4, out = new Uint8Array(28 + long + m.size), u = new DataView(out.buffer), bin = 28 + long;
    [0x46546C67, 2, out.length, long, 0x4E4F534A].forEach((v, i) => u.setUint32(i * 4, v, true)); out.fill(32, 20, 20 + long); out.set(text, 20); u.setUint32(20 + long, m.size, true); u.setUint32(24 + long, 0x004E4942, true);
    for (const r of m.rest) { const s = atob(r.data); for (let k = 0; k < s.length; k++) out[bin + r.at + k] = s.charCodeAt(k) } for (const p of parts) out.set(p.bytes, bin + p.at);
    return new Response(out);
  };
}
// For a page packed with `few`: answers from few.json and sounds.json, both beside the page, what the program asks for by its old name. The sounds come with the first one that is asked for, and each is handed over as the plain .wav it was.
export async function few() {
  const plain = globalThis.fetch.bind(globalThis), json = async at => { const r = await plain(at); if (!r.ok) throw Error(`${at}: ${r.status}`); return r.json() }, all = await json('./few.json'), bytes = s => Uint8Array.from(atob(s), c => c.charCodeAt(0)); let sounds;
  const wav = async s => {
    const heard = (await new OfflineAudioContext(1, 1, s.rate).decodeAudioData(bytes(s.data).buffer)).getChannelData(0), out = new DataView(new ArrayBuffer(44 + heard.length * 2));
    [[0, 0x52494646], [8, 0x57415645], [12, 0x666D7420], [36, 0x64617461]].forEach(([at, v]) => out.setUint32(at, v)); [[4, 36 + heard.length * 2], [16, 16], [24, s.rate], [28, s.rate * 2], [40, heard.length * 2]].forEach(([at, v]) => out.setUint32(at, v, true)); [[20, 1], [22, 1], [32, 2], [34, 16]].forEach(([at, v]) => out.setUint16(at, v, true));
    heard.forEach((v, k) => out.setInt16(44 + k * 2, Math.max(-1, Math.min(1, v)) * 32767, true)); return out;
  };
  globalThis.fetch = async (at, ...more) => {
    const name = String(at).replace(/^\.\//, ''), f = all[name]; if (f) return f.packed ? unpacked(await (await plain('./' + f.packed)).arrayBuffer()) : new Response(f);
    if (name.endsWith('.wav')) { const s = (await (sounds ??= json('./sounds.json')))[name]; if (s) return new Response(await wav(s)) }
    return plain(at, ...more);
  };
}
