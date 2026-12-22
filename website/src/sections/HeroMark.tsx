import { animate, createAnimatable } from 'animejs';
import { useEffect, useRef } from 'react';
import logoUrl from '../assets/logo.svg';
import { mountLogo3D, type LogoScene, type MountDeps } from '../lib/logo3d';

/**
 * The hero's logo: the flat SVG first (it is in the prerendered page and rises with the heading),
 * then, once the page is idle and WebGL is there, the extruded chrome logo fades in over it and
 * sweeps round into a slow turn. Without WebGL the flat logo simply stays.
 */
export function HeroMark({ deps }: { deps?: MountDeps }) {
    const host = useRef<HTMLDivElement>(null);
    const flat = useRef<HTMLImageElement>(null);

    useEffect(() => {
        const el = host.current;
        const img = flat.current;
        if (!el) return;
        const media = window.matchMedia('(prefers-reduced-motion: reduce)');
        const still = media.matches;
        let alive = true;
        let scene: LogoScene | null = null;
        let stopPointer = () => {};
        mountLogo3D(el, { still, cancelled: () => !alive }, deps).then((r) => {
            if (r === 'fallback' || r === 'cancelled') return;
            if (!alive) {
                r.dispose();
                return;
            }
            scene = r;
            el.dataset.ready = '';
            if (still) {
                if (img) img.style.opacity = '0';
                return;
            }
            animate(r.canvas, { opacity: [0, 1], scale: [0.92, 1], duration: 1400, ease: 'out(4)' });
            if (img) animate(img, { opacity: [1, 0], scale: [1, 0.96], duration: 700, ease: 'out(2)' });
            animate(r.state, { enter: [1, 0], duration: 2400, ease: 'out(4)' });
            if (window.matchMedia('(hover: hover) and (pointer: fine)').matches) {
                // A mouse tilts the logo a little toward itself.
                const lean = createAnimatable(r.state, { tiltX: 1100, tiltY: 1100, ease: 'out(3)' });
                const onMove = (e: PointerEvent) => {
                    lean.tiltX((e.clientX / window.innerWidth - 0.5) * 0.5);
                    lean.tiltY((e.clientY / window.innerHeight - 0.5) * 0.3);
                };
                window.addEventListener('pointermove', onMove, { passive: true });
                stopPointer = () => window.removeEventListener('pointermove', onMove);
            }
        });
        return () => {
            alive = false;
            stopPointer();
            scene?.dispose();
            delete el.dataset.ready;
            if (img) img.style.opacity = '';
        };
    }, [deps]);

    return (
        <div className="hero__mark" aria-hidden="true">
            <img ref={flat} className="hero__logo-flat" src={logoUrl} alt="" width="420" height="420" decoding="async" />
            <div className="hero__logo3d" ref={host} />
        </div>
    );
}
