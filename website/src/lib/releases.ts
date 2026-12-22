import { DESKTOP_PLATFORMS, type DesktopPlatform } from './os';

export const REPO = 'Arakuma-Studio/JasperEngine';
export const REPO_URL = `https://github.com/${REPO}`;
export const RELEASES_API = `https://api.github.com/repos/${REPO}/releases?per_page=10`;
/** Where every download falls back to when the API cannot answer. */
export const NIGHTLY_RELEASES_URL = `${REPO_URL}/releases?q=nightly&expanded=true`;
export const ALL_RELEASES_URL = `${REPO_URL}/releases`;

export type Format = 'dmg' | 'appimage' | 'zip';

export interface EditorAsset {
    platform: DesktopPlatform;
    format: Format;
    arch: string | null;
    name: string;
    url: string;
    size: number;
    updatedAt: string | null;
    sha256: string | null;
}

export interface Nightly {
    tag: string;
    /** YYYY-MM-DD, from the tag. */
    date: string;
    publishedAt: string | null;
    pageUrl: string;
    /** Sorted by platform, then preferred format first. */
    assets: EditorAsset[];
    checksumsUrl: string | null;
}

const NIGHTLY_TAG = /^nightly-(\d{4})(\d{2})(\d{2})$/;
// Export runtimes, debug symbols and AppImage delta files ride along in every nightly; none of them is the editor.
const NOT_EDITOR = /enginelib|player|symbols|\.zsync$|\.sha256$|\.sig$|\.asc$/i;
const FORMAT_RANK: Record<DesktopPlatform, Partial<Record<Format, number>>> = {
    windows: { zip: 0 },
    macos: { dmg: 0, zip: 1 },
    linux: { appimage: 0, zip: 1 },
};

export function classifyAsset(name: string): { platform: DesktopPlatform; format: Format; arch: string | null } | null {
    if (!/^jasperengine[-_]/i.test(name) || NOT_EDITOR.test(name)) return null;
    const lower = name.toLowerCase();
    let format: Format;
    if (lower.endsWith('.dmg')) format = 'dmg';
    else if (lower.endsWith('.appimage')) format = 'appimage';
    else if (lower.endsWith('.zip')) format = 'zip';
    else return null;

    let platform: DesktopPlatform;
    if (/[-_.](windows|win64|win)[-_.]/.test(lower)) platform = 'windows';
    else if (/[-_.](macos|mac|osx|darwin)[-_.]/.test(lower)) platform = 'macos';
    else if (/[-_.]linux[-_.]/.test(lower)) platform = 'linux';
    else return null;
    if (FORMAT_RANK[platform][format] === undefined) return null;

    const arch = /(x86_64|x64|amd64|arm64|aarch64|universal)/.exec(lower)?.[1] ?? null;
    return { platform, format, arch };
}

interface RawAsset {
    name?: unknown;
    browser_download_url?: unknown;
    size?: unknown;
    updated_at?: unknown;
    digest?: unknown;
    state?: unknown;
}

interface RawRelease {
    tag_name?: unknown;
    draft?: unknown;
    prerelease?: unknown;
    published_at?: unknown;
    html_url?: unknown;
    assets?: unknown;
}

const str = (v: unknown): string | null => (typeof v === 'string' ? v : null);

function editorAssets(release: RawRelease): { assets: EditorAsset[]; checksumsUrl: string | null } {
    const raw = Array.isArray(release.assets) ? (release.assets as RawAsset[]) : [];
    const assets: EditorAsset[] = [];
    let checksumsUrl: string | null = null;
    for (const a of raw) {
        const name = str(a?.name);
        const url = str(a?.browser_download_url);
        if (!name || !url) continue;
        // An asset still uploading has state "open"; its link would 404.
        if (a.state !== undefined && a.state !== 'uploaded') continue;
        if (/^sha256sums(\.txt)?$/i.test(name)) {
            checksumsUrl = url;
            continue;
        }
        const kind = classifyAsset(name);
        if (!kind) continue;
        const digest = str(a.digest);
        assets.push({
            ...kind,
            name,
            url,
            size: typeof a.size === 'number' ? a.size : 0,
            updatedAt: str(a.updated_at),
            sha256: digest?.startsWith('sha256:') ? digest.slice(7) : null,
        });
    }
    assets.sort(
        (x, y) =>
            DESKTOP_PLATFORMS.indexOf(x.platform) - DESKTOP_PLATFORMS.indexOf(y.platform) ||
            (FORMAT_RANK[x.platform][x.format] ?? 9) - (FORMAT_RANK[y.platform][y.format] ?? 9) ||
            x.name.localeCompare(y.name),
    );
    return { assets, checksumsUrl };
}

/** The newest pre-release tagged nightly-YYYYMMDD that carries at least one editor build. */
export function selectNightly(releases: unknown): Nightly | null {
    if (!Array.isArray(releases)) return null;
    const candidates: { r: RawRelease; tag: string; date: string }[] = [];
    for (const r of releases as RawRelease[]) {
        if (!r || r.draft === true || r.prerelease !== true) continue;
        const tag = str(r.tag_name);
        const m = tag ? NIGHTLY_TAG.exec(tag) : null;
        if (!tag || !m) continue;
        candidates.push({ r, tag, date: `${m[1]}-${m[2]}-${m[3]}` });
    }
    candidates.sort(
        (a, b) => b.date.localeCompare(a.date) || (str(b.r.published_at) ?? '').localeCompare(str(a.r.published_at) ?? ''),
    );
    for (const { r, tag, date } of candidates) {
        const { assets, checksumsUrl } = editorAssets(r);
        if (assets.length === 0) continue;
        return {
            tag,
            date,
            publishedAt: str(r.published_at),
            pageUrl: str(r.html_url) ?? `${REPO_URL}/releases/tag/${tag}`,
            assets,
            checksumsUrl,
        };
    }
    return null;
}

export function assetsFor(nightly: Nightly, platform: DesktopPlatform): EditorAsset[] {
    return nightly.assets.filter((a) => a.platform === platform);
}

/** The build the big button downloads: the .dmg on macOS, the AppImage on Linux, the .zip on Windows. */
export function primaryAsset(nightly: Nightly, platform: DesktopPlatform): EditorAsset | null {
    return assetsFor(nightly, platform)[0] ?? null;
}

export type NightlyResult =
    | { status: 'ok'; nightly: Nightly }
    | { status: 'unavailable'; reason: 'rate-limited' | 'http' | 'network' | 'no-nightly' };

export type NightlyState = { status: 'loading' } | NightlyResult;

/** Where a download link points for this state: the file itself, or the nightly list on GitHub. */
export function downloadHref(state: NightlyState, platform: DesktopPlatform | null): string {
    if (state.status === 'ok' && platform) {
        const asset = primaryAsset(state.nightly, platform);
        if (asset) return asset.url;
        return state.nightly.pageUrl;
    }
    return NIGHTLY_RELEASES_URL;
}

export const CACHE_KEY = 'jasperengine.nightly.v1';
export const CACHE_TTL_MS = 10 * 60 * 1000;
export const ERROR_TTL_MS = 2 * 60 * 1000;

type StorageLike = Pick<Storage, 'getItem' | 'setItem'>;

export interface LoadDeps {
    fetch?: typeof fetch;
    storage?: StorageLike | null;
    now?: () => number;
}

interface CacheEntry {
    at: number;
    result: NightlyResult;
}

function readCache(storage: StorageLike | null | undefined, now: number): NightlyResult | null {
    if (!storage) return null;
    try {
        const raw = storage.getItem(CACHE_KEY);
        if (!raw) return null;
        const entry = JSON.parse(raw) as CacheEntry;
        const ttl = entry.result?.status === 'ok' ? CACHE_TTL_MS : ERROR_TTL_MS;
        if (typeof entry.at !== 'number' || now - entry.at > ttl || now < entry.at) return null;
        return entry.result;
    } catch {
        return null;
    }
}

function writeCache(storage: StorageLike | null | undefined, now: number, result: NightlyResult): void {
    if (!storage) return;
    try {
        storage.setItem(CACHE_KEY, JSON.stringify({ at: now, result } satisfies CacheEntry));
    } catch {
        // Storage can be full or disabled (private windows); the cache is only an optimisation.
    }
}

/**
 * Reads the newest nightly from the GitHub API. Unauthenticated visitors get 60 calls an hour, so
 * the answer (or the failure) is kept in sessionStorage for a few minutes.
 */
export async function loadNightly(deps: LoadDeps = {}): Promise<NightlyResult> {
    const now = (deps.now ?? Date.now)();
    const cached = readCache(deps.storage, now);
    if (cached) return cached;

    const fetchImpl = deps.fetch ?? globalThis.fetch;
    let result: NightlyResult;
    try {
        const res = await fetchImpl(RELEASES_API, { headers: { Accept: 'application/vnd.github+json' } });
        if (!res.ok) {
            const limited =
                res.status === 429 || (res.status === 403 && res.headers.get('x-ratelimit-remaining') === '0');
            result = { status: 'unavailable', reason: limited ? 'rate-limited' : 'http' };
        } else {
            const nightly = selectNightly(await res.json());
            result = nightly ? { status: 'ok', nightly } : { status: 'unavailable', reason: 'no-nightly' };
        }
    } catch {
        result = { status: 'unavailable', reason: 'network' };
    }
    writeCache(deps.storage, now, result);
    return result;
}

let shared: Promise<NightlyResult> | null = null;

/** One request per page load, however many components ask. */
export function getNightly(): Promise<NightlyResult> {
    if (!shared) {
        let storage: StorageLike | null;
        try {
            storage = window.sessionStorage;
        } catch {
            storage = null;
        }
        shared = loadNightly({ storage });
    }
    return shared;
}
