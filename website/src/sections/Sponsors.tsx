import { animate, stagger, type JSAnimation } from 'animejs';
import { useRef } from 'react';
import { useI18n } from '../i18n';
import { useMotion, whenVisible } from '../lib/motion';
import { SPONSORS, sponsorLayout, type Sponsor } from '../lib/sponsors';

// In the marquee, each half of the loop holds at least this many logos so the strip is full on a wide screen.
const MIN_PER_GROUP = 8;
const SPEED_PX_PER_S = 38;

function Logo({ s, echo }: { s: Sponsor; echo: boolean }) {
    const { lang } = useI18n();
    return (
        <a className="marquee__link" href={s.href} tabIndex={echo ? -1 : undefined} aria-label={`${s.name}: ${s.gives[lang]}`}>
            <img src={s.logo} width={s.width} height={s.height} alt={s.name} loading="lazy" decoding="async" />
        </a>
    );
}

/**
 * "Sponsored by". A short list is a still, centred row with each logo once; a long one
 * (sponsors.ts, MARQUEE_MIN_SPONSORS) is an endless strip: the list is drawn twice and the track
 * slides by one copy's width before it wraps, so the seam never shows. Hover or focus eases the
 * strip to a stop; reduced motion shows the list once, still.
 */
export function Sponsors({ list = SPONSORS }: { list?: Sponsor[] }) {
    const { t } = useI18n();
    const root = useRef<HTMLElement>(null);
    const layout = sponsorLayout(list.length);
    const repeat = Math.max(1, Math.ceil(MIN_PER_GROUP / list.length));

    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;

        if (layout === 'row') {
            animate(el.querySelectorAll('.sponsors__label, .sponsors__row .marquee__link'), {
                opacity: [0, 1],
                y: [18, 0],
                scale: [0.96, 1],
                duration: 1000,
                delay: stagger(110),
                ease: 'out(4)',
                autoplay: whenVisible(el, '4%'),
            });
            return;
        }

        const track = el.querySelector<HTMLElement>('.marquee__track');
        const group = el.querySelector<HTMLElement>('.marquee__group');
        if (!track || !group) return;
        animate(el.querySelectorAll('.sponsors__label, .marquee'), {
            opacity: [0, 1],
            y: [16, 0],
            duration: 900,
            delay: stagger(120),
            ease: 'out(4)',
            autoplay: whenVisible(el, '4%'),
        });

        // One group's width plus the gap after it: sliding by exactly that lands on the copy.
        const span = () => group.offsetWidth + parseFloat(getComputedStyle(track).columnGap || '0');
        const start = () => animate(track, { x: [0, -span()], duration: (span() / SPEED_PX_PER_S) * 1000, ease: 'linear', loop: true });
        let loop: JSAnimation = start();
        // The playback rate eases down and up rather than the strip stopping dead. (A rate of exactly 0
        // would divide by zero in the timer, so it slows to a crawl and then pauses.)
        let held = 0;
        const hold = () => {
            held++;
            animate(loop, { speed: 0.02, duration: 450, ease: 'out(2)', onComplete: () => held && loop.pause() });
        };
        const release = () => {
            held = Math.max(0, held - 1);
            if (held) return;
            loop.play();
            animate(loop, { speed: 1, duration: 700, ease: 'out(2)' });
        };
        const marquee = el.querySelector<HTMLElement>('.marquee');
        marquee?.addEventListener('pointerenter', hold);
        marquee?.addEventListener('pointerleave', release);
        marquee?.addEventListener('focusin', hold);
        marquee?.addEventListener('focusout', release);

        let t = 0;
        const onResize = () => {
            clearTimeout(t);
            t = window.setTimeout(() => {
                loop.revert();
                loop = start();
            }, 200);
        };
        window.addEventListener('resize', onResize);
        return () => {
            marquee?.removeEventListener('pointerenter', hold);
            marquee?.removeEventListener('pointerleave', release);
            marquee?.removeEventListener('focusin', hold);
            marquee?.removeEventListener('focusout', release);
            window.removeEventListener('resize', onResize);
            clearTimeout(t);
            loop.revert();
        };
    });

    const group = (copy: boolean) => (
        <ul className="marquee__group" aria-hidden={copy || undefined}>
            {Array.from({ length: repeat }, (_, k) =>
                list.map((s) => {
                    const echo = copy || k > 0;
                    return (
                        <li key={`${k}-${s.name}`} className="marquee__item" aria-hidden={echo || undefined}>
                            <Logo s={s} echo={echo} />
                        </li>
                    );
                }),
            )}
        </ul>
    );

    return (
        <section className={`sponsors sponsors--${layout}`} ref={root} aria-labelledby="sponsors-title">
            <div className="wrap sponsors__inner">
                <h2 className="sponsors__label" id="sponsors-title">
                    {t.sponsors.title}
                </h2>
                {layout === 'row' ? (
                    <ul className="sponsors__row">
                        {list.map((s) => (
                            <li key={s.name}>
                                <Logo s={s} echo={false} />
                            </li>
                        ))}
                    </ul>
                ) : (
                    <div className="marquee">
                        <div className="marquee__track">
                            {group(false)}
                            {group(true)}
                        </div>
                    </div>
                )}
            </div>
        </section>
    );
}
