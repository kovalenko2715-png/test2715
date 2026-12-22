import { useEffect, useState, useSyncExternalStore } from 'react';
import { I18nContext, LANG_KEY, notFoundLang, type Lang } from '../i18n';
import { en } from '../i18n/en';
import { es } from '../i18n/es';
import { NotFoundPage } from '../pages/NotFound';
import '../styles/base.css';
import '../styles/download.css';
import { hydrate } from './mount';

const DICTS = { en, es };
const noSubscribe = () => () => {};

function storedLang(): string | null {
    try {
        return window.localStorage.getItem(LANG_KEY);
    } catch {
        return null;
    }
}

/**
 * GitHub Pages serves this one page for every missing path. It is prerendered in English, then
 * hydrates into Spanish under /es/ or when the visitor chose Spanish before; its language switch
 * flips it in place.
 */
function NotFoundRoot() {
    const detected = useSyncExternalStore(
        noSubscribe,
        () => notFoundLang(window.location.pathname, storedLang()),
        (): Lang => 'en',
    );
    const [chosen, setChosen] = useState<Lang | null>(null);
    const lang = chosen ?? detected;
    const t = DICTS[lang];

    useEffect(() => {
        document.documentElement.lang = lang;
        document.title = t.notFound.docTitle;
        document.querySelector('meta[name="description"]')?.setAttribute('content', t.notFound.description);
    }, [lang, t]);

    return (
        <I18nContext value={{ lang, t }}>
            <NotFoundPage onLang={setChosen} />
        </I18nContext>
    );
}

hydrate(<NotFoundRoot />);
