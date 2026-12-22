import { useEffect, useState, useSyncExternalStore } from 'react';
import { desktopPlatformFor, type DesktopPlatform } from './os';
import { getNightly, type NightlyState } from './releases';

const noSubscribe = () => () => {};

/**
 * The visitor's desktop platform. `undefined` while prerendered and hydrating (the HTML must not
 * depend on the visitor), `null` when there is none to offer (a phone, ChromeOS, ARM Linux).
 */
export function useDesktopPlatform(): DesktopPlatform | null | undefined {
    const value = useSyncExternalStore(
        noSubscribe,
        () => desktopPlatformFor(navigator) ?? 'none',
        () => 'pending' as const,
    );
    if (value === 'pending') return undefined;
    return value === 'none' ? null : value;
}

export function useNightly(): NightlyState {
    const [state, setState] = useState<NightlyState>({ status: 'loading' });
    useEffect(() => {
        let alive = true;
        getNightly().then((r) => {
            if (alive) setState(r);
        });
        return () => {
            alive = false;
        };
    }, []);
    return state;
}
