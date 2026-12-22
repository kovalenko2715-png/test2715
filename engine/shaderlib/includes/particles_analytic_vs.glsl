// Analytic particles (docs/specs/S49-pixel-particles.md R15-R19, D2, D3): the vertex part of the
// PARTICLE_ANALYTIC variant ('Ana'). Each instance is a slot (i_particleSlot, a shared static
// stream); its particle at the frame's time is a pure function of the slot, the time and the
// analytic* members of u_vs_particlesParams (particles::AnalyticBlock, byte for byte), worked
// out into the values the 32-byte record would hold, so the rest of includes/particles_vs.glsl
// and the fragment stage run unchanged. Nothing is read back and nothing is kept between
// frames. The CPU twin is engine/core/particles/AnalyticParticles.cpp (evaluate): the same
// float32 formulas in the same order, with S20's stateless hash (highp uint) and its keys.
//
// The motion under gravity and linear drag (fly, flyV) and the seamless cycle follow pixelfx's
// src/core/particles.js, MIT License, Copyright (c) 2026 Patch. See NOTICE.md.
//
// PARTICLE_PATH ('Pth', docs/specs/VFX-visual-effects.md R11, D5): the Path shape and Follow Path
// read the bound path from particlesPath; analyticPathFrame is particles/ParticlePath.cpp's
// pathFrame, the rest AnalyticParticles.cpp's path functions, operation for operation.

#ifndef PARTICLES_ANALYTIC_VS_GLSL
#define PARTICLES_ANALYTIC_VS_GLSL

const float ANALYTIC_TWO_PI = 6.28318530718;

// the wobble the particle sways by, base pixels (the pixel box adds it before it snaps)
vec2 analyticWobblePx = vec2(0.0);

// S20's hashRandom (ParticleKernels.h): a stateless value per key and particle
uint analyticHash(uint key, uint particle){
    uint x = key ^ (particle * 0x9e3779b9u);
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

// a random key of AnalyticBlock (analyticKey in AnalyticParticles.h)
uint analyticKey(int group, int i){
    // (copied out first: a flattened block allows no dynamic component index)
    vec4 lo = particlesParams.analyticKeys[group * 2];
    vec4 hi = particlesParams.analyticKeys[group * 2 + 1];
    return uint(lo[i]) | (uint(hi[i]) << 16u);
}

float analyticRandom(uint key, uint particle){
    return float(analyticHash(key, particle) & 0xffffffu) * (1.0 / 16777216.0);
}

float analyticEncode(float linear){
    return linear <= 0.0 ? 0.0 : pow(min(linear, 1.0), 1.0 / 2.2);
}

float analyticDecode(float srgb){
    return srgb <= 0.0 ? 0.0 : pow(srgb, 2.2);
}

vec3 analyticUnitSphere(float u, float v){
    float cy = u * 2.0 - 1.0;
    float r = sqrt(max(1.0 - cy * cy, 0.0));
    float a = v * ANALYTIC_TWO_PI;
    return vec3(r * cos(a), cy, r * sin(a));
}

float analyticCbrt(float x){
    return x <= 0.0 ? 0.0 : pow(x, 1.0 / 3.0);
}

// the size (0) and fade (1) curves: 32 samples, 12 bits over the curve's range, two to a float
// (AnalyticParticles.cpp's curveSample)
float analyticCurveSample(int curve, int i){
    int j = i / 2;
    vec4 row = particlesParams.analyticCurves[curve * 4 + j / 4];
    uint word = uint(row[j - (j / 4) * 4]);
    uint q = (i - (i / 2) * 2) == 1 ? (word >> 12u) : (word & 4095u);
    vec4 range = particlesParams.analyticCurveRange;
    return (curve == 0 ? range.x : range.z) + (curve == 0 ? range.y : range.w) * float(q);
}

// linearly interpolated over normalized age (fade: 1)
float analyticCurve(float t, bool fade){
    int curve = fade ? 1 : 0;
    float x = clamp(t, 0.0, 1.0) * 31.0;
    int i = min(int(x), 30);
    float f = x - float(i);
    float a = analyticCurveSample(curve, i);
    float b = analyticCurveSample(curve, i + 1);
    return a + (b - a) * f;
}

// the colour table's entry e: RGBA8 as two floats (r + 256 g, b + 256 a)
vec4 analyticColor(int e){
    vec4 row = particlesParams.analyticColorTable[e / 2];
    vec2 pair = (e - (e / 2) * 2) == 1 ? row.zw : row.xy;
    uint rg = uint(pair.x);
    uint ba = uint(pair.y);
    return vec4(float(rg & 255u), float(rg >> 8u), float(ba & 255u), float(ba >> 8u)) * (1.0 / 255.0);
}

// pixelfx fly / flyV: after t under g with drag k. Below k t = 1 the Taylor series of f and h (ten
// terms by Horner, as AnalyticParticles.cpp's flyTerms), where the closed form cancels
void analyticFly(vec3 p0, vec3 v0, vec3 g, float k, float t, out vec3 position, out vec3 velocity){
    float f, h;
    float kt = k * t;
    float e = exp(-kt);
    if (kt < 1.0){
        float a = -kt;
        f = t * (1.0 + a * ((1.0 / 2.0) + a * ((1.0 / 6.0) + a * ((1.0 / 24.0) + a * ((1.0 / 120.0) + a * ((1.0 / 720.0) + a * ((1.0 / 5040.0) +
                a * ((1.0 / 40320.0) + a * ((1.0 / 362880.0) + a * (1.0 / 3628800.0))))))))));
        h = t * t * ((1.0 / 2.0) + a * ((1.0 / 6.0) + a * ((1.0 / 24.0) + a * ((1.0 / 120.0) + a * ((1.0 / 720.0) + a * ((1.0 / 5040.0) + a * ((1.0 / 40320.0) +
                a * ((1.0 / 362880.0) + a * ((1.0 / 3628800.0) + a * (1.0 / 39916800.0))))))))));
    }else{
        f = (1.0 - e) / k;
        h = (t - f) / k;
    }
    position = p0 + v0 * f + g * h;
    velocity = v0 * e + g * f;
}

#ifdef PARTICLE_PATH
// a sample's normal, packed octahedral at 12 bits a component (unpackPathNormal)
vec3 analyticPathNormal(float code){
    uint word = uint(code);
    float px = float(word & 4095u) * (2.0 / 4095.0) - 1.0;
    float py = float(word >> 12u) * (2.0 / 4095.0) - 1.0;
    vec3 n = vec3(px, py, 1.0 - abs(px) - abs(py));
    float t = max(-n.z, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.y += n.y >= 0.0 ? -t : t;
    return n * (1.0 / sqrt(dot(n, n)));
}

// the frame at path position u (pathFrame): a uniform Catmull-Rom cubic through the samples, its
// derivative the tangent, the samples' normals blended and made perpendicular to it
void analyticPathFrame(float u, out vec3 position, out vec3 tangent, out vec3 normal){
    int n = int(particlesPath.pathInfo.x + 0.5);
    tangent = vec3(1.0, 0.0, 0.0);
    normal = vec3(0.0, 1.0, 0.0);
    if (n < 2){
        position = n == 1 ? particlesPath.pathSamples[0].xyz : vec3(0.0);
        return;
    }
    vec4 s1, s2;
    vec3 p0, p3;
    float f;
    if (particlesPath.pathInfo.y > 0.5){
        // closed: segment i joins sample i to i + 1, the last one back to the first
        float x = (u - floor(u)) * float(n);
        int i = min(int(floor(x)), n - 1);
        f = x - float(i);
        int i0 = i + n - 1;
        int i2 = i + 1;
        int i3 = i + 2;
        s1 = particlesPath.pathSamples[i];
        s2 = particlesPath.pathSamples[i2 - (i2 / n) * n];
        p0 = particlesPath.pathSamples[i0 - (i0 / n) * n].xyz;
        p3 = particlesPath.pathSamples[i3 - (i3 / n) * n].xyz;
    }else{
        // open: the ends continue straight (mirrored neighbours)
        float x = clamp(u, 0.0, 1.0) * float(n - 1);
        int i = min(int(floor(x)), n - 2);
        f = x - float(i);
        s1 = particlesPath.pathSamples[i];
        s2 = particlesPath.pathSamples[i + 1];
        vec3 before = particlesPath.pathSamples[max(i - 1, 0)].xyz;
        vec3 after = particlesPath.pathSamples[min(i + 2, n - 1)].xyz;
        p0 = i > 0 ? before : s1.xyz * 2.0 - s2.xyz;
        p3 = i + 2 < n ? after : s2.xyz * 2.0 - s1.xyz;
    }
    vec3 p1 = s1.xyz;
    vec3 p2 = s2.xyz;
    vec3 b = p2 - p0;
    vec3 c = p0 * 2.0 - p1 * 5.0 + p2 * 4.0 - p3;
    vec3 d = (p1 - p2) * 3.0 + p3 - p0;
    position = (p1 * 2.0 + (b + (c + d * f) * f) * f) * 0.5;
    vec3 slope = b + (c * 2.0 + d * (3.0 * f)) * f;
    float slopeLength = sqrt(dot(slope, slope));
    if (slopeLength > 1.0e-12){
        tangent = slope * (1.0 / slopeLength);
    }else{
        vec3 chord = p2 - p1;
        float chordLength = sqrt(dot(chord, chord));
        if (chordLength > 1.0e-12)
            tangent = chord * (1.0 / chordLength);
    }
    vec3 n1 = analyticPathNormal(s1.w);
    vec3 n2 = analyticPathNormal(s2.w);
    vec3 blend = n1 + (n2 - n1) * f;
    blend = blend - tangent * dot(blend, tangent);
    float blendLength = sqrt(dot(blend, blend));
    if (blendLength > 1.0e-6){
        normal = blend * (1.0 / blendLength);
    }else{
        vec3 up = abs(tangent.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 q = up - tangent * dot(up, tangent);
        normal = q * (1.0 / sqrt(dot(q, q)));
    }
}

// the Path shape's ring around the path (analyticPathRing): its angle and distance
void analyticPathRing(uint key, uint index, out float angle, out float ringDistance){
    angle = analyticRandom(key ^ (2u * 0x27d4eb2fu), index) * ANALYTIC_TWO_PI;
    float inner = particlesParams.analyticShape.z;
    float inner2 = inner * inner;
    ringDistance = sqrt((1.0 - inner2) * analyticRandom(key ^ (3u * 0x27d4eb2fu), index) + inner2) * particlesParams.analyticShape.y;
}

// the Path shape's place along the path (analyticPathSpawn): Loop and Ping-Pong at the phase of
// the birth, Burst Spread at the particle's share of its burst (spread < 0: at random)
float analyticPathSpawn(float random, float birth, float spread){
    int mode = int(particlesPath.pathSpawn.x + 0.5);
    float phase = birth * particlesPath.pathSpawn.z;
    float v = random;
    if (mode == 1){
        v = phase - floor(phase);
    }else if (mode == 2){
        float m = phase - floor(phase * 0.5) * 2.0;
        v = m > 1.0 ? 2.0 - m : m;
    }else if (mode == 3 && spread >= 0.0){
        v = spread;
    }
    float stepSize = min(particlesPath.pathSpawn.y, 1.0);
    if (stepSize > 0.0)
        v = min(floor(v / stepSize + 1.0e-4) * stepSize, 1.0);
    return v;
}

// Travel (0) and Radius (1): 32 samples, 12 bits over the curve's range, two to a float
float analyticPathCurveSample(int curve, int i){
    int j = i / 2;
    vec4 row = particlesPath.pathCurves[curve * 4 + j / 4];
    uint word = uint(row[j - (j / 4) * 4]);
    uint q = (i - (i / 2) * 2) == 1 ? (word >> 12u) : (word & 4095u);
    vec4 range = particlesPath.pathCurveRange;
    return (curve == 0 ? range.x : range.z) + (curve == 0 ? range.y : range.w) * float(q);
}

float analyticPathCurve(int curve, float t){
    float x = clamp(t, 0.0, 1.0) * 31.0;
    int i = min(int(x), 30);
    float f = x - float(i);
    float a = analyticPathCurveSample(curve, i);
    float b = analyticPathCurveSample(curve, i + 1);
    return a + (b - a) * f;
}

// Follow Path's place in the path's frame at normalized age t (analyticFollowRider)
vec3 analyticFollowRider(float u0, float around, float r0, float t){
    float travel = analyticPathCurve(0, t);
    float ringDistance = r0 + analyticPathCurve(1, t);
    vec3 centre, tangent, normal;
    analyticPathFrame(u0 + travel, centre, tangent, normal);
    vec3 binormal = cross(tangent, normal);
    float angle = around + particlesPath.pathFollow.z * t;
    return centre + (normal * cos(angle) + binormal * sin(angle)) * ringDistance;
}

// a move in the shape's space through its rotation and scale (analyticShapeDir)
vec3 analyticShapeDir(vec3 v){
    vec3 o = vec3(0.0);
    for (int r = 0; r < 3; r++){
        vec4 m = particlesParams.analyticShapeXform[r];
        o[r] = m.x * v.x + m.y * v.y + m.z * v.z;
    }
    return o;
}
#endif

// the shape's start position and direction (S20's spawnShape for Analytic's shapes); the Path
// shape at path position pathU
void analyticShape(uint key, uint index, float pathU, out vec3 p, out vec3 d){
    #define RND(stream) analyticRandom(key ^ (uint(stream) * 0x27d4eb2fu), index)
    int kind = int(particlesParams.analyticShape.x + 0.5);
    float radius = particlesParams.analyticShape.y;
    float inner = particlesParams.analyticShape.z;
    float arc = particlesParams.analyticShape.w;
    float tanAngle = particlesParams.analyticShape2.x;
    float len = particlesParams.analyticShape2.y;
    float donut = particlesParams.analyticShape2.z;
    int emitFrom = int(particlesParams.analyticShape2.w + 0.5);
    p = vec3(0.0);
    d = vec3(0.0, 1.0, 0.0);
    float angle = RND(1) * arc;
    float sa = sin(angle);
    float ca = cos(angle);
    if (kind == 1 || kind == 2){
        // Sphere, Hemisphere
        float u = RND(2);
        float cy = kind == 1 ? u * 2.0 - 1.0 : u;
        float rr = sqrt(max(1.0 - cy * cy, 0.0));
        d = vec3(rr * ca, cy, rr * sa);
        float inner3 = inner * inner * inner;
        float r = analyticCbrt((1.0 - inner3) * RND(3) + inner3) * radius;
        p = d * r;
    }else if (kind == 5){
        // Circle
        float inner2 = inner * inner;
        float r = sqrt((1.0 - inner2) * RND(3) + inner2) * radius;
        d = vec3(ca, 0.0, sa);
        p = vec3(ca * r, 0.0, sa * r);
    }else if (kind == 3){
        // Cone
        float inner2 = inner * inner;
        bool shell = emitFrom == 1 || emitFrom == 2;
        float rho = shell ? 1.0 : sqrt((1.0 - inner2) * RND(3) + inner2);
        float tilt = rho * tanAngle;
        float inv = 1.0 / sqrt(tilt * tilt + 1.0);
        d = vec3(ca * tilt * inv, inv, sa * tilt * inv);
        float h = 0.0;
        if (emitFrom == 0){
            float u = RND(4);
            if (tanAngle > 1.0e-6){
                float r0 = radius;
                float r1 = radius + len * tanAngle;
                float r03 = r0 * r0 * r0;
                h = (analyticCbrt((r1 * r1 * r1 - r03) * u + r03) - r0) / tanAngle;
            }else{
                h = u * len;
            }
        }
        float at = h * tanAngle + radius;
        p = vec3(ca * rho * at, h, sa * rho * at);
    }else if (kind == 4){
        // Box
        float ux = RND(2) * 2.0 - 1.0;
        float uy = RND(3) * 2.0 - 1.0;
        float uz = RND(4) * 2.0 - 1.0;
        vec3 halfExtent = particlesParams.analyticShape3.xyz;
        if (emitFrom == 0){
            p = vec3(ux, uy, uz) * halfExtent;
        }else{
            float pick = RND(5);
            float sgn = RND(6) < 0.5 ? -1.0 : 1.0;
            vec3 s = vec3(ux, uy, uz);
            float hx = halfExtent.x, hy = halfExtent.y, hz = halfExtent.z;
            if (emitFrom == 1){
                float ax = hy * hz, ay = hx * hz, az = hx * hy, total = ax + ay + az;
                bool onX = pick < (total > 0.0 ? ax / total : 1.0 / 3.0);
                bool onY = !onX && pick < (total > 0.0 ? (ax + ay) / total : 2.0 / 3.0);
                bool onZ = !onX && !onY;
                float depth = RND(7);
                vec3 innerRatio = particlesParams.analyticShape4.xyz;
                if (onX) s.x = sgn * ((1.0 - innerRatio.x) * depth + innerRatio.x);
                if (onY) s.y = sgn * ((1.0 - innerRatio.y) * depth + innerRatio.y);
                if (onZ) s.z = sgn * ((1.0 - innerRatio.z) * depth + innerRatio.z);
            }else{
                float total = hx + hy + hz;
                bool alongX = pick < (total > 0.0 ? hx / total : 1.0 / 3.0);
                bool alongY = !alongX && pick < (total > 0.0 ? (hx + hy) / total : 2.0 / 3.0);
                bool alongZ = !alongX && !alongY;
                float sgn2 = RND(7) < 0.5 ? -1.0 : 1.0;
                s.x = alongX ? ux : sgn;
                s.y = alongY ? uy : (alongX ? sgn : sgn2);
                s.z = alongZ ? uz : sgn2;
            }
            p = s * halfExtent;
        }
    }else if (kind == 6){
        // Donut
        float tube = RND(2) * ANALYTIC_TWO_PI;
        float st = sin(tube);
        float ct = cos(tube);
        float inner2 = inner * inner;
        float rt = sqrt((1.0 - inner2) * RND(3) + inner2) * donut;
        d = vec3(ca * ct, st, sa * ct);
        p = vec3(d.x * rt + ca * radius, d.y * rt, d.z * rt + sa * radius);
    }else if (kind == 7){
        // Edge
        p = vec3((RND(2) * 2.0 - 1.0) * radius, 0.0, 0.0);
    }
    #ifdef PARTICLE_PATH
    else if (kind == 10){
        // Path: a ring around the bound path, leaving outward
        vec3 centre, tangent, normal;
        analyticPathFrame(pathU, centre, tangent, normal);
        float around, ringDistance;
        analyticPathRing(key, index, around, ringDistance);
        d = normal * cos(around) + cross(tangent, normal) * sin(around);
        p = centre + d * ringDistance;
    }
    #endif
    if (particlesParams.analyticShape4.w > 0.0){
        vec3 r = analyticUnitSphere(RND(10), RND(11));
        p = p + r * (RND(12) * particlesParams.analyticShape4.w);
    }
    if (particlesParams.analyticShapeRot[0].w > 0.0){
        float l = length(p);
        vec3 s = l > 1.0e-20 ? p * (1.0 / l) : vec3(0.0);
        d = d + (s - d) * particlesParams.analyticShapeRot[0].w;
    }
    if (particlesParams.analyticShape3.w > 0.0){
        vec3 r = analyticUnitSphere(RND(13), RND(14));
        d = d + (r - d) * particlesParams.analyticShape3.w;
    }
    float dl = length(d);
    d = dl > 1.0e-20 ? d * (1.0 / dl) : vec3(0.0);
    vec3 point = p;
    vec3 dir = d;
    for (int r = 0; r < 3; r++){
        vec4 m = particlesParams.analyticShapeXform[r];
        vec4 q = particlesParams.analyticShapeRot[r];
        p[r] = m.x * point.x + m.y * point.y + m.z * point.z + m.w;
        d[r] = q.x * dir.x + q.y * dir.y + q.z * dir.z;
    }
    #undef RND
}

// Which particle the slot holds now (D3): its identity and age, its birth in the emitter's cycle and
// its share of its burst (-1: a rate particle); false when it holds none
bool analyticSlotParticle(uint slot, out uint index, out float age, out float birth, out float spread){
    index = 0u;
    age = 0.0;
    birth = 0.0;
    spread = -1.0;
    uint rateSlots = uint(particlesParams.analyticSlots.x + 0.5);
    uint nLoop = uint(particlesParams.analyticSlots.z + 0.5);
    float rate = particlesParams.analyticTiming.x;
    float duration = particlesParams.analyticTiming.y;
    float phase = particlesParams.analyticFrame.x;
    float loops = particlesParams.analyticFrame.y;
    float emitEnd = particlesParams.analyticFrame.z;
    bool bornAlways = particlesParams.analyticFrame.w > 0.5;
    bool looping = nLoop > 0u;
    if (slot < rateSlots){
        if (looping){
            // pixelfx's cycle: particle m of the loop born at m / rate, a copy per loop it outlives
            uint m = slot % nLoop;
            uint copy = slot / nLoop;
            float a = phase - float(m) / rate;
            if (a < 0.0) a += duration;
            a += float(copy) * duration;
            float absolute = loops * duration + phase;
            if (!bornAlways && absolute - a < 0.0)
                return false;
            if (absolute - a >= emitEnd)
                return false;
            index = m;
            age = a;
            birth = float(m) / rate;
            return true;
        }
        float tr = phase * rate;
        if (tr < float(slot))
            return false;
        int c = int(rateSlots);
        int n = int(slot) + c * int(floor((tr - float(slot)) / float(c)));
        float end = min(duration, emitEnd);
        int total = int(ceil(rate * end));
        if (n >= total)
            n -= c * ((n - total + c) / c);
        if (n < 0)
            return false;
        index = uint(n);
        birth = float(n) / rate;
        age = phase - birth;
        return age >= 0.0;
    }
    uint s = slot - rateSlots;
    for (int bi = 0; bi < 4; bi++){
        vec4 burst = particlesParams.analyticBursts[bi];
        vec4 info = particlesParams.analyticBurstSlots[bi];
        uint countMax = uint(info.y + 0.5);
        uint copies = uint(info.w + 0.5);
        uint loopCopies = max(uint(info.z + 0.5), 1u);
        uint size = countMax * copies * loopCopies;
        if (s >= size){
            s -= size;
            continue;
        }
        uint j = s % countMax;
        uint q = (s / countMax) % copies;
        uint lc = s / (countMax * copies);
        float time = burst.x;
        float interval = burst.y;
        float probability = burst.w;
        int cyclesN = burst.z > 0.5 ? int(burst.z + 0.5) : 2147483647;
        float tEff = phase + float(lc) * duration;
        if (tEff < time)
            return false;
        if (looping && !bornAlways && float(lc) > loops)
            return false;
        int cNow = min(int(floor((tEff - time) / interval)), cyclesN - 1);
        int qn = int(copies);
        int cycle = int(q) + qn * int(floor(float(cNow - int(q)) / float(qn)));
        if (cycle < 0)
            return false;
        float fired = time + float(cycle) * interval;
        if (fired >= duration)
            return false;
        float absolute = looping ? (loops - float(lc)) * duration + fired : fired;
        if (absolute >= emitEnd)
            return false;
        uint firing = uint(bi) * 65536u + uint(cycle);
        if (probability < 1.0 && analyticRandom(analyticKey(2, 2), firing) >= probability)
            return false;
        float countMin = info.x;
        float count = countMin == float(countMax) ? countMin
                    : min(floor(countMin + (float(countMax) - countMin + 1.0) * analyticRandom(analyticKey(2, 3), firing)), float(countMax));
        if (float(j) >= count)
            return false;
        index = 0x40000000u + uint(bi) * 0x01000000u + ((uint(cycle) * countMax + j) & 0x00ffffffu);
        age = tEff - fired;
        birth = fired;
        spread = float(j) / count;
        return true;
    }
    return false;
}

int analyticRampIndex(float t){
    int entries = int(particlesParams.analyticRamp.x + 0.5);
    if (particlesParams.analyticRamp.y != 1.0 && t > 0.0)
        t = pow(t, particlesParams.analyticRamp.y);
    int stepIndex = int(min(max(floor(t * float(entries)), 0.0), float(entries - 1)));
    return particlesParams.analyticRamp.z > 0.5 ? entries - 1 - stepIndex : stepIndex;
}

// The slot's particle into the record's values (i_particle*); false when the slot is empty
bool analyticParticle(float slotValue){
    uint slot = uint(slotValue + 0.5);
    uint index;
    float age;
    float birth;
    float spread;
    if (!analyticSlotParticle(slot, index, age, birth, spread))
        return false;
    float lifeMin = particlesParams.analyticTiming.z;
    float lifeMax = particlesParams.analyticTiming.w;
    float life = max(lifeMin == lifeMax ? lifeMin : lifeMin + (lifeMax - lifeMin) * analyticRandom(analyticKey(0, 0), index), 1.0e-4);
    if (age >= life)
        return false;
    float normAge = age / life;
    // Flicker (pixelfx EMBER): hidden on alternate half periods near the end of life
    if (particlesParams.analyticPixel.x > 0.0 && 1.0 - normAge < particlesParams.analyticPixel.x){
        float cycle = particlesParams.analyticFrame.x * particlesParams.analyticPixel.y + analyticRandom(analyticKey(1, 3), index);
        if (sin((cycle - floor(cycle)) * ANALYTIC_TWO_PI) < 0.0)
            return false;
    }

    // start values
    vec4 start = particlesParams.analyticStart;
    vec4 start2 = particlesParams.analyticStart2;
    float speed = start.x == start.y ? start.x : start.x + (start.y - start.x) * analyticRandom(analyticKey(0, 1), index);
    float size = start.z == start.w ? start.z : start.z + (start.w - start.z) * analyticRandom(analyticKey(0, 2), index);
    size = max(size, 0.0);
    float rotation = start2.x == start2.y ? start2.x : start2.x + (start2.y - start2.x) * analyticRandom(analyticKey(0, 3), index);
    if (start2.z > 0.0 && analyticRandom(analyticKey(1, 2), index) < start2.z)
        rotation = -rotation;
    rotation += start2.w * age;

    // the flight, from the Path shape's place on the path when it has one
    uint shapeKey = analyticKey(1, 1);
    float pathU = 0.0;
    #ifdef PARTICLE_PATH
        bool onPath = int(particlesParams.analyticShape.x + 0.5) == 10;
        if (onPath)
            pathU = analyticPathSpawn(analyticRandom(shapeKey ^ 0x27d4eb2fu, index), birth, spread);
    #endif
    vec3 p0, dir;
    analyticShape(shapeKey, index, pathU, p0, dir);
    vec3 v0 = dir * speed + particlesParams.analyticVelocity.xyz;
    vec3 position, velocity;
    analyticFly(p0, v0, particlesParams.analyticMotion.xyz, particlesParams.analyticMotion.w, age, position, velocity);
    #ifdef PARTICLE_PATH
        // Follow Path: the move in the path's frame since birth, the velocity over a step ahead
        if (particlesPath.pathSpawn.w > 0.5){
            float around = 0.0;
            float r0 = 0.0;
            if (onPath){
                analyticPathRing(shapeKey, index, around, r0);
            }else{
                uint angleKey = uint(particlesPath.pathFollow.x) | (uint(particlesPath.pathFollow.y) << 16u);
                around = analyticRandom(angleKey, index) * ANALYTIC_TWO_PI;
            }
            float stepAge = particlesPath.pathFollow.w;
            vec3 from = analyticFollowRider(pathU, around, r0, 0.0);
            vec3 now = analyticFollowRider(pathU, around, r0, normAge);
            vec3 ahead = analyticFollowRider(pathU, around, r0, normAge + stepAge);
            position += analyticShapeDir(now - from);
            velocity += analyticShapeDir(ahead - now) * (1.0 / (stepAge * life));
        }
    #endif

    if (particlesParams.analyticRamp.w > 0.5)
        size *= analyticCurve(normAge, false);

    // colour (sRGB rgb, as the record holds it)
    int modes = int(particlesParams.analyticVelocity.w + 0.5);
    int startKind = modes - (modes / 4) * 4;
    int lifetimeKind = modes / 4;
    int entries = int(particlesParams.analyticRamp.x + 0.5);
    float rampStep = 255.0;
    vec4 c = particlesParams.analyticColor0;
    if (startKind == 1){
        float r = analyticRandom(analyticKey(1, 0), index);
        vec4 c0 = particlesParams.analyticColor0;
        vec4 c1 = particlesParams.analyticColor1;
        for (int k = 0; k < 3; k++)
            c[k] = analyticEncode(analyticDecode(c0[k]) + (analyticDecode(c1[k]) - analyticDecode(c0[k])) * r);
        c.a = c0.a + (c1.a - c0.a) * r;
    }else if (startKind == 2){
        int s = analyticRampIndex(analyticRandom(analyticKey(1, 0) ^ 0x68e31da4u, index));
        c = analyticColor(s);
        rampStep = float(s);
    }
    if (lifetimeKind > 0){
        float t = clamp(normAge * particlesParams.analyticRemap.x + particlesParams.analyticRemap.y, 0.0, 1.0);
        vec4 e;
        bool srgb = true;
        if (particlesParams.analyticRemap.z > 0.5){
            int s = analyticRampIndex(t);
            e = analyticColor(s);
            if (particlesParams.analyticRemap.w > 1.5) rampStep = float(s);
        }else{
            float x = t * float(entries - 1);
            int i = min(int(x), entries - 2);
            float f = x - float(i);
            // interpolated in linear between the encoded samples
            vec4 e0 = analyticColor(i);
            vec4 e1 = analyticColor(i + 1);
            for (int k = 0; k < 3; k++)
                e[k] = analyticDecode(e0[k]) + (analyticDecode(e1[k]) - analyticDecode(e0[k])) * f;
            e.a = e0.a + (e1.a - e0.a) * f;
            srgb = false;
        }
        bool white = c.r == 1.0 && c.g == 1.0 && c.b == 1.0;
        for (int k = 0; k < 3; k++){
            if (white && srgb)
                c[k] = e[k];
            else
                c[k] = analyticEncode(analyticDecode(c[k]) * (srgb ? analyticDecode(e[k]) : e[k]));
        }
        c.a *= e.a;
    }
    if (particlesParams.analyticPixel.w > 0.5)
        c.a *= clamp(analyticCurve(normAge, true), 0.0, 1.0);

    // the sheet's frame
    float frame01 = 0.0;
    vec4 sheet = particlesParams.analyticSheet;
    if (sheet.x > 0.5){
        float frames = sheet.y;
        float f;
        if (sheet.x > 1.5){
            f = age * sheet.z;
        }else{
            float cyc = normAge * sheet.z;
            float t = cyc >= sheet.z ? 1.0 : cyc - floor(cyc);
            f = t * frames;
        }
        f += sheet.w;
        f -= floor(f / frames) * frames;
        frame01 = (floor(f) + 0.5) / frames;
    }

    // Wobble (R7): base pixels, added before the box snaps
    vec4 wobble = particlesParams.analyticWobble;
    if (wobble.x != 0.0 || wobble.y != 0.0){
        bool randomPhase = particlesParams.analyticPixel.z > 0.5;
        float phx = randomPhase ? analyticRandom(analyticKey(2, 0), index) * ANALYTIC_TWO_PI : 0.0;
        float phy = randomPhase ? analyticRandom(analyticKey(2, 1), index) * ANALYTIC_TWO_PI : 0.0;
        analyticWobblePx = vec2(sin(age * wobble.z * ANALYTIC_TWO_PI + phx) * wobble.x, sin(age * wobble.w * ANALYTIC_TWO_PI + phy) * wobble.y);
    }

    float turns = rotation * (1.0 / ANALYTIC_TWO_PI);
    i_particlePosition = position;
    i_particleColor = clamp(c, 0.0, 1.0);
    i_particleSize = vec2(size);
    i_particleRotFrame = vec2(turns - floor(turns), frame01);
    i_particleVelocity = vec4(velocity, particlesParams.analyticExtra.x);
    float phase = floor(analyticRandom(analyticKey(1, 3), index) * 256.0);
    i_particlePixel = vec4(rampStep / 255.0, normAge, phase / 255.0, 0.0);
    return true;
}

#endif
