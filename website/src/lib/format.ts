import { LOCALE, type Dict, type Lang } from '../i18n';
import type { EditorAsset, Format } from './releases';

/**
 * GitHub's own convention: 1024-based units with the decimal names, so sizes match the release page.
 * The number follows the page's language ("30.8 KB", "30,8 KB").
 */
export function formatBytes(bytes: number, lang: Lang = 'en'): string {
    if (!Number.isFinite(bytes) || bytes <= 0) return '';
    const units = ['B', 'KB', 'MB', 'GB'];
    let v = bytes;
    let i = 0;
    while (v >= 1024 && i < units.length - 1) {
        v /= 1024;
        i++;
    }
    const digits = v >= 100 || i === 0 ? 0 : 1;
    const n = new Intl.NumberFormat(LOCALE[lang], {
        minimumFractionDigits: digits,
        maximumFractionDigits: digits,
        useGrouping: false,
    }).format(v);
    return `${n} ${units[i]}`;
}

/**
 * "2026-12-06" to "Dec 6, 2026" or "6 dic 2026", the same in every time zone (the date is the
 * build's, not the visitor's).
 */
export function formatDate(isoDate: string, lang: Lang = 'en'): string {
    const m = /^(\d{4})-(\d{2})-(\d{2})/.exec(isoDate);
    if (!m) return isoDate;
    const month = Number(m[2]);
    const day = Number(m[3]);
    if (month < 1 || month > 12 || day < 1 || day > 31) return isoDate;
    return new Intl.DateTimeFormat(LOCALE[lang], { day: 'numeric', month: 'short', year: 'numeric', timeZone: 'UTC' }).format(
        Date.UTC(Number(m[1]), month - 1, day),
    );
}

export const FORMAT_LABEL: Record<Format, string> = {
    dmg: '.dmg',
    appimage: '.AppImage',
    zip: '.zip',
};

export function archLabel(arch: string | null, t: Dict): string {
    switch (arch) {
        case 'universal':
            return t.format.universal;
        case 'x64':
        case 'x86_64':
        case 'amd64':
            return 'x64';
        case 'arm64':
        case 'aarch64':
            return 'ARM64';
        default:
            return '';
    }
}

export function assetSummary(asset: EditorAsset): string {
    return [FORMAT_LABEL[asset.format], formatBytes(asset.size)].filter(Boolean).join(' · ');
}
