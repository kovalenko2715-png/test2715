import { animate, stagger } from 'animejs';
import { useEffect, useId, useLayoutEffect, useRef, useState, type KeyboardEvent, type ReactNode } from 'react';
import { createPortal } from 'react-dom';
import { useI18n } from '../i18n';
import { archLabel, formatBytes, FORMAT_LABEL } from '../lib/format';
import { DESKTOP_PLATFORMS, PLATFORM_LABEL } from '../lib/os';
import { assetsFor, NIGHTLY_RELEASES_URL, type NightlyState } from '../lib/releases';
import { ArrowIcon, ChevronIcon, PlatformIcon } from './Icons';

interface Props {
    state: NightlyState;
    triggerLabel: ReactNode;
    triggerClassName: string;
}

const reduceMotion = () => window.matchMedia('(prefers-reduced-motion: reduce)').matches;
const EDGE = 12;
const GAP = 10;

/**
 * "Other platforms": a disclosure listing every editor build of the latest nightly.
 *
 * The panel is portalled to <body> and positioned against its button. Inside the hero it would sit
 * in the glass dock, whose own backdrop filter makes it a backdrop root: the panel's blur would then
 * see only the dock and the page text behind would show through. On <body> it blurs the real page
 * and stacks above every animated layer of the hero.
 */
export function PlatformMenu({ state, triggerLabel, triggerClassName }: Props) {
    const { lang, t, paths } = useI18n();
    const [open, setOpen] = useState(false);
    const id = useId();
    const panel = useRef<HTMLDivElement>(null);
    const trigger = useRef<HTMLButtonElement>(null);
    const byKeyboard = useRef(false);

    // Placed under the button (or above it when there is no room), kept inside the viewport.
    useLayoutEffect(() => {
        if (!open) return;
        const el = panel.current;
        const btn = trigger.current;
        if (!el || !btn) return;
        let raf = 0;
        const place = () => {
            raf = 0;
            const r = btn.getBoundingClientRect();
            const w = el.offsetWidth;
            const h = el.offsetHeight;
            const left = Math.max(EDGE, Math.min(r.left, window.innerWidth - w - EDGE));
            const below = r.bottom + GAP;
            const above = r.top - GAP - h;
            const flip = below + h > window.innerHeight - EDGE && above > EDGE;
            el.style.left = `${Math.round(left)}px`;
            el.style.top = `${Math.round(flip ? above : below)}px`;
            el.style.transformOrigin = `${Math.round(r.left + r.width / 2 - left)}px ${flip ? '100%' : '0'}`;
        };
        place();
        const schedule = () => {
            if (!raf) raf = requestAnimationFrame(place);
        };
        window.addEventListener('scroll', schedule, { passive: true });
        window.addEventListener('resize', schedule);
        return () => {
            window.removeEventListener('scroll', schedule);
            window.removeEventListener('resize', schedule);
            cancelAnimationFrame(raf);
        };
    }, [open]);

    useEffect(() => {
        if (!open) return;
        const el = panel.current;
        if (el && !reduceMotion()) {
            animate(el, { opacity: [0, 1], y: [-8, 0], scale: [0.97, 1], duration: 420, ease: 'out(4)' });
            animate(el.querySelectorAll('.menu__item'), {
                opacity: [0, 1],
                x: [-6, 0],
                duration: 380,
                delay: stagger(28, { start: 60 }),
                ease: 'out(3)',
            });
        }
        if (byKeyboard.current) el?.querySelector<HTMLAnchorElement>('a')?.focus();
        const onDown = (e: PointerEvent) => {
            const t = e.target as Node;
            if (!panel.current?.contains(t) && !trigger.current?.contains(t)) setOpen(false);
        };
        document.addEventListener('pointerdown', onDown);
        return () => document.removeEventListener('pointerdown', onDown);
    }, [open]);

    const close = (refocus: boolean) => {
        setOpen(false);
        if (refocus) trigger.current?.focus();
    };

    // Keys bubble here from the portal too: React events follow the component tree.
    const onKeyDown = (e: KeyboardEvent<HTMLDivElement>) => {
        if (!open) return;
        if (e.key === 'Escape') {
            e.preventDefault();
            close(true);
            return;
        }
        const items = Array.from(panel.current?.querySelectorAll<HTMLAnchorElement>('a') ?? []);
        if (!items.length) return;
        const i = items.indexOf(document.activeElement as HTMLAnchorElement);
        if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
            e.preventDefault();
            const next = e.key === 'ArrowDown' ? (i + 1) % items.length : (i - 1 + items.length) % items.length;
            items[next]?.focus();
        } else if (e.key === 'Tab' && i >= 0 && ((e.shiftKey && i === 0) || (!e.shiftKey && i === items.length - 1))) {
            e.preventDefault();
            close(true);
        }
    };

    return (
        <div className={open ? 'menu menu--open' : 'menu'} onKeyDown={onKeyDown}>
            <button
                ref={trigger}
                type="button"
                className={triggerClassName}
                aria-expanded={open}
                aria-controls={open ? id : undefined}
                onClick={(e) => {
                    byKeyboard.current = e.detail === 0;
                    setOpen((o) => !o);
                }}
            >
                {triggerLabel}
                <ChevronIcon className="menu__chevron" />
            </button>
            {open
                ? createPortal(
                      <div className="menu__panel" id={id} ref={panel}>
                          {DESKTOP_PLATFORMS.map((p) => {
                              const assets = state.status === 'ok' ? assetsFor(state.nightly, p) : [];
                              return (
                                  <ul className="menu__group" key={p} aria-label={PLATFORM_LABEL[p]}>
                                      {assets.length > 0 ? (
                                          assets.map((a) => (
                                              <li key={a.name}>
                                                  <a className="menu__item" href={a.url} onClick={() => close(false)}>
                                                      <PlatformIcon platform={p} />
                                                      <span className="menu__item-name">
                                                          {PLATFORM_LABEL[p]} <span className="muted">{FORMAT_LABEL[a.format]}</span>
                                                          <span className="menu__item-meta">{archLabel(a.arch, t)}</span>
                                                      </span>
                                                      <span className="menu__item-size">{formatBytes(a.size, lang)}</span>
                                                  </a>
                                              </li>
                                          ))
                                      ) : (
                                          <li>
                                              <a
                                                  className="menu__item"
                                                  href={state.status === 'loading' ? `${paths.download}#${p}` : NIGHTLY_RELEASES_URL}
                                              >
                                                  <PlatformIcon platform={p} />
                                                  <span className="menu__item-name">
                                                      {PLATFORM_LABEL[p]}
                                                      <span className="menu__item-meta">
                                                          {state.status === 'loading' ? t.dl.menuLoading : t.dl.menuOnGitHub}
                                                      </span>
                                                  </span>
                                                  <span />
                                              </a>
                                          </li>
                                      )}
                                  </ul>
                              );
                          })}
                          <ul className="menu__group">
                              <li>
                                  <a className="menu__item menu__all" href={paths.download}>
                                      <ArrowIcon />
                                      <span className="menu__item-name">{t.dl.menuAll}</span>
                                  </a>
                              </li>
                          </ul>
                      </div>,
                      document.body,
                  )
                : null}
        </div>
    );
}
