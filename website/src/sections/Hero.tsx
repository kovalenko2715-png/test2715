import { animate, createAnimatable, createTimeline, onScroll, stagger } from 'animejs';
import { Fragment, useRef, type CSSProperties } from 'react';
import hero960Url from '../assets/screens/hero-960.webp';
import heroUrl from '../assets/screens/hero.webp';
import { DownloadButton } from '../components/DownloadButton';
import { ArrowIcon } from '../components/Icons';
import { useI18n } from '../i18n';
import { refract, supportsRefraction } from '../lib/glass';
import { LINKS } from '../lib/links';
import { useMotion } from '../lib/motion';
import type { NightlyState } from '../lib/releases';
import { HeroMark } from './HeroMark';
import { Sponsors } from './Sponsors';

/** Splits a heading into masked words the intro can lift one by one, in the prerendered HTML itself. */
export function Words({ text, start = 0 }: { text: string; start?: number }) {
    const words = text.split(' ');
    return (
        <>
            {words.map((w, i) => (
                <Fragment key={i}>
                    <span className="w" style={{ '--i': start + i } as CSSProperties}>
                        <span>{w}</span>
                    </span>
                    {i < words.length - 1 ? ' ' : null}
                </Fragment>
            ))}
        </>
    );
}

// Where each panel sits on hero.webp (1600 x 900), in percent of the image.
const CALLOUTS = [
    { key: 'hierarchy', x: 9, y: 22, side: 'right' },
    { key: 'scene', x: 40, y: 47, side: 'right' },
    { key: 'inspector', x: 86, y: 30, side: 'left' },
    { key: 'project', x: 22, y: 80, side: 'right' },
    { key: 'play', x: 49, y: 3.4, side: 'below' },
] as const;

const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));

// The fixed nav's bottom edge on wide screens: its 14px offset plus its 84px height (base.css).
const NAV_BOTTOM = 98;

export function Hero({ state }: { state: NightlyState }) {
    const { t } = useI18n();
    const h = t.hero;
    const root = useRef<HTMLElement>(null);

    useMotion(root, (scope) => {
        const { reduce, wide, fine } = scope.matches;
        const el = root.current;
        if (!el) return;
        const html = document.documentElement;
        const cleanups: (() => void)[] = [];
        const fields = document.querySelectorAll<HTMLElement>('.backdrop__field');

        if (reduce) {
            html.classList.remove('js-intro');
            return;
        }

        createTimeline({ defaults: { ease: 'out(4)' } })
            .add(fields, { opacity: [0, 0.55], duration: 1800, ease: 'out(2)' }, 0)
            .add(document.querySelector('.nav__bar') ?? [], { opacity: [0, 1], y: [-18, 0], duration: 900 }, 120)
            .add('.dl__row--dock', { opacity: [0, 1], y: [22, 0], scale: [0.96, 1], duration: 1100 }, 680)
            .add('.hero__dock .dl__meta', { opacity: [0, 1], duration: 900 }, 900);
        // The heading, the lead and the editor window rise in CSS from the first paint (home.css), so
        // the largest paint never waits for this script; the timeline above choreographs the rest
        // around them. Its from-values are applied now, so the CSS that hid its pieces can go.
        html.classList.remove('js-intro');

        if (fine) {
            // The download button leans toward a pointer that comes near it.
            const btn = el.querySelector<HTMLElement>('[data-magnet]');
            const dock = el.querySelector<HTMLElement>('.hero__dock');
            let stopMagnet = () => {};
            if (btn && dock) {
                const magnet = createAnimatable(btn, { x: 500, y: 500, ease: 'out(3)' });
                const onDock = (e: PointerEvent) => {
                    const r = btn.getBoundingClientRect();
                    magnet.x(clamp((e.clientX - (r.left + r.width / 2)) * 0.12, -8, 8));
                    magnet.y(clamp((e.clientY - (r.top + r.height / 2)) * 0.18, -5, 5));
                };
                const onOut = () => {
                    magnet.x(0);
                    magnet.y(0);
                };
                dock.addEventListener('pointermove', onDock);
                dock.addEventListener('pointerleave', onOut);
                stopMagnet = () => {
                    dock.removeEventListener('pointermove', onDock);
                    dock.removeEventListener('pointerleave', onOut);
                };
            }
            cleanups.push(stopMagnet);
        }

        // The light fields drift while the hero is on screen and rest once it scrolls away, so the
        // glass further down only re-blurs when the page moves.
        const drift = [
            animate(document.querySelector('.backdrop__field--accent') ?? [], { x: [0, -90], y: [0, 70], scale: [1, 1.12], duration: 19000, loop: true, alternate: true, ease: 'inOut(2)' }),
            animate(document.querySelector('.backdrop__field--teal') ?? [], { x: [0, 110], y: [0, -60], scale: [1, 1.15], duration: 23000, loop: true, alternate: true, ease: 'inOut(2)' }),
            animate(document.querySelector('.backdrop__field--accent-2') ?? [], { x: [0, -140], y: [0, 90], duration: 17000, loop: true, alternate: true, ease: 'inOut(2)' }),
            animate(document.querySelector('.backdrop__field--sky') ?? [], { x: [0, 120], y: [0, -80], duration: 21000, loop: true, alternate: true, ease: 'inOut(2)' }),
        ];
        onScroll({
            target: el,
            enter: 'end start',
            leave: 'start end',
            onEnter: () => drift.forEach((a) => a.play()),
            onLeave: () => drift.forEach((a) => a.pause()),
        });

        const dock = el.querySelector<HTMLElement>('.dl__row--dock');
        if (dock && supportsRefraction()) cleanups.push(refract(dock, { radius: 36, bezel: 18, strength: 40 }));

        // Scrolling through the hero lays the editor window flat, brings it up to fill the screen
        // and labels its panels.
        if (wide) {
            const track = el.querySelector<HTMLElement>('.hero__track') ?? el;
            const frame = el.querySelector<HTMLElement>('.frame');
            const stage = el.querySelector<HTMLElement>('.hero__stage');
            // Where the window ends up: just under the nav, scaled down if the screen is too short for it.
            const top = () => NAV_BOTTOM + 16;
            const lift = () => (stage ? stage.offsetTop - top() : 400);
            const fit = () => (stage ? Math.min(1, (window.innerHeight - top() - 20) / stage.offsetHeight) : 1);
            const scrubbed = createTimeline({
                defaults: { ease: 'linear' },
                autoplay: onScroll({ target: track, enter: 'start start', leave: 'end end', sync: 0.8 }),
            })
                .add(frame ?? [], {
                    rotateX: [28, 0],
                    scale: { from: 0.92, to: () => fit() },
                    y: { from: 0, to: () => -lift() },
                    duration: 1000,
                    ease: 'inOut(2)',
                }, 0)
                .add('.hero__copy', { opacity: [1, 0], y: [0, -80], duration: 520, ease: 'in(2)' }, 0)
                .add('.hero__mark', { opacity: [1, 0], y: [0, -120], duration: 600, ease: 'in(2)' }, 0)
                .add('.callout__card', { opacity: [0, 1], scale: [0.85, 1], x: [-10, 0], duration: 260, delay: stagger(150), ease: 'out(3)' }, 1000)
                .add('.callout__dot', { scale: [0, 1], duration: 200, delay: stagger(150) }, 980)
                .add({}, { duration: 300 });
            let t = 0;
            const onResize = () => {
                clearTimeout(t);
                t = window.setTimeout(() => scrubbed.refresh(), 150);
            };
            window.addEventListener('resize', onResize);
            cleanups.push(() => {
                window.removeEventListener('resize', onResize);
                clearTimeout(t);
            });
        }
        return () => cleanups.forEach((f) => f());
    });

    return (
        <section className="hero" ref={root} aria-labelledby="hero-title">
            <div className="hero__track">
                <div className="hero__pin">
                    <div className="wrap hero__top">
                        <div className="hero__copy">
                            <h1 className="h1 hero__title" id="hero-title">
                                <Words text={h.title[0]} /> <Words text={h.title[1]} start={h.title[0].split(' ').length} />
                            </h1>
                            <p className="lead hero__lead">{h.lead}</p>
                            <div className="hero__dock" data-intro>
                                <DownloadButton state={state} hero />
                            </div>
                            <p className="hero__note small">
                                {h.note.before}
                                <code>main</code>
                                {h.note.after}
                            </p>
                        </div>
                        <HeroMark />
                    </div>
                    <div className="wrap hero__stage">
                        <div className="frame-intro">
                            <figure className="frame glass">
                                <div className="frame__bar" aria-hidden="true">
                                    <span />
                                    <span />
                                    <span />
                                </div>
                                <div className="frame__shot">
                                    <img
                                        src={heroUrl}
                                        srcSet={`${hero960Url} 960w, ${heroUrl} 1600w`}
                                        sizes="(min-width: 1340px) 1240px, calc(100vw - 40px)"
                                        width="1600"
                                        height="900"
                                        alt={h.shotAlt}
                                        fetchPriority="high"
                                        decoding="async"
                                    />
                                    <ul className="callouts">
                                        {CALLOUTS.map((c) => (
                                            <li
                                                key={c.key}
                                                className={`callout callout--${c.side}`}
                                                style={{ left: `${c.x}%`, top: `${c.y}%` }}
                                            >
                                                <span className="callout__dot" aria-hidden="true" />
                                                <span className="callout__card glass">
                                                    <strong>{h.callouts[c.key].name}</strong>
                                                    <span>{h.callouts[c.key].text}</span>
                                                </span>
                                            </li>
                                        ))}
                                    </ul>
                                </div>
                            </figure>
                        </div>
                    </div>
                </div>
            </div>
            <Sponsors />
            <div className="wrap showcase" id="editor">
                <div className="showcase__copy">
                    <h2 className="h2" data-reveal>
                        {h.showcaseTitle}
                    </h2>
                    <div className="showcase__side">
                        <p className="lead" data-reveal>
                            {h.showcaseLead}
                        </p>
                        <a className="text-link" href={LINKS.glossary} data-reveal>
                            {h.glossary} <ArrowIcon />
                        </a>
                    </div>
                </div>
                <ul className="showcase__facts">
                    {h.facts.map((f) => (
                        <li data-fact key={f}>
                            {f}
                        </li>
                    ))}
                </ul>
            </div>
        </section>
    );
}
