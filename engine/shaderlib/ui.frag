#version 450

// A fork may declare a u_fs_customParams block: its members are filled by name from the
// component's shader uniforms (Properties window, setShaderUniform). Two names are
// written by the engine instead: "time" (seconds since startup) and "resolution"
// (xy = render target size, zw = 1 / size). Do not mix int and float members: GL
// uploads the block typed after its first member.
//
//   uniform u_fs_customParams {
//       float time;
//       vec4 tint;
//   } customParams;

uniform u_fs_uiParams {
    vec4 color;
} uiParams;

out vec4 g_finalColor;

#ifdef HAS_VERTEX_COLOR_VEC3
    in vec3 v_color;
#endif
#ifdef HAS_VERTEX_COLOR_VEC4
    in vec4 v_color;
#endif

#if defined(HAS_TEXTURE) || defined(HAS_FONTATLAS_TEXTURE)
    uniform texture2D u_uiTexture;
    uniform sampler u_ui_smp;
    in vec2 v_uv1;
#endif

#ifdef HAS_FONTATLAS_SDF
    // a Text with outline or shadow: its atlas holds signed distances (stb: 128 on the edge)
    uniform u_fs_textParams {
        vec4 outlineColor;  // linear, alpha
        vec4 shadowColor;   // linear, alpha
        vec4 params;        // x outline width, y shadow softness, z shadow dilate (atlas pixels), w distance scale
        vec4 shadowUV;      // xy: the shadow's offset in atlas uv, z: the layer drawn (below)
    } textParams;
#endif

#include "includes/srgb.glsl"
// a Text Mesh (S107 R8, R14): the scene fog ('Wld': HAS_FOG) and the post-processing colour ('Pcl':
// USE_POST_COLOR), from blocks of their own (u_fs_fog, u_fs_postColor: the frame block is not needed)
#if defined(HAS_FOG) || defined(USE_POST_COLOR)
    #include "includes/output.glsl"
#endif

vec4 getVertexColor(){
   vec4 color = vec4(1.0, 1.0, 1.0, 1.0);

    #ifdef HAS_VERTEX_COLOR_VEC3
        color.rgb = v_color.rgb;
    #endif
    #ifdef HAS_VERTEX_COLOR_VEC4
        color = v_color;
    #endif

   return color;
}

vec4 getBaseColor(){
    vec4 baseColor = uiParams.color;
    #ifdef HAS_TEXTURE
        baseColor *= sRGBToLinear(texture(sampler2D(u_uiTexture, u_ui_smp), v_uv1));
    #endif
    #ifdef HAS_FONTATLAS_TEXTURE
        baseColor *= vec4(1.0, 1.0, 1.0, texture(sampler2D(u_uiTexture, u_ui_smp), v_uv1).r);
    #endif
    return baseColor * getVertexColor();
}

#ifdef HAS_FONTATLAS_SDF
// atlas pixels from the glyph edge, positive inside
float sdfDistance(vec2 uv){
    return (texture(sampler2D(u_uiTexture, u_ui_smp), uv).r - 128.0 / 255.0) * textParams.params.w;
}

// face, outline and shadow (TMP's underlay), antialiased over a screen pixel. The layer
// (textParams.shadowUV.z): 0 all three in one pass; a text with a visible outline or shadow is
// drawn twice over the whole string, 1 the shadow and the outline (under the face too), then 2
// the faces, so no glyph's outline or shadow covers its neighbour's face (TMP's order)
vec4 getSdfColor(){
    vec4 vertexColor = getVertexColor();
    vec4 face = uiParams.color * vertexColor;
    // a glyph's fade (Text Effect, typewriter) and the Text's alpha fade its outline and shadow too
    float fade = vertexColor.a * uiParams.color.a;
    float layer = textParams.shadowUV.z;

    float dist = sdfDistance(v_uv1);
    float aa = max(fwidth(dist), 0.0001);
    float faceAlpha = clamp(dist / aa + 0.5, 0.0, 1.0);
    float outlineAlpha = clamp((dist + textParams.params.x) / aa + 0.5, 0.0, 1.0);

    if (layer > 1.5)
        return vec4(face.rgb, face.a * faceAlpha);

    // premultiplied while compositing
    vec4 color = vec4(0.0);
    if (layer < 0.5){
        color = vec4(face.rgb * face.a, face.a) * faceAlpha;
        outlineAlpha = max(outlineAlpha - faceAlpha, 0.0);
    }
    float outline = textParams.outlineColor.a * fade * outlineAlpha;
    color += vec4(textParams.outlineColor.rgb * outline, outline);

    if (textParams.shadowColor.a > 0.0){
        float shadowDist = sdfDistance(v_uv1 - textParams.shadowUV.xy) + textParams.params.z;
        float band = textParams.params.y + 0.5 * aa;
        float shadowAlpha = smoothstep(-band, band, shadowDist) * textParams.shadowColor.a * fade;
        color += vec4(textParams.shadowColor.rgb * shadowAlpha, shadowAlpha) * (1.0 - color.a);
    }

    return (color.a > 0.0) ? vec4(color.rgb / color.a, color.a) : vec4(0.0);
}
#endif

void main() {  
    #ifdef HAS_FONTATLAS_SDF
        vec4 color = getSdfColor();
    #else
        vec4 color = getBaseColor();
    #endif

    #if defined(HAS_FOG) || defined(USE_POST_COLOR)
        // as the built-in Unlit takes them: the fog mixed in, then the display encoding of the
        // draw's blend (postColorEncodeBlended reads it from the pass block of that blend)
        color.rgb = applyFog(color.rgb);
        #ifdef USE_POST_COLOR
            g_finalColor = postColorEncodeBlended(color);
        #else
            g_finalColor = vec4(linearTosRGB(color.rgb), color.a);
        #endif
    #else
        g_finalColor = (vec4(linearTosRGB(color.rgb), color.a));
    #endif
}