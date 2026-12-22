#version 450
precision highp float;
precision highp int;

// A centred four-pixel box integrates the estimator's rotation tile. Reject
// neighbours that leave the surface, even where similar depths meet at a crease.
// In half resolution each pass also reconstructs the full size along its own
// axis, using the destination surface as the guide before mixing visibility.

in vec2 v_texcoord;
out vec4 frag_color;

#include "includes/cortao_surface.glsl"

uniform texture2D u_aoTexture;
uniform sampler u_ao_smp;

void main(){
    bool vertical = cortao.options.x > 0.5;
    ivec2 fullSize = ivec2(cortao.dimensions.xy);
    ivec2 rawSize = ivec2(cortao.dimensions.zw);
    ivec2 intermediateSize = ivec2(fullSize.x, rawSize.y);
    ivec2 sourceSize = vertical ? intermediateSize : rawSize;
    ivec2 targetSize = vertical ? fullSize : intermediateSize;
    ivec2 axis = vertical ? ivec2(0, 1) : ivec2(1, 0);
    bool upsample = any(notEqual(sourceSize, targetSize));

    ivec2 pixel = cortaoPixel(v_texcoord, targetSize);
    ivec2 base = pixel;
    if (upsample){
        if (vertical)
            base.y >>= 1;
        else
            base.x >>= 1;
    }
    // Five open scalar taps resolve to white even if the surface guide
    // rejects them all. Directions still need that guide on open surfaces.
    if (cortao.options.y < 0.5){
        float visibility = 1.0;
        for (int i = -2; i <= 2; ++i){
            ivec2 tap = clamp(base + axis * i, ivec2(0), sourceSize - 1);
            ivec2 texel = cortaoFlip(tap, sourceSize.y);
            visibility = min(visibility, texelFetch(sampler2D(u_aoTexture, u_ao_smp), texel, 0).r);
        }
        if (visibility == 1.0){
            frag_color = vec4(1.0);
            return;
        }
    }
    ivec2 centre = cortaoFullPixel(pixel, targetSize);
    vec3 position, normal;
    if (!cortaoSurface(centre, position, normal)){
        frag_color = cortaoOpen();
        return;
    }
    float width = max(2.0 * dot(cortaoHalfPixel(position), vec2(axis)), 1e-10);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int i = -2; i <= 2; ++i){
        ivec2 tap = base + axis * i;
        if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, sourceSize)))
            continue;
        ivec2 other = cortaoFullPixel(tap, sourceSize);
        // [0.5, 1, 1, 1, 0.5] at a source texel or four equal weights between texels.
        float distancePixels = abs(dot(vec2(other - centre), vec2(axis)));
        float weight = clamp(2.5 - distancePixels * (upsample ? 0.5 : 1.0), 0.0, 1.0);
        if (weight <= 0.0)
            continue;
        if (any(notEqual(other, centre))){
            vec3 q, n;
            if (!cortaoSurface(other, q, n))
                continue;
            vec3 delta = q - position;
            float planeError = max(abs(dot(delta, normal)), abs(dot(delta, n))) / width;
            weight *= exp2(-2.0 * planeError * planeError - 16.0 * max(0.0, 1.0 - dot(normal, n)));
        }
        ivec2 texel = cortaoFlip(tap, sourceSize.y);
        sum += weight * texelFetch(sampler2D(u_aoTexture, u_ao_smp), texel, 0);
        total += weight;
    }

    // At half resolution a very thin surface can have no matching source texel.
    // Avoid amplifying a different surface's tiny contribution in that case.
    if (total < 1e-3){
        frag_color = cortaoOpen();
        return;
    }
    vec4 resolved = sum / total;
    if (cortao.options.y > 0.5){
        vec3 bent = resolved.gba * 2.0 - 1.0;
        if (dot(bent, bent) < 1e-4)
            bent = normal * mat3(cortao.view);
        frag_color = vec4(resolved.r, normalize(bent) * 0.5 + 0.5);
    }else{
        frag_color = vec4(vec3(resolved.r), 1.0);
    }
}
