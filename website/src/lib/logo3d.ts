/**
 * Starts the hero's 3D logo without ever standing in the way of the page: no WebGL means the flat
 * logo stays, and three.js (its own chunk, lib/logoScene.ts) is only fetched once the page has loaded
 * and the browser is idle, so it is never part of the first paint or the largest one.
 */

export interface CanvasLike {
    getContext(id: string, options?: unknown): unknown;
}

export function hasWebGL(makeCanvas: () => CanvasLike | null): boolean {
    try {
        const c = makeCanvas();
        if (!c) return false;
        return Boolean(c.getContext('webgl2') ?? c.getContext('webgl'));
    } catch {
        return false;
    }
}

export interface LogoScene {
    canvas: HTMLCanvasElement;
    /** Values the page's anime.js tweens drive; the render loop reads them every frame. */
    state: { enter: number; tiltX: number; tiltY: number };
    dispose(): void;
}

export interface MountDeps {
    webgl(): boolean;
    idle(): Promise<void>;
    load(): Promise<{ createLogoScene(host: HTMLElement, options: { still: boolean }): LogoScene }>;
}

export const browserDeps: MountDeps = {
    webgl: () => hasWebGL(() => document.createElement('canvas')),
    idle: () =>
        new Promise((resolve) => {
            const go = () => {
                const ric = (window as Window & { requestIdleCallback?: (cb: () => void, o?: { timeout: number }) => number })
                    .requestIdleCallback;
                if (ric) ric(() => resolve(), { timeout: 1500 });
                else setTimeout(resolve, 300);
            };
            if (document.readyState === 'complete') go();
            else window.addEventListener('load', go, { once: true });
        }),
    load: () => import('./logoScene'),
};

/** The scene, or 'fallback' when the flat logo should stay (no WebGL, or the scene failed to start). */
export async function mountLogo3D(
    host: HTMLElement,
    options: { still: boolean; cancelled?: () => boolean },
    deps: MountDeps = browserDeps,
): Promise<LogoScene | 'fallback' | 'cancelled'> {
    if (!deps.webgl()) return 'fallback';
    await deps.idle();
    if (options.cancelled?.()) return 'cancelled';
    try {
        const { createLogoScene } = await deps.load();
        if (options.cancelled?.()) return 'cancelled';
        return createLogoScene(host, { still: options.still });
    } catch {
        return 'fallback';
    }
}
