import { describe, expect, it } from 'vitest';
import { en } from '../i18n/en';
import { es } from '../i18n/es';
import { archLabel, formatBytes, formatDate } from './format';

describe('formatBytes', () => {
    it('matches the sizes GitHub shows on the release page', () => {
        expect(formatBytes(217332216)).toBe('207 MB');
        expect(formatBytes(31530)).toBe('30.8 KB');
        expect(formatBytes(512)).toBe('512 B');
        expect(formatBytes(1610612736)).toBe('1.5 GB');
    });

    it('writes the number the Spanish way on Spanish pages', () => {
        expect(formatBytes(217332216, 'es')).toBe('207 MB');
        expect(formatBytes(31530, 'es')).toBe('30,8 KB');
        expect(formatBytes(1610612736, 'es')).toBe('1,5 GB');
    });

    it('prints nothing for a missing size', () => {
        expect(formatBytes(0)).toBe('');
        expect(formatBytes(Number.NaN)).toBe('');
    });
});

describe('formatDate', () => {
    it('formats the tag date without shifting it to the local time zone', () => {
        expect(formatDate('2026-12-06')).toBe('Dec 6, 2026');
        expect(formatDate('2027-01-31T23:59:00Z')).toBe('Jan 31, 2027');
    });

    it('reads naturally in Spanish', () => {
        expect(formatDate('2026-12-06', 'es')).toBe('6 dic 2026');
        expect(formatDate('2027-01-31T23:59:00Z', 'es')).toBe('31 ene 2027');
    });

    it('passes through what it cannot read', () => {
        expect(formatDate('soon')).toBe('soon');
        expect(formatDate('2026-13-01')).toBe('2026-13-01');
    });
});

describe('archLabel', () => {
    it('names architectures for people', () => {
        expect(archLabel('universal', en)).toBe('Apple silicon and Intel');
        expect(archLabel('universal', es)).toBe('Apple silicon e Intel');
        expect(archLabel('x86_64', en)).toBe('x64');
        expect(archLabel('aarch64', es)).toBe('ARM64');
        expect(archLabel(null, en)).toBe('');
    });
});
