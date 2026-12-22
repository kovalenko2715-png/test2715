// Traces a binary mask into closed polygons with holes, for scripts/make-images.mjs (the 3D logo).
//
// The boundary between filled and empty pixels is walked as directed pixel-corner edges, filled
// side on the right, so outer contours and holes come out with opposite windings. Each loop is
// smoothed (the pixel staircase averaged out) and simplified (Ramer-Douglas-Peucker), and every hole
// is given to the smallest outer contour that contains it.

/**
 * @param {Uint8Array} mask 1 where filled, row-major
 * @param {number} w
 * @param {number} h
 * @param {{ smooth?: number, tolerance?: number, minArea?: number }} [opts]
 * @returns {{ outer: number[][], holes: number[][][] }[]} points in pixel units, y down
 */
export function traceMask(mask, w, h, { smooth = 2, tolerance = 0.7, minArea = 30 } = {}) {
    const at = (x, y) => (x >= 0 && y >= 0 && x < w && y < h ? mask[y * w + x] : 0);
    const W = w + 1;
    const key = (x, y) => y * W + x;
    // Edges keyed by their start corner; a corner can start two edges at a diagonal pinch.
    const out = new Map();
    const add = (x0, y0, x1, y1) => {
        const k = key(x0, y0);
        const list = out.get(k);
        if (list) list.push([x1, y1]);
        else out.set(k, [[x1, y1]]);
    };
    for (let y = 0; y < h; y++) {
        for (let x = 0; x < w; x++) {
            if (!at(x, y)) continue;
            if (!at(x, y - 1)) add(x, y, x + 1, y);
            if (!at(x + 1, y)) add(x + 1, y, x + 1, y + 1);
            if (!at(x, y + 1)) add(x + 1, y + 1, x, y + 1);
            if (!at(x - 1, y)) add(x, y + 1, x, y);
        }
    }

    // Loops start at plain corners (one way out) and end when they come back, so a diagonal pinch is
    // always resolved by the right-turn rule below instead of by where a walk happened to start.
    const loops = [];
    const walk = (k0) => {
        const loop = [];
        const sx = k0 % W;
        const sy = Math.floor(k0 / W);
        let x = sx;
        let y = sy;
        let dx = 0;
        let dy = 0;
        do {
            const list = out.get(key(x, y));
            if (!list || !list.length) break;
            // At a pinch take the right-hand turn, so diagonal touching pixels stay separate shapes.
            let i = 0;
            if (list.length > 1) {
                const turn = (nx, ny) => dx * (ny - y) - dy * (nx - x);
                i = turn(...list[0]) >= turn(...list[1]) ? 0 : 1;
            }
            const [nx, ny] = list.splice(i, 1)[0];
            loop.push([x, y]);
            dx = nx - x;
            dy = ny - y;
            x = nx;
            y = ny;
        } while (x !== sx || y !== sy);
        if (loop.length >= 8) loops.push(loop);
    };
    for (const pass of [1, 2]) {
        for (const [k, list] of out) {
            while (list.length && (pass === 2 || list.length === 1)) walk(k);
        }
    }

    const area = (p) => {
        let a = 0;
        for (let i = 0; i < p.length; i++) {
            const [x0, y0] = p[i];
            const [x1, y1] = p[(i + 1) % p.length];
            a += x0 * y1 - x1 * y0;
        }
        return a / 2;
    };
    const smoothLoop = (p) => {
        let q = p;
        for (let pass = 0; pass < smooth; pass++) {
            q = q.map((_, i) => {
                const a = q[(i - 1 + q.length) % q.length];
                const b = q[i];
                const c = q[(i + 1) % q.length];
                return [(a[0] + 2 * b[0] + c[0]) / 4, (a[1] + 2 * b[1] + c[1]) / 4];
            });
        }
        return q;
    };
    const rdp = (pts, eps) => {
        if (pts.length < 3) return pts;
        const [ax, ay] = pts[0];
        const [bx, by] = pts[pts.length - 1];
        const len = Math.hypot(bx - ax, by - ay) || 1;
        let best = -1;
        let bi = 0;
        for (let i = 1; i < pts.length - 1; i++) {
            const d = Math.abs((bx - ax) * (ay - pts[i][1]) - (ax - pts[i][0]) * (by - ay)) / len;
            if (d > best) {
                best = d;
                bi = i;
            }
        }
        if (best <= eps) return [pts[0], pts[pts.length - 1]];
        return [...rdp(pts.slice(0, bi + 1), eps).slice(0, -1), ...rdp(pts.slice(bi), eps)];
    };
    const simplify = (p) => {
        // Split the closed loop at its farthest pair so RDP has two open runs.
        let far = 0;
        let fd = -1;
        for (let i = 0; i < p.length; i++) {
            const d = Math.hypot(p[i][0] - p[0][0], p[i][1] - p[0][1]);
            if (d > fd) {
                fd = d;
                far = i;
            }
        }
        const a = rdp(p.slice(0, far + 1), tolerance);
        const b = rdp([...p.slice(far), p[0]], tolerance);
        return [...a.slice(0, -1), ...b.slice(0, -1)];
    };
    const inside = (pt, poly) => {
        let c = false;
        for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
            const [xi, yi] = poly[i];
            const [xj, yj] = poly[j];
            if (yi > pt[1] !== yj > pt[1] && pt[0] < ((xj - xi) * (pt[1] - yi)) / (yj - yi) + xi) c = !c;
        }
        return c;
    };

    const outers = [];
    const holes = [];
    for (const raw of loops) {
        const a = area(raw);
        if (Math.abs(a) < minArea) continue;
        const poly = simplify(smoothLoop(raw));
        // Filled on the right of a y-down walk: outer contours have positive area here.
        (a > 0 ? outers : holes).push({ poly, area: Math.abs(a) });
    }
    const shapes = outers.map((o) => ({ outer: o.poly, holes: [], area: o.area }));
    for (const hole of holes) {
        const owner = shapes
            .filter((s) => inside(hole.poly[0], s.outer))
            .sort((s, t) => s.area - t.area)[0];
        if (owner) owner.holes.push(hole.poly);
    }
    return shapes.map(({ outer, holes: hs }) => ({ outer, holes: hs }));
}
