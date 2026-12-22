#version 450

// @shader mesh
// @name "Visual Effect Card"
// @category "Effects"
// @description "The quad of a Visual Effect's Media and Lettering layers: an image or video frame (a rectangle of the texture: a sheet's frame) times opacity and brightness, cut out by a luma or chroma key, in one premultiplied blend whose Additive slides from over (0) to pure add (1). Cutout is Hides Effects Behind It: alpha tested at one half and writing depth. Drawn by Visual Effect layers; not meant for a material."
// @lighting none
// @require uv1
// @state blend=premultiplied zwrite=off cull=off shadows=off
// @state[CUTOUT] zwrite=on
// @property uvRect vector4 (0, 0, 1, 1) "Texture rectangle (xy offset, zw size)"
// @property keyColor color (0, 1, 0, 1) "Key Color" feature=CHROMA_KEY
// @property uvRect2 vector4 (0, 0, 1, 1) "Next frame's texture rectangle" feature=FRAME_BLEND
// @property opacity range(0, 1) 1 "Opacity"
// @property brightness range(0, 10) 1 "Brightness"
// @property additive range(0, 1) 0 "Additive"
// @property keyThreshold range(0, 1) 0.4 "Key Threshold"
// @property keySoftness range(0, 1) 0.08 "Key Softness"
// @property keyInvert range(0, 1) 0 "Key Invert (1: keep the other side)"
// @property frameBlend range(0, 1) 0 "Next frame's share" feature=FRAME_BLEND
// @texture u_cardTexture white "Image" main
// @feature LUMA_KEY "Luma key"
// @feature CHROMA_KEY "Chroma key"
// @feature CUTOUT "Hides Effects Behind It (alpha test, writes depth)"
// @feature FRAME_BLEND "Frame blending (two cells of a sheet mixed)"

// The card (ported from VFX.LAB js/engine.js CARD_FS and G_KEY, MIT, (c) 2026 Spellbound Labs):
// the texture at uvRect.xy + uv x uvRect.zw, its alpha times the key, times opacity. LUMA_KEY
// keeps what is brighter than keyThreshold (Rec. 601 luma of the stored colour), CHROMA_KEY what
// is farther than keyThreshold from keyColor (RGB distance), each over keySoftness; keyInvert
// keeps the other side. Colours stay display values as the image stores them; Brightness above 1
// rolls off as a Visual Effect surface does (library/vfx_rolloff.glsl: the hue holds and the
// hottest whiten); the output is (rgb x a, a x (1 - additive)) through the post-processing
// colour's encoding. CUTOUT drops what is under one half and writes depth, so effects behind the
// card are hidden by it; without it only what is all but clear (under 0.02) is dropped.
// FRAME_BLEND mixes a second rectangle (uvRect2, a sheet's next frame) in by frameBlend, the
// two texels mixed premultiplied so a frame's clear border does not darken the other's colour:
// a Visual Effect's Baked quad (R37).

precision highp float;

uniform u_fs_customParams {
    vec4 uvRect;
    #ifdef CHROMA_KEY
        vec4 keyColor;
    #endif
    #ifdef FRAME_BLEND
        vec4 uvRect2;
    #endif
    float opacity;
    float brightness;
    float additive;
    float keyThreshold;
    float keySoftness;
    float keyInvert;
    #ifdef FRAME_BLEND
        float frameBlend;
    #endif
} customParams;

uniform texture2D u_cardTexture;
uniform sampler u_cardTexture_smp;

#include "includes/surface_uv.glsl"
SURFACE_UV_IN vec2 v_uv1;

out vec4 g_finalColor;

#include "includes/output.glsl"
#include "library/vfx_rolloff.glsl"

// the key's coverage of a stored colour: 1 kept, 0 cut
float vfxCardKey(vec3 color){
    float key = 1.0;
    float soft = customParams.keySoftness;
    #if defined(LUMA_KEY)
        key = smoothstep(customParams.keyThreshold - soft, customParams.keyThreshold + soft + 0.001, dot(color, vec3(0.299, 0.587, 0.114)));
    #elif defined(CHROMA_KEY)
        key = smoothstep(customParams.keyThreshold - soft, customParams.keyThreshold + soft + 0.001, distance(color, customParams.keyColor.rgb));
    #endif
    return key;
}

void main() {
    vec4 texel = texture(sampler2D(u_cardTexture, u_cardTexture_smp), customParams.uvRect.xy + v_uv1 * customParams.uvRect.zw);
    #ifdef FRAME_BLEND
        vec4 next = texture(sampler2D(u_cardTexture, u_cardTexture_smp), customParams.uvRect2.xy + v_uv1 * customParams.uvRect2.zw);
        float share = clamp(customParams.frameBlend, 0.0, 1.0);
        vec3 premultiplied = mix(texel.rgb * texel.a, next.rgb * next.a, share);
        float coverage = mix(texel.a, next.a, share);
        texel = vec4(premultiplied / max(coverage, 0.0001), coverage);
    #endif
    float a = texel.a;
    #if defined(LUMA_KEY) || defined(CHROMA_KEY)
        a *= vfxCardKey(texel.rgb);
        if (customParams.keyInvert > 0.5)
            a = 1.0 - a;
    #endif
    a = clamp(a * customParams.opacity, 0.0, 1.0);
    #ifdef CUTOUT
        if (a < 0.5)
            discard;
    #else
        if (a < 0.02)
            discard;
    #endif
    float added = clamp(customParams.additive, 0.0, 1.0);
    vec3 display = vfxRollOff(texel.rgb * customParams.brightness * a);
    #ifdef USE_POST_COLOR
        vec3 over = encodeOutput(sRGBToLinear(display / a)) * a;
        display = mix(over, encodeAdditiveOutput(sRGBToLinear(display)), added);
    #endif
    g_finalColor = vec4(display, a * (1.0 - added));
}
