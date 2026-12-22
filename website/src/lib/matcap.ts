/**
 * The 3D logo's two materials, matcaps drawn here in code (no third-party texture, so nothing to
 * license). Each texel is the colour a sphere shows facing the viewer at that point, so the function
 * reflects the view ray off the sphere and looks it up in a small analytic studio: a crisp key light
 * up and to the left, a second small one to the right, a thin strip across the horizon, a floor
 * bounce and a rim that leans toward the site's violet.
 *
 * - black: deep black chrome for the line art, almost no light of its own, so only the crisp
 *   reflections draw its shape (the owner's references).
 * - white: pearl white metal for the logo's white parts, bright everywhere with a soft metallic
 *   falloff and a faint lilac sheen at the rim, white rather than grey.
 */
export type Finish = 'black' | 'white';

export function matcapPixels(size: number, finish: Finish = 'black'): Uint8ClampedArray {
    const px = new Uint8ClampedArray(size * size * 4);
    const key = norm(-0.5, 0.72, 0.48);
    const kick = norm(0.82, 0.18, 0.55);
    for (let j = 0; j < size; j++) {
        for (let i = 0; i < size; i++) {
            let x = ((i + 0.5) / size) * 2 - 1;
            let y = 1 - ((j + 0.5) / size) * 2;
            const d = Math.hypot(x, y);
            if (d > 1) {
                // Outside the sphere: the edge colour, so filtering at the rim never pulls in black.
                x /= d;
                y /= d;
            }
            const z = Math.sqrt(Math.max(0, 1 - x * x - y * y));
            // Reflect the view ray (0, 0, -1) off the normal.
            const rx = 2 * z * x;
            const ry = 2 * z * y;
            const rz = 2 * z * z - 1;

            const key1 = rx * key[0] + ry * key[1] + rz * key[2];
            const key2 = rx * kick[0] + ry * kick[1] + rz * kick[2];
            const strip = Math.exp(-(((ry - 0.2) / 0.028) ** 2)) * smooth(-0.4, 0.3, rz);
            const floor = smooth(-0.5, -0.95, ry);
            const edge = smooth(0.8, 1, Math.hypot(x, y));
            const arc = smooth(0.15, 0.95, -0.62 * x + 0.78 * y) + 0.7 * smooth(0.45, 0.98, -y);
            let r: number;
            let g: number;
            let b: number;
            if (finish === 'black') {
                const k = smooth(0.93, 0.99, key1);
                const k2 = smooth(0.96, 0.996, key2);
                r = 0.004 + 1.3 * k + 0.55 * k2 + 0.22 * strip + 0.07 * floor + edge * (0.42 * arc + 0.03);
                g = 0.004 + 1.26 * k + 0.55 * k2 + 0.22 * strip + 0.06 * floor + edge * (0.39 * arc + 0.02);
                b = 0.008 + 1.22 * k + 0.6 * k2 + 0.26 * strip + 0.05 * floor + edge * (0.34 * arc + 0.09);
            } else {
                // Lit like a matte white ball, then the crisp reflections on top, then a lilac sheen.
                const lambert = 0.5 + 0.5 * (x * -0.45 + y * 0.6 + z * 0.66);
                const base = 0.58 + 0.34 * lambert - 0.16 * Math.exp(-(((ry + 0.12) / 0.09) ** 2));
                const k = smooth(0.82, 0.97, key1);
                const k2 = smooth(0.9, 0.99, key2);
                const sheen = edge * (0.5 + 0.5 * arc);
                r = base + 0.5 * k + 0.3 * k2 + 0.2 * strip + 0.08 * floor - 0.08 * sheen;
                g = base + 0.5 * k + 0.3 * k2 + 0.2 * strip + 0.06 * floor - 0.12 * sheen;
                b = base + 0.045 + 0.5 * k + 0.32 * k2 + 0.22 * strip + 0.04 * floor + 0.02 * sheen;
            }
            const o = (j * size + i) * 4;
            px[o] = toSrgb(r);
            px[o + 1] = toSrgb(g);
            px[o + 2] = toSrgb(b);
            px[o + 3] = 255;
        }
    }
    return px;
}

function norm(x: number, y: number, z: number): [number, number, number] {
    const l = Math.hypot(x, y, z);
    return [x / l, y / l, z / l];
}

function smooth(a: number, b: number, t: number): number {
    const u = Math.min(1, Math.max(0, (t - a) / (b - a)));
    return u * u * (3 - 2 * u);
}

function toSrgb(c: number): number {
    const v = Math.min(1, Math.max(0, c));
    return Math.round(255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055));
}
