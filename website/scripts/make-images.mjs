// Renders the share images (English and Spanish, one template) and the raster app icons from the real logo, screenshot and fonts, and
// traces the logo's black line art and its silhouette into src/assets/logo-shape.json, the outlines
// the hero's 3D logo extrudes. Not part of the build: run it after changing one of them, then commit its outputs.
//
//   docker run --rm -v "$PWD:/w" -w /w mcr.microsoft.com/playwright:v1.65.2-noble \
//     sh -c 'npm i --no-save playwright@1.65.2 && node scripts/make-images.mjs'
//
// CHROME_PATH=<chrome> uses an installed Chrome instead of Playwright's own build.
/* global document */
import { readFile, writeFile } from 'node:fs/promises';
import { chromium } from 'playwright';
import { traceMask } from './trace-mask.mjs';

const root = new URL('../', import.meta.url);
const dataUrl = async (path, type) => `data:${type};base64,${(await readFile(new URL(path, root))).toString('base64')}`;

const logo = await dataUrl('src/assets/logo.svg', 'image/svg+xml');
const wordmark = await dataUrl('src/assets/wordmark.svg', 'image/svg+xml');
const shot = await dataUrl('src/assets/screens/hero.webp', 'image/webp');
const font = await dataUrl('node_modules/@fontsource-variable/mona-sans/files/mona-sans-latin-wdth-normal.woff2', 'font/woff2');

// The share image's words, one set per language; the design is the same template for both.
const OG = [
    {
        out: 'public/og-image.jpg',
        title: 'Open-source game engine for 2D and 3D',
        lead: 'Unity-style editor, Lua and C++,<br>desktop, mobile and web.',
        license: 'MIT license',
    },
    {
        out: 'public/og-image-es.jpg',
        title: 'Motor de código abierto para juegos 2D y 3D',
        lead: 'Editor al estilo Unity, Lua y C++,<br>escritorio, móvil y web.',
        license: 'Licencia MIT',
    },
];

const og = (copy) => /* html */ `<!doctype html><html><head><style>
@font-face { font-family: Mona; src: url(${font}) format('woff2'); font-weight: 200 900; font-stretch: 75% 125%; }
* { box-sizing: border-box; margin: 0; }
body { width: 1200px; height: 630px; overflow: hidden; background: #05070a; font-family: Mona; color: #f2f4f6; position: relative; }
.f { position: absolute; border-radius: 50%; }
.j { width: 900px; height: 900px; right: -300px; top: -460px; background: radial-gradient(closest-side, rgb(139 92 246 / .55), rgb(139 92 246 / .1) 55%, transparent); }
.t { width: 900px; height: 900px; left: -380px; bottom: -560px; background: radial-gradient(closest-side, rgb(47 209 191 / .4), transparent); }
.a { width: 500px; height: 500px; right: 240px; top: 120px; background: radial-gradient(closest-side, rgb(192 132 252 / .22), transparent); }
.copy { position: absolute; left: 72px; top: 64px; width: 600px; }
.wm { height: 54px; }
h1 { margin-top: 44px; font-size: 68px; line-height: .98; font-weight: 560; font-stretch: 110%; letter-spacing: -.035em; }
p { margin-top: 24px; font-size: 26px; line-height: 1.35; color: #b8bfc8; }
.frame { position: absolute; left: 700px; top: 150px; width: 760px; border-radius: 16px; overflow: hidden;
  border: 1px solid rgb(255 255 255 / .22); box-shadow: 0 40px 80px -20px rgb(0 0 0 / .8);
  transform: perspective(1600px) rotateY(-16deg) rotateX(6deg); transform-origin: 0 50%; background: #0b0f14; }
.bar { height: 26px; display: flex; gap: 7px; align-items: center; padding: 0 12px; border-bottom: 1px solid rgb(255 255 255 / .1); }
.bar i { width: 9px; height: 9px; border-radius: 50%; background: #ff5a4e; } .bar i:nth-child(2) { background: #57d36f; } .bar i:nth-child(3) { background: #4b8dff; }
.frame img { display: block; width: 100%; }
.chip { position: absolute; left: 72px; bottom: 60px; display: flex; gap: 10px; font-size: 20px; color: #b8bfc8; }
.chip span { padding: 8px 16px; border-radius: 999px; background: rgb(255 255 255 / .08); border: 1px solid rgb(255 255 255 / .14); }
</style></head><body>
<div class="f j"></div><div class="f t"></div><div class="f a"></div>
<div class="frame"><div class="bar"><i></i><i></i><i></i></div><img src="${shot}"></div>
<div class="copy"><img class="wm" src="${wordmark}"><h1>${copy.title}</h1>
<p>${copy.lead}</p></div>
<div class="chip"><span>${copy.license}</span><span>Windows · macOS · Linux · Android · iOS · Web</span></div>
</body></html>`;

const icon = (size, pad) => /* html */ `<!doctype html><html><head><style>
* { margin: 0; } body { width: ${size}px; height: ${size}px; background: #1a1a1a; display: grid; place-items: center; }
img { width: ${size - 2 * pad}px; height: ${size - 2 * pad}px; }
</style></head><body><img src="${logo}"></body></html>`;

const browser = await chromium.launch(process.env.CHROME_PATH ? { executablePath: process.env.CHROME_PATH } : {});
async function render(html, width, height, out) {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    await page.setContent(html, { waitUntil: 'load' });
    await page.evaluate('document.fonts.ready');
    // The share images are JPEG: as PNG the screenshot and the glows weigh over 300 KB, more than link previews like.
    const shot = out.endsWith('.jpg') ? { type: 'jpeg', quality: 95 } : { type: 'png' };
    await writeFile(new URL(out, root), await page.screenshot(shot));
    await page.close();
    console.log(`wrote ${out}`);
}
for (const copy of OG) await render(og(copy), 1200, 630, copy.out);
await render(icon(180, 18), 180, 180, 'public/apple-touch-icon.png');
await render(icon(192, 16), 192, 192, 'public/icon-192.png');
await render(icon(512, 40), 512, 512, 'public/icon-512.png');
// A smaller hero screenshot for phones and narrow windows (srcset in sections/Hero.tsx).
{
    const page = await browser.newPage();
    await page.setContent(`<img id="s" src="${shot}">`, { waitUntil: 'load' });
    const webp = await page.evaluate(() => {
        const img = document.getElementById('s');
        const c = document.createElement('canvas');
        c.width = 960;
        c.height = Math.round((img.naturalHeight * 960) / img.naturalWidth);
        c.getContext('2d').drawImage(img, 0, 0, c.width, c.height);
        return c.toDataURL('image/webp', 0.86).split(',')[1];
    });
    await writeFile(new URL('src/assets/screens/hero-960.webp', root), Buffer.from(webp, 'base64'));
    await page.close();
    console.log('wrote src/assets/screens/hero-960.webp');
}
// The logo as two layers for the 3D hero logo: its black line art (polygons with holes) and its
// whole silhouette, the white sticker included, which becomes the white metal behind the lines.
// Traced at 1024 px and normalised to the silhouette: height 2 units, centred, y up.
{
    const N = 1024;
    const page = await browser.newPage();
    await page.setContent(`<img id="l" src="${logo}">`, { waitUntil: 'load' });
    const masks = await page.evaluate((n) => {
        const c = document.createElement('canvas');
        c.width = n;
        c.height = n;
        const ctx = c.getContext('2d');
        ctx.drawImage(document.getElementById('l'), 0, 0, n, n);
        const d = ctx.getImageData(0, 0, n, n).data;
        let black = '';
        let solid = '';
        for (let i = 0; i < n * n; i++) {
            const k = i * 4;
            const opaque = d[k + 3] > 127;
            black += opaque && d[k] + d[k + 1] + d[k + 2] < 384 ? '1' : '0';
            solid += opaque ? '1' : '0';
        }
        return { black, solid };
    }, N);
    await page.close();
    const toMask = (bits) => Uint8Array.from(bits, (ch) => (ch === '1' ? 1 : 0));
    const black = traceMask(toMask(masks.black), N, N, { smooth: 2, tolerance: 0.75, minArea: 40 });
    const silhouette = traceMask(toMask(masks.solid), N, N, { smooth: 3, tolerance: 0.9, minArea: 400 });
    let minX = Infinity;
    let minY = Infinity;
    let maxX = -Infinity;
    let maxY = -Infinity;
    for (const { outer } of silhouette) {
        for (const [x, y] of outer) {
            minX = Math.min(minX, x);
            maxX = Math.max(maxX, x);
            minY = Math.min(minY, y);
            maxY = Math.max(maxY, y);
        }
    }
    const scale = 2 / (maxY - minY);
    const cx = (minX + maxX) / 2;
    const cy = (minY + maxY) / 2;
    const flat = (poly) => poly.flatMap(([x, y]) => [+((x - cx) * scale).toFixed(4), +((cy - y) * scale).toFixed(4)]);
    const layer = (shapes) => shapes.map((sh) => ({ outer: flat(sh.outer), holes: sh.holes.map(flat) }));
    const json = {
        note: 'Generated by scripts/make-images.mjs from src/assets/logo.svg: the black line art and the whole silhouette, as polygons with holes.',
        width: +((maxX - minX) * scale).toFixed(4),
        height: 2,
        black: layer(black),
        silhouette: layer(silhouette),
    };
    await writeFile(new URL('src/assets/logo-shape.json', root), JSON.stringify(json) + '\n');
    const count = (shapes) => shapes.reduce((n, sh) => n + sh.outer.length + sh.holes.reduce((m, hl) => m + hl.length, 0), 0);
    console.log(`wrote src/assets/logo-shape.json (black: ${black.length} shapes, ${count(black)} points; silhouette: ${silhouette.length} shapes, ${count(silhouette)} points)`);
}
await browser.close();
