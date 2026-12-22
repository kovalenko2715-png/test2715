#version 450

// Each level covers 2x2 texels of the preceding one. Keep the nearest visible
// child's packed depth in RGB and its offset in the original image in A, so
// the estimator can read the normal of precisely that surface. A white texel
// marks an empty block. The largest block is 8x8, so offsets only use 0..63.
in vec2 v_texcoord;
out vec4 frag_color;

uniform texture2D u_depthTexture;
uniform sampler u_depth_smp;

uniform u_fs_cortaoReduce {
    vec4 source; // x full-resolution pixels along a source texel's edge (1, 2 or 4)
} reduction;

#include "includes/depth_util.glsl"

void main(){
    ivec2 sourceSize = textureSize(sampler2D(u_depthTexture, u_depth_smp), 0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    // Both the partition of odd-sized images and tie breaking run bottom up
    // on every backend. Only the storage addresses change with the API.
    #ifndef IS_GLSL
        pixel.y = ((sourceSize.y + 1) >> 1) - 1 - pixel.y;
    #endif
    int span = int(reduction.source.x);
    float nearestDepth = 1.0;
    vec4 winner = vec4(1.0);
    for (int y = 0; y < 2; ++y){
        for (int x = 0; x < 2; ++x){
            ivec2 child = 2 * pixel + ivec2(x, y);
            if (any(greaterThanEqual(child, sourceSize)))
                continue;
            #ifndef IS_GLSL
                child.y = sourceSize.y - 1 - child.y;
            #endif
            vec4 value = texelFetch(sampler2D(u_depthTexture, u_depth_smp), child, 0);
            // Only the original depth texture stores depth bits in alpha.
            float depth = decodeDepth(vec4(value.rgb, span == 1 ? value.a : 0.0));
            if (depth < nearestDepth){
                nearestDepth = depth;
                int offset = (x + 8 * y) * span;
                if (span > 1)
                    offset += int(value.a * 255.0 + 0.5);
                winner = vec4(value.rgb, float(offset) / 255.0);
            }
        }
    }
    frag_color = winner;
}
