import namespaceLogo from '../assets/sponsors/namespace.svg';
import type { Lang } from '../i18n';

export interface Sponsor {
    name: string;
    /** What the sponsor gives, for the link's accessible name, in each language. */
    gives: Record<Lang, string>;
    href: string;
    logo: string;
    /** The logo's intrinsic size, so it reserves its space before it loads. */
    width: number;
    height: number;
}

/**
 * With fewer sponsors than this the strip is a still, centred row showing each logo once; from
 * this many on it becomes an endless marquee (a short list scrolling past would only repeat itself).
 */
const MARQUEE_MIN_SPONSORS = 5;

export type SponsorLayout = 'row' | 'marquee';

export function sponsorLayout(count: number): SponsorLayout {
    return count >= MARQUEE_MIN_SPONSORS ? 'marquee' : 'row';
}

/** The "Sponsored by" strip under the hero. Add a sponsor here. */
export const SPONSORS: Sponsor[] = [
    {
        name: 'Namespace',
        gives: {
            en: 'CI runners through its open-source program',
            es: 'máquinas de integración continua con su programa para proyectos de código abierto',
        },
        href: 'https://namespace.so/github-actions/?utm_source=oss&utm_campaign=jasperengine',
        logo: namespaceLogo,
        width: 665,
        height: 158,
    },
];
