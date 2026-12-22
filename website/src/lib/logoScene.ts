// The hero's 3D logo, built like the real one: the white sticker and face as a slab of white metal,
// and the black line art standing proud of it in black chrome, both extruded with rounded bevels. Loaded on its own (lib/logo3d.ts) after the page is idle, so three.js never weighs
// on the first paint.
import {
    DataTexture,
    ExtrudeGeometry,
    Group,
    LinearFilter,
    Mesh,
    MeshMatcapMaterial,
    Path,
    PerspectiveCamera,
    Scene,
    Shape,
    SRGBColorSpace,
    Vector2,
    WebGLRenderer,
    type BufferGeometry,
} from 'three';
import { toCreasedNormals } from 'three/examples/jsm/utils/BufferGeometryUtils.js';
import shapeData from '../assets/logo-shape.json';
import type { LogoScene } from './logo3d';
import { matcapPixels, type Finish } from './matcap';

// The black strokes are deeper than the white slab, so they stand out of it on both sides by a few
// hundredths and catch the light as raised edges; no faces of the two layers lie in the same plane.
const BLACK_DEPTH = 0.26;
const WHITE_DEPTH = 0.15;
const BEVEL = 0.014;
// The front-on pose the still frame and the rotation centre on: a little turned and tilted, so the
// bevel and the side walls show.
const REST_Y = -0.42;
const REST_X = 0.12;
const SPIN = 0.32; // radians a second

function toPoints(flat: number[]): Vector2[] {
    const pts: Vector2[] = [];
    for (let i = 0; i < flat.length; i += 2) pts.push(new Vector2(flat[i], flat[i + 1]));
    return pts;
}

type Layer = { outer: number[]; holes: number[][] }[];

function extrude(layer: Layer, depth: number, bevel: number, bevelThickness: number): BufferGeometry[] {
    return layer.map((s) => {
        const shape = new Shape(toPoints(s.outer));
        for (const h of s.holes) shape.holes.push(new Path(toPoints(h)));
        // The bevel is centred on the outline (half in, half out), so thin strokes keep their width
        // and the narrow gaps between them stay open.
        const g = new ExtrudeGeometry(shape, {
            depth,
            bevelEnabled: true,
            bevelThickness,
            bevelSize: bevel,
            bevelOffset: -bevel / 2,
            bevelSegments: 4,
            curveSegments: 1,
        });
        g.translate(0, 0, -depth / 2);
        // Smooth across the rounded bevel, sharp at the outline's corners.
        return toCreasedNormals(g, Math.PI / 5);
    });
}

function matcapTexture(finish: Finish): DataTexture {
    const size = 256;
    const tex = new DataTexture(matcapPixels(size, finish), size, size);
    tex.colorSpace = SRGBColorSpace;
    tex.magFilter = LinearFilter;
    tex.minFilter = LinearFilter;
    tex.flipY = true;
    tex.needsUpdate = true;
    return tex;
}

export function createLogoScene(host: HTMLElement, { still }: { still: boolean }): LogoScene {
    const renderer = new WebGLRenderer({ antialias: true, alpha: true, powerPreference: 'low-power' });
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    renderer.setClearColor(0x000000, 0);
    const canvas = renderer.domElement;
    canvas.className = 'hero__logo3d-canvas';
    canvas.setAttribute('aria-hidden', 'true');

    const scene = new Scene();
    const camera = new PerspectiveCamera(26, 1, 0.1, 50);
    camera.position.set(0, 0, 5.4);

    const textures = [matcapTexture('black'), matcapTexture('white')];
    const [black, white] = textures.map((matcap) => new MeshMatcapMaterial({ matcap }));
    const pivot = new Group();
    const lines = extrude(shapeData.black, BLACK_DEPTH, BEVEL, 0.03);
    const slab = extrude(shapeData.silhouette, WHITE_DEPTH, 0.03, 0.03);
    for (const g of lines) pivot.add(new Mesh(g, black));
    for (const g of slab) pivot.add(new Mesh(g, white));
    const geometries = [...lines, ...slab];
    scene.add(pivot);

    const state = { enter: still ? 0 : 1, tiltX: 0, tiltY: 0 };
    // The mark fades out as the hero scrolls away (Hero.tsx); nothing is drawn once it is gone.
    const mark = host.closest<HTMLElement>('.hero__mark');

    const resize = () => {
        const w = host.clientWidth;
        const h = host.clientHeight;
        if (!w || !h) return;
        renderer.setSize(w, h, false);
        camera.aspect = w / h;
        camera.updateProjectionMatrix();
    };
    resize();

    let angle = 0;
    let last = 0;
    let raf = 0;
    let onScreen = true;
    const draw = (t: number) => {
        const dt = last ? Math.min(0.05, (t - last) / 1000) : 0;
        last = t;
        if (!still) angle += dt * SPIN;
        const sway = still ? 0 : Math.sin(t / 2400) * 0.05;
        // While entering, the logo sweeps in from a quarter turn away and rises a little.
        pivot.rotation.y = REST_Y + angle - state.enter * 1.6 + state.tiltX;
        pivot.rotation.x = REST_X + sway + state.tiltY;
        pivot.position.y = still ? 0 : Math.sin(t / 1900) * 0.05 - state.enter * 0.25;
        renderer.render(scene, camera);
    };
    const loop = (t: number) => {
        raf = 0;
        if (!onScreen || document.hidden) return;
        if (!mark || parseFloat(mark.style.opacity || '1') > 0.01) draw(t);
        raf = requestAnimationFrame(loop);
    };
    const start = () => {
        if (still || raf || !onScreen || document.hidden) return;
        last = 0;
        raf = requestAnimationFrame(loop);
    };
    const stop = () => {
        cancelAnimationFrame(raf);
        raf = 0;
    };

    const io = new IntersectionObserver(([e]) => {
        onScreen = Boolean(e?.isIntersecting);
        if (onScreen) start();
        else stop();
    });
    io.observe(host);
    const onVisibility = () => (document.hidden ? stop() : start());
    document.addEventListener('visibilitychange', onVisibility);
    const ro = new ResizeObserver(() => {
        resize();
        if (still) draw(performance.now());
    });
    ro.observe(host);

    host.appendChild(canvas);
    if (still) draw(performance.now());
    else start();

    return {
        canvas,
        state,
        dispose() {
            stop();
            io.disconnect();
            ro.disconnect();
            document.removeEventListener('visibilitychange', onVisibility);
            for (const g of geometries) g.dispose();
            black?.dispose();
            white?.dispose();
            for (const t of textures) t.dispose();
            renderer.dispose();
            canvas.remove();
        },
    };
}
