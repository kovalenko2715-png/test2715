import { createContext, useContext } from 'react';
import type { Dict } from './en';

export type { Dict };

export type Lang = 'en' | 'es';

export const LANGS: readonly Lang[] = ['en', 'es'];

/** The locale each language formats dates and numbers with. */
export const LOCALE: Record<Lang, string> = { en: 'en-US', es: 'es' };

export const ORIGIN = 'https://jaspergameengine.com';

/** English lives at the root, Spanish under /es/: every page has one fixed URL per language. */
export const PATHS: Record<Lang, { home: string; download: string }> = {
    en: { home: '/', download: '/download/' },
    es: { home: '/es/', download: '/es/download/' },
};

/** The visitor's explicit choice, set by the language switch. Only the 404 page reads it. */
export const LANG_KEY = 'jasperengine.lang';

export interface I18n {
    lang: Lang;
    t: Dict;
}

export const I18nContext = createContext<I18n | null>(null);

/**
 * The page's language and its strings. The provider sits in each entry (and in the prerender), so a
 * page only downloads its own language's dictionary.
 */
export function useI18n(): I18n & { paths: (typeof PATHS)[Lang] } {
    const ctx = useContext(I18nContext);
    if (!ctx) throw new Error('useI18n needs an I18nContext provider');
    return { ...ctx, paths: PATHS[ctx.lang] };
}

export function rememberLang(lang: Lang): void {
    try {
        window.localStorage.setItem(LANG_KEY, lang);
    } catch {
        // Storage can be disabled (private windows); the choice is then only not remembered.
    }
}

/** For the 404 page, which GitHub Pages serves at every missing path: /es/... or a remembered choice of Spanish. */
export function notFoundLang(pathname: string, stored: string | null): Lang {
    if (pathname === '/es' || pathname.startsWith('/es/')) return 'es';
    return stored === 'es' ? 'es' : 'en';
}
