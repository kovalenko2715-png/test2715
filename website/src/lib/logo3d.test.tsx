import { renderToString } from 'react-dom/server';
import { describe, expect, it, vi } from 'vitest';
import { HeroMark } from '../sections/HeroMark';
import { hasWebGL, mountLogo3D, type LogoScene, type MountDeps } from './logo3d';
import { matcapPixels } from './matcap';

const host = {} as HTMLElement;

function deps(webgl: boolean, scene?: Partial<LogoScene>): MountDeps & { load: ReturnType<typeof vi.fn> } {
    return {
        webgl: () => webgl,
        idle: () => Promise.resolve(),
        load: vi.fn(async () => ({ createLogoScene: () => scene as LogoScene })),
    };
}

describe('hasWebGL', () => {
    it('is false without a canvas, without a context, or when asking throws', () => {
        expect(hasWebGL(() => null)).toBe(false);
        expect(hasWebGL(() => ({ getContext: () => null }))).toBe(false);
        expect(
            hasWebGL(() => ({
                getContext: () => {
                    throw new Error('blocked');
                },
            })),
        ).toBe(false);
        expect(
            hasWebGL(() => {
                throw new Error('no DOM');
            }),
        ).toBe(false);
    });

    it('is true with WebGL 2 or WebGL 1', () => {
        expect(hasWebGL(() => ({ getContext: (id) => (id === 'webgl2' ? {} : null) }))).toBe(true);
        expect(hasWebGL(() => ({ getContext: (id) => (id === 'webgl' ? {} : null) }))).toBe(true);
    });
});

describe('mountLogo3D', () => {
    it('keeps the flat logo without WebGL and never downloads three.js', async () => {
        const d = deps(false);
        expect(await mountLogo3D(host, { still: false }, d)).toBe('fallback');
        expect(d.load).not.toHaveBeenCalled();
    });

    it('keeps the flat logo when the scene fails to start', async () => {
        const d: MountDeps = {
            webgl: () => true,
            idle: () => Promise.resolve(),
            load: async () => ({
                createLogoScene: () => {
                    throw new Error('context lost');
                },
            }),
        };
        expect(await mountLogo3D(host, { still: false }, d)).toBe('fallback');
    });

    it('loads the scene after the page is idle when WebGL works', async () => {
        const scene = { state: { enter: 1, tiltX: 0, tiltY: 0 } };
        const d = deps(true, scene);
        let release!: () => void;
        const idle = new Promise<void>((resolve) => {
            release = resolve;
        });
        d.idle = () => idle;
        const mounted = mountLogo3D(host, { still: true }, d);
        expect(d.load).not.toHaveBeenCalled();
        release();
        expect(await mounted).toBe(scene);
        expect(d.load).toHaveBeenCalledTimes(1);
    });

    it('stops if the hero went away while it waited', async () => {
        const d = deps(true, {});
        let cancelled = false;
        d.idle = async () => {
            cancelled = true;
        };
        expect(await mountLogo3D(host, { still: false, cancelled: () => cancelled }, d)).toBe('cancelled');
        expect(d.load).not.toHaveBeenCalled();
    });
});

describe('HeroMark', () => {
    it('prerenders the flat logo and an empty slot for the 3D one', () => {
        const html = renderToString(<HeroMark />);
        expect(html).toMatch(/<img[^>]+logo[^>]*\.svg/);
        expect(html).not.toContain('<canvas');
    });
});

describe('matcapPixels', () => {
    it('is white metal for the white parts: bright everywhere, never grey', () => {
        const size = 64;
        const px = matcapPixels(size, 'white');
        let darkest = 765;
        for (let i = 0; i < px.length; i += 4) darkest = Math.min(darkest, px[i]! + px[i + 1]! + px[i + 2]!);
        expect(darkest / 3).toBeGreaterThan(170);
    });

    it('is black chrome for the lines: a dark centre, bright highlights, an opaque texture', () => {
        const size = 64;
        const px = matcapPixels(size, 'black');
        const at = (x: number, y: number) => Array.from(px.slice((y * size + x) * 4, (y * size + x) * 4 + 4));
        const centre = at(32, 32);
        expect(Math.max(...centre.slice(0, 3))).toBeLessThan(60);
        let brightest = 0;
        for (let i = 0; i < px.length; i += 4) brightest = Math.max(brightest, px[i]! + px[i + 1]! + px[i + 2]!);
        expect(brightest).toBeGreaterThan(600);
        expect(px.every((v, i) => i % 4 !== 3 || v === 255)).toBe(true);
    });
});
