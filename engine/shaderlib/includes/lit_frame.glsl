// The built-in Lit shader's per-camera block (fragment stage, lit variants): the members of
// the engine frame block Lit reads, packed into at most 7 vectors (no matrices, time or
// main light). A variant declares the prefix it reads, so a draw uploads only that:
// 2 vectors (camera position, ambient), 3 with fog, 4 with shadows, 6 with IBL, 7 with
// SSAO. The engine uploads the reflected size. Filled with the frame block by
// RenderSystem::updatePassFrame (lit_frame_t in RenderSystem.h). Engine-internal: library
// shaders use includes/frame.glsl. A variant with the post-processing colour (USE_POST_COLOR)
// has its four vectors before the prefix (lit_frame_block_t).
//
// includes/lights.glsl (shadows), includes/shadows.glsl, includes/ibl.glsl and
// includes/fog.glsl read it when LIT_FRAME_DECLARED is defined, the frame block otherwise.

#ifndef LIT_FRAME_DECLARED
#define LIT_FRAME_DECLARED

uniform u_fs_litFrame {
    #ifdef USE_POST_COLOR
        // the post-processing colour's parameters (includes/post_color.glsl), first so a variant
        // without them keeps its prefix: the engine uploads lit_frame_block_t from them
        vec4 postColor_vignetteScaleOffset;
        vec4 postColor_vignetteColor;
        vec4 postColor_params;
        vec4 postColor_shaper;
    #endif
    vec4 cameraPosition_fogEnd;     // xyz camera world position, w fog linear end
    vec4 ambient_fogType;           // rgb scene ambient, w fog type (0 linear, 1 exp, 2 exp2)
    #if defined(HAS_FOG) || defined(USE_SHADOWS) || defined(USE_SSAO) || defined(USE_IBL)
        vec4 fogColor_param;        // rgb fog colour, w fog linear start (linear) or density
    #endif
    #if defined(USE_SHADOWS) || defined(USE_SSAO) || defined(USE_IBL)
        vec4 cameraForward_pcf;     // xyz camera world forward, w 3D shadow PCF tap radius
    #endif
    #if defined(USE_SSAO) || defined(USE_IBL)
        vec4 viewport_ssao_envRotation; // xy 1 / viewport size, z SSAO flags (1 debug view, 2 Y flip), w environment rotation (radians)
        vec4 environmentColor;      // rgb environment colour (linear)
    #endif
    #ifdef USE_SSAO
        vec4 ssaoViewport;          // xy colour viewport origin, z Minimum, w 0 Classic, -1 scalar CORTAO, +1 bent
    #endif
} litFrame;

#endif
