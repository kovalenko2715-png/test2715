import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { renderToString } from 'react-dom/server';
import { describe, expect, it } from 'vitest';
import { LangSwitch, langHref, type Page } from '../components/Chrome';
import { render } from '../entries/ssr';
import { en } from './en';
import { es } from './es';
import { I18nContext, notFoundLang, ORIGIN, PATHS, type Lang } from '.';

// Each page as scripts/prerender.mjs writes it: its HTML file with the React tree rendered in.
const PAGES: { file: string; page: Page; lang: Lang }[] = [
    { file: 'index.html', page: 'home', lang: 'en' },
    { file: 'download/index.html', page: 'download', lang: 'en' },
    { file: 'es/index.html', page: 'home', lang: 'es' },
    { file: 'es/download/index.html', page: 'download', lang: 'es' },
    { file: '404.html', page: 'notfound', lang: 'en' },
];
const built = (file: string, page: Page, lang: Lang) =>
    readFileSync(resolve(import.meta.dirname, '../..', file), 'utf8').replace('<!--app-->', render(page, lang));
const rendered = new Map(PAGES.map(({ file, page, lang }) => [file, built(file, page, lang)] as const));
const page = (file: string) => rendered.get(file)!;

/** Every string of a dictionary, by its path; a function is called with a marker. */
function leaves(dict: unknown, path = ''): Map<string, string> {
    const out = new Map<string, string>();
    if (typeof dict === 'string') out.set(path, dict);
    else if (typeof dict === 'function') out.set(path, String((dict as (s: string) => string)('{x}')));
    else if (dict && typeof dict === 'object')
        for (const [k, v] of Object.entries(dict)) for (const [p, s] of leaves(v, `${path}/${k}`)) out.set(p, s);
    return out;
}

const textOf = (html: string) =>
    html
        .replace(/<script[\s\S]*?<\/script>/g, '')
        .replace(/<[^>]+>/g, ' ')
        .replace(/&#x27;/g, "'")
        .replace(/&amp;/g, '&')
        .replace(/\s+/g, ' ');

describe('the dictionaries', () => {
    it('translate every sentence: no Spanish string is left in English', () => {
        const english = leaves(en);
        const spanish = leaves(es);
        // Dict checks field types but a translated list can still lose an entry.
        expect([...spanish.keys()].sort()).toEqual([...english.keys()].sort());
        const untranslated = [...english].filter(([p, s]) => s.split(' ').length > 2 && spanish.get(p) === s);
        expect(untranslated).toEqual([]);
    });
});

describe('the Spanish pages', () => {
    // Words of the English copy that must not survive anywhere on a Spanish page, head included.
    const SENTINELS: Record<string, string[]> = {
        'es/index.html': [
            'Open-source game engine',
            'open-source game engine',
            'Other platforms',
            'Download the editor',
            'Tools for 2D and 3D in one editor',
            'Script in Lua or C++',
            'export targets',
            'An editor AI agents can drive',
            'Sponsored by',
            'Skip to content',
            'Open the menu',
            'Read the ',
            'Based on',
            'Free and open source',
        ],
        'es/download/index.html': [
            'Download JasperEngine',
            'Every platform and format',
            'Check a download',
            'Build it from source',
            'Nightlies are pre-release builds',
            'Unzip the archive',
            'Loading the builds',
            'Read the ',
            'with sizes, dates and SHA-256',
        ],
    };

    it.each(Object.keys(SENTINELS))('%s keeps no English UI text', (file) => {
        const html = page(file);
        expect(SENTINELS[file]!.filter((s) => html.includes(s))).toEqual([]);
        // Nor any English sentence of the dictionaries that Spanish words differently.
        const spanish = leaves(es);
        const text = textOf(html);
        const left = [...leaves(en)].filter(([p, s]) => !s.includes('{x}') && s.length >= 12 && spanish.get(p) !== s && text.includes(s));
        expect(left).toEqual([]);
    });

    it.each(['es/index.html', 'es/download/index.html'])('%s links to Spanish pages only, but for the switch to English', (file) => {
        const root = page(file).split('<div id="root">')[1]!;
        const internal = [...root.matchAll(/<a\b[^>]*>/g)]
            .map((m) => m[0])
            .filter((a) => !a.includes('hrefLang="en"') && !a.includes('hreflang="en"'))
            .map((a) => /href="([^"]*)"/.exec(a)?.[1] ?? '')
            .filter((href) => href.startsWith('/') && !href.startsWith('//'));
        expect(internal.length).toBeGreaterThan(3);
        expect(internal.filter((href) => !href.startsWith('/es/'))).toEqual([]);
    });
});

describe('every page', () => {
    // The real text each page must carry without JavaScript: its heading and a line of its body.
    const TEXT: Record<string, string[]> = {
        'index.html': ['Open-source', 'Tools for 2D and 3D in one editor', 'Script in Lua or C++'],
        'download/index.html': ['Download', 'Every platform and format', 'Unzip the archive'],
        'es/index.html': ['Motor de código abierto', 'Herramientas para 2D y 3D en un solo editor', 'Programa en Lua o C++'],
        'es/download/index.html': ['Descarga', 'Todas las plataformas y formatos', 'Descomprime el archivo'],
        '404.html': ['This page is not here', 'The link may be old'],
    };

    it.each(PAGES.map((p) => p.file))('%s is prerendered with its own text, in its language', (file) => {
        const html = page(file);
        const { lang } = PAGES.find((p) => p.file === file)!;
        expect(html).toContain(`<html lang="${lang}"`);
        expect(html).not.toContain('<!--app-->');
        const text = textOf(html.split('<div id="root">')[1]!);
        for (const s of TEXT[file]!) expect(text).toContain(s);
    });

    const PAIRS = [
        { files: ['index.html', 'es/index.html'], paths: [PATHS.en.home, PATHS.es.home] },
        { files: ['download/index.html', 'es/download/index.html'], paths: [PATHS.en.download, PATHS.es.download] },
    ];
    it.each(PAIRS.flatMap(({ files, paths }) => files.map((file, i) => ({ file, self: paths[i]!, paths }))))(
        '$file names itself canonical and both languages as alternates',
        ({ file, self, paths }) => {
            const html = page(file);
            const links = [...html.matchAll(/<link rel="(canonical|alternate)"(?: hreflang="([^"]+)")? href="([^"]+)"/g)].map((m) => [m[1], m[2] ?? '', m[3]]);
            expect(links).toEqual([
                ['canonical', '', ORIGIN + self],
                ['alternate', 'en', ORIGIN + paths[0]],
                ['alternate', 'es', ORIGIN + paths[1]],
                ['alternate', 'x-default', ORIGIN + paths[0]],
            ]);
            const es = file.startsWith('es/');
            expect(html).toContain(`<meta property="og:url" content="${ORIGIN + self}" />`);
            expect(html).toContain(`<meta property="og:locale" content="${es ? 'es_ES' : 'en_US'}" />`);
            expect(html).toContain(`<meta property="og:locale:alternate" content="${es ? 'en_US' : 'es_ES'}" />`);
        },
    );

    /** A JPEG's size, from its first start-of-frame marker. */
    const jpegSize = (b: Buffer) => {
        for (let i = 2; i < b.length - 8; ) {
            const marker = b[i + 1]!;
            if (marker >= 0xc0 && marker <= 0xc3) return { width: b.readUInt16BE(i + 7), height: b.readUInt16BE(i + 5) };
            i += 2 + b.readUInt16BE(i + 2);
        }
        return null;
    };
    const meta = (html: string, attr: 'property' | 'name', key: string) =>
        [...html.matchAll(new RegExp(`<meta ${attr}="${key}" content="([^"]*)"`, 'g'))].map((m) => m[1]);

    it.each(PAGES.map((p) => p.file))('%s shares its own language: preview image, title and description', (file) => {
        const html = page(file);
        const image = `${ORIGIN}/${file.startsWith('es/') ? 'og-image-es.jpg' : 'og-image.jpg'}`;
        expect(meta(html, 'property', 'og:image')).toEqual([image]);
        expect(meta(html, 'name', 'twitter:image')).toEqual([image]);
        for (const ld of html.matchAll(/"image": "([^"]+)"/g)) expect(ld[1]).toBe(image);
        // A link preview shows the same words as the page's own title and description.
        const title = /<title>([^<]*)<\/title>/.exec(html)![1];
        expect(meta(html, 'property', 'og:title')).toEqual([title]);
        expect(meta(html, 'name', 'twitter:title')).toEqual([title]);
        const description = meta(html, 'name', 'description');
        expect(meta(html, 'property', 'og:description')).toEqual(description);
        expect(meta(html, 'name', 'twitter:description')).toEqual(description);

        const bytes = readFileSync(resolve(import.meta.dirname, '../../public', image.slice(ORIGIN.length + 1)));
        expect(bytes.length).toBeLessThan(300 * 1024);
        expect(jpegSize(bytes)).toEqual({
            width: Number(meta(html, 'property', 'og:image:width')[0]),
            height: Number(meta(html, 'property', 'og:image:height')[0]),
        });
    });

    it('lists both languages in the sitemap, each with its alternates', () => {
        const xml = readFileSync(resolve(import.meta.dirname, '../../public/sitemap.xml'), 'utf8');
        const locs = [...xml.matchAll(/<loc>([^<]+)<\/loc>/g)].map((m) => m[1]);
        expect(locs).toEqual([PATHS.en.home, PATHS.es.home, PATHS.en.download, PATHS.es.download].map((p) => ORIGIN + p));
        expect(xml.match(/<xhtml:link rel="alternate" hreflang="es"/g)).toHaveLength(4);
    });
});

describe('the language switch', () => {
    const renderSwitch = (page: Page, lang: Lang) =>
        renderToString(
            <I18nContext value={{ lang, t: lang === 'en' ? en : es }}>
                <LangSwitch page={page} variant="bar" />
            </I18nContext>,
        );
    const links = (html: string) => [...html.matchAll(/<a\b[^>]*>/g)].map((m) => m[0]);

    it.each([
        ['home', 'en', ['/', '/es/']],
        ['home', 'es', ['/', '/es/']],
        ['download', 'en', ['/download/', '/es/download/']],
        ['download', 'es', ['/download/', '/es/download/']],
    ] as const)('on the %s page in %s links the same page in each language and marks the current one', (page, lang, hrefs) => {
        const html = renderSwitch(page, lang);
        const [toEn, toEs] = links(html);
        expect(toEn).toContain(`href="${hrefs[0]}"`);
        expect(toEs).toContain(`href="${hrefs[1]}"`);
        expect(toEn).toMatch(/hrefLang="en"|hreflang="en"/);
        expect(toEn).toContain('lang="en"');
        expect(toEs).toMatch(/hrefLang="es"|hreflang="es"/);
        expect(toEs).toContain('lang="es"');
        expect(toEn!.includes('aria-current="true"')).toBe(lang === 'en');
        expect(toEs!.includes('aria-current="true"')).toBe(lang === 'es');
        // Each language is named in itself, in its own language.
        expect(html).toContain('English');
        expect(html).toContain('Español');
    });

    it('keeps the section the visitor jumped to', () => {
        expect(langHref('home', 'es', '#features')).toBe('/es/#features');
        expect(langHref('home', 'en', '#agents')).toBe('/#agents');
        expect(langHref('download', 'es', '#linux')).toBe('/es/download/#linux');
    });

    it('leads from the 404 page to each home page', () => {
        expect(langHref('notfound', 'es', '#x')).toBe('/es/');
        expect(langHref('notfound', 'en', '')).toBe('/');
    });
});

describe('notFoundLang', () => {
    it('is Spanish under /es/ or after the visitor chose Spanish, English otherwise', () => {
        expect(notFoundLang('/es/nope', null)).toBe('es');
        expect(notFoundLang('/es', null)).toBe('es');
        expect(notFoundLang('/nope', 'es')).toBe('es');
        expect(notFoundLang('/es/nope', 'en')).toBe('es');
        expect(notFoundLang('/nope', 'en')).toBe('en');
        expect(notFoundLang('/nope', null)).toBe('en');
        expect(notFoundLang('/espresso', null)).toBe('en');
    });
});
