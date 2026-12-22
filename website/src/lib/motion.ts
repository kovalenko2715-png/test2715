import { createScope, onScroll, type Scope } from 'animejs';
import { useEffect, useEffectEvent, type RefObject } from 'react';

export const MEDIA = {
    reduce: '(prefers-reduced-motion: reduce)',
    wide: '(min-width: 1024px)',
    fine: '(hover: hover) and (pointer: fine)',
};

/**
 * Runs anime.js setup code in a scope rooted at `ref`: selectors resolve inside it, every animation
 * and scroll observer it creates is reverted on unmount, and the setup runs again when one of the
 * MEDIA queries flips (reduced motion switched on, a window resized past the wide breakpoint).
 */
export function useMotion(ref: RefObject<HTMLElement | null>, setup: (scope: Scope) => void | (() => void)): void {
    const run = useEffectEvent(setup);
    useEffect(() => {
        if (!ref.current) return;
        const scope = createScope({ root: ref, mediaQueries: MEDIA }).add((self) => run(self as Scope));
        return () => scope.revert();
    }, [ref]);
}

/** Plays once, when the top of `target` comes `offset` above the bottom of the viewport. */
export function whenVisible(target: Element, offset = '12%') {
    return onScroll({ target, enter: `end-=${offset} start`, repeat: false });
}

/** Scrubs with the scroll while `target` crosses the viewport, smoothed a little. */
export function scrub(target: Element, enter = 'end start', leave = 'start end', smooth = 0.75) {
    return onScroll({ target, enter, leave, sync: smooth });
}

export const EASE_OUT = 'out(4)';
export const EASE_OUT_SOFT = 'out(3)';
