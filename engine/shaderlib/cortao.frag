#version 450
precision highp float;
precision highp int;

// Circular Occluder Ray-Traced Ambient Occlusion. Adapted from CORTAO 1.0.3,
// CORTAOMainPass.h, Copyright (c) 2026 Daniel Isheden (MIT, LICENSE.CORTAO.txt).
// One fragment per receiver. Each disk blocks a subset of the same sixteen
// cosine-weighted rays. Overlapping disks block a ray only once.

in vec2 v_texcoord;
out vec4 frag_color;

#include "includes/cortao_surface.glsl"

uniform texture3D u_lutTexture;
uniform sampler u_lut_smp;
#ifdef CORTAO_PYRAMID
    uniform texture2D u_depth2Texture;
    uniform sampler u_depth2_smp;
    uniform texture2D u_depth4Texture;
    uniform sampler u_depth4_smp;
    uniform texture2D u_depth8Texture;
    uniform sampler u_depth8_smp;
#endif

// A golden-angle step for both the screen spiral and the directions in the table.
const mat2 GOLDEN_TURN = mat2(-0.737368878, 0.675490294, -0.675490294, -0.737368878);

mat3 cortaoBasis(vec3 n){
    if (n.z < -0.99999)
        return mat3(vec3(0.0, -1.0, 0.0), vec3(-1.0, 0.0, 0.0), n);
    vec2 k = n.xy / (1.0 + n.z);
    return mat3(vec3(k * n.x - vec2(1.0, 0.0), n.x),
                vec3(k * n.y - vec2(0.0, 1.0), n.y), n);
}

uint cortaoMask(vec3 axis, float radius){
    // The sphere map has no unique projection at the south pole.
    if (axis.z <= -0.99)
        return 0u;
    vec2 uv = 0.5 + axis.xy * inversesqrt(8.0 * (1.0 + axis.z));
    vec3 location = vec3(uv, radius * 0.70710678);
    vec2 pair = textureLod(sampler3D(u_lutTexture, u_lut_smp), location, 0.0).rg;
    uvec2 bytes = uvec2(pair * 255.0 + 0.5);
    return bytes.x | (bytes.y << 8u);
}

uint cortaoCount(uint bits){
    #ifdef CORTAO_NATIVE_BIT_COUNT
    return uint(bitCount(bits));
    #else
    // Same population count over the low 16 bits for GLES3 and WebGL2.
    bits -= (bits >> 1u) & 0x5555u;
    bits = (bits & 0x3333u) + ((bits >> 2u) & 0x3333u);
    bits = (bits + (bits >> 4u)) & 0x0f0fu;
    return (bits + (bits >> 8u)) & 31u;
    #endif
}

#ifdef CORTAO_BENT
vec3 cortaoBent(uint bits, mat3 rays){
    // Do not tint open surfaces with the finite ray set's residual bias. The
    // fully blocked case has no direction to normalize either.
    if (bits == 0u || bits == 0xffffu)
        return rays[2];
    vec2 spiral = vec2(1.0, 0.0);
    vec3 sum = vec3(0.0);
    for (int j = 0; j < 16; ++j){
        float r2 = (float(j) + 0.5) / 16.0;
        if ((bits & (1u << uint(j))) == 0u)
            sum += vec3(spiral * sqrt(r2), sqrt(1.0 - r2));
        spiral = GOLDEN_TURN * spiral;
    }
    return normalize(rays * sum);
}
#endif

#ifdef CORTAO_PYRAMID
float cortaoReducedDepth(inout ivec2 pixel, float reach){
    // Nearest mip of log2(reach) - 4. The reduction keeps the closest depth
    // and its original texel, so a thin occluder keeps its own normal too.
    float depth = 1.0;
    if (reach < 22.627417){
        depth = cortaoDepth(pixel);
    }else{
        int level = reach < 45.254834 ? 1 : (reach < 90.509668 ? 2 : 3);
        int stepSize = 1 << level;
        ivec2 block = pixel >> level;
        int rows = (int(cortao.dimensions.y) + stepSize - 1) >> level;
        ivec2 texel = cortaoFlip(block, rows);
        vec4 data = vec4(1.0);
        if (stepSize == 2)
            data = texelFetch(sampler2D(u_depth2Texture, u_depth2_smp), texel, 0);
        else if (stepSize == 4)
            data = texelFetch(sampler2D(u_depth4Texture, u_depth4_smp), texel, 0);
        else
            data = texelFetch(sampler2D(u_depth8Texture, u_depth8_smp), texel, 0);
        int code = int(data.a * 255.0 + 0.5);
        pixel = block * stepSize + ivec2(code & 7, code >> 3);
        if (code <= 63 && all(lessThan(pixel, ivec2(cortao.dimensions.xy))))
            depth = decodeDepth(vec4(data.rgb, 0.0));
    }
    return depth;
}
#endif

// The centred separable filter integrates a complete 4x4 tile on a flat surface.
// In orthographic views a pan is one translation for every receiver. Remove it
// in whole texels to keep the sampling pattern on the world. Beyond 2^22 texels
// the translation's fractional part loses precision, so use screen space.
vec3 cortaoPattern(ivec2 pixel, bool ortho){
    vec2 key = vec2(pixel);
    if (ortho){
        vec2 shift = (cortao.projection * cortao.view[3]).xy * (0.5 * cortao.dimensions.zw);
        if (all(lessThan(abs(shift), vec2(4194304.0))))
            key -= mod(floor(shift + 0.5), 4.0);
    }
    vec2 tile = mod(key, 4.0);
    float index = tile.x + tile.y * 4.0;
    // Reprojection already combines different samples as the camera moves.
    // Rotating the tile over time adds noise even when nothing is moving.
    return fract((vec3(7.0, 5.0, 3.0) * index + 0.5) / 16.0);
}

void main(){
    ivec2 size = ivec2(cortao.dimensions.zw);
    ivec2 pixel = cortaoPixel(v_texcoord, size);
    vec3 position, normal;
    if (!cortaoSurface(cortaoFullPixel(pixel, size), position, normal)){
        frag_color = cortaoOpen();
        return;
    }

    bool ortho = cortao.params.w > 0.5;
    vec3 eye = ortho ? vec3(0.0, 0.0, 1.0) : -normalize(position);
    vec3 phase = cortaoPattern(pixel, ortho);
    float angle = 6.28318530718 * phase.z;
    mat3 t = cortaoBasis(normal);
    mat3 rays = mat3(cos(angle) * t[0] + sin(angle) * t[1],
                     cos(angle) * t[1] - sin(angle) * t[0], normal);

    // At most 20% of the screen height. Perspective sees the silhouette of
    // the sampling sphere on a larger disk as it approaches the camera.
    float cap = 0.4 * abs(cortao.invProjection[1][1]);
    float z = -position.z;
    float radius = min(cortao.params.x, ortho ? cap : z * cap * inversesqrt(1.0 + cap * cap));
    float projected = ortho ? radius : radius * z * inversesqrt(max(z * z - radius * radius, 1e-20));
    #ifdef CORTAO_PYRAMID
        float reach = projected * 0.5 * abs(cortao.projection[1][1]) * cortao.dimensions.y;
        if (!ortho)
            reach *= inversesqrt(max(eye.z, 1e-6)) / z;
    #endif
    vec3 receiver = position + normal * length(cortaoHalfPixel(position));
    mat3 disk = ortho ? mat3(1.0) : cortaoBasis(eye);
    if (!ortho && ((pixel.x + pixel.y) & 1) == 0)
        disk[0] = -disk[0];
    // Project the basis once. The sample loop only has to offset the clip centre.
    vec4 centre = cortao.projection * vec4(ortho ? position : receiver, 1.0);
    vec4 dx = cortao.projection * vec4(disk[0] * projected, 0.0);
    vec4 dy = cortao.projection * vec4(disk[1] * projected, 0.0);
    float rotation = 6.28318530718 * phase.x;
    vec2 spiral = vec2(sin(rotation), -cos(rotation));
    float inner = 0.0;
    uint mask = 0u;
    for (int i = 0; i < CORTAO_SAMPLES; ++i){
        // Bias the spiral toward contacts. The area represented by the ring
        // sets the disk size, independent of the dithered sample location.
        float outer = pow(float(i + 1) / float(CORTAO_SAMPLES), 1.75);
        float area = outer * outer - inner * inner;
        vec2 offset = spiral * mix(inner, outer, phase.y);
        inner = outer;
        spiral = GOLDEN_TURN * spiral;
        vec4 clip = centre + dx * offset.x + dy * offset.y;
        if (!(clip.w > 1e-10))
            continue;
        vec2 uv = 0.5 + 0.5 * clip.xy / clip.w;
        if (!all(greaterThanEqual(uv, vec2(0.0))) || !all(lessThan(uv, vec2(1.0))))
            continue;

        ivec2 otherPixel = ivec2(uv * cortao.dimensions.xy);
        #ifdef CORTAO_PYRAMID
            float depth = cortaoReducedDepth(otherPixel, outer * reach);
        #else
            float depth = cortaoDepth(otherPixel);
        #endif
        vec3 other;
        if (!cortaoPosition(otherPixel, depth, other))
            continue;
        vec3 delta = other - receiver;
        float length2 = dot(delta, delta);
        if (length2 < 1e-12 || length2 >= radius * radius || dot(delta, normal) <= 0.0)
            continue;

        vec3 ns;
        if (!cortaoNormal(otherPixel, other, ns))
            continue;
        float invDistance = inversesqrt(length2);
        vec3 direction = delta * invDistance;
        float r = radius * invDistance * sqrt(area / max(dot(ns, eye), 0.25));
        // Shift a front-facing disk into its solid to avoid self-occlusion.
        // A back-facing disk represents a possible thin occluder. Keep it.
        if (dot(ns, direction) < 0.5)
            direction = normalize(direction * max(1.0 - 0.5 * r * r, 1e-6) - ns * r);
        mask |= cortaoMask(direction * rays, r);
    }

    float visibility = pow(max(1.0 - float(cortaoCount(mask)) / 16.0, 0.0), max(cortao.params.y, 1e-6));
    #ifdef CORTAO_BENT
        vec3 world = normalize(cortaoBent(mask, rays) * mat3(cortao.view));
        frag_color = vec4(visibility, world * 0.5 + 0.5);
    #else
        frag_color = vec4(vec3(visibility), 1.0);
    #endif
}
