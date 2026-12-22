#version 450

// Lit can consume the bent normal in GBA. Other users of the scene's SSAO
// texture still see grayscale visibility, including shaders that read RGB.
in vec2 v_texcoord;
out vec4 frag_color;

uniform texture2D u_aoTexture;
uniform sampler u_ao_smp;

void main(){
    float visibility = texelFetch(sampler2D(u_aoTexture, u_ao_smp), ivec2(gl_FragCoord.xy), 0).r;
    frag_color = vec4(vec3(visibility), 1.0);
}
