// S105's baked lighting (docs/specs/S105-baked-dynamic-lighting.md R31-R40, R43, R49, R69), included
// by includes/lights.glsl in a fragment stage that reads the lights' per-light vectors: a lightmapped
// receiver's shadow masks (MESH 'Bk2': BAKED_LIGHTING_MASKS, LIGHTS_BAKED; with 'Bk1' its bounce
// light, BAKED_LIGHTING_BOUNCE), another lit mesh's depth tiles ('Bk1' alone: BAKED_DEPTH_TILES,
// LIGHTS_BAKED_DEPTH) and the light patterns ('Lpt': includes/light_patterns.glsl). Engine-internal:
// shaders reach it through lightShadow (with USE_SHADOWS) or getLight (without), which multiply each
// Mixed light by its baked term; mesh.frag also adds the bounce light and draws the Scene view's
// baked Draw Modes.
//
// The array texture (BakedLightingData.h): the mask layers of every page, then the bounce layers.
// The depth atlas: one R16F texture, read with texelFetch (no float filtering anywhere).
// What the lights' block holds (RenderSystem::writeBakedLightingTail):
//   bakedPlacement  masks: xy, zw the lightmap UV (v_lightmapUV) to the page's coordinate (uv * xy + zw)
//   bakedLayers     masks: x the page's first mask layer, y its mask layers (0: the receiver moved off
//                   its baked transform and samples nothing), z the first bounce layer, w the bounce
//                   layers; depth tiles: x a tile's inner side, y tiles a row, z taps (1 or 4)
//   bakedIndirect   docs/specs/baked-probes-and-indirect.md R7, R8: x the page's indirect layer + 1 (0: none,
//                   or the receiver moved), y the bake's indirect scale, z the page's bounce colour layer + 1
//                   (0: none; the bounce is grey, as S105 baked it)
//   bakedParams     x where the per-light vectors are (1: the block's own, or a Tiled view's rows; the
//                   records' base record + 1; 0: none this frame); masks: y the Draw Mode view (0
//                   shaded, 1 shadow mask, 2 texel density, 3 bounce) + 4 * (the selected light's mask
//                   channel + 1), z the selected light's x (shadow mask) or the bake's texels per
//                   metre (texel density), w the page's size in texels
// A light's first vector (RenderSystem::packBakedLight): x its mask channel + 1 (bits 0-4), bounce
// channel + 1 (5-8), pattern (9-12) and depth tile + 1 (13-23), 0: none; y its shadowStrength; z
// indirectMultiplier * bounceScale * the tint's largest component; w the tint over that component, 8
// bits a channel (r + 256 g + 65536 b). Both packed numbers are integers a float holds exactly: read
// with int(), never rounded (+ 0.5 past 2^23 rounds to the next even integer). Its second vector
// (RenderSystem::packBakedLight2): xyz the pattern's values (includes/light_patterns.glsl), w the
// light's baked range (its depth tile's unit)

#ifndef BAKED_LIGHTING_GLSL
#define BAKED_LIGHTING_GLSL

// the per-light vectors of a pixel light (zero: it samples no baked data and has no pattern)
vec4 bakedLightRow(int index, int row){
#if defined(LIGHTS_TILED)
    if (objectLights.bakedParams.x < 0.5){
        return vec4(0.0);
    }
    // after the tiles, two texels a light of the view (TiledLights::build)
    int local = tiledLightRecord(index) / TILED_LIGHTS_RECORD_TEXELS;
    int start = TILED_LIGHTS_LIST_START + int(objectLights.tileCount.x * objectLights.tileCount.y + 0.5) * TILED_LIGHTS_TILE_TEXELS;
    return tiledLightsTexel(start + local * 2 + row);
#elif defined(LIGHTS_RECORDS)
    int base = int(objectLights.bakedParams.x + 0.5) - 1;
    if (base < 0){
        return vec4(0.0);
    }
    // rows of u_lightRecords after the frame's others, a record a scene light (syncLightRecords)
    return lightRecordTexel(base + int(lightRecordEntry(index).x + 0.5), row);
#else
    #ifdef LIGHTS_BAKED_DATA2
        return (row == 0) ? objectLights.bakedLights[index] : objectLights.bakedLights2[index];
    #else
        return objectLights.bakedLights[index];
    #endif
#endif
}

vec4 bakedLightVector(int index){
    return bakedLightRow(index, 0);
}

vec4 bakedLightVector2(int index){
    return bakedLightRow(index, 1);
}

float bakedComponent(vec4 value, int component){
    return (component == 0) ? value.x : ((component == 1) ? value.y : ((component == 2) ? value.z : value.w));
}

#ifdef LIGHTS_BAKED
in vec2 v_lightmapUV;
uniform texture2DArray u_bakedLighting;
uniform sampler u_bakedLighting_smp;

// the page's mask layers at this fragment, read once (bakedLightingBegin) for every light
vec4 bakedCoverage[4];
bool bakedLightingBegun = false;

vec2 bakedLightmapCoord(){
    return v_lightmapUV * objectLights.bakedPlacement.xy + objectLights.bakedPlacement.zw;
}

// the mask layers, before the light loop (mesh.frag), else at the first baked light
void bakedLightingBegin(){
    bakedLightingBegun = true;
    vec2 coord = bakedLightmapCoord();
    float first = objectLights.bakedLayers.x;
    int count = int(objectLights.bakedLayers.y + 0.5);
    for (int k = 0; k < 4; k++){
        bakedCoverage[k] = vec4(1.0);
        if (k < count){
            bakedCoverage[k] = textureLod(sampler2DArray(u_bakedLighting, u_bakedLighting_smp), vec3(coord, first + float(k)), 0.0);
        }
    }
}

// docs/specs/baked-probes-and-indirect.md R7, R8: rgb the baked indirect light at the fragment (to
// multiply by albedo, as ambientLight), a its sky visibility; (0, 0, 0, 1) without an indirect layer
vec4 bakedIndirect(){
    float layer = objectLights.bakedIndirect.x - 1.0;
    if (layer < -0.5){
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    vec4 stored = textureLod(sampler2DArray(u_bakedLighting, u_bakedLighting_smp), vec3(bakedLightmapCoord(), layer), 0.0);
    return vec4(stored.rgb * stored.rgb * objectLights.bakedIndirect.y, stored.a);
}

// R33: a pixel light's baked term, mix(1, its channel's coverage, shadowStrength); 1 for a light
// that samples no baked data
float lightBakedShadow(int index, vec3 worldPosition, vec3 worldNormal){
    int layers = int(objectLights.bakedLayers.y + 0.5);
    if (layers == 0){
        return 1.0;
    }
    vec4 data = bakedLightVector(index);
    int channel = (int(data.x) & 31) - 1;
    if (channel < 0 || channel >= layers * 4){
        return 1.0;
    }
    if (!bakedLightingBegun){
        bakedLightingBegin();
    }
    return mix(1.0, bakedComponent(bakedCoverage[channel >> 2], channel & 3), data.y);
}
#endif

#ifdef LIGHTS_BAKED_DEPTH
// @image_sample_type u_bakedDepth unfilterable_float
uniform texture2D u_bakedDepth;
// @sampler_type u_bakedDepth_smp nonfiltering
uniform sampler u_bakedDepth_smp;

// a unit direction to the unit square: bakedlighting::octEncode (BakedLightingData.h)
vec2 bakedOctEncode(vec3 d){
    vec2 e = d.xy / max(abs(d.x) + abs(d.y) + abs(d.z), 1e-8);
    if (d.z < 0.0){
        e = (1.0 - abs(e.yx)) * vec2(e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0);
    }
    return e * 0.5 + 0.5;
}

// one compare: lit (1) when the fragment is no farther than the nearest occluder the texel holds
float bakedDepthCompare(ivec2 texel, float ratio){
    return step(ratio, texelFetch(sampler2D(u_bakedDepth, u_bakedDepth_smp), texel, 0).r);
}

// R38: a mesh that is not a baked receiver, shadowed by a BAKED light's depth tile: one compare on
// the Low tier, four blended bilinearly above it, with a slope-scaled bias, as mix(1, lit,
// shadowStrength); 1 for a light without a tile (its S10 slot shadows it, if it has one)
float lightBakedShadow(int index, vec3 worldPosition, vec3 worldNormal){
    vec4 data = bakedLightVector(index);
    int tile = ((int(data.x) >> 13) & 2047) - 1;
    if (tile < 0){
        return 1.0;
    }
    float range = bakedLightVector2(index).w;
    Light light = getLightData(index);
    vec3 d = worldPosition - light.position;
    float distance = length(d);
    if (range <= 0.0 || distance >= range){
        return 1.0;
    }
    vec3 direction = d / max(distance, 1e-6);
    float size = objectLights.bakedLayers.x;
    int perRow = max(int(objectLights.bakedLayers.y + 0.5), 1);
    // the tile's inner square (its one-texel border holds the wrapped texels), texel centres at +0.5
    vec2 origin = vec2(float(tile % perRow), float(tile / perRow)) * (size + 2.0) + 1.0;
    vec2 position = origin + bakedOctEncode(direction) * size;
    // a texel spans about 2 / size of the range's directions: more of the surface behind it as the
    // surface turns from the light
    float cosine = clamp(dot(worldNormal, -direction), 0.05, 1.0);
    float slope = min(sqrt(1.0 - cosine * cosine) / cosine, 4.0);
    float ratio = distance / range * (1.0 - (2.0 / size) * (1.0 + slope)) - 0.002;
    float lit;
    if (objectLights.bakedLayers.z < 1.5){
        lit = bakedDepthCompare(ivec2(floor(position)), ratio);
    }else{
        vec2 corner = position - 0.5;
        vec2 f = fract(corner);
        ivec2 base = ivec2(floor(corner));
        float a = bakedDepthCompare(base, ratio);
        float b = bakedDepthCompare(base + ivec2(1, 0), ratio);
        float c = bakedDepthCompare(base + ivec2(0, 1), ratio);
        float e = bakedDepthCompare(base + ivec2(1, 1), ratio);
        lit = mix(mix(a, b, f.x), mix(c, e, f.x), f.y);
    }
    return mix(1.0, lit, data.y);
}
#endif

#if defined(LIGHTS_BAKED) && defined(BAKED_LIGHTING_BOUNCE)
vec3 bakedTint(float packedTint){
    int bits = int(packedTint);
    return vec3(float(bits & 255), float((bits >> 8) & 255), float((bits >> 16) & 255)) * (1.0 / 255.0);
}

// R49: the summed bounce light of the pixel lights with a bounce channel, light to multiply by the
// diffuse albedo: colour * intensity (the effect's multiplier in it) * indirectMultiplier *
// bounceTint * the bounce factor, no N.L and none of the cone, mask, profile or pattern. The stored
// factor has Lambert's 1/PI in it already (BakedLightingData.h), as every function of
// includes/lights.glsl returns light to multiply by the albedo
vec3 bakedBounceLight(){
    vec3 bounce = vec3(0.0);
    int bounceLayers = int(objectLights.bakedLayers.w + 0.5);
    if (objectLights.bakedLayers.y < 0.5 || bounceLayers == 0){
        return bounce;
    }
    vec2 coord = bakedLightmapCoord();
    vec4 stored[2];
    for (int k = 0; k < 2; k++){
        stored[k] = vec4(0.0);
        if (k < bounceLayers){
            stored[k] = textureLod(sampler2DArray(u_bakedLighting, u_bakedLighting_smp), vec3(coord, objectLights.bakedLayers.z + float(k)), 0.0);
        }
    }
    for (int i = 0; i < LIGHT_CAPACITY; i++){
        if (i >= pixelLightCount()) break;
        vec4 data = bakedLightVector(i);
        int channel = ((int(data.x) >> 5) & 15) - 1;
        if (channel < 0 || channel >= bounceLayers * 4){
            continue;
        }
        Light light = getLightData(i);
        // (BakedLightingData.h: the stored square root, its scale in data.z)
        float s = bakedComponent(stored[channel >> 2], channel & 3);
        bounce += light.color * light.intensity * (s * s * data.z) * bakedTint(data.w);
    }
    // docs/specs/baked-probes-and-indirect.md R63: the colour the surfaces gave the bounce (each light's
    // channel holds its largest component; the colour layer, square-root encoded, the rest)
    float colourLayer = objectLights.bakedIndirect.z - 1.0;
    if (colourLayer > -0.5){
        vec3 colour = textureLod(sampler2DArray(u_bakedLighting, u_bakedLighting_smp), vec3(coord, colourLayer), 0.0).rgb;
        bounce *= colour * colour;
    }
    return bounce;
}
#endif

#ifdef LIGHTS_BAKED
// R69: the Scene view's baked Draw Modes, a colour replacing the shaded one (alpha 1 when a view
// is on). The view is the draw's, so this runs in uniform control flow (derivatives)
vec4 bakedLightingViewColor(vec3 worldPosition){
    int params = int(objectLights.bakedParams.y + 0.5);
    int view = params & 3;
    if (view == 0){
        return vec4(0.0);
    }
    vec2 texel = bakedLightmapCoord() * objectLights.bakedParams.w;
    if (view == 2){
        // a checker one texel wide, blue where denser than the bake's texels per metre, red where sparser
        float perMetre = length(fwidth(texel)) / max(length(fwidth(worldPosition)), 1e-6);
        float t = clamp(0.5 + 0.5 * log2(objectLights.bakedParams.z / max(perMetre, 1e-6)), 0.0, 1.0);
        vec3 tint = mix(vec3(0.15, 0.35, 1.0), vec3(1.0, 0.2, 0.1), t);
        float checker = mod(floor(texel.x) + floor(texel.y), 2.0);
        return vec4(tint * mix(0.45, 0.9, checker), 1.0);
    }
    if (objectLights.bakedLayers.y < 0.5 && objectLights.bakedIndirect.x < 0.5){
        // a receiver off its baked transform samples nothing
        return vec4(vec3(0.05, 0.06, 0.09), 1.0);
    }
#ifdef BAKED_LIGHTING_BOUNCE
    if (view == 3){
        return vec4(bakedBounceLight(), 1.0);
    }
#else
    if (view == 3){
        return vec4(vec3(0.0), 1.0);
    }
#endif
    if (!bakedLightingBegun){
        bakedLightingBegin();
    }
    // the receiver's lights at this texel: a light's channel counts only within its range (outside
    // it the baker leaves 0, or a light sharing the channel there), so the mean is over the lights
    // that reach the texel. Selected (a channel and, in bakedParams.z, its light's x): that light
    // alone, black where it is shadowed or out of range
    int selected = (params >> 2) - 1;
    int channels = int(objectLights.bakedLayers.y + 0.5) * 4;
    float sum = 0.0;
    float count = 0.0;
    for (int i = 0; i < LIGHT_CAPACITY; i++){
        if (i >= pixelLightCount()) break;
        int channel = (int(bakedLightVector(i).x) & 31) - 1;
        if (channel < 0 || channel >= channels){
            continue;
        }
        Light light = getLightData(i);
        if (selected >= 0 && (channel != selected || abs(light.position.x - objectLights.bakedParams.z) > 1e-3)){
            continue;
        }
        if (light.range > 0.0 && distance(worldPosition, light.position) >= light.range){
            continue;
        }
        sum += bakedComponent(bakedCoverage[channel >> 2], channel & 3);
        count += 1.0;
    }
    if (count < 0.5){
        // no light of its own reaches it: black for the selected light, else the slate of the
        // meshes that do not receive
        return vec4(selected >= 0 ? vec3(0.0) : vec3(0.05, 0.06, 0.09), 1.0);
    }
    float coverage = sum / count;
    return vec4(vec3(coverage), 1.0);
}

#endif

#endif // BAKED_LIGHTING_GLSL
