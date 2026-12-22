import { createTimeline, stagger } from 'animejs';
import { useRef } from 'react';
import logoUrl from '../assets/logo.svg';
import { Backdrop, Footer, Nav, SkipLink } from '../components/Chrome';
import { ArrowIcon, DownloadIcon } from '../components/Icons';
import { useI18n, type Lang } from '../i18n';
import { LINKS } from '../lib/links';
import { useMotion } from '../lib/motion';
import { Words } from '../sections/Hero';

export function NotFoundPage({ onLang }: { onLang?: (lang: Lang) => void }) {
    const { t, paths } = useI18n();
    const nf = t.notFound;
    const root = useRef<HTMLElement>(null);
    useMotion(root, (scope) => {
        const html = document.documentElement;
        if (scope.matches.reduce) {
            html.classList.remove('js-intro');
            return;
        }
        createTimeline({ defaults: { ease: 'out(4)' } })
            .add(document.querySelectorAll('.backdrop__field'), { opacity: [0, 0.45], duration: 1600, ease: 'out(2)' }, 0)
            .add(document.querySelector('.nav__bar') ?? [], { opacity: [0, 1], y: [-18, 0], duration: 900 }, 80)
            .add('.lost__mascot', { opacity: [0, 1], y: [-40, 0], rotate: [-18, 0], duration: 1500, ease: 'outElastic(1, .6)' }, 120)
            .add('.lost h1 .w > span', { y: ['105%', '0%'], duration: 1000, delay: stagger(60) }, 260)
            .add('.lost h1', { opacity: [0, 1], duration: 10 }, 260)
            .add('.lost [data-intro]:not(h1):not(.lost__mascot)', { opacity: [0, 1], y: [16, 0], duration: 900, delay: stagger(90) }, 520);
        html.classList.remove('js-intro');
    });
    return (
        <>
            <SkipLink />
            <Backdrop />
            <Nav page="notfound" onLang={onLang} />
            <main id="main" ref={root}>
                <section className="wrap lost" aria-labelledby="lost-title">
                    <img className="lost__mascot" src={logoUrl} alt="" width="150" height="150" data-intro />
                    <h1 className="h1" id="lost-title" data-intro>
                        <Words text={nf.title} />
                    </h1>
                    <p className="lead" data-intro>
                        {nf.lead}
                    </p>
                    <div className="lost__actions" data-intro>
                        <a className="btn btn--primary" href={paths.home}>
                            {nf.home}
                        </a>
                        <a className="btn btn--glass" href={paths.download}>
                            <DownloadIcon /> {nf.download}
                        </a>
                    </div>
                    <a className="text-link" href={LINKS.features} data-intro>
                        {nf.docs} <ArrowIcon />
                    </a>
                </section>
            </main>
            <Footer />
        </>
    );
}
