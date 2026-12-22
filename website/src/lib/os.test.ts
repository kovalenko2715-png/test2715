import { describe, expect, it } from 'vitest';
import { desktopPlatformFor, detectOS, type NavigatorLike, type OS } from './os';

const UA = {
    winChrome:
        'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36',
    winFirefox: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:146.0) Gecko/20100101 Firefox/146.0',
    winEdge:
        'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36 Edg/141.0.0.0',
    macSafari:
        'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.1 Safari/605.1.15',
    macFirefox: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10.15; rv:146.0) Gecko/20100101 Firefox/146.0',
    iphone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 26_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.1 Mobile/15E148 Safari/604.1',
    androidChrome:
        'Mozilla/5.0 (Linux; Android 16; Pixel 9) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Mobile Safari/537.36',
    androidFirefox: 'Mozilla/5.0 (Android 16; Mobile; rv:146.0) Gecko/146.0 Firefox/146.0',
    linuxFirefox: 'Mozilla/5.0 (X11; Linux x86_64; rv:146.0) Gecko/20100101 Firefox/146.0',
    ubuntuFirefox: 'Mozilla/5.0 (X11; Ubuntu; Linux x86_64; rv:146.0) Gecko/20100101 Firefox/146.0',
    linuxArm: 'Mozilla/5.0 (X11; Linux aarch64; rv:146.0) Gecko/20100101 Firefox/146.0',
    chromeos:
        'Mozilla/5.0 (X11; CrOS x86_64 16181.61.0) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/141.0.0.0 Safari/537.36',
    bot: 'Mozilla/5.0 (compatible; Googlebot/2.1; +http://www.google.com/bot.html)',
};

describe('detectOS', () => {
    const cases: [string, NavigatorLike, OS][] = [
        ['Chrome on Windows', { userAgent: UA.winChrome, platform: 'Win32' }, 'windows'],
        ['Windows platform without a UA', { platform: 'Win32' }, 'windows'],
        ['Firefox on Windows', { userAgent: UA.winFirefox }, 'windows'],
        ['Edge on Windows', { userAgent: UA.winEdge }, 'windows'],
        ['Safari on macOS', { userAgent: UA.macSafari, platform: 'MacIntel', maxTouchPoints: 0 }, 'macos'],
        ['Firefox on macOS', { userAgent: UA.macFirefox, platform: 'MacIntel' }, 'macos'],
        ['macOS platform without a UA', { platform: 'MacIntel' }, 'macos'],
        ['iPadOS asking for the desktop site', { userAgent: UA.macSafari, platform: 'MacIntel', maxTouchPoints: 5 }, 'ios'],
        ['iPhone', { userAgent: UA.iphone, platform: 'iPhone', maxTouchPoints: 5 }, 'ios'],
        ['Chrome on Android (its UA says Linux too)', { userAgent: UA.androidChrome, platform: 'Linux armv8l' }, 'android'],
        ['Firefox on Android', { userAgent: UA.androidFirefox }, 'android'],
        ['Firefox on Linux', { userAgent: UA.linuxFirefox, platform: 'Linux x86_64' }, 'linux'],
        ['Linux platform without a UA', { platform: 'Linux x86_64' }, 'linux'],
        ['Firefox on Ubuntu', { userAgent: UA.ubuntuFirefox }, 'linux'],
        ['ChromeOS', { userAgent: UA.chromeos }, 'chromeos'],
        ['a crawler', { userAgent: UA.bot }, 'unknown'],
        ['an empty navigator', {}, 'unknown'],
        // Client hints win over a frozen user agent string.
        ['hints: Windows', { userAgent: UA.linuxFirefox, userAgentData: { platform: 'Windows' } }, 'windows'],
        ['hints: macOS', { userAgent: UA.winChrome, userAgentData: { platform: 'macOS' } }, 'macos'],
        ['hints: Android', { userAgent: UA.linuxFirefox, userAgentData: { platform: 'Android', mobile: true } }, 'android'],
        ['hints: Chrome OS', { userAgent: UA.linuxFirefox, userAgentData: { platform: 'Chrome OS' } }, 'chromeos'],
        ['hints: Linux', { userAgent: UA.winChrome, userAgentData: { platform: 'Linux' } }, 'linux'],
        ['hints: empty platform falls back to the UA', { userAgent: UA.macSafari, userAgentData: { platform: '' } }, 'macos'],
    ];
    it.each(cases)('%s', (_name, nav, expected) => {
        expect(detectOS(nav)).toBe(expected);
    });

    it('returns unknown without a navigator', () => {
        expect(detectOS(undefined)).toBe('unknown');
        expect(detectOS(null)).toBe('unknown');
    });
});

describe('desktopPlatformFor', () => {
    it('offers the editor build on the three desktop systems', () => {
        expect(desktopPlatformFor({ userAgent: UA.winChrome })).toBe('windows');
        expect(desktopPlatformFor({ userAgent: UA.macSafari, maxTouchPoints: 0 })).toBe('macos');
        expect(desktopPlatformFor({ userAgent: UA.linuxFirefox })).toBe('linux');
    });

    it('does not guess on phones, tablets, ChromeOS or unknown systems', () => {
        expect(desktopPlatformFor({ userAgent: UA.iphone })).toBeNull();
        expect(desktopPlatformFor({ userAgent: UA.macSafari, maxTouchPoints: 5 })).toBeNull();
        expect(desktopPlatformFor({ userAgent: UA.androidChrome })).toBeNull();
        expect(desktopPlatformFor({ userAgent: UA.chromeos })).toBeNull();
        expect(desktopPlatformFor({ userAgent: UA.bot })).toBeNull();
        expect(desktopPlatformFor(undefined)).toBeNull();
    });

    it('does not hand an x86_64 AppImage to ARM Linux', () => {
        expect(desktopPlatformFor({ userAgent: UA.linuxArm })).toBeNull();
        expect(desktopPlatformFor({ userAgent: UA.linuxFirefox, platform: 'Linux aarch64' })).toBeNull();
    });
});
