#version 450

// The scene's background colour under the in-shader post-processing colour (tier T0, issue #78).
// The background colour is a display colour: exposure and the tone curve do not reach it, the
// grade, the vignette and the dither do, as the uber pass gives them to it. Without the uber pass
// the engine grades the clear colour on the CPU (RenderSystem::backgroundClearColor) and draws
// this fullscreen triangle at the far plane under a LESS_EQUAL test (first, without a test, in a
// pass without depth), so the pixels no mesh or sky covered take the vignette and the dither of
// the pass's u_fs_postColor block: the same maths the meshes end with (includes/post_color.glsl),
// so a floor matched to the background still meets it at the horizon.

in vec2 v_texcoord;
out vec4 frag_color;

uniform u_fs_background {
    vec4 color;     // rgb the graded display colour, a the clear's alpha
} background;

#include "includes/post_color.glsl"

void main() {
    vec3 color = mix(background.color.rgb, POST_COLOR_BLOCK.postColor_vignetteColor.rgb, postColorVignette());
    frag_color = vec4(color + vec3(postColorDither()), background.color.a);
}
