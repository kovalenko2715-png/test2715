#version 450
// The shape of #1199's shader: a texture with its own sampler, UVs, vertex colours, a custom block
// and the scene's shadows. Its shadow-less variant drops the shadow atlases, so the slots of
// u_baseTexture and u_base_smp move (AsyncCreateGpu, the variant switch tests)
// @shader mesh
// @name "Variant switch probe"
// @lighting pixel none
// @require position normals color uv1
// @texture u_baseTexture white "Mask" main
uniform texture2D u_baseTexture;
uniform sampler u_base_smp;
#include "includes/surface_uv.glsl"
SURFACE_UV_IN vec2 v_uv1;
in vec4 v_color;
// @state blend=opaque
// @property v float 0 "Phase"
uniform u_fs_customParams { float v; } customParams;
#define FRAME_FS
#include "includes/frame.glsl"
#ifdef USE_PUNCTUAL
#define LIGHTS_FS
#include "includes/lights.glsl"
#endif
in vec3 v_position;
in vec3 v_normal;
out vec4 g_finalColor;
#include "includes/output.glsl"
void main(){
    float shadow=1.;
#if defined(USE_PUNCTUAL) && defined(USE_SHADOWS)
    if(pixelLightCount()>0)shadow=lightShadow(0,v_position,normalize(v_normal));
#endif
    g_finalColor=finalizeColor(v_color*texture(sampler2D(u_baseTexture,u_base_smp),v_uv1)*vec4(vec3(.82,.7,.5)*(.82+.1*shadow+customParams.v*.002),1.));
}
