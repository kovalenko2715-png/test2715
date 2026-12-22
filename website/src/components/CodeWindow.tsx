import { animate, stagger } from 'animejs';
import { useEffect, useRef, useState } from 'react';
import { useI18n } from '../i18n';
import { highlight } from '../lib/highlight';

export interface CodeFile {
    name: string;
    lang: 'lua' | 'cpp' | 'sh';
    code: string;
}

function Code({ file }: { file: CodeFile }) {
    const { t } = useI18n();
    const lines = highlight(file.code, file.lang);
    return (
        <pre className="code code-window__code" tabIndex={0} aria-label={t.code.source(file.name)}>
            <code>
                {lines.map((tokens, i) => (
                    <span className="code__line" key={i}>
                        {file.lang !== 'sh' ? (
                            <span className="code__ln" aria-hidden="true">
                                {i + 1}
                            </span>
                        ) : null}
                        {tokens.map((t, j) =>
                            t.t ? (
                                <span className={`tok-${t.t}`} key={j}>
                                    {t.v}
                                </span>
                            ) : (
                                t.v
                            ),
                        )}
                    </span>
                ))}
            </code>
        </pre>
    );
}

/** A glass editor window holding one or more files, with tabs when there are several. */
export function CodeWindow({ files, label }: { files: CodeFile[]; label: string }) {
    const { t } = useI18n();
    const [active, setActive] = useState(0);
    const body = useRef<HTMLDivElement>(null);
    const first = useRef(true);

    useEffect(() => {
        if (first.current) {
            first.current = false;
            return;
        }
        if (!body.current || window.matchMedia('(prefers-reduced-motion: reduce)').matches) return;
        animate(body.current.querySelectorAll('.code__line'), {
            opacity: [0, 1],
            x: [-10, 0],
            duration: 420,
            delay: stagger(18),
            ease: 'out(3)',
        });
    }, [active]);

    const file = files[active]!;
    return (
        <div className="code-window glass" aria-label={label} role="group">
            <div className="code-window__bar">
                <span className="code-window__lights" aria-hidden="true">
                    <span />
                    <span />
                    <span />
                </span>
                {files.length > 1 ? (
                    <div className="code-window__tabs" role="tablist" aria-label={t.code.files}>
                        {files.map((f, i) => (
                            <button
                                key={f.name}
                                type="button"
                                role="tab"
                                aria-selected={i === active}
                                className="code-window__tab"
                                onClick={() => setActive(i)}
                            >
                                {f.name}
                            </button>
                        ))}
                    </div>
                ) : (
                    <span className="code-window__title">{file.name}</span>
                )}
            </div>
            <div className="code-window__body" ref={body}>
                <Code file={file} key={file.name} />
            </div>
        </div>
    );
}
