import { animate, createTimeline, stagger } from 'animejs';
import { useRef } from 'react';
import logoUrl from '../assets/logo.svg';
import { ArrowIcon, GitHubIcon, HeartIcon } from '../components/Icons';
import { useI18n, type Dict } from '../i18n';
import { LINKS } from '../lib/links';
import { useMotion, whenVisible } from '../lib/motion';

const CARDS: { key: keyof Dict['community']['cards']; href: string }[] = [
    { key: 'star', href: LINKS.github },
    { key: 'bug', href: LINKS.issues },
    { key: 'pr', href: LINKS.contributing },
    { key: 'docs', href: LINKS.features },
];

export function Community() {
    const { t } = useI18n();
    const c = t.community;
    const root = useRef<HTMLElement>(null);

    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;
        const panel = el.querySelector('.community');
        if (!panel) return;
        createTimeline({ autoplay: whenVisible(panel, '10%'), defaults: { ease: 'out(4)' } })
            .add(panel, { opacity: [0, 1], scale: [0.97, 1], duration: 1200 }, 0)
            .add(panel.querySelector('.community__mascot') ?? [], { y: [60, 0], rotate: [12, 0], opacity: [0, 1], duration: 1400, ease: 'outElastic(1, .75)' }, 200)
            .add(panel.querySelectorAll('[data-reveal]'), { opacity: [0, 1], y: [24, 0], duration: 900, delay: stagger(80) }, 250)
            .add(panel.querySelectorAll('.ccard'), { opacity: [0, 1], y: [30, 0], duration: 900, delay: stagger(80) }, 500);
        animate(panel.querySelector('.community__mascot img') ?? [], { rotate: [-3, 3], duration: 2600, loop: true, alternate: true, ease: 'inOut(2)', delay: 1600 });
    });

    return (
        <section className="section" id="community" ref={root} aria-labelledby="community-title">
            <div className="wrap">
                <div className="community glass">
                    <div className="community__mascot" aria-hidden="true">
                        <img src={logoUrl} alt="" width="120" height="120" loading="lazy" />
                    </div>
                    <div className="community__head">
                        <h2 className="h2" id="community-title" data-reveal>
                            {c.title}
                        </h2>
                        <p className="lead" data-reveal>
                            {c.lead.before}
                            <a className="inline-link" href={LINKS.doriax}>
                                Doriax
                            </a>
                            {c.lead.after}
                        </p>
                        <a className="btn btn--primary" href={LINKS.github} data-reveal>
                            <GitHubIcon /> {c.github}
                        </a>
                        <div className="sponsor-card" data-reveal>
                            <p>{c.sponsorText}</p>
                            <a className="btn btn--sponsor btn--small" href={LINKS.sponsor}>
                                <HeartIcon className="heart" /> {c.sponsor}
                            </a>
                        </div>
                    </div>
                    <ul className="community__cards">
                        {CARDS.map((card) => (
                            <li key={card.key}>
                                <a className="ccard" href={card.href}>
                                    <span className="ccard__title">
                                        {c.cards[card.key].title} <ArrowIcon />
                                    </span>
                                    <span className="ccard__text">{c.cards[card.key].text}</span>
                                </a>
                            </li>
                        ))}
                    </ul>
                </div>
            </div>
        </section>
    );
}
