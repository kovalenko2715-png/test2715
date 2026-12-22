import { useEffect, useRef, useState, useSyncExternalStore, type MouseEvent } from 'react';
import { animate, stagger } from 'animejs';
import wordmarkUrl from '../assets/wordmark.svg';
import { LANGS, PATHS, rememberLang, useI18n, type Lang } from '../i18n';
import { initGlassPointer } from '../lib/glass';
import { LINKS } from '../lib/links';
import { GitHubIcon, HeartIcon, SpainFlag, UsFlag } from './Icons';

export type Page = 'home' | 'download' | 'notfound';

// Each language is named in itself, whatever the page's language.
const LANG_NAME: Record<Lang, string> = { en: 'English', es: 'Español' };
const FLAG: Record<Lang, typeof UsFlag> = { en: UsFlag, es: SpainFlag };

const subscribeHash = (onChange: () => void) => {
    window.addEventListener('hashchange', onChange);
    return () => window.removeEventListener('hashchange', onChange);
};

/**
 * The same page in `lang`, keeping the section the visitor jumped to. The 404 page has no
 * counterpart, so its switch leads to each language's home page.
 */
export function langHref(page: Page, lang: Lang, hash: string): string {
    if (page === 'notfound') return PATHS[lang].home;
    return PATHS[lang][page] + hash;
}

interface LangSwitchProps {
    page: Page;
    variant: 'bar' | 'sheet';
    /** Given on the 404 page: a plain click switches its language in place instead of leaving it. */
    onLang?: (lang: Lang) => void;
}

/** Real links to this page in each language, so every language has its own crawlable URL. */
export function LangSwitch({ page, variant, onLang }: LangSwitchProps) {
    const { lang, t } = useI18n();
    // Empty while prerendered and hydrating; the section's hash once the page runs.
    const hash = useSyncExternalStore(subscribeHash, () => window.location.hash, () => '');
    const choose = (e: MouseEvent<HTMLAnchorElement>, l: Lang) => {
        rememberLang(l);
        if (onLang && e.button === 0 && !e.metaKey && !e.ctrlKey && !e.shiftKey && !e.altKey) {
            e.preventDefault();
            onLang(l);
        }
    };
    return (
        <div className={`lang lang--${variant}`} role="group" aria-label={t.nav.language}>
            {LANGS.map((l) => {
                const Flag = FLAG[l];
                return (
                    <a
                        key={l}
                        className="lang__opt"
                        href={langHref(page, l, hash)}
                        hrefLang={l}
                        lang={l}
                        title={variant === 'bar' ? LANG_NAME[l] : undefined}
                        aria-current={l === lang ? 'true' : undefined}
                        onClick={(e) => choose(e, l)}
                    >
                        <Flag className="lang__flag" />
                        <span className={variant === 'bar' ? 'sr-only' : 'lang__name'}>{LANG_NAME[l]}</span>
                    </a>
                );
            })}
        </div>
    );
}

export function Nav({ page, onLang }: { page: Page; onLang?: (lang: Lang) => void }) {
    const { t, paths } = useI18n();
    const [open, setOpen] = useState(false);
    const sheet = useRef<HTMLDivElement>(null);
    const sections = [
        { href: `${paths.home}#features`, label: t.nav.features },
        { href: `${paths.home}#scripting`, label: t.nav.scripting },
        { href: `${paths.home}#platforms`, label: t.nav.platforms },
        { href: `${paths.home}#agents`, label: t.nav.agents },
    ];

    useEffect(() => {
        return initGlassPointer();
    }, []);

    useEffect(() => {
        if (!open) return;
        const el = sheet.current;
        if (el && !window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
            animate(el, { opacity: [0, 1], y: [-10, 0], scale: [0.98, 1], duration: 450, ease: 'out(4)' });
            animate(el.querySelectorAll('a'), { opacity: [0, 1], y: [8, 0], delay: stagger(35, { start: 80 }), duration: 420, ease: 'out(3)' });
        }
        const onKey = (e: KeyboardEvent) => {
            if (e.key === 'Escape') setOpen(false);
        };
        document.addEventListener('keydown', onKey);
        return () => document.removeEventListener('keydown', onKey);
    }, [open]);

    return (
        <header className="nav" data-intro>
            <div className="wrap">
                <div className="nav__bar glass">
                    <a className="nav__brand" href={paths.home} aria-label={t.nav.home}>
                        <img className="nav__wordmark" src={wordmarkUrl} alt="" width="313" height="60" />
                    </a>
                    <nav className="nav__links" aria-label={t.nav.sections}>
                        {sections.map((s) => (
                            <a className="nav__link" href={s.href} key={s.href}>
                                {s.label}
                            </a>
                        ))}
                        <a className="nav__link" href={LINKS.features}>
                            {t.nav.docs}
                        </a>
                    </nav>
                    <a className="nav__icon-link" href={LINKS.github} aria-label={t.nav.github}>
                        <GitHubIcon />
                    </a>
                    <LangSwitch page={page} variant="bar" onLang={onLang} />
                    <a className="btn btn--sponsor btn--small nav__sponsor" href={LINKS.sponsor} aria-label={t.nav.sponsorLabel}>
                        <HeartIcon className="heart" />
                        <span className="nav__sponsor-label">{t.nav.sponsor}</span>
                    </a>
                    <a
                        className="btn btn--primary btn--small nav__cta"
                        href={paths.download}
                        aria-current={page === 'download' ? 'page' : undefined}
                    >
                        {t.nav.download}
                    </a>
                    <button
                        type="button"
                        className="nav__menu-btn"
                        aria-expanded={open}
                        aria-controls="nav-sheet"
                        aria-label={open ? t.nav.closeMenu : t.nav.openMenu}
                        onClick={() => setOpen((o) => !o)}
                    >
                        <span />
                    </button>
                </div>
            </div>
            <div className="nav__sheet glass" id="nav-sheet" ref={sheet} hidden={!open}>
                {sections.map((s) => (
                    <a href={s.href} key={s.href} onClick={() => setOpen(false)}>
                        {s.label}
                    </a>
                ))}
                <a href={LINKS.features}>{t.nav.docs}</a>
                <a href={LINKS.github}>GitHub</a>
                <a href={LINKS.sponsor} className="nav__sheet-sponsor">
                    <HeartIcon className="heart" /> {t.nav.sheetSponsor}
                </a>
                <LangSwitch page={page} variant="sheet" onLang={onLang} />
                <a className="btn btn--primary" href={paths.download}>
                    {t.nav.sheetDownload}
                </a>
            </div>
        </header>
    );
}

export function Footer() {
    const { t, paths } = useI18n();
    const f = t.footer;
    const year = 2026;
    return (
        <footer className="footer">
            <div className="wrap">
                <div className="footer__grid">
                    <div className="footer__brand">
                        <img className="footer__wordmark" src={wordmarkUrl} alt="JasperEngine" width="300" height="58" loading="lazy" />
                        <p>{f.blurb}</p>
                    </div>
                    <div className="footer__col">
                        <h2>{f.product}</h2>
                        <ul>
                            <li>
                                <a href={paths.download}>{f.download}</a>
                            </li>
                            <li>
                                <a href={`${paths.home}#features`}>{f.features}</a>
                            </li>
                            <li>
                                <a href={`${paths.home}#platforms`}>{f.platforms}</a>
                            </li>
                            <li>
                                <a href={`${paths.home}#agents`}>{f.mcp}</a>
                            </li>
                            <li>
                                <a href={LINKS.features}>{f.featureList}</a>
                            </li>
                        </ul>
                    </div>
                    <div className="footer__col">
                        <h2>{f.docs}</h2>
                        <ul>
                            <li>
                                <a href={LINKS.shipping}>{f.shipping}</a>
                            </li>
                            <li>
                                <a href={LINKS.luaApi}>{f.luaApi}</a>
                            </li>
                            <li>
                                <a href={LINKS.cpp}>{f.cpp}</a>
                            </li>
                            <li>
                                <a href={LINKS.glossary}>{f.glossary}</a>
                            </li>
                            <li>
                                <a href={LINKS.shortcuts}>{f.shortcuts}</a>
                            </li>
                        </ul>
                    </div>
                    <div className="footer__col">
                        <h2>{f.community}</h2>
                        <ul>
                            <li>
                                <a href={LINKS.github}>GitHub</a>
                            </li>
                            <li>
                                <a href={LINKS.issues}>{f.issues}</a>
                            </li>
                            <li>
                                <a href={LINKS.contributing}>{f.contributing}</a>
                            </li>
                            <li>
                                <a href={LINKS.sponsor} className="footer__sponsor">
                                    <HeartIcon className="heart" /> {f.sponsor}
                                </a>
                            </li>
                            <li>
                                <a href={LINKS.license}>{f.license}</a>
                            </li>
                        </ul>
                    </div>
                </div>
                <div className="footer__base">
                    <p>
                        © {year} {f.copyright.before}
                        <a href={LINKS.doriax}>Doriax</a>
                        {f.copyright.after}
                    </p>
                    <p>
                        {f.ci.before}
                        <a href={LINKS.namespace}>Namespace</a>
                        {f.ci.after}
                    </p>
                </div>
            </div>
        </footer>
    );
}

export function Backdrop() {
    return (
        <div className="backdrop" aria-hidden="true">
            <div className="backdrop__field backdrop__field--accent" data-intro />
            <div className="backdrop__field backdrop__field--accent-2" data-intro />
            <div className="backdrop__field backdrop__field--sky" data-intro />
            <div className="backdrop__field backdrop__field--teal" data-intro />
            <div className="backdrop__grain" />
        </div>
    );
}

export function SkipLink() {
    const { t } = useI18n();
    return (
        <a className="skip-link" href="#main">
            {t.nav.skip}
        </a>
    );
}
