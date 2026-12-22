// The editor's material channel Draw Modes (docs/specs/scene-rendering-controls.md R25-R29, D8): a
// mesh variant's view of one input of its material. ShaderVariantCompiler wraps the fragment main
// of a variant with the 'Mcv' bit (MATERIAL_CHANNEL_VIEW, the channel) and includes this after it.
// mesh.frag includes it too and calls materialChannelViewColor where its material values are
// known, then returns; a fragment stage without that hook draws MATERIAL_CHANNEL_STANDIN_COLOR
// (MATERIAL_CHANNEL_VIEW_STANDIN).
//
// MATERIAL_CHANNEL_VIEW: 0 Unlit, 1 Albedo, 2 Normals, 3 Roughness, 4 Metallic, 5 Ambient
// Occlusion, 6 Emission, 7 Mipmaps, 8 Validate Albedo (render/ViewDrawMode.h, materialChannelOf).
// The colour returned is the display colour (the target is display encoded): colours through
// linearTosRGB, a scalar as its value, a normal as n * 0.5 + 0.5.

#ifndef MATERIAL_CHANNEL_VIEW_GLSL
#define MATERIAL_CHANNEL_VIEW_GLSL

#include "includes/srgb.glsl"

// slate: a shader without the hook, never a channel's colour
#define MATERIAL_CHANNEL_STANDIN_COLOR vec3(0.25, 0.28, 0.33)

// sRGB luminance of a display colour
float materialChannelLuminance(vec3 display){
    return dot(display, vec3(0.2126, 0.7152, 0.0722));
}

// The base colour texture's mip level at this fragment (R27): uv over a texture of size texels,
// from the derivatives, so every backend runs it (no textureQueryLod). Call it in uniform control
// flow, before any discard
float materialChannelMipLevel(vec2 uv, vec2 size){
    vec2 dx = dFdx(uv * size);
    vec2 dy = dFdy(uv * size);
    float longest = max(dot(dx, dx), dot(dy, dy));
    return 0.5 * log2(max(longest, 1e-12));
}

// The view's packed values (RenderSystem, the material block's foliageTransmission, which no
// channel reads): 2^20 when the material has a base colour texture, then the Validate Albedo
// range in thousandths of sRGB luminance, minimum * 1024 + maximum
struct MaterialChannelParams {
    bool textured;
    float minLuminance;
    float maxLuminance;
};

MaterialChannelParams materialChannelUnpack(float packed){
    MaterialChannelParams params;
    float value = max(floor(packed + 0.5), 0.0);
    params.textured = value >= 1048576.0;
    if (params.textured){
        value -= 1048576.0;
    }
    float high = floor(value / 1024.0);
    params.minLuminance = high / 1000.0;
    params.maxLuminance = (value - high * 1024.0) / 1000.0;
    return params;
}

// The defaults (30 and 240 of 255) where the variant's block has no room for the range (an unlit one)
MaterialChannelParams materialChannelDefaults(bool textured){
    MaterialChannelParams params;
    params.textured = textured;
    params.minLuminance = 30.0 / 255.0;
    params.maxLuminance = 240.0 / 255.0;
    return params;
}

// baseColor: linear, tinted by the vertex colour, alpha as the material blends it; n the world
// shading normal (0 for none); emission linear; occlusion 1 for none; mipLevel from materialChannelMipLevel
// (ignored without a texture); lit false for an unlit material (no metallic: Validate Albedo draws
// it as it draws metals, unvalidated)
vec4 materialChannelViewColor(vec4 baseColor, vec3 n, float roughness, float metallic, float occlusion, vec3 emission,
                              float mipLevel, MaterialChannelParams params, bool lit){
    vec3 albedo = clamp(baseColor.rgb, 0.0, 1.0);
    #if MATERIAL_CHANNEL_VIEW == 0
        return vec4(linearTosRGB(max(baseColor.rgb + emission, vec3(0.0))), baseColor.a);
    #elif MATERIAL_CHANNEL_VIEW == 1
        return vec4(linearTosRGB(albedo), 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 2
        // (an unlit variant without normals passes 0: mid grey)
        float length2 = dot(n, n);
        return vec4((length2 > 0.0 ? n * inversesqrt(length2) : n) * 0.5 + 0.5, 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 3
        return vec4(vec3(clamp(roughness, 0.0, 1.0)), 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 4
        return vec4(vec3(clamp(metallic, 0.0, 1.0)), 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 5
        return vec4(vec3(clamp(occlusion, 0.0, 1.0)), 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 6
        return vec4(linearTosRGB(max(emission, vec3(0.0))), 1.0);
    #elif MATERIAL_CHANNEL_VIEW == 7
        // R27: blue where the texture could be larger (below -0.5), as it is to 1, red where it is
        // larger than the view needs (rising to full at 3); its luminance under the tint
        if (!params.textured){
            return vec4(vec3(0.5), 1.0);
        }
        float grey = mix(0.2, 0.9, materialChannelLuminance(linearTosRGB(albedo)));
        vec3 color = vec3(grey);
        if (mipLevel < -0.5){
            color = mix(color, vec3(0.1, 0.3, 1.0) * grey, 0.5 + 0.5 * clamp((-0.5 - mipLevel) / 1.5, 0.0, 1.0));
        }else if (mipLevel > 1.0){
            color = mix(color, vec3(1.0, 0.12, 0.08) * max(grey, 0.6), clamp((mipLevel - 1.0) / 2.0, 0.0, 1.0));
        }
        return vec4(color, 1.0);
    #else
        // R28: a dielectric's albedo below the range red, above it blue, else its luminance as grey;
        // metals (and unlit materials) dark grey
        if (!lit || metallic >= 0.5){
            return vec4(vec3(0.12), 1.0);
        }
        float luminance = materialChannelLuminance(linearTosRGB(albedo));
        if (luminance < params.minLuminance){
            return vec4(0.9, 0.1, 0.1, 1.0);
        }
        if (luminance > params.maxLuminance){
            return vec4(0.1, 0.3, 1.0, 1.0);
        }
        return vec4(vec3(luminance), 1.0);
    #endif
}

#endif
