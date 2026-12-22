#version 450

// Reproject the current surface into the previous camera. Test the four
// bilinear taps separately so neither depth nor AO blends across silhouettes.
// The frame has no object velocities, so also bound the result by the current
// neighbourhood and reduce history where the shading has changed.
in vec2 v_texcoord;
out vec4 frag_color;

uniform texture2D u_depthTexture;
uniform sampler u_depth_smp;
uniform texture2D u_aoTexture;
uniform sampler u_ao_smp;
uniform texture2D u_previousDepthTexture;
uniform sampler u_previousDepth_smp;
uniform texture2D u_previousTexture;
uniform sampler u_previous_smp;

uniform u_fs_cortaoTemporal {
    mat4 previousFromCurrent; // previous view-projection times inverse current view-projection
    vec4 history;            // x reproject, y bent normals, zw previous pixel size at clip w = 1
    vec4 projection;         // previous inverse projection's z and w rows, last two columns
} temporal;

#include "includes/depth_util.glsl"

vec2 previousViewZW(float ndcZ){
    return temporal.projection.xz * ndcZ + temporal.projection.yw;
}

void main(){
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 now = texelFetch(sampler2D(u_aoTexture, u_ao_smp), pixel, 0);
    frag_color = now;
    if (temporal.history.x < 0.5)
        return;
    bool bent = temporal.history.y > 0.5;
    vec3 direction = now.gba * 2.0 - 1.0;
    // Missing normals have the quantized zero vector in GBA.
    if (bent && dot(direction, direction) < 0.25)
        return;
    float depth = decodeDepth(texelFetch(sampler2D(u_depthTexture, u_depth_smp), pixel, 0));
    if (depth >= 1.0)
        return;

    ivec2 size = textureSize(sampler2D(u_aoTexture, u_ao_smp), 0);
    vec2 uv = gl_FragCoord.xy / vec2(size);
    vec4 ndc = vec4(uv.x * 2.0 - 1.0, depthUVToNDCY(uv.y), depth * 2.0 - 1.0, 1.0);
    vec4 previous = temporal.previousFromCurrent * ndc;
    if (!(previous.w > 1e-6) || !all(lessThanEqual(abs(previous.xyz), vec3(previous.w))))
        return;
    vec3 previousNdc = previous.xyz / previous.w;
    vec2 previousUV = vec2(previousNdc.x * 0.5 + 0.5, ndcYToDepthUV(previousNdc.y));
    // A small camera translation can still move a nearby surface a large
    // fraction of the image. Treat it as a cut for that surface alone.
    if (any(greaterThan(abs(previousUV - uv), vec2(0.125))))
        return;
    vec2 expected = previousViewZW(previousNdc.z);
    if (!(abs(expected.y) > 1e-8))
        return;
    float expectedZ = expected.x / expected.y;
    // Compare in view units divided by clip w. Allow a pixel and a half
    // of slope and the propagated roundoff of the packed depth at long range.
    float tolerance = 1.5 * max(temporal.history.z, temporal.history.w)
                    + 4.8e-7 * abs(temporal.projection.x - expectedZ * temporal.projection.z);

    ivec2 previousSize = textureSize(sampler2D(u_previousTexture, u_previous_smp), 0);
    vec2 reprojected = previousUV * vec2(previousSize) - 0.5;
    ivec2 base = ivec2(floor(reprojected));
    vec2 fraction = fract(reprojected);
    vec4 sum = vec4(0.0);
    float coverage = 0.0;
    for (int y = 0; y < 2; ++y){
        for (int x = 0; x < 2; ++x){
            ivec2 tap = base + ivec2(x, y);
            if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, previousSize)))
                continue;
            float weight = (x == 0 ? 1.0 - fraction.x : fraction.x) * (y == 0 ? 1.0 - fraction.y : fraction.y);
            if (weight <= 0.0)
                continue;
            float oldDepth = decodeDepth(texelFetch(sampler2D(u_previousDepthTexture, u_previousDepth_smp), tap, 0));
            if (oldDepth >= 1.0)
                continue;
            vec2 oldZW = previousViewZW(oldDepth * 2.0 - 1.0);
            float error = abs(oldZW.x - expectedZ * oldZW.y);
            if (error >= tolerance)
                continue;
            weight *= 1.0 - smoothstep(0.5 * tolerance, tolerance, error);
            vec4 old = texelFetch(sampler2D(u_previousTexture, u_previous_smp), tap, 0);
            // Both frames store directions in world space.
            if (bent)
                weight *= smoothstep(0.5, 0.95, dot(direction, old.gba * 2.0 - 1.0));
            sum += old * weight;
            coverage += weight;
        }
    }
    if (coverage < 1e-5)
        return;

    vec4 lower = now;
    vec4 upper = now;
    for (int y = -1; y <= 1; ++y){
        for (int x = -1; x <= 1; ++x){
            if (x == 0 && y == 0)
                continue;
            ivec2 tap = clamp(pixel + ivec2(x, y), ivec2(0), size - 1);
            vec4 neighbour = texelFetch(sampler2D(u_aoTexture, u_ao_smp), tap, 0);
            lower = min(lower, neighbour);
            upper = max(upper, neighbour);
        }
    }
    vec4 prior = sum / coverage;
    // At full coverage keep seven eighths of stable history. Use the
    // unclipped difference to catch moving shadows on stationary surfaces.
    float trust = 1.0 - smoothstep(0.08, 0.35, abs(prior.r - now.r));
    vec4 result = mix(now, clamp(prior, lower, upper), 0.875 * coverage * trust);
    if (bent){
        vec3 blended = result.gba * 2.0 - 1.0;
        result.gba = dot(blended, blended) > 1e-6 ? normalize(blended) * 0.5 + 0.5 : now.gba;
    }
    frag_color = result;
}
