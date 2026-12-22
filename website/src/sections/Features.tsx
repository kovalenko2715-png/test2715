import { animate, createTimeline, stagger } from 'animejs';
import { useRef } from 'react';
import animatorUrl from '../assets/screens/animator.webp';
import codeEditorUrl from '../assets/screens/code-editor.webp';
import htmlUiUrl from '../assets/screens/html-ui.webp';
import lights2dUrl from '../assets/screens/lights-2d.webp';
import titleDesignerUrl from '../assets/screens/title-designer.webp';
import { ArrowIcon } from '../components/Icons';
import { useI18n, type Dict } from '../i18n';
import { LINKS } from '../lib/links';
import { scrub, useMotion, whenVisible } from '../lib/motion';

interface Card {
    key: keyof Dict['features']['cards'];
    img: string;
    w: number;
    h: number;
    href: string;
}

const CARDS: Card[] = [
    { key: 'animator', img: animatorUrl, w: 960, h: 593, href: LINKS.animator },
    { key: 'titles', img: titleDesignerUrl, w: 960, h: 593, href: LINKS.titleDesigner },
    { key: 'lights', img: lights2dUrl, w: 1092, h: 320, href: LINKS.sprites },
    { key: 'htmlui', img: htmlUiUrl, w: 960, h: 593, href: LINKS.htmlUi },
    { key: 'code', img: codeEditorUrl, w: 960, h: 593, href: LINKS.luaApi },
];

export function Features() {
    const { t } = useI18n();
    const root = useRef<HTMLElement>(null);

    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;

        const head = el.querySelector('.section-head');
        if (head) {
            animate(head.querySelectorAll('[data-reveal]'), {
                opacity: [0, 1],
                y: [28, 0],
                duration: 1000,
                delay: stagger(90),
                ease: 'out(4)',
                autoplay: whenVisible(head),
            });
        }

        // Each picture opens out of a smaller window as its card arrives, then drifts against the
        // scroll inside its frame.
        el.querySelectorAll<HTMLElement>('.card').forEach((card) => {
            const media = card.querySelector('.card__media');
            const img = card.querySelector('.card__media img');
            const body = card.querySelectorAll('.card__body > *');
            createTimeline({ autoplay: whenVisible(card, '8%'), defaults: { ease: 'out(4)' } })
                .add(card, { opacity: [0, 1], y: [48, 0], duration: 1100 }, 0)
                .add(media ?? [], { clipPath: ['inset(10% 8% 10% 8% round 18px)', 'inset(0% 0% 0% 0% round 18px)'], duration: 1300 }, 80)
                .add(img ?? [], { scale: [1.22, 1.06], duration: 1600 }, 80)
                .add(body, { opacity: [0, 1], y: [16, 0], duration: 800, delay: stagger(70) }, 320);
            if (img) animate(img, { y: ['-3.5%', '3.5%'], ease: 'linear', autoplay: scrub(card) });
        });
    });

    return (
        <section className="section features" id="features" ref={root} aria-labelledby="features-title">
            <div className="wrap">
                <div className="section-head">
                    <h2 className="h2" id="features-title" data-reveal>
                        {t.features.title}
                    </h2>
                    <p className="lead" data-reveal>
                        {t.features.lead}
                    </p>
                </div>
                <div className="bento">
                    {CARDS.map((c) => {
                        const copy = t.features.cards[c.key];
                        return (
                            <article className={`card glass card--${c.key}`} key={c.key}>
                                <div className="card__media">
                                    <div className="card__zoom">
                                        <img src={c.img} width={c.w} height={c.h} alt={copy.alt} loading="lazy" decoding="async" />
                                    </div>
                                </div>
                                <div className="card__body">
                                    <h3 className="h3">{copy.title}</h3>
                                    <p className="body">{copy.text}</p>
                                    <a className="text-link" href={c.href}>
                                        {copy.link} <ArrowIcon />
                                    </a>
                                </div>
                            </article>
                        );
                    })}
                </div>
            </div>
        </section>
    );
}
