// Renders each page's React tree into its built HTML, so the pages read complete without
// JavaScript (search engines, link previews, slow phones) and the client only hydrates them.
import { readFile, rm, writeFile } from 'node:fs/promises';

const root = new URL('../', import.meta.url);
const ssrDir = new URL('.ssr/', root);
const { render } = await import(new URL('ssr.js', ssrDir).href);

// English at the root, Spanish under /es/. The 404 page is prerendered in English and switches on the client.
const pages = [
    ['home', 'en', 'dist/index.html'],
    ['download', 'en', 'dist/download/index.html'],
    ['home', 'es', 'dist/es/index.html'],
    ['download', 'es', 'dist/es/download/index.html'],
    ['notfound', 'en', 'dist/404.html'],
];

for (const [page, lang, file] of pages) {
    const path = new URL(file, root);
    const html = await readFile(path, 'utf8');
    if (!html.includes('<!--app-->')) throw new Error(`${file} has no <!--app--> placeholder`);
    if (!html.includes(`<html lang="${lang}"`)) throw new Error(`${file} is not marked lang="${lang}"`);
    const app = render(page, lang);
    if (!/<h1[\s>]/.test(app)) throw new Error(`${file} rendered without its heading`);
    await writeFile(path, html.replace('<!--app-->', app));
    console.log(`prerendered ${file} (${lang})`);
}

await rm(ssrDir, { recursive: true, force: true });
