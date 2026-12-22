#version 450

// @shader lines
// @name "Visual Effect Ribbon"
// @category "Effects"
// @description "The surface of a Visual Effect's Ribbon layer (slashes, beams, lightning, helix threads): the Visual Effect Surface's pattern, erosion and gradient across a strip whose cross-section and tail erosion shape it, in one premultiplied blend whose Additive slides from over (0) to pure add (1). Drawn by Visual Effect layers on a strip they build each frame; not meant for a Line or Trail Renderer. Pattern, Distortion and Soft Intersection are features."
// @require uv1 color
// @require scenedepth feature=SOFT
// @state blend=premultiplied zwrite=off
// @property tiling vector2 (2, 1) "Tiling"
// @property scroll vector2 (0, 0) "Scroll offset (layer time x Scroll)"
// @property distortionTiling vector2 (1, 1) "Distortion Tiling" feature=DISTORTION
// @property distortionScroll vector2 (0, 0) "Distortion Scroll offset (layer time x Distortion Scroll)" feature=DISTORTION
// @property contrast range(0.2, 8) 1.4 "Contrast"
// @property skew range(-10, 10) 0 "Skew"
// @property distortion range(0, 4) 0 "Distortion" feature=DISTORTION
// @property cutoff range(0, 1) 0.2 "Cutoff"
// @property fill range(0, 1) 0.3 "Fill"
// @property softness range(0, 1) 0.03 "Softness"
// @property edgeBoost range(0, 10) 0.8 "Edge Boost"
// @property edgeWidth range(0, 1) 0.1 "Edge Width"
// @property core range(0, 1) 0.6 "Core"
// @property coreThreshold range(0, 1) 0.7 "Core Threshold"
// @property bands range(0, 16) 0 "Bands"
// @property gradientSource range(0, 2) 1 "Gradient Source (0 Life, 1 Pattern, 2 V)"
// @property additive range(0, 1) 1 "Additive"
// @property intensity range(0, 50) 2.2 "Intensity"
// @property opacity range(0, 1) 1 "Opacity"
// @property visibility range(0, 1) 1 "Visibility (the Visibility Curve now)"
// @property life range(0, 1) 0 "Life (the layer's u)"
// @property rampRow range(0, 1) 0.5 "Ramp atlas row (v)"
// @property edgePower range(0.2, 8) 2 "Edge Power"
// @property edgeBias range(-1, 1) 0 "Edge Bias"
// @property tailErode range(0, 1) 0.5 "Tail Erode"
// @property softIntersection range(0, 10) 0 "Soft Intersection" feature=SOFT
// @texture u_vfxRamp white "Ramp atlas (the layer's gradient row)" linear
// @texture u_pattern gray "Pattern (red, tileable)" linear feature=PATTERN
// @texture u_distortionPattern gray "Distortion pattern (red, tileable)" linear feature=DISTORTION
// @feature PATTERN "Pattern"
// @feature DISTORTION "Distortion"
// @feature SOFT "Soft Intersection (reads the scene depth)"

// The Ribbon layer's shading (library/vfx_surface.glsl has the surface model; ported from VFX.LAB
// js/engine.js R_FS, MIT, (c) 2026 Spellbound Labs). The strip is built on the CPU
// (engine/core/vfx/VfxRender.h RibbonDraw): its uv carries x = s + 2 x strand, s the position
// along the visible window (0 head, 1 tail) and the strand's index above it, and y = 0..1 across;
// its colour multiplies the surface (rgb) and its coverage (a: the alpha along the length, a
// strand's fade). Across, the mask is 1 - |2y' - 1|^edgePower with y' = y^(2^(1.6 edgeBias)) (a
// blade's bright line pushed to one edge); the pattern runs along s, each strand shifted by
// 0.37 so strands do not repeat each other; the tail erodes first (dissolve =
// 1 - visibility x (1 - tailErode x s)); the life coordinate is s (a Life gradient runs head to
// tail).

precision highp float;

out vec4 g_finalColor;

#include "includes/lines_fs.glsl"
#ifdef SOFT
    #include "library/soft_fade.glsl"
#endif
#include "includes/output.glsl"
#define VFX_RIBBON
#include "library/vfx_surface.glsl"

void main() {
    vec2 uv = lineUV();
    float strand = floor(uv.x * 0.5);
    float s = clamp(uv.x - 2.0 * strand, 0.0, 1.0);
    float across = clamp(uv.y, 0.0, 1.0);
    float y = pow(across, exp2(customParams.edgeBias * 1.6));
    float mask = 1.0 - pow(abs(y * 2.0 - 1.0), max(customParams.edgePower, 0.2));
    float dissolve = 1.0 - customParams.visibility * (1.0 - customParams.tailErode * s);
    vec4 surface = vfxStylize(vec2(s + strand * 0.37, across), mask, dissolve, s);
    vec4 tint = lineVertexColor();
    surface.rgb *= tint.rgb;
    surface.a *= tint.a;
    #ifdef SOFT
        surface.a *= softIntersection(customParams.softIntersection);
    #endif
    g_finalColor = vfxOutput(surface);
}
