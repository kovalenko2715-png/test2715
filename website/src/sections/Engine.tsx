import { animate, stagger } from 'animejs';
import { useEffect, useRef, useState, type KeyboardEvent } from 'react';
import { ArrowIcon } from '../components/Icons';
import { useI18n, type Dict } from '../i18n';
import { doc, LINKS } from '../lib/links';
import { useMotion, whenVisible } from '../lib/motion';

// The areas and highlights of README.md's feature table; their names and items are in the dictionaries.
const AREAS: { id: keyof Dict['engine']['areas']; guide: string }[] = [
    { id: 'rendering', guide: doc('docs/rendering/shadows.md') },
    { id: '2d', guide: doc('docs/tilemaps.md') },
    { id: 'world', guide: doc('docs/terrain.md') },
    { id: 'animation', guide: doc('docs/animation-clips.md') },
    { id: 'physics', guide: doc('docs/mcp/guide/physics.md') },
    { id: 'ui', guide: LINKS.htmlUi },
    { id: 'audio', guide: doc('docs/mcp/guide/audio.md') },
    { id: 'editor', guide: LINKS.features },
];

export function Engine() {
    const { t } = useI18n();
    const root = useRef<HTMLElement>(null);
    const [active, setActive] = useState(0);
    const tabs = useRef<(HTMLButtonElement | null)[]>([]);
    const first = useRef(true);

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
        const panel = el.querySelector('.engine');
        if (panel) {
            animate(el.querySelectorAll('.engine__tab'), {
                opacity: [0, 1],
                x: [-18, 0],
                duration: 800,
                delay: stagger(45),
                ease: 'out(4)',
                autoplay: whenVisible(panel),
            });
            animate(el.querySelector('.engine__panel') ?? [], {
                opacity: [0, 1],
                scale: [0.97, 1],
                duration: 1100,
                ease: 'out(4)',
                autoplay: whenVisible(panel),
            });
        }
    });

    // A new area's items arrive one after another; the lit pill slides to the selected tab.
    useEffect(() => {
        const el = root.current;
        if (!el) return;
        const reduce = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
        const pill = el.querySelector<HTMLElement>('.engine__pill');
        const tab = tabs.current[active];
        if (pill && tab) {
            const y = tab.offsetTop;
            if (first.current || reduce) pill.style.transform = `translateY(${y}px)`;
            else animate(pill, { y, duration: 520, ease: 'out(4)' });
        }
        if (first.current) {
            first.current = false;
            return;
        }
        if (reduce) return;
        animate(el.querySelectorAll('.engine__item'), {
            opacity: [0, 1],
            y: [14, 0],
            duration: 560,
            delay: stagger(40),
            ease: 'out(3)',
        });
    }, [active]);

    const onKeyDown = (e: KeyboardEvent) => {
        const n = AREAS.length;
        let next = -1;
        if (e.key === 'ArrowDown' || e.key === 'ArrowRight') next = (active + 1) % n;
        else if (e.key === 'ArrowUp' || e.key === 'ArrowLeft') next = (active - 1 + n) % n;
        else if (e.key === 'Home') next = 0;
        else if (e.key === 'End') next = n - 1;
        if (next < 0) return;
        e.preventDefault();
        setActive(next);
        tabs.current[next]?.focus();
    };

    const area = AREAS[active]!;
    const copy = t.engine.areas[area.id];

    return (
        <section className="section" id="engine" ref={root} aria-labelledby="engine-title">
            <div className="wrap">
                <div className="section-head">
                    <h2 className="h2" id="engine-title" data-reveal>
                        {t.engine.title}
                    </h2>
                    <p className="lead" data-reveal>
                        {t.engine.lead}
                    </p>
                </div>
                <div className="engine">
                    <div className="engine__tabs" role="tablist" aria-label={t.engine.tabs} aria-orientation="vertical" onKeyDown={onKeyDown}>
                        <span className="engine__pill" aria-hidden="true" />
                        {AREAS.map((a, i) => (
                            <button
                                key={a.id}
                                ref={(b) => {
                                    tabs.current[i] = b;
                                }}
                                type="button"
                                role="tab"
                                id={`engine-tab-${a.id}`}
                                aria-selected={i === active}
                                aria-controls="engine-panel"
                                tabIndex={i === active ? 0 : -1}
                                className="engine__tab"
                                onClick={() => setActive(i)}
                            >
                                {t.engine.areas[a.id].name}
                            </button>
                        ))}
                    </div>
                    <div
                        className="engine__panel glass"
                        role="tabpanel"
                        id="engine-panel"
                        aria-labelledby={`engine-tab-${area.id}`}
                    >
                        <h3 className="h3 engine__name">{copy.name}</h3>
                        <ul className="engine__list">
                            {copy.items.map((item) => (
                                <li className="engine__item" key={item}>
                                    {item}
                                </li>
                            ))}
                        </ul>
                        <a className="text-link engine__guide" href={area.guide}>
                            {copy.guide} <ArrowIcon />
                        </a>
                    </div>
                </div>
            </div>
        </section>
    );
}
