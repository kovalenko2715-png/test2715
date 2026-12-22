#version 450

// @shader postprocess
// @name "Duotone"
// @category "Post-processing"
// @description "Two colours: the picture's brightness mapped from a dark colour to a light one (a gradient map), mixed over the picture by the amount. Swap the colours for a negative."
// @property amount range(0, 1) 1 "Amount"
// @property contrast range(0.5, 2) 1 "Contrast"
// @property saturation range(0, 2) 1 "Saturation"
// @property darkColor color (0, 0, 0, 1) "Dark colour"
// @property lightColor color (1, 1, 1, 1) "Light colour"

// Saturation, then the display luma with its contrast around mid grey, picks the point between
// the two colours (colour properties, linear, encoded for the display); the amount mixes that
// over the saturated picture. The saturation and contrast sit here, ahead of the map, because
// the engine's grade runs after the user passes. Display colour in and out.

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
    float contrast;
    float saturation;
    vec4 darkColor;
    vec4 lightColor;
} postParams;

void main(){
    mediump vec3 color = texture(sampler2D(u_sceneColorTexture, u_sceneColor_smp), v_texcoord).rgb;
    mediump float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = clamp(mix(vec3(luma), color, postParams.saturation), 0.0, 1.0);

    mediump float t = clamp((luma - 0.5) * postParams.contrast + 0.5, 0.0, 1.0);
    mediump vec3 mapped = mix(linearTosRGB(postParams.darkColor.rgb), linearTosRGB(postParams.lightColor.rgb), t);

    frag_color = vec4(clamp(mix(color, mapped, postParams.amount), 0.0, 1.0), 1.0);
}
