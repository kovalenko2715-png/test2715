#version 450

// The depth pre-pass or G-buffer gets overwritten before the next temporal
// resolve. Keep all four channels intact, including the white sky sentinel.
in vec2 v_texcoord;
out vec4 frag_color;

uniform texture2D u_depthTexture;
uniform sampler u_depth_smp;

void main(){
    frag_color = texelFetch(sampler2D(u_depthTexture, u_depth_smp), ivec2(gl_FragCoord.xy), 0);
}
