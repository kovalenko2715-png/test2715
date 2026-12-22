import { animate, createTimeline, stagger } from 'animejs';
import { createDrawable } from 'animejs/svg';
import { useRef, type ReactElement } from 'react';
import { AndroidIcon, AppleIcon, ArrowIcon, CheckIcon, LinuxIcon, PhoneIcon, WebIcon, WindowsIcon } from '../components/Icons';
import { useI18n } from '../i18n';
import { LINKS } from '../lib/links';
import { useMotion, whenVisible } from '../lib/motion';

// README.md, "Platforms".
const TARGETS: { name: string; icon: ReactElement; editor: boolean; graphics: string[] }[] = [
    { name: 'Windows', icon: <WindowsIcon />, editor: true, graphics: ['D3D11', 'OpenGL', 'Vulkan'] },
    { name: 'Linux', icon: <LinuxIcon />, editor: true, graphics: ['OpenGL', 'GLES3', 'Vulkan'] },
    { name: 'macOS', icon: <AppleIcon />, editor: true, graphics: ['Metal', 'OpenGL', 'Vulkan'] },
    { name: 'Android', icon: <AndroidIcon />, editor: false, graphics: ['GLES3'] },
    { name: 'iOS', icon: <PhoneIcon />, editor: false, graphics: ['Metal'] },
    { name: 'Web', icon: <WebIcon />, editor: false, graphics: ['WebGL2'] },
];

// AGENTS.md, "Invariants": the five backends every runtime feature works on.
const BACKENDS = ['OpenGL 4.1 core', 'GLES3 / WebGL2', 'Metal', 'Direct3D 11', 'Vulkan'];

const W = 1200;
const H = 200;
const MID = { x: W / 2, y: H / 2 };
const IN = TARGETS.map((_, i) => `M${((i + 0.5) * W) / TARGETS.length} 0 C ${((i + 0.5) * W) / TARGETS.length} ${H * 0.32}, ${MID.x} ${MID.y - H * 0.28}, ${MID.x} ${MID.y}`);
const OUT = BACKENDS.map((_, i) => `M${MID.x} ${MID.y} C ${MID.x} ${MID.y + H * 0.28}, ${((i + 0.5) * W) / BACKENDS.length} ${H * 0.68}, ${((i + 0.5) * W) / BACKENDS.length} ${H}`);

export function Platforms() {
    const { t } = useI18n();
    const p = t.platforms;
    const root = useRef<HTMLElement>(null);

    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;
        const cleanups: (() => void)[] = [];

        const head = el.querySelector('.section-head');
        if (head) {
            const counters = head.querySelectorAll<HTMLElement>('[data-count]');
            const tl = createTimeline({ autoplay: whenVisible(head), defaults: { ease: 'out(4)' } }).add(
                head.querySelectorAll('[data-reveal]'),
                { opacity: [0, 1], y: [28, 0], duration: 1000, delay: stagger(90) },
                0,
            );
            // The two numbers in the heading count up as it arrives.
            counters.forEach((c) => {
                const end = Number(c.dataset.count);
                const n = { v: 0 };
                c.textContent = '0';
                tl.add(n, { v: end, duration: 1100, ease: 'out(3)', onUpdate: () => {
                    c.textContent = String(Math.round(n.v));
                } }, 200);
            });
            cleanups.push(() => counters.forEach((c) => (c.textContent = c.dataset.count ?? '')));
        }

        const map = el.querySelector('.pmap');
        if (map) {
            const wires = createDrawable(map.querySelectorAll('.pmap__wire'));
            createTimeline({ autoplay: whenVisible(map, '10%'), defaults: { ease: 'out(4)' } })
                .add(map.querySelectorAll('.target'), { opacity: [0, 1], y: [30, 0], duration: 900, delay: stagger(70) }, 0)
                .add(map.querySelectorAll('.target__check'), { scale: [0, 1], duration: 700, delay: stagger(70), ease: 'outBack(2.2)' }, 400)
                .add(map.querySelectorAll('.target__gfx span'), { opacity: [0, 1], x: [-8, 0], duration: 500, delay: stagger(25) }, 500)
                .add(wires, { draw: ['0 0', '0 1'], duration: 900, delay: stagger(50), ease: 'inOut(2)' }, 600)
                .add(map.querySelector('.pmap__hub') ?? [], { opacity: [0, 1], scale: [0.6, 1], duration: 900, ease: 'outBack(1.6)' }, 1050)
                .add(map.querySelectorAll('.backend'), { opacity: [0, 1], y: [-16, 0], duration: 800, delay: stagger(70) }, 1250)
                .add(map.querySelectorAll('.pmap__pulse'), { opacity: [0, 1], duration: 400 }, 1700);
            // Light runs down the wires, from each target through sokol-gfx to the backends.
            animate(map.querySelectorAll('.pmap__pulse'), {
                strokeDashoffset: [0, -1000],
                duration: 4200,
                delay: stagger(260),
                loop: true,
                ease: 'linear',
            });
        }

        const notes = el.querySelector('.platforms__notes');
        if (notes) {
            animate(notes.children, {
                opacity: [0, 1],
                y: [24, 0],
                duration: 900,
                delay: stagger(90),
                ease: 'out(4)',
                autoplay: whenVisible(notes),
            });
        }
        return () => cleanups.forEach((f) => f());
    });

    return (
        <section className="section platforms" id="platforms" ref={root} aria-labelledby="platforms-title">
            <div className="wrap">
                <div className="section-head section-head--center">
                    <h2 className="h2" id="platforms-title" data-reveal>
                        <span className="num" data-count="6">6</span> {p.title.targets}
                        <br />
                        <span className="num" data-count="5">5</span> {p.title.backends}
                    </h2>
                    <p className="lead" data-reveal>
                        {p.lead.before}
                        <a className="inline-link" href={LINKS.sokol}>
                            sokol-gfx
                        </a>
                        {p.lead.after}
                    </p>
                </div>

                <div className="pmap">
                    <ul className="pmap__targets" aria-label={p.targets}>
                        {TARGETS.map((target) => (
                            <li className="target glass" key={target.name}>
                                <span className="target__icon">{target.icon}</span>
                                <span className="target__name">{target.name}</span>
                                <span className="target__role">
                                    <CheckIcon className="target__check" />
                                    {target.editor ? p.editorAndGames : p.games}
                                </span>
                                <span className="target__gfx" aria-label={p.graphics(target.graphics.join(', '))}>
                                    {target.graphics.map((g) => (
                                        <span key={g}>{g}</span>
                                    ))}
                                </span>
                            </li>
                        ))}
                    </ul>
                    <div className="pmap__wires" aria-hidden="true">
                        <svg viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none">
                            <defs>
                                <linearGradient id="pmap-wire" x1="0" y1="0" x2="0" y2="1">
                                    <stop offset="0" stopColor="#ffffff" stopOpacity="0.08" />
                                    <stop offset="0.5" style={{ stopColor: 'var(--accent-hi)' }} stopOpacity="0.75" />
                                    <stop offset="1" stopColor="#ffffff" stopOpacity="0.08" />
                                </linearGradient>
                            </defs>
                            {[...IN, ...OUT].map((d, i) => (
                                <g key={i}>
                                    <path className="pmap__wire" d={d} />
                                    <path className="pmap__pulse" d={d} pathLength={1000} />
                                </g>
                            ))}
                        </svg>
                        <span className="pmap__hub glass">sokol-gfx</span>
                    </div>
                    <ul className="pmap__backends" aria-label={p.backends}>
                        {BACKENDS.map((b) => (
                            <li className="backend glass" key={b}>
                                {b}
                            </li>
                        ))}
                    </ul>
                </div>

                <div className="platforms__notes">
                    {p.notes.map((n) => (
                        <p key={n.title}>
                            <strong>{n.title}</strong> {n.text}
                        </p>
                    ))}
                    <p>
                        <a className="text-link" href={LINKS.shipping}>
                            {p.shipping} <ArrowIcon />
                        </a>
                    </p>
                </div>
            </div>
        </section>
    );
}
