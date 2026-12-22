import { renderToString } from 'react-dom/server';
import type { ReactNode } from 'react';
import { describe, expect, it } from 'vitest';
import { I18nContext } from '../i18n';
import { en } from '../i18n/en';
import { SPONSORS, type Sponsor } from '../lib/sponsors';
import { Sponsors } from './Sponsors';

const sponsor = (i: number): Sponsor => ({
    name: `Sponsor ${i}`,
    gives: { en: 'support', es: 'apoyo' },
    href: `https://example.com/${i}`,
    logo: `/logo-${i}.svg`,
    width: 300,
    height: 80,
});
const list = (n: number) => Array.from({ length: n }, (_, i) => sponsor(i));
const count = (html: string, needle: string) => html.split(needle).length - 1;
const render = (node: ReactNode) => renderToString(<I18nContext value={{ lang: 'en', t: en }}>{node}</I18nContext>);

describe('Sponsors', () => {
    it('shows four sponsors once each, still', () => {
        const sponsors = list(4);
        const html = render(<Sponsors list={sponsors} />);
        expect(count(html, '<img')).toBe(4);
        expect(html).not.toContain('marquee__track');
        for (const { href } of sponsors) expect(count(html, 'href="' + href + '"')).toBe(1);
        expect(html).not.toContain('tabindex="-1"');
    });

    it('turns five sponsors into a marquee whose copies are hidden from assistive tech', () => {
        const sponsors = list(5);
        const html = render(<Sponsors list={sponsors} />);
        const links = [...html.matchAll(/<a\b[^>]+>/g)].map(([link]) => link);
        // The animation finds its target by this selector.
        expect(html).toContain('marquee__track');
        expect(count(html, '<img')).toBeGreaterThan(5);
        expect(links).toHaveLength(count(html, '<img'));
        // Only one link per sponsor belongs in the tab order.
        const reachable = links.filter((link) => !link.includes('tabindex="-1"'));
        expect(reachable).toHaveLength(5);
        for (const { href } of sponsors) expect(reachable.some((link) => link.includes('href="' + href + '"'))).toBe(true);
    });

    it('renders the real list, Namespace today, as a still row', () => {
        const html = render(<Sponsors />);
        expect(count(html, '<img')).toBe(SPONSORS.length);
        expect(html).toContain('namespace.so/github-actions/?utm_source=oss&amp;utm_campaign=jasperengine');
    });
});
