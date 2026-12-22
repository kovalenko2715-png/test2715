import { animate, stagger } from 'animejs';
import { useRef } from 'react';
import { Backdrop, Footer, Nav, SkipLink } from '../components/Chrome';
import { DownloadButton } from '../components/DownloadButton';
import { useI18n } from '../i18n';
import { useNightly } from '../lib/hooks';
import { useMotion, whenVisible } from '../lib/motion';
import type { NightlyState } from '../lib/releases';
import { Agents } from '../sections/Agents';
import { Community } from '../sections/Community';
import { Engine } from '../sections/Engine';
import { Features } from '../sections/Features';
import { Hero, Words } from '../sections/Hero';
import { Platforms } from '../sections/Platforms';
import { Scripting } from '../sections/Scripting';
import { Start } from '../sections/Start';

function Closing({ state }: { state: NightlyState }) {
    const { t } = useI18n();
    const root = useRef<HTMLElement>(null);
    useMotion(root, (scope) => {
        const el = root.current;
        if (!el || scope.matches.reduce) return;
        animate(el.querySelectorAll('.w > span'), {
            y: ['105%', '0%'],
            duration: 1100,
            delay: stagger(60),
            ease: 'out(4)',
            autoplay: whenVisible(el, '5%'),
        });
        animate(el.querySelectorAll('[data-reveal]'), {
            opacity: [0, 1],
            y: [20, 0],
            duration: 900,
            delay: stagger(90, { start: 350 }),
            ease: 'out(4)',
            autoplay: whenVisible(el, '5%'),
        });
    });
    return (
        <section className="section closing" ref={root} aria-labelledby="closing-title">
            <div className="wrap closing__inner">
                <h2 className="closing__title" id="closing-title">
                    <Words text={t.closing.title[0]} /> <Words text={t.closing.title[1]} />
                </h2>
                <div className="closing__dl" data-reveal>
                    <DownloadButton state={state} />
                </div>
            </div>
        </section>
    );
}

export function HomePage() {
    const state = useNightly();
    return (
        <>
            <SkipLink />
            <Backdrop />
            <Nav page="home" />
            <main id="main">
                <Hero state={state} />
                <Features />
                <Engine />
                <Scripting />
                <Platforms />
                <Agents />
                <Start />
                <Community />
                <Closing state={state} />
            </main>
            <Footer />
        </>
    );
}
