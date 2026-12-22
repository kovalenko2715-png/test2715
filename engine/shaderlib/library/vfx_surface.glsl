// The Visual Effect surface (docs/specs/VFX-visual-effects.md R14, R48, D6, D7, D9), shared by
// library:vfx_surface (Mesh layers) and library:vfx_ribbon (Ribbon layers) as library/
// dissolve.glsl is shared by its colour and depth stages. Fragment stage; declares the parameter
// block, the ramp atlas and the pattern textures. Include it after includes/output.glsl (its
// vfxOutput encodes through it); define VFX_RIBBON before it for the ribbon's own members.
//
// The model (ported from VFX.LAB js/engine.js G_SURF stylize(), MIT, (c) 2026 Spellbound Labs):
// a tileable pattern (PATTERN: an R8 texture, red read; without it the value is 1) at
// uv x tiling - scroll, optionally displaced (DISTORTION) by a second pattern texture sampled at
// its own tiling and scroll, twice at decorrelated offsets so the offset is 2D (the reference
// moved along the diagonal only); contrast; lifted toward 1 by fill; times the caller's shape mask
// (ribbon cross-section, mesh fades and fresnel); eroded by a threshold swept from cutoff to
// gone by dissolve (1 - the Visibility Curve), with a soft edge of `softness` in pattern units
// (resolution independent: no derivative); the density above the threshold, optionally in
// bands, picks the gradient colour (Gradient Source Life, Pattern or V); an edge boost just
// inside the erosion edge, a white core above coreThreshold; the ramp's alpha at the life
// coordinate fades it; intensity scales it.
//
// 8-bit targets (R48, D6): colours are display (sRGB-encoded) values, as the ramp atlas stores
// them and as the reference computed them. What the layer adds to the pixel, colour x Intensity
// x coverage, goes through the reference's tone mapper (library/vfx_rolloff.glsl) instead of
// feeding an HDR bloom: the hue holds, the hottest values whiten, a soft rim keeps its colour
// and Intensity 1 draws the gradient as it is. The result is one premultiplied output with one blend state, ONE /
// ONE_MINUS_SRC_ALPHA: (rgb * a, a * (1 - additive)), so additive 0 (over), 0.5 and 1 (pure add)
// share a pipeline (AC8). With the post-processing colour the over share goes through
// encodeOutput, as the meshes around the effect do, and the added share through
// encodeAdditiveOutput (a grade's lifted black adds nothing); without it the display value is
// written unchanged.
//
// Scroll offsets are layer time x speed, multiplied on the CPU (the caller keeps them short by
// wrapping whole tiles), so a scrub draws the same frame; highp keeps them exact on mobile.

#ifndef VFX_SURFACE_GLSL
#define VFX_SURFACE_GLSL

#include "library/vfx_rolloff.glsl"

uniform u_fs_customParams {
    vec2 tiling;
    vec2 scroll;            // layer time x Scroll (pattern units), subtracted
    vec2 distortionTiling;
    vec2 distortionScroll;  // layer time x Distortion Scroll, subtracted
    float contrast;
    float skew;
    float distortion;
    float cutoff;
    float fill;
    float softness;
    float edgeBoost;
    float edgeWidth;
    float core;
    float coreThreshold;
    float bands;
    float gradientSource;   // 0 Life, 1 Pattern, 2 V
    float additive;
    float intensity;
    float opacity;
    float visibility;       // the Visibility Curve at the layer's u: 0 dissolves the surface away
    float life;             // the layer's u (0..1): the mesh's life coordinate
    float rampRow;          // the ramp atlas row's v, (row + 0.5) / rows
    #ifdef VFX_RIBBON
        float edgePower;
        float edgeBias;
        float tailErode;
    #else
        float fresnel;
        float fresnelPower;
        float fadeStart;
        float fadeEnd;
    #endif
    #ifdef SOFT
        float softIntersection;
    #endif
} customParams;

uniform texture2D u_vfxRamp;
uniform sampler u_vfxRamp_smp;

#ifdef PATTERN
    uniform texture2D u_pattern;
    uniform sampler u_pattern_smp;
#endif
#ifdef DISTORTION
    uniform texture2D u_distortionPattern;
    uniform sampler u_distortionPattern_smp;
#endif

// the ramp row at t in 0..1: texel i holds the gradient at i / 63 (engine/core/vfx/VfxRamp.h), so
// t reads between the texel centres, (t x 63 + 0.5) / 64
vec4 vfxRamp(float t){
    return texture(sampler2D(u_vfxRamp, u_vfxRamp_smp), vec2((clamp(t, 0.0, 1.0) * 63.0 + 0.5) / 64.0, customParams.rampRow));
}

// the pattern's value at q: contrast around the middle grey (1 without a pattern)
float vfxPatternValue(vec2 q){
    #ifdef PATTERN
        float n = texture(sampler2D(u_pattern, u_pattern_smp), q).r;
        float width = 0.5 / max(customParams.contrast, 0.2);
        return smoothstep(0.5 - width, 0.5 + width, n);
    #else
        return 1.0;
    #endif
}

// the surface at uv with the caller's shape mask, dissolve and life coordinate: a straight
// display colour times Intensity (above 1 where it is hot) and its coverage
vec4 vfxStylize(vec2 uv, float mask, float dissolve, float lifeCoord){
    uv.x += uv.y * customParams.skew;
    vec2 q = uv * customParams.tiling - customParams.scroll;
    #ifdef DISTORTION
        vec2 d = uv * customParams.distortionTiling - customParams.distortionScroll;
        vec2 offset = vec2(texture(sampler2D(u_distortionPattern, u_distortionPattern_smp), d).r,
                           texture(sampler2D(u_distortionPattern, u_distortionPattern_smp), d + vec2(0.37, 0.61)).r) - 0.5;
        q += offset * customParams.distortion;
    #endif
    float n = vfxPatternValue(q);
    float v = mix(n, 1.0, customParams.fill) * mask;
    float soft = max(customParams.softness, 0.003);
    float threshold = mix(max(customParams.cutoff, soft + 0.002), 1.0 + soft, clamp(dissolve, 0.0, 1.0));
    float a = smoothstep(threshold - soft, threshold + soft, v);
    float density = clamp((v - threshold) / max(0.001, 1.0 - threshold), 0.0, 1.0);
    float banded = customParams.bands > 0.5 ? floor(density * customParams.bands + 0.5) / customParams.bands : density;
    float coordinate = customParams.gradientSource < 0.5 ? lifeCoord : (customParams.gradientSource < 1.5 ? banded : uv.y);
    vec3 color = vfxRamp(coordinate).rgb;
    float rampAlpha = vfxRamp(lifeCoord).a;
    float edge = 1.0 - smoothstep(threshold + soft, threshold + soft + customParams.edgeWidth + 0.0001, v);
    color *= 1.0 + customParams.edgeBoost * edge;
    float coreAmount = smoothstep(customParams.coreThreshold, customParams.coreThreshold + max(soft, 0.015), density);
    color = mix(color, vec3(1.0), coreAmount * customParams.core);
    a *= rampAlpha * customParams.opacity;
    return vec4(color * customParams.intensity, clamp(a, 0.0, 1.0));
}

// the one-blend-state output of a straight display colour (Intensity in it) and coverage: the
// roll-off sees what the layer adds to the pixel, as the reference's tone mapper saw its sum
vec4 vfxOutput(vec4 surface){
    float a = clamp(surface.a, 0.0, 1.0);
    float added = clamp(customParams.additive, 0.0, 1.0);
    vec3 display = vfxRollOff(surface.rgb * a);
    #ifdef USE_POST_COLOR
        vec3 over = encodeOutput(sRGBToLinear(display / max(a, 1e-4))) * a;
        display = mix(over, encodeAdditiveOutput(sRGBToLinear(display)), added);
    #endif
    return vec4(display, a * (1.0 - added));
}

#endif
