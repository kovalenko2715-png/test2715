import { describe, expect, it } from 'vitest';
import { highlight } from './highlight';

describe('highlight', () => {
    it('keeps every character of the source', () => {
        const src = 'local Mover = {\n    speed = 5.0, -- units a second\n}\nreturn Mover';
        const lines = highlight(src, 'lua');
        expect(lines.map((l) => l.map((t) => t.v).join('')).join('\n')).toBe(src);
    });

    it('marks Lua keywords, numbers, strings, comments and calls', () => {
        const [line] = highlight('local p = Vector3(1, "x") -- move', 'lua');
        const kinds = Object.fromEntries((line ?? []).filter((t) => t.t).map((t) => [t.v.trim(), t.t]));
        expect(kinds).toMatchObject({ local: 'k', Vector3: 'f', '1': 'n', '"x"': 's', '-- move': 'c' });
    });

    it('marks C++ comments and preprocessor lines', () => {
        const lines = highlight('#include "Spinner.h"\nfloat speed = 90.0f; // degrees', 'cpp');
        expect(lines[0]?.[0]).toEqual({ t: 'k', v: '#include' });
        expect(lines[1]?.find((t) => t.t === 'c')?.v).toBe('// degrees');
        expect(lines[1]?.find((t) => t.t === 'n')?.v).toBe('90.0f');
    });
});
