export type OS = 'windows' | 'macos' | 'linux' | 'android' | 'ios' | 'chromeos' | 'unknown';

/** The platforms the editor ships for. */
export type DesktopPlatform = 'windows' | 'macos' | 'linux';

export const DESKTOP_PLATFORMS: readonly DesktopPlatform[] = ['windows', 'macos', 'linux'];

export interface NavigatorLike {
    userAgent?: string;
    platform?: string;
    maxTouchPoints?: number;
    userAgentData?: { platform?: string; mobile?: boolean } | null;
}

export function detectOS(nav: NavigatorLike | null | undefined): OS {
    if (!nav) return 'unknown';
    const ua = nav.userAgent ?? '';
    const platform = nav.platform ?? '';

    // Client hints are not frozen the way the user agent string is, so they win when present.
    const hint = (nav.userAgentData?.platform ?? '').toLowerCase();
    if (hint === 'android') return 'android';
    if (hint === 'ios') return 'ios';
    if (hint === 'chrome os' || hint === 'chromeos') return 'chromeos';
    if (hint === 'windows') return 'windows';
    if (hint === 'macos') return 'macos';
    if (hint === 'linux') return /Android/i.test(ua) ? 'android' : 'linux';

    if (/Android/i.test(ua)) return 'android';
    if (/iPhone|iPad|iPod/i.test(ua)) return 'ios';
    if (/Macintosh|Mac OS X/i.test(ua) || /^Mac/i.test(platform)) {
        // iPadOS asks for desktop sites as a Mac; only the touch points give it away.
        return (nav.maxTouchPoints ?? 0) > 1 ? 'ios' : 'macos';
    }
    if (/CrOS/.test(ua)) return 'chromeos';
    if (/Windows NT|Win64|Win32|WOW64/i.test(ua) || /^Win/i.test(platform)) return 'windows';
    if (/Linux|X11|FreeBSD|OpenBSD/i.test(ua) || /Linux/i.test(platform)) return 'linux';
    return 'unknown';
}

/** The editor build for this visitor, or null when we should not guess (phones, ChromeOS, ARM Linux). */
export function desktopPlatformFor(nav: NavigatorLike | null | undefined): DesktopPlatform | null {
    const os = detectOS(nav);
    if (os === 'windows' || os === 'macos') return os;
    if (os === 'linux') {
        // The Linux editor is x86_64 only: an ARM machine gets the picker, not a file it cannot run.
        const ua = nav?.userAgent ?? '';
        const platform = nav?.platform ?? '';
        return /aarch64|arm64|armv\d/i.test(ua + ' ' + platform) ? null : 'linux';
    }
    return null;
}

export const PLATFORM_LABEL: Record<DesktopPlatform, string> = {
    windows: 'Windows',
    macos: 'macOS',
    linux: 'Linux',
};
