// The roll-off of a Visual Effect layer's colour onto an 8-bit target (docs/specs/VFX-visual-
// effects.md R48, D6), included by library/vfx_surface.glsl (Mesh and Ribbon) and
// library/vfx_card.frag (Media and Lettering). Ported from VFX.LAB js/engine.js COMP_FS (MIT,
// (c) 2026 Spellbound Labs), which ran its tone mapper once on its HDR frame; a layer here runs it
// on what it adds to the pixel (colour x coverage), so no HDR target is needed.
//
// It works on the largest channel, so the hue is kept: a colour past display white is scaled
// down until its largest channel is 1, then, past 1.3 (an Intensity above 1), fades toward
// white, up to 70 % at 6: the white-hot core of a glow whose rim keeps its colour, and a layer
// at Intensity 3 a saturated colour that whitens toward its core, not a white silhouette. The
// reference's shoulder from 0.6 is left out: what reaches white at most is drawn as it is, so a
// layer at Intensity 1 shows its gradient's colours exactly.

#ifndef VFX_ROLLOFF_GLSL
#define VFX_ROLLOFF_GLSL

// `color` in display values, unbounded
vec3 vfxRollOff(vec3 color){
    vec3 c = max(color, vec3(0.0));
    float m = max(c.r, max(c.g, c.b));
    c /= max(m, 1.0);
    return mix(c, vec3(min(m, 1.0)), smoothstep(1.3, 6.0, m) * 0.7);
}

#endif
