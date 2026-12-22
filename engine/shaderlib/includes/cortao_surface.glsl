// The estimator and both spatial passes must agree on which surface a texel belongs to.
// Pixel indices below start at the bottom left on every backend. Only attachment reads
// (and the destination's v_texcoord) use the backend's native row order.

#include "includes/depth_util.glsl"
#include "includes/depth_normals.glsl"

uniform texture2D u_depthTexture;
uniform sampler u_depth_smp;
uniform texture2D u_normalTexture;
uniform sampler u_normal_smp;
uniform texture2D u_extraTexture;
uniform sampler u_extra_smp;

uniform u_fs_cortao {
    mat4 projection;
    mat4 invProjection;
    mat4 view;
    vec4 params;     // world radius, intensity, G-buffer normals, orthographic
    vec4 dimensions; // xy full resolution, zw estimator resolution
    vec4 options;    // vertical pass, bent normals
} cortao;

ivec2 cortaoFlip(ivec2 pixel, int height){
    #ifndef IS_GLSL
        pixel.y = height - 1 - pixel.y;
    #endif
    return pixel;
}

ivec2 cortaoPixel(vec2 uv, ivec2 size){
    ivec2 pixel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    return cortaoFlip(pixel, size.y);
}

// Nearest full-resolution texel to a sample centre. For a ceil-half axis this is
// 2i on odd sizes and 2i+1 on even sizes. Avoid rounding differently on exact ties.
ivec2 cortaoFullPixel(ivec2 pixel, ivec2 size){
    ivec2 fullSize = ivec2(cortao.dimensions.xy);
    ivec2 expanded = pixel * 2 + 1 - (size * 2 - fullSize);
    return ivec2(size.x == fullSize.x ? pixel.x : expanded.x,
                 size.y == fullSize.y ? pixel.y : expanded.y);
}

float cortaoDepth(ivec2 pixel){
    ivec2 texel = cortaoFlip(pixel, int(cortao.dimensions.y));
    return decodeDepth(texelFetch(sampler2D(u_depthTexture, u_depth_smp), texel, 0));
}

bool cortaoPosition(ivec2 pixel, float depth, out vec3 position){
    position = vec3(0.0);
    // The clear is white. Signed and zero view depths can be valid in orthographic views.
    if (!(depth >= 0.0 && depth < 1.0))
        return false;
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 / cortao.dimensions.xy) - 1.0;
    vec4 p = cortao.invProjection * vec4(ndc, depth * 2.0 - 1.0, 1.0);
    if (!(abs(p.w) > 1e-10))
        return false;
    position = p.xyz / p.w;
    return (cortao.params.w > 0.5 || position.z < -1e-8) && all(lessThan(abs(position), vec3(1e18)));
}

// As in Cavity, a depth program without normal output can still contribute wherever
// a neighbour exists on each axis. Take the smaller depth step to avoid silhouettes.
vec3 cortaoSide(ivec2 pixel, ivec2 axis, vec3 centre){
    vec3 a = centre, b = centre;
    bool minus = false, plus = false;
    if (all(greaterThanEqual(pixel - axis, ivec2(0))))
        minus = cortaoPosition(pixel - axis, cortaoDepth(pixel - axis), a);
    if (all(lessThan(pixel + axis, ivec2(cortao.dimensions.xy))))
        plus = cortaoPosition(pixel + axis, cortaoDepth(pixel + axis), b);
    vec3 side = vec3(0.0);
    if (plus && (!minus || abs(b.z - centre.z) < abs(a.z - centre.z)))
        side = b - centre;
    else if (minus)
        side = centre - a;
    return side;
}

bool cortaoNormal(ivec2 pixel, vec3 position, out vec3 n){
    n = vec3(0.0);
    ivec2 texel = cortaoFlip(pixel, int(cortao.dimensions.y));
    vec4 coarse = texelFetch(sampler2D(u_normalTexture, u_normal_smp), texel, 0);
    // The G-buffer stores metallic in coarse.a. Its normal validity travels with
    // the fine bits so a missing normal shares the prepass depth fallback.
    bool gbuffer = cortao.params.z > 0.5;
    bool valid = true;
    vec4 extra = vec4(0.0);
    if (gbuffer)
        extra = texelFetch(sampler2D(u_extraTexture, u_extra_smp), texel, 0);
    if (extra.a > 0.5){
        n = octDecode16(coarse.rg, extra.gb);
    }else{
        if (!gbuffer && coarse.a > 0.5){
            n = mat3(cortao.view) * depthNormalsDecode(coarse).xyz;
        }else{
            // A missing axis returns zero, so the cross product also fails
            // the length check below. Keep one return for HLSL's out parameter.
            vec3 dx = cortaoSide(pixel, ivec2(1, 0), position);
            vec3 dy = cortaoSide(pixel, ivec2(0, 1), position);
            n = cross(dx, dy);
        }
        float length2 = dot(n, n);
        valid = length2 > 1e-30 && length2 < 1e38;
        if (valid)
            n *= inversesqrt(length2);
    }
    if ((cortao.params.w > 0.5 ? n.z : dot(n, -position)) < 0.0)
        n = -n;
    return valid;
}

bool cortaoSurface(ivec2 pixel, out vec3 position, out vec3 n){
    n = vec3(0.0);
    if (!cortaoPosition(pixel, cortaoDepth(pixel), position))
        return false;
    return cortaoNormal(pixel, position, n);
}

// Half the width and height of a full-resolution pixel at the receiver's view depth.
vec2 cortaoHalfPixel(vec3 position){
    vec2 scale = abs(vec2(cortao.invProjection[0][0], cortao.invProjection[1][1]));
    return scale * (cortao.params.w > 0.5 ? 1.0 : -position.z) / cortao.dimensions.xy;
}

vec4 cortaoOpen(){
    return cortao.options.y > 0.5 ? vec4(1.0, 0.5, 0.5, 0.5) : vec4(1.0);
}
