#version 450

// @shader mesh
// @name "Visual Effect Surface"
// @category "Effects"
// @description "The surface of a Visual Effect's Mesh layer (rings, shells, spikes): a scrolling pattern eroded by a cutoff and mapped through the layer's gradient, with an edge boost, a white core, bands, a fresnel rim and fades along v, in one premultiplied blend whose Additive slides from over (0) to pure add (1). Drawn by Visual Effect layers, which write every parameter each frame from the layer's fields and curves; not meant for a material. Pattern, Distortion, Soft Intersection and Wobble are features (a layer without them pays nothing for them); Occluder is its depth-only draw."
// @lighting none
// @require uv1 normals position feature=!OCCLUDER
// @require scenedepth feature=SOFT
// @state blend=premultiplied zwrite=off cull=off shadows=off
// @state[OCCLUDER] blend=opaque zwrite=on colorwrite=none
// @property tiling vector2 (8, 1) "Tiling"
// @property scroll vector2 (0, 0) "Scroll offset (layer time x Scroll)"
// @property distortionTiling vector2 (1, 1) "Distortion Tiling" feature=DISTORTION
// @property distortionScroll vector2 (0, 0) "Distortion Scroll offset (layer time x Distortion Scroll)" feature=DISTORTION
// @property contrast range(0.2, 8) 1.4 "Contrast"
// @property skew range(-10, 10) 0 "Skew"
// @property distortion range(0, 4) 0 "Distortion" feature=DISTORTION
// @property cutoff range(0, 1) 0.2 "Cutoff"
// @property fill range(0, 1) 0.4 "Fill"
// @property softness range(0, 1) 0.03 "Softness"
// @property edgeBoost range(0, 10) 1 "Edge Boost"
// @property edgeWidth range(0, 1) 0.1 "Edge Width"
// @property core range(0, 1) 0.4 "Core"
// @property coreThreshold range(0, 1) 0.7 "Core Threshold"
// @property bands range(0, 16) 0 "Bands"
// @property gradientSource range(0, 2) 1 "Gradient Source (0 Life, 1 Pattern, 2 V)"
// @property additive range(0, 1) 1 "Additive"
// @property intensity range(0, 50) 2.4 "Intensity"
// @property opacity range(0, 1) 1 "Opacity"
// @property visibility range(0, 1) 1 "Visibility (the Visibility Curve now)"
// @property life range(0, 1) 0 "Life (the layer's u)"
// @property rampRow range(0, 1) 0.5 "Ramp atlas row (v)"
// @property fresnel range(-1, 1) 0 "Fresnel"
// @property fresnelPower range(0.3, 6) 2 "Fresnel Power"
// @property fadeStart range(0, 1) 0.12 "Fade Start"
// @property fadeEnd range(0, 1) 0.3 "Fade End"
// @property softIntersection range(0, 10) 0 "Soft Intersection" feature=SOFT
// @property twist range(-50, 50) 0 "Twist"
// @property wobble range(0, 4) 0 "Wobble" feature=WOBBLE
// @property wobbleTiling range(1, 32) 3 "Wobble Tiling" feature=WOBBLE
// @property wobbleSpeed float 0 "Wobble offset (layer time x Wobble Speed)" feature=WOBBLE
// @texture u_vfxRamp white "Ramp atlas (the layer's gradient row)" linear
// @texture u_pattern gray "Pattern (red, tileable)" linear feature=PATTERN
// @texture u_distortionPattern gray "Distortion pattern (red, tileable)" linear feature=DISTORTION
// @feature PATTERN "Pattern"
// @feature DISTORTION "Distortion"
// @feature SOFT "Soft Intersection (reads the scene depth)"
// @feature WOBBLE "Wobble"
// @feature OCCLUDER "Occluder (depth only, no colour)"

// The Mesh layer's shading (library/vfx_surface.glsl has the surface model): the mask is the
// fades toward v = 0 (fadeStart) and v = 1 (fadeEnd) times the fresnel term, f = (1 - |n.v|)^
// fresnelPower, kept at the rim (fresnel > 0) or in the centre (< 0); the dissolve is
// 1 - visibility; the life coordinate is the layer's u, so a Life gradient sweeps the whole mesh
// through the ramp over time. Ported from VFX.LAB js/engine.js M_FS (MIT, (c) 2026 Spellbound
// Labs). SOFT fades it where it meets the opaque scene (library/soft_fade.glsl) over
// softIntersection world units. OCCLUDER is the Occluder layer's draw: depth only, no colour,
// no varyings. Twist and Wobble move the vertices (library/vfx_surface.vert).

precision highp float;

out vec4 g_finalColor;

#ifndef OCCLUDER
    #include "includes/surface_uv.glsl"
    SURFACE_UV_IN vec2 v_uv1;
    in vec3 v_position;
    in vec3 v_normal;

    // the frame block for the fresnel's view direction (first: the post colour shares it)
    #define FRAME_FS
    #include "includes/frame.glsl"
    #ifdef SOFT
        #include "library/soft_fade.glsl"
    #endif
    #include "includes/output.glsl"
    #include "library/vfx_surface.glsl"
#endif

void main() {
    #ifdef OCCLUDER
        g_finalColor = vec4(0.0);
    #else
        float mask = 1.0;
        if (customParams.fadeStart > 0.0)
            mask *= smoothstep(0.0, customParams.fadeStart, v_uv1.y);
        if (customParams.fadeEnd > 0.0)
            mask *= smoothstep(0.0, customParams.fadeEnd, 1.0 - v_uv1.y);
        if (customParams.fresnel != 0.0){
            vec3 toCamera = frame.cameraPosition.w > 0.5 ? -frame.cameraDirection.xyz : frame.cameraPosition.xyz - v_position;
            float facing = abs(dot(normalize(v_normal), normalize(toCamera)));
            float f = pow(clamp(1.0 - facing, 0.0, 1.0), customParams.fresnelPower);
            mask *= customParams.fresnel > 0.0 ? mix(1.0, f, customParams.fresnel) : mix(1.0, 1.0 - f, -customParams.fresnel);
        }
        vec4 surface = vfxStylize(v_uv1, mask, 1.0 - customParams.visibility, customParams.life);
        #ifdef SOFT
            surface.a *= softIntersection(customParams.softIntersection);
        #endif
        g_finalColor = vfxOutput(surface);
    #endif
}
