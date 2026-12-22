#version 450
precision highp float;
precision highp int;

// The Visual Effects' screen pass (docs/specs/VFX-visual-effects.md R15, R18, R34, R53, D15): one
// fullscreen triangle drawn inside the frame's output pass, after post-processing and under the
// UI documents, only while a Flash or an Overlay is live (RenderSystem::drawVfxScreen). It
// composes, in order and premultiplied (ONE, ONE_MINUS_SRC_ALPHA over the frame):
//   VFX_IMPACT  the Impact Frame: the frame (u_vfxFrame, the pass's source or a copy) mapped to
//               two tones by its luma, Color under the threshold and Color 2 over it (swapped
//               with invert), mixed over the frame by its opacity: alpha 1, the frame replaced
//   VFX_LINES   up to four line overlays: Focus Lines (angular cells, jagged inner tips, a width
//               growing outward), Speed Lines (scrolling dashed lanes along the angle, an
//               optional clear band) and Sunburst (rotating rays), in their ink colour
//   VFX_TONE    one Screentone: 45-degree dots whose radius follows a gradient across the
//               screen along the angle
//   VFX_FLASH   the Flash: Add adds its colour times its amount, Alpha covers by its amount
// A frame with a flash alone compiles to the last step. Colours are display values (the target
// holds display-encoded colour). The line and tone maths is ported from VFX.LAB js/engine.js
// MANGA_FS and the impact frame from its LOOK_FS (MIT, (c) 2026 Spellbound Labs); the per-line
// randoms hash integer cells (includes/pixel_fx.glsl) where the reference hashed with sin(),
// and the anti-aliasing width comes from the target's resolution, not from derivatives.

#include "includes/pixel_fx.glsl"

in vec2 v_texcoord;
out vec4 frag_color;

uniform u_fs_vfxScreen {
    vec4 view;          // xy the viewport's size (pixels), z 1: rows run bottom-up (the GL swapchain), w line overlays
    vec4 flash;         // rgb display colour, a amount
    vec4 flashMode;     // x 1 Alpha, 0 Add
    vec4 impactInk;     // rgb Color, a opacity
    vec4 impactPaper;   // rgb Color 2, a threshold
    vec4 impactParams;  // x 1: invert
    vec4 toneColor;     // rgb Color, a opacity
    vec4 toneParams;    // x angle (radians), y Dot Size, zw Gradient Range
    vec4 lineColor[4];  // rgb Color, a opacity
    vec4 lineShape[4];  // x kind (0 Focus Lines, 1 Speed Lines, 2 Sunburst), y Density, z Thickness, w Inner Radius
    vec4 lineMore[4];   // x Inner Variation, y Skip, z seed (re-rolled at the Boil Rate), w layer time x Scroll
    vec4 lineFrame[4];  // xy centre (0..1, y up), z angle (radians)
} screen;

#ifdef VFX_IMPACT
    uniform texture2D u_vfxFrame;
    uniform sampler u_vfxFrame_smp;
#endif

const float VFX_TAU = 6.28318530718;
const float VFX_PI = 3.14159265359;

// a line's random in 0..1: its cell and one of three channels, hashed with the overlay's seed
float vfxLineRandom(float id, int channel, uint seed){
    return pfxHash01(uvec2(ivec2(int(id), channel)), seed);
}

#ifdef VFX_LINES
    // the coverage of line overlay i at uv (0..1, y up) on a target of `size` pixels
    float vfxLineOverlay(int i, vec2 uv, vec2 size){
        vec4 shape = screen.lineShape[i];
        vec4 more = screen.lineMore[i];
        vec4 frame = screen.lineFrame[i];
        // height spans -1..1, a pixel is px of it
        vec2 p = (uv - frame.xy) * vec2(size.x / size.y, 1.0) * 2.0;
        float px = 2.0 / size.y;
        float kind = shape.x;
        float density = max(shape.y, 1.0);
        float thickness = shape.z;
        float inner = shape.w;
        uint seed = uint(max(more.z, 0.0) + 0.5);
        float a = 0.0;
        if (kind < 0.5 || kind > 1.5){
            float r = length(p);
            if (r < 1e-5)
                return 0.0;
            // angular cells (a sunburst rotates them by its scroll)
            float k = (atan(p.y, p.x) / VFX_TAU + 0.5) * density + (kind > 1.5 ? more.w : 0.0);
            float id = floor(k);
            float f = abs(fract(k) - 0.5) * 2.0;
            float aa = density / (VFX_TAU * max(r, 0.02)) * px * 1.5;
            if (kind > 1.5){
                a = smoothstep(inner, inner + 0.02, r) * (1.0 - smoothstep(thickness - aa, thickness + aa, f));
            }else{
                float rnd = vfxLineRandom(id, 1, seed);
                float rnd2 = vfxLineRandom(id, 2, seed);
                float rnd3 = vfxLineRandom(id, 3, seed);
                // a jagged inner tip, then a wedge widening outward
                float start = inner * (1.0 + more.x * (rnd * 2.0 - 1.0));
                float taper = clamp((r - start) / max(0.05, 1.5 - start), 0.0, 1.0);
                float width = thickness * (0.3 + 0.7 * rnd2) * taper;
                a = step(start, r) * step(more.y, rnd3) * (1.0 - smoothstep(width - aa, width + aa, f));
            }
        }else{
            // lanes along the angle, dashes scrolling along them, each a spindle
            float c = cos(frame.z);
            float s = sin(frame.z);
            vec2 q = vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
            float k = q.y * density * 0.5;
            float id = floor(k);
            float f = abs(fract(k) - 0.5) * 2.0;
            float aa = density * 0.5 * px * 1.5;
            float rnd = vfxLineRandom(id, 1, seed);
            float rnd2 = vfxLineRandom(id, 2, seed);
            float rnd3 = vfxLineRandom(id, 3, seed);
            float segment = fract(q.x * 0.22 * (0.6 + rnd) + rnd * 7.0 - more.w * (0.5 + rnd2) * 0.25);
            float dash = 0.4 + 0.5 * rnd2;
            float width = thickness * (0.3 + 0.7 * rnd2) * sin(VFX_PI * clamp(segment / dash, 0.0, 1.0));
            a = step(segment, dash) * step(more.y, rnd3) * (1.0 - smoothstep(width - aa, width + aa, f));
            if (inner > 0.0)
                a *= smoothstep(inner, inner + 0.3, abs(q.y));
        }
        return a;
    }
#endif

#ifdef VFX_TONE
    // the screentone's coverage at uv (0..1, y up)
    float vfxScreentone(vec2 uv, vec2 size){
        vec2 pixel = uv * size;
        float cell = max(3.0, screen.toneParams.y * size.y / 95.0);
        vec2 g = mat2(0.7071, -0.7071, 0.7071, 0.7071) * pixel / cell;
        float d = length(fract(g) - 0.5);
        vec2 centred = (uv - 0.5) * vec2(size.x / size.y, 1.0) * 2.0;
        float angle = screen.toneParams.x;
        float t = clamp((dot(centred, vec2(cos(angle), sin(angle))) * 0.5 + 0.5 - screen.toneParams.z) /
                        max(0.001, screen.toneParams.w - screen.toneParams.z), 0.0, 1.0);
        float radius = t * 0.72;
        return (1.0 - smoothstep(radius - 0.06, radius + 0.06, d)) * step(0.001, t);
    }
#endif

void main() {
    vec2 size = max(screen.view.xy, vec2(1.0));
    // the image's rows from the top (the frame copy's order), and y up for the overlays
    vec2 uvDown = vec2(v_texcoord.x, screen.view.z > 0.5 ? 1.0 - v_texcoord.y : v_texcoord.y);
    vec2 uv = vec2(uvDown.x, 1.0 - uvDown.y);

    // premultiplied, composed front over back
    vec3 color = vec3(0.0);
    float alpha = 0.0;

    #ifdef VFX_IMPACT
        vec3 frameColor = texture(sampler2D(u_vfxFrame, u_vfxFrame_smp), uvDown).rgb;
        float luma = dot(frameColor, vec3(0.299, 0.587, 0.114));
        float threshold = screen.impactPaper.a;
        float bw = smoothstep(threshold - 0.03, threshold + 0.03, luma);
        if (screen.impactParams.x > 0.5)
            bw = 1.0 - bw;
        color = mix(frameColor, mix(screen.impactInk.rgb, screen.impactPaper.rgb, bw), clamp(screen.impactInk.a, 0.0, 1.0));
        alpha = 1.0;
    #endif

    #ifdef VFX_LINES
        int count = int(screen.view.w + 0.5);
        for (int i = 0; i < 4; i++){
            if (i >= count)
                break;
            float a = clamp(vfxLineOverlay(i, uv, size) * screen.lineColor[i].a, 0.0, 1.0);
            color = screen.lineColor[i].rgb * a + color * (1.0 - a);
            alpha = a + alpha * (1.0 - a);
        }
    #endif

    #ifdef VFX_TONE
        float tone = clamp(vfxScreentone(uv, size) * screen.toneColor.a, 0.0, 1.0);
        color = screen.toneColor.rgb * tone + color * (1.0 - tone);
        alpha = tone + alpha * (1.0 - tone);
    #endif

    #ifdef VFX_FLASH
        if (screen.flashMode.x > 0.5){
            float cover = clamp(screen.flash.a, 0.0, 1.0);
            color = screen.flash.rgb * cover + color * (1.0 - cover);
            alpha = cover + alpha * (1.0 - cover);
        }else{
            // added light: no coverage, what is behind stays
            color += screen.flash.rgb * max(screen.flash.a, 0.0);
        }
    #endif

    frag_color = vec4(color, alpha);
}
