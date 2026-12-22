// S105's light patterns (docs/specs/S105-baked-dynamic-lighting.md R41-R44), included by
// includes/lights.glsl in a fragment stage of the 'Lpt' variants (LIGHT_PATTERNS): a factor in [0,1]
// on a point or spot light's radiance at a pixel, from the pixel's position relative to the light,
// the light's rotation and the values the CPU packs in its second per-light vector
// (RenderSystem::packBakedLight2; engine/core/lighting/LightPatterns.cpp is the CPU reference and
// must stay in step). Pixel lights only: vertex lights, lights folded into SH, the fog and the
// bounce light never read a pattern (R44).
//
// The pattern math is ported from Dynamic Lighting by Henry de Jongh (MIT, commit e2a51ad,
// Shaders/DynamicLighting.cginc: calculate_wave, calculate_interference, calculate_rotor,
// calculate_shock, calculate_disco, the discoball beams and the two shimmers; © 2022-2024 Henry de
// Jongh, LICENSE.dynamiclighting.txt beside this file, NOTICE.md). The block hash, the shimmer's
// trilinear blend and the snapping of a direction to the 45 degree beams are written here from the
// math, not ported.
//
// The second vector per pattern: WAVE x phase + time * speed, y frequency * 2 pi; INTERFERENCE
// x (phase + time * speed) * 2 pi, y frequency * pi; ROTOR x as INTERFERENCE's, y round(frequency),
// z rotorCenter; SHOCK x phase + time * speed, y frequency; DISCO x as ROTOR's, y round(frequency),
// z (phase + time * discoVerticalSpeed) * 2 pi; DISCOBALL y the outer, z the inner cone cos; the
// shimmers x phase + time * speed, y shimmerScale, z shimmerMinimum. w is the depth tiles' (the
// light's baked range).

#ifndef LIGHT_PATTERNS_GLSL
#define LIGHT_PATTERNS_GLSL

const float PATTERN_PI = 3.14159265358979;

// the point relative to the light in the light's frame: x right, y up, z forward
vec3 patternFrame(Light light, vec3 lightMinusWorld){
    vec3 forward = normalize(light.direction);
    vec3 up = light.spotUp;
    vec3 right = cross(forward, up);
    return vec3(dot(lightMinusWorld, right), dot(lightMinusWorld, up), dot(lightMinusWorld, forward));
}

// atan(y, x), defined at the origin
float patternAtan(float y, float x){
    return (abs(x) + abs(y) < 1e-8) ? 0.0 : atan(y, x);
}

// a value in [0,1] per integer cell and salt (an integer hash, LightPatterns::hash on the CPU)
float patternHash(ivec3 cell, int salt){
    uint h = uint(cell.x) * 73856093u ^ uint(cell.y) * 19349663u ^ uint(cell.z) * 83492791u ^ uint(salt) * 2654435761u;
    h ^= h >> 16;
    h *= 2246822519u;
    h ^= h >> 13;
    h *= 3266489917u;
    h ^= h >> 16;
    return float(h & 16777215u) * (1.0 / 16777215.0);
}

// a water shimmer block: a stable random level whose brightness a sine moves
float patternWaterBlock(ivec3 cell, float time, float depth){
    return 1.0 - abs(sin(patternHash(cell, 0) * 3.0 * time + time / 20.0)) * depth;
}

// the light's factor for a pattern (1..8) at a world position
float lightPatternFactor(int pattern, vec4 p, Light light, vec3 worldPosition){
    vec3 lightMinusWorld = light.position - worldPosition;
    float factor = 1.0;
    if (pattern == 1){
        // WAVE: rings moving out from the light
        factor = 0.7 + 0.3 * sin((length(lightMinusWorld) - p.x) * p.y);
    }else if (pattern == 2){
        // INTERFERENCE: bands along the light's up axis
        vec3 w = patternFrame(light, lightMinusWorld);
        float angle = patternAtan(sqrt(w.x * w.x + w.z * w.z), w.y) * p.y;
        factor = 0.5 + 0.5 * cos(angle - p.x);
    }else if (pattern == 3){
        // ROTOR: blades sweeping around the up axis, a blob of light (or shadow) at their centre
        vec3 w = patternFrame(light, lightMinusWorld);
        float scale = 0.5 + 0.5 * cos(p.y * patternAtan(w.x, w.z) + p.x);
        float center = max(light.range * light.range, 1e-4) * abs(p.z);
        float distanceSquared = dot(w.xz, w.xz);
        if (center > 0.0){
            if (p.z < 0.0){
                if (distanceSquared < center)
                    scale *= pow(distanceSquared / center, PATTERN_PI);
            }else{
                float t = distanceSquared / center;
                if (t < 1.0)
                    scale = 1.0 - t + scale * t;
            }
        }
        factor = pow(max(scale, 0.0), PATTERN_PI * 0.5);
    }else if (pattern == 4){
        // SHOCK: a pulsing shell moving out
        float d = p.y * length(lightMinusWorld);
        factor = (0.9 + 0.1 * sin((d * 2.0 - p.x) * PATTERN_PI * 2.0)) *
                 (0.9 + 0.1 * cos((d + p.x) * PATTERN_PI * 2.0)) *
                 (0.9 + 0.1 * sin((d * 0.5 - p.x) * PATTERN_PI * 2.0));
    }else if (pattern == 5){
        // DISCO: spots circling the up axis and rising
        vec3 w = patternFrame(light, lightMinusWorld);
        float horizontal = p.y * patternAtan(w.x, w.z);
        float vertical = p.y * patternAtan(sqrt(w.x * w.x + w.z * w.z), w.y);
        float a = 0.5 + 0.5 * cos(horizontal + p.x);
        float b = 0.5 + 0.5 * cos(vertical - p.z);
        float scale = a + b - a * b;
        float d = 0.5 * (w.x * w.x + w.z * w.z);
        if (d < 1.0)
            scale *= d;
        factor = 1.0 - scale;
    }else if (pattern == 6){
        // DISCOBALL: a beam every 45 degrees, each with the light's inner and outer cone. The beam
        // nearest a direction: each of its components to -1, 0 or 1, a component counting when it is
        // past tan(22.5 degrees) of the largest
        vec3 w = patternFrame(light, -lightMinusWorld);
        vec3 direction = w / max(length(w), 1e-6);
        float largest = max(abs(direction.x), max(abs(direction.y), abs(direction.z)));
        vec3 scaled = direction / max(largest, 1e-6);
        vec3 beam = vec3(abs(scaled.x) < 0.41421356 ? 0.0 : sign(scaled.x),
                         abs(scaled.y) < 0.41421356 ? 0.0 : sign(scaled.y),
                         abs(scaled.z) < 0.41421356 ? 0.0 : sign(scaled.z));
        float theta = dot(normalize(beam), direction);
        factor = clamp((theta - p.y) / max(p.z - p.y, 1e-4), 0.0, 1.0);
    }else if (pattern == 7){
        // WATER_SHIMMER: world blocks of 1 / shimmerScale metres, blended across their corners
        vec3 q = worldPosition * max(p.y, 1e-4) - 0.5;
        ivec3 c = ivec3(floor(q));
        vec3 f = fract(q);
        f = f * f * (3.0 - 2.0 * f);
        float depth = 1.0 - p.z;
        float x00 = mix(patternWaterBlock(c, p.x, depth), patternWaterBlock(c + ivec3(1, 0, 0), p.x, depth), f.x);
        float x10 = mix(patternWaterBlock(c + ivec3(0, 1, 0), p.x, depth), patternWaterBlock(c + ivec3(1, 1, 0), p.x, depth), f.x);
        float x01 = mix(patternWaterBlock(c + ivec3(0, 0, 1), p.x, depth), patternWaterBlock(c + ivec3(1, 0, 1), p.x, depth), f.x);
        float x11 = mix(patternWaterBlock(c + ivec3(0, 1, 1), p.x, depth), patternWaterBlock(c + ivec3(1, 1, 1), p.x, depth), f.x);
        factor = mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z);
    }else if (pattern == 8){
        // FIRE_SHIMMER: the blocks a random level each, a new one 30 times a second
        ivec3 c = ivec3(floor(worldPosition * max(p.y, 1e-4)));
        factor = p.z + (1.0 - p.z) * patternHash(c, int(floor(p.x * 30.0)));
    }
    return clamp(factor, 0.0, 1.0);
}

// R43: a pixel light's pattern at a world position (1 without one)
float lightPattern(int index, vec3 worldPosition){
    int pattern = (int(bakedLightVector(index).x) >> 9) & 15;
    if (pattern == 0){
        return 1.0;
    }
    return lightPatternFactor(pattern, bakedLightVector2(index), getLightData(index), worldPosition);
}

#endif // LIGHT_PATTERNS_GLSL
