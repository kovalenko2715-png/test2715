#version 450

// library:vfx_surface: the shared vertex path with the Mesh layer's Twist and Wobble (ported
// from VFX.LAB js/engine.js M_VS, MIT, (c) 2026 Spellbound Labs). Twist turns the shape's x z
// about its y axis by twist x v (spiral cylinders and cones); WOBBLE pushes it along its normal
// by a value noise periodic in u (no crack at the u seam of a closed shape), wobbleSpeed the
// layer time x Wobble Speed. The noise hashes integer cells (includes/pixel_fx.glsl), no sin().
// The Occluder (OCCLUDER) draws its shape as it is: no hook, no block.

#ifndef OCCLUDER
    #define SURFACE_DISPLACE
    #define SURFACE_DISPLACE_NORMAL
#endif

#include "includes/surface_vs.glsl"

#ifndef OCCLUDER

#include "includes/pixel_fx.glsl"

uniform u_vs_customParams {
    float twist;
    #ifdef WOBBLE
        float wobble;
        float wobbleTiling;
        float wobbleSpeed;
    #endif
} customParams;

vec3 vfxTwist(vec3 v, float v01){
    float angle = customParams.twist * v01;
    float c = cos(angle);
    float s = sin(angle);
    return vec3(c * v.x - s * v.z, v.y, s * v.x + c * v.z);
}

#ifdef WOBBLE
    // a value noise cell, periodic in x
    float vfxWobbleCell(vec2 cell, float period){
        vec2 wrapped = vec2(mod(cell.x, period), cell.y);
        return pfxHash01(uvec2(ivec2(wrapped)), 0x9E37u);
    }

    float vfxWobbleNoise(vec2 p, float period){
        vec2 i = floor(p);
        vec2 f = fract(p);
        f = f * f * (3.0 - 2.0 * f);
        float a = vfxWobbleCell(i, period);
        float b = vfxWobbleCell(i + vec2(1.0, 0.0), period);
        float c = vfxWobbleCell(i + vec2(0.0, 1.0), period);
        float d = vfxWobbleCell(i + vec2(1.0, 1.0), period);
        return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
    }

    // four octaves, the period doubling with the frequency (0..1)
    float vfxWobbleFbm(vec2 p, float period){
        float amplitude = 0.5;
        float sum = 0.0;
        for (int octave = 0; octave < 4; octave++){
            sum += amplitude * vfxWobbleNoise(p, period);
            p = p * 2.0 + vec2(0.0, 7.3);
            period *= 2.0;
            amplitude *= 0.5;
        }
        return sum / 0.9375;
    }

    vec3 vfxWobble(vec3 position, vec3 normal, vec2 uv){
        float period = max(1.0, floor(customParams.wobbleTiling + 0.5));
        float w = vfxWobbleFbm(vec2(uv.x * period, uv.y * customParams.wobbleTiling - customParams.wobbleSpeed), period);
        return position + normal * (w - 0.5) * 2.0 * customParams.wobble;
    }
#endif

vec3 surfaceDisplace(vec3 objectPosition, vec3 objectNormal, vec4 color, vec2 uv){
    vec3 position = objectPosition;
    #ifdef WOBBLE
        position = vfxWobble(position, objectNormal, uv);
    #endif
    return vfxTwist(position, uv.y);
}

vec3 surfaceDisplaceNormal(vec3 objectPosition, vec3 objectNormal, vec4 color, vec2 uv){
    return vfxTwist(objectNormal, uv.y);
}

#endif
