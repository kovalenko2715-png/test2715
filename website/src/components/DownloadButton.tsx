import { useState } from 'react';
import { useI18n } from '../i18n';
import { formatBytes, formatDate, FORMAT_LABEL } from '../lib/format';
import { useDesktopPlatform } from '../lib/hooks';
import { PLATFORM_LABEL } from '../lib/os';
import { downloadHref, primaryAsset, REPO_URL, type NightlyState } from '../lib/releases';
import { DownloadIcon, GitHubIcon } from './Icons';
import { PlatformMenu } from './PlatformMenu';

interface Props {
    state: NightlyState;
    /** The hero's version adds the GitHub link and the larger size. */
    hero?: boolean;
}

/**
 * The download flow: one button for the visitor's system (the newest nightly's file itself), an
 * "Other platforms" menu beside it, and a line saying exactly what the button downloads.
 */
export function DownloadButton({ state, hero = false }: Props) {
    const { lang, t, paths } = useI18n();
    const platform = useDesktopPlatform();
    const [started, setStarted] = useState<string | null>(null);
    const size = hero ? ' btn--large' : '';

    const asset = state.status === 'ok' && platform ? primaryAsset(state.nightly, platform) : null;

    let meta: string;
    if (platform === null) meta = t.dl.anyDesktop;
    else if (state.status === 'ok') {
        const nightly = t.dl.nightly(formatDate(state.nightly.date, lang));
        meta = asset ? `${nightly} · ${FORMAT_LABEL[asset.format]} · ${formatBytes(asset.size, lang)}` : nightly;
    } else if (state.status === 'loading') meta = t.dl.loading;
    else meta = t.dl.unavailable;

    return (
        <div className="dl">
            <div className={hero ? 'dl__row glass dl__row--dock' : 'dl__row'}>
                {platform === null ? (
                    <PlatformMenu
                        state={state}
                        triggerClassName={`btn btn--primary${size} dl__main`}
                        triggerLabel={
                            <>
                                <DownloadIcon />
                                <span>{t.dl.choose}</span>
                            </>
                        }
                    />
                ) : (
                    <>
                        <a
                            className={`btn btn--primary${size} dl__main`}
                            href={platform === undefined ? paths.download : downloadHref(state, platform)}
                            data-magnet={hero ? '' : undefined}
                            onClick={() => {
                                if (asset) setStarted(asset.name);
                            }}
                        >
                            <DownloadIcon />
                            <span>{platform ? t.dl.downloadFor(PLATFORM_LABEL[platform]) : t.dl.download}</span>
                        </a>
                        <PlatformMenu
                            state={state}
                            triggerClassName={`btn btn--glass${size} dl__other`}
                            triggerLabel={<span>{t.dl.other}</span>}
                        />
                    </>
                )}
                {hero ? (
                    <a className={`btn btn--glass${size} dl__gh`} href={REPO_URL}>
                        <GitHubIcon />
                        <span className="dl__gh-label">GitHub</span>
                    </a>
                ) : null}
            </div>
            <p className="dl__meta" aria-live="polite">
                {started ? (
                    <>
                        {t.dl.downloading} <span className="dl__file">{started}</span>.{' '}
                        <a className="text-link" href={`${paths.download}#${platform ?? ''}`}>
                            {t.dl.installSteps}
                        </a>
                    </>
                ) : (
                    <>
                        <span className={`dot${state.status === 'unavailable' ? ' dot--warn' : ''}`} aria-hidden="true" />
                        {meta}
                    </>
                )}
            </p>
        </div>
    );
}
