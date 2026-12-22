import { describe, expect, it, vi } from 'vitest';
import fixture from './__fixtures__/releases-2026-12-06.json';
import {
    CACHE_KEY,
    CACHE_TTL_MS,
    ERROR_TTL_MS,
    NIGHTLY_RELEASES_URL,
    RELEASES_API,
    assetsFor,
    classifyAsset,
    downloadHref,
    loadNightly,
    primaryAsset,
    selectNightly,
    type Nightly,
} from './releases';

// A trimmed copy of GET /repos/Arakuma-Studio/JasperEngine/releases?per_page=10 on 2026-12-06:
// two nightlies, a toolchain pre-release and the pr-evidence pre-release, each with a few of its
// export-runtime decoys (jasperengine-player-*, jasperengine-enginelib-*, *.zsync).
const releases = fixture as Record<string, unknown>[];
const clone = () => structuredClone(releases);
const BASE = 'https://github.com/Arakuma-Studio/JasperEngine/releases/download/nightly-20261206/';

function mustSelect(input: unknown): Nightly {
    const n = selectNightly(input);
    if (!n) throw new Error('no nightly selected');
    return n;
}

describe('selectNightly on the real response', () => {
    const n = mustSelect(releases);

    it('picks the newest nightly', () => {
        expect(n.tag).toBe('nightly-20261206');
        expect(n.date).toBe('2026-12-06');
        expect(n.pageUrl).toBe('https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261206');
    });

    it('keeps exactly the five editor builds, in platform and format order', () => {
        expect(n.assets.map((a) => a.name)).toEqual([
            'JasperEngine-nightly-20261206-windows-x64.zip',
            'JasperEngine-nightly-20261206-macos-universal.dmg',
            'JasperEngine-nightly-20261206-macos-universal.zip',
            'JasperEngine-nightly-20261206-linux-x86_64.AppImage',
            'JasperEngine-nightly-20261206-linux-x86_64.zip',
        ]);
    });

    it('picks the .dmg on macOS, the AppImage on Linux and the .zip on Windows', () => {
        expect(primaryAsset(n, 'macos')?.url).toBe(BASE + 'JasperEngine-nightly-20261206-macos-universal.dmg');
        expect(primaryAsset(n, 'linux')?.url).toBe(BASE + 'JasperEngine-nightly-20261206-linux-x86_64.AppImage');
        expect(primaryAsset(n, 'windows')?.url).toBe(BASE + 'JasperEngine-nightly-20261206-windows-x64.zip');
    });

    it('reads size, architecture and the SHA-256 digest of each build', () => {
        const linux = assetsFor(n, 'linux');
        expect(linux.map((a) => [a.format, a.arch, a.size])).toEqual([
            ['appimage', 'x86_64', 217332216],
            ['zip', 'x86_64', 236114508],
        ]);
        expect(primaryAsset(n, 'macos')?.arch).toBe('universal');
        for (const a of n.assets) expect(a.sha256).toMatch(/^[0-9a-f]{64}$/);
    });

    it('links the SHA256SUMS file', () => {
        expect(n.checksumsUrl).toBe(BASE + 'SHA256SUMS');
    });
});

describe('selectNightly edge cases', () => {
    it('orders by the date in the tag, not by the order of the response', () => {
        expect(mustSelect(clone().reverse()).tag).toBe('nightly-20261206');
    });

    it('skips drafts', () => {
        const r = clone();
        r[0].draft = true;
        expect(mustSelect(r).tag).toBe('nightly-20261205');
    });

    it('skips a nightly-named release that is not a pre-release', () => {
        const r = clone();
        r[0].prerelease = false;
        expect(mustSelect(r).tag).toBe('nightly-20261205');
    });

    it('skips a newer nightly whose editor builds are not uploaded yet', () => {
        const r = clone();
        r[0].assets = (r[0].assets as { name: string }[]).filter((a) => !a.name.startsWith('JasperEngine-'));
        expect(mustSelect(r).tag).toBe('nightly-20261205');
    });

    it('ignores assets still uploading', () => {
        const r = clone();
        for (const a of r[0].assets as { name: string; state: string }[]) {
            if (a.name.endsWith('.dmg')) a.state = 'open';
        }
        const n = mustSelect(r);
        expect(n.tag).toBe('nightly-20261206');
        expect(primaryAsset(n, 'macos')?.format).toBe('zip');
    });

    it('ignores tags that only look like nightlies', () => {
        const r = clone().slice(2);
        r.push({ ...releases[0], tag_name: 'nightly-2026126' });
        r.push({ ...releases[0], tag_name: 'nightly-20261206-rc' });
        r.push({ ...releases[0], tag_name: 'v1.0.0' });
        expect(selectNightly(r)).toBeNull();
    });

    it('returns null for anything that is not a release list', () => {
        expect(selectNightly(null)).toBeNull();
        expect(selectNightly({ message: 'API rate limit exceeded' })).toBeNull();
        expect(selectNightly([])).toBeNull();
        expect(selectNightly([null, 3, 'x'])).toBeNull();
    });

    it('works without a checksum file or digests', () => {
        const r = clone();
        r[0].assets = (r[0].assets as { name: string; digest?: string }[])
            .filter((a) => a.name !== 'SHA256SUMS')
            .map(({ digest: _digest, ...rest }) => rest);
        const n = mustSelect(r);
        expect(n.checksumsUrl).toBeNull();
        expect(n.assets.every((a) => a.sha256 === null)).toBe(true);
    });
});

describe('classifyAsset', () => {
    it.each([
        ['JasperEngine-nightly-20261206-windows-x64.zip', 'windows', 'zip', 'x64'],
        ['JasperEngine-nightly-20261206-macos-universal.dmg', 'macos', 'dmg', 'universal'],
        ['JasperEngine-1.0.0-linux-arm64.zip', 'linux', 'zip', 'arm64'],
        ['jasperengine-nightly-20270101-macos-arm64.zip', 'macos', 'zip', 'arm64'],
    ])('%s is an editor build', (name, platform, format, arch) => {
        expect(classifyAsset(name)).toEqual({ platform, format, arch });
    });

    it.each([
        'jasperengine-enginelib-android-arm64-gles3-release-core-nightly-20261206.zip',
        'jasperengine-enginelib-linux-x64-glcore-release-core-nightly-20261206.zip',
        'JasperEngine-nightly-20261206-windows-x64-symbols.zip',
        'JasperEngine-nightly-20261206-windows-x64.dmg',
        'JasperEngine-nightly-20261206-source.zip',
        'build.log',
        'Unrelated-windows-x64.zip',
    ])('%s is not', (name) => {
        expect(classifyAsset(name)).toBeNull();
    });
});

describe('downloadHref', () => {
    const nightly = mustSelect(releases);

    it('links the file itself once the nightly is known', () => {
        expect(downloadHref({ status: 'ok', nightly }, 'linux')).toBe(
            BASE + 'JasperEngine-nightly-20261206-linux-x86_64.AppImage',
        );
    });

    it('falls back to the nightly list while loading, on errors and without a platform', () => {
        expect(downloadHref({ status: 'loading' }, 'windows')).toBe(NIGHTLY_RELEASES_URL);
        expect(downloadHref({ status: 'unavailable', reason: 'rate-limited' }, 'windows')).toBe(NIGHTLY_RELEASES_URL);
        expect(downloadHref({ status: 'ok', nightly }, null)).toBe(NIGHTLY_RELEASES_URL);
    });

    it('links the release page when that nightly lacks the platform', () => {
        const noWindows = { ...nightly, assets: nightly.assets.filter((a) => a.platform !== 'windows') };
        expect(downloadHref({ status: 'ok', nightly: noWindows }, 'windows')).toBe(nightly.pageUrl);
    });
});

class MemoryStorage {
    data = new Map<string, string>();
    getItem(k: string) {
        return this.data.get(k) ?? null;
    }
    setItem(k: string, v: string) {
        this.data.set(k, v);
    }
}

function jsonResponse(body: unknown, init: ResponseInit = {}) {
    return new Response(JSON.stringify(body), { status: 200, ...init });
}

describe('loadNightly', () => {
    it('asks the releases API once and caches the answer for the session', async () => {
        const storage = new MemoryStorage();
        const fetch = vi.fn(async () => jsonResponse(releases));
        const first = await loadNightly({ fetch, storage, now: () => 1000 });
        expect(first.status === 'ok' && first.nightly.tag).toBe('nightly-20261206');
        expect(fetch).toHaveBeenCalledTimes(1);
        expect(fetch).toHaveBeenCalledWith(RELEASES_API, expect.anything());

        const second = await loadNightly({ fetch, storage, now: () => 1000 + CACHE_TTL_MS - 1 });
        expect(second).toEqual(first);
        expect(fetch).toHaveBeenCalledTimes(1);

        await loadNightly({ fetch, storage, now: () => 1000 + CACHE_TTL_MS + 1 });
        expect(fetch).toHaveBeenCalledTimes(2);
    });

    it('caches only the trimmed result, not the raw response', async () => {
        const storage = new MemoryStorage();
        await loadNightly({ fetch: async () => jsonResponse(releases), storage, now: () => 0 });
        const raw = storage.getItem(CACHE_KEY) ?? '';
        expect(raw).toContain('nightly-20261206');
        expect(raw).not.toContain('jasperengine-player');
    });

    it('reports a rate limit and keeps the failure briefly', async () => {
        const storage = new MemoryStorage();
        const fetch = vi.fn(
            async () =>
                new Response('{"message":"API rate limit exceeded"}', {
                    status: 403,
                    headers: { 'x-ratelimit-remaining': '0' },
                }),
        );
        expect(await loadNightly({ fetch, storage, now: () => 0 })).toEqual({
            status: 'unavailable',
            reason: 'rate-limited',
        });
        await loadNightly({ fetch, storage, now: () => ERROR_TTL_MS - 1 });
        expect(fetch).toHaveBeenCalledTimes(1);
        await loadNightly({ fetch, storage, now: () => ERROR_TTL_MS + 1 });
        expect(fetch).toHaveBeenCalledTimes(2);
    });

    it('treats 429 as a rate limit and other errors as http', async () => {
        expect(await loadNightly({ fetch: async () => new Response('', { status: 429 }) })).toEqual({
            status: 'unavailable',
            reason: 'rate-limited',
        });
        expect(await loadNightly({ fetch: async () => new Response('', { status: 502 }) })).toEqual({
            status: 'unavailable',
            reason: 'http',
        });
        expect(await loadNightly({ fetch: async () => new Response('', { status: 403 }) })).toEqual({
            status: 'unavailable',
            reason: 'http',
        });
    });

    it('survives a network error, a bad body and no nightly at all', async () => {
        expect(
            await loadNightly({
                fetch: async () => {
                    throw new TypeError('Failed to fetch');
                },
            }),
        ).toEqual({ status: 'unavailable', reason: 'network' });
        expect(await loadNightly({ fetch: async () => new Response('not json') })).toEqual({
            status: 'unavailable',
            reason: 'network',
        });
        expect(await loadNightly({ fetch: async () => jsonResponse(releases.slice(2)) })).toEqual({
            status: 'unavailable',
            reason: 'no-nightly',
        });
    });

    it('works when storage throws or holds garbage', async () => {
        const throwing = {
            getItem: () => {
                throw new Error('SecurityError');
            },
            setItem: () => {
                throw new Error('QuotaExceededError');
            },
        };
        const r = await loadNightly({ fetch: async () => jsonResponse(releases), storage: throwing });
        expect(r.status).toBe('ok');

        const garbage = new MemoryStorage();
        garbage.setItem(CACHE_KEY, '{not json');
        const fetch = vi.fn(async () => jsonResponse(releases));
        expect((await loadNightly({ fetch, storage: garbage })).status).toBe('ok');
        expect(fetch).toHaveBeenCalledTimes(1);
    });

    it('ignores a cache entry from the future (a clock moved back)', async () => {
        const storage = new MemoryStorage();
        const fetch = vi.fn(async () => jsonResponse(releases));
        await loadNightly({ fetch, storage, now: () => 50_000 });
        await loadNightly({ fetch, storage, now: () => 10_000 });
        expect(fetch).toHaveBeenCalledTimes(2);
    });
});
