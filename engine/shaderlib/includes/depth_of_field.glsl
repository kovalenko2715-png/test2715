// Depth of field (docs/specs/depth-of-field.md): how blurred a pixel is, from the scene's packed
// depth (includes/depth_util.glsl, the pre-pass's orientation). The bloom chain's 'Coc' prefilter
// weights each scene tap by it, and its composite ('Coc' alone) mixes the chain's result in by it.
//
//   focus    x focus distance, y half the sharp range, z 1 / falloff (0: no blur anywhere, the
//            engine's "no depth this frame"), w 1 when what is nearer than the sharp range blurs
//   depthZ   the view-space z of an NDC depth zn: (x zn + y) / (z zn + w), from the camera's
//            inverse projection (perspective and orthographic alike)

#ifndef DEPTH_OF_FIELD_GLSL
#define DEPTH_OF_FIELD_GLSL

#include "includes/depth_util.glsl"

// the depth texture's UV of a scene target's UV (row 0 the top of the view)
highp vec2 dofDepthUV(highp vec2 uv){
    return vec2(uv.x, ndcYToDepthUV(1.0 - 2.0 * uv.y));
}

// 0 (sharp) .. 1 (fully blurred) at a packed depth; the background (cleared to 1) is at the far plane
mediump float dofBlur(highp vec4 packedDepth, highp vec4 focus, highp vec4 depthZ){
    highp float zn = min(decodeDepth(packedDepth), 1.0) * 2.0 - 1.0;
    highp float distance = -(depthZ.x * zn + depthZ.y) / (depthZ.z * zn + depthZ.w);
    highp float offset = distance - focus.x;
    mediump float blur = clamp((abs(offset) - focus.y) * focus.z, 0.0, 1.0);
    return offset < 0.0 ? blur * focus.w : blur;
}

#endif
