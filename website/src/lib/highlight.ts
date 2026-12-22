export type TokenKind = 'k' | 's' | 'c' | 'n' | 'f' | 'p' | '';
export interface Token {
    t: TokenKind;
    v: string;
}

const KEYWORDS: Record<'lua' | 'cpp' | 'sh', Set<string>> = {
    lua: new Set(['local', 'function', 'end', 'return', 'if', 'then', 'else', 'elseif', 'for', 'in', 'do', 'while', 'nil', 'true', 'false', 'and', 'or', 'not', 'self']),
    cpp: new Set(['class', 'public', 'private', 'virtual', 'void', 'float', 'int', 'bool', 'if', 'else', 'return', 'using', 'namespace', 'nullptr', 'true', 'false', 'const', 'auto', '#pragma', '#include', 'once']),
    sh: new Set([]),
};

/** A small highlighter for the few snippets on the site; it only has to be right for them. */
export function highlight(code: string, lang: 'lua' | 'cpp' | 'sh'): Token[][] {
    const comment = lang === 'lua' ? /^--.*/ : lang === 'cpp' ? /^\/\/.*/ : /^#.*/;
    const rules: [TokenKind, RegExp][] = [
        ['c', comment],
        ['s', /^"(?:[^"\\]|\\.)*"|^'(?:[^'\\]|\\.)*'/],
        ['n', /^\d+(?:\.\d+)?f?\b/],
        ['k', /^#?[A-Za-z_][A-Za-z0-9_]*/],
        ['p', /^[{}()[\]:;,.=+\-*<>&|/]+/],
    ];
    return code.split('\n').map((line) => {
        const out: Token[] = [];
        let rest = line;
        const push = (t: TokenKind, v: string) => {
            const last = out[out.length - 1];
            if (last && last.t === t) last.v += v;
            else out.push({ t, v });
        };
        while (rest.length) {
            let matched = false;
            for (const [kind, re] of rules) {
                const m = re.exec(rest);
                if (!m) continue;
                const v = m[0];
                let t = kind;
                if (kind === 'k') {
                    const word = v;
                    if (KEYWORDS[lang].has(word)) t = 'k';
                    else if (rest.slice(v.length).startsWith('(')) t = 'f';
                    else t = '';
                }
                push(t, v);
                rest = rest.slice(v.length);
                matched = true;
                break;
            }
            if (!matched) {
                push('', rest[0]!);
                rest = rest.slice(1);
            }
        }
        return out;
    });
}
