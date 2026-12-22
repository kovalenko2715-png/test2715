import { StrictMode, type ReactNode } from 'react';
import { hydrateRoot } from 'react-dom/client';
import { I18nContext, type Dict, type Lang } from '../i18n';

/** Hydrates the prerendered page: the same tree scripts/prerender.mjs rendered. */
export function hydrate(tree: ReactNode): void {
    hydrateRoot(document.getElementById('root')!, <StrictMode>{tree}</StrictMode>);
}

/** A page in one fixed language. */
export function mount(page: ReactNode, lang: Lang, t: Dict): void {
    hydrate(<I18nContext value={{ lang, t }}>{page}</I18nContext>);
}
