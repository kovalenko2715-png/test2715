#version 450

// @shader postprocess
// @name "Halftone"
// @category "Post-processing"
// @description "Printed dots: round dots on a 45-degree grid, bigger where the picture is brighter, in the picture's own colour or one ink colour, over a paper colour. The grid follows the screen's height, so it reads the same at any resolution."
// @property amount range(0, 1) 1 "Amount"
// @property size range(0.25, 4) 1 "Dot size"
// @property sourceColor range(0, 1) 1 "Dots in the picture's colour"
// @property ink color (1, 1, 1, 1) "Ink"
// @property paper color (0, 0, 0, 1) "Paper"

// The cell is about 1/105 of the output's height (never below 5 pixels), times the dot size; a
// dot's radius grows with the display luma, and the dot keeps the picture's hue at a lifted
// brightness (Dots in the picture's colour 1, times the ink) or takes the ink itself (0). The
// edge is one pixel wide from the cell size alone: no derivatives. Display colour in and out.
// The grid constants and the dot's radius and brightness are ported from VFX.LAB js/engine.js
// (LOOK_FS, grade()), MIT, (c) 2026 Spellbound Labs.

#include "includes/srgb.glsl"

// the defaults Vulkan GLSL has anyway, stated: glslang warns about implicit ones in a shader
// using precision qualifiers (the mediump below reaches GLES as RelaxedPrecision)
precision highp float;
precision highp int;

in vec2 v_texcoord;
out vec4 frag_color;

uniform texture2D u_sceneColorTexture;
uniform sampler u_sceneColor_smp;

uniform u_fs_postParams {
    vec4 resolution; // engine-written: xy output size, zw 1 / size
    float amount;
    float size;
    float sourceColor;
    vec4 ink;
    vec4 paper;
} postParams;

void main(){
    mediump vec3 color = texture(sampler2D(u_sceneColorTexture, u_sceneColor_smp), v_texcoord).rgb;

    highp float cell = max(5.0, postParams.resolution.y / 105.0) * max(postParams.size, 0.25);
    // gl_FragCoord's origin is the bottom-left on GL and the top-left on the other backends: the
    // flip mirrors the 45-degree lattice onto itself, so only the dots' phase differs
    highp vec2 grid = mat2(0.70710678, -0.70710678, 0.70710678, 0.70710678) * gl_FragCoord.xy / cell;
    mediump float distanceToCentre = length(fract(grid) - 0.5);

    mediump float luma = clamp(dot(color, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    mediump float radius = luma * 0.64 + 0.04 * step(0.02, luma);
    mediump float edge = 0.75 / cell;
    mediump float coverage = 1.0 - smoothstep(radius - edge, radius + edge, distanceToCentre);

    mediump vec3 inkColor = linearTosRGB(postParams.ink.rgb);
    mediump vec3 paperColor = linearTosRGB(postParams.paper.rgb);
    // the picture's hue at a brightness that keeps small dots readable
    mediump vec3 lifted = min(color / max(luma, 0.001) * min(1.0, luma * 1.6 + 0.25), vec3(1.0));
    mediump vec3 dotColor = mix(inkColor, lifted * inkColor, postParams.sourceColor);
    mediump vec3 toned = mix(paperColor, dotColor, coverage);

    frag_color = vec4(clamp(mix(color, toned, postParams.amount), 0.0, 1.0), 1.0);
}
