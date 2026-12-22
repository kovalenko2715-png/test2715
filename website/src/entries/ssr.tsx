import { StrictMode } from 'react';
import { renderToString } from 'react-dom/server';
import { I18nContext, type Lang } from '../i18n';
import { en } from '../i18n/en';
import { es } from '../i18n/es';
import { DownloadPage } from '../pages/Download';
import { HomePage } from '../pages/Home';
import { NotFoundPage } from '../pages/NotFound';

const PAGES = { home: HomePage, download: DownloadPage, notfound: NotFoundPage };
const DICTS = { en, es };

/** Used by scripts/prerender.mjs at build time only. */
export function render(page: keyof typeof PAGES, lang: Lang): string {
    const Page = PAGES[page];
    return renderToString(
        <StrictMode>
            <I18nContext value={{ lang, t: DICTS[lang] }}>
                <Page />
            </I18nContext>
        </StrictMode>,
    );
}
