/**
 * The interactive half of the glass material: a specular spot that follows the pointer on any
 * `.glass` surface, and, in Chromium, a refracting rim drawn with an SVG displacement map used as a
 * backdrop filter. Other browsers keep the plain blurred glass from base.css.
 */

export function initGlassPointer(): () => void {
    if (!window.matchMedia('(hover: hover) and (pointer: fine)').matches) return () => {};
    let active: HTMLElement | null = null;
    let raf = 0;
    let x = 0;
    let y = 0;

    const paint = () => {
        raf = 0;
        if (!active) return;
        const r = active.getBoundingClientRect();
        active.style.setProperty('--mx', `${Math.round(x - r.left)}px`);
        active.style.setProperty('--my', `${Math.round(y - r.top)}px`);
    };
    const onMove = (e: PointerEvent) => {
        const el = e.target instanceof Element ? e.target.closest<HTMLElement>('.glass') : null;
        if (el !== active) {
            active?.removeAttribute('data-lit');
            active = el;
            el?.setAttribute('data-lit', '');
        }
        if (!el) return;
        x = e.clientX;
        y = e.clientY;
        if (!raf) raf = requestAnimationFrame(paint);
    };
    const onLeave = () => {
        active?.removeAttribute('data-lit');
        active = null;
    };
    document.addEventListener('pointermove', onMove, { passive: true });
    document.documentElement.addEventListener('pointerleave', onLeave);
    return () => {
        document.removeEventListener('pointermove', onMove);
        document.documentElement.removeEventListener('pointerleave', onLeave);
        cancelAnimationFrame(raf);
    };
}

interface UAData {
    brands?: { brand: string }[];
    mobile?: boolean;
}

export function supportsRefraction(): boolean {
    const ua = (navigator as Navigator & { userAgentData?: UAData }).userAgentData;
    // Only Chromium draws an SVG filter as a backdrop filter; Safari and Firefox accept the syntax and show nothing.
    if (!ua?.brands?.some((b) => /Chromium/i.test(b.brand)) || ua.mobile) return false;
    if (window.matchMedia('(prefers-reduced-transparency: reduce)').matches) return false;
    return CSS.supports('backdrop-filter', 'url(#a)');
}

const SVG_NS = 'http://www.w3.org/2000/svg';
let defs: SVGSVGElement | null = null;
let counter = 0;

function filterHost(): SVGSVGElement {
    if (defs?.isConnected) return defs;
    defs = document.createElementNS(SVG_NS, 'svg');
    defs.setAttribute('width', '0');
    defs.setAttribute('height', '0');
    defs.setAttribute('aria-hidden', 'true');
    defs.style.position = 'absolute';
    document.body.appendChild(defs);
    return defs;
}

/**
 * A displacement map for a rounded rectangle: neutral grey inside, and across a bezel along the rim
 * a vector pointing inward, strongest at the edge, so the backdrop bends like light through a lens rim.
 */
function displacementMap(w: number, h: number, radius: number, bezel: number): string {
    const s = 0.5;
    const cw = Math.max(1, Math.ceil(w * s));
    const ch = Math.max(1, Math.ceil(h * s));
    const canvas = document.createElement('canvas');
    canvas.width = cw;
    canvas.height = ch;
    const ctx = canvas.getContext('2d');
    if (!ctx) return '';
    const img = ctx.createImageData(cw, ch);
    const r = Math.min(radius, w / 2, h / 2);
    const hw = w / 2;
    const hh = h / 2;
    for (let j = 0; j < ch; j++) {
        for (let i = 0; i < cw; i++) {
            const px = (i + 0.5) / s - hw;
            const py = (j + 0.5) / s - hh;
            const qx = Math.abs(px) - (hw - r);
            const qy = Math.abs(py) - (hh - r);
            const ox = Math.max(qx, 0);
            const oy = Math.max(qy, 0);
            const sdf = Math.hypot(ox, oy) + Math.min(Math.max(qx, qy), 0) - r;
            const depth = -sdf;
            let dx = 0;
            let dy = 0;
            if (depth >= 0 && depth < bezel) {
                let nx: number;
                let ny: number;
                if (qx > 0 && qy > 0) {
                    const len = Math.hypot(qx, qy) || 1;
                    nx = (qx / len) * Math.sign(px);
                    ny = (qy / len) * Math.sign(py);
                } else if (qx > qy) {
                    nx = Math.sign(px);
                    ny = 0;
                } else {
                    nx = 0;
                    ny = Math.sign(py);
                }
                const t = 1 - depth / bezel;
                const m = t * t * (3 - 2 * t);
                dx = -nx * m;
                dy = -ny * m;
            }
            const k = (j * cw + i) * 4;
            img.data[k] = Math.round(128 + dx * 127);
            img.data[k + 1] = Math.round(128 + dy * 127);
            img.data[k + 2] = 128;
            img.data[k + 3] = 255;
        }
    }
    ctx.putImageData(img, 0, 0);
    return canvas.toDataURL('image/png');
}

export interface RefractOptions {
    radius: number;
    bezel?: number;
    strength?: number;
    blur?: number;
}

export function refract(el: HTMLElement, { radius, bezel = 18, strength = 46, blur = 9 }: RefractOptions): () => void {
    const id = `je-refract-${++counter}`;
    const filter = document.createElementNS(SVG_NS, 'filter');
    filter.id = id;
    filter.setAttribute('filterUnits', 'userSpaceOnUse');
    filter.setAttribute('color-interpolation-filters', 'sRGB');
    const blurNode = document.createElementNS(SVG_NS, 'feGaussianBlur');
    blurNode.setAttribute('in', 'SourceGraphic');
    blurNode.setAttribute('stdDeviation', String(blur));
    blurNode.setAttribute('result', 'blurred');
    const image = document.createElementNS(SVG_NS, 'feImage');
    image.setAttribute('preserveAspectRatio', 'none');
    image.setAttribute('result', 'map');
    const displace = document.createElementNS(SVG_NS, 'feDisplacementMap');
    displace.setAttribute('in', 'blurred');
    displace.setAttribute('in2', 'map');
    displace.setAttribute('scale', String(strength));
    displace.setAttribute('xChannelSelector', 'R');
    displace.setAttribute('yChannelSelector', 'G');
    const saturate = document.createElementNS(SVG_NS, 'feColorMatrix');
    saturate.setAttribute('type', 'saturate');
    saturate.setAttribute('values', '1.6');
    filter.append(blurNode, image, displace, saturate);
    filterHost().appendChild(filter);

    let lastW = 0;
    let lastH = 0;
    const update = () => {
        const w = el.offsetWidth;
        const h = el.offsetHeight;
        if (!w || !h || (w === lastW && h === lastH)) return;
        lastW = w;
        lastH = h;
        for (const node of [filter, image]) {
            node.setAttribute('x', '0');
            node.setAttribute('y', '0');
            node.setAttribute('width', String(w));
            node.setAttribute('height', String(h));
        }
        image.setAttribute('href', displacementMap(w, h, radius, bezel));
        el.style.setProperty('--refract', `url(#${id})`);
        el.setAttribute('data-refract', '');
    };
    update();
    const ro = new ResizeObserver(() => requestAnimationFrame(update));
    ro.observe(el);
    return () => {
        ro.disconnect();
        filter.remove();
        el.removeAttribute('data-refract');
        el.style.removeProperty('--refract');
    };
}
