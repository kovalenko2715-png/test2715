// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SCENESETTINGS_H
#define SCENESETTINGS_H

#include "Export.h"
#include "render/Render.h"
#include "shader/ShaderUniforms.h"
#include "texture/Texture.h"
#include "asset/AssetRef.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "util/CanvasScaler.h"
#include "physics/WorldSettings.h"
#include <string>
#include <vector>

namespace jasperengine{

    enum class LightState {
        OFF,
        ON,
        AUTO
    };

    // Environment Lighting > Source (Unity's names: ambientMode, Color and Gradient): where lit
    // surfaces take their ambient light from. Stored as ints: append only.
    enum class AmbientMode {
        // as scenes always drew: the Ambient Color (globalIllum*), which the built-in Lit swaps for
        // the sky's image (IBL) where the scene has a sky with an image
        COLOR,
        // Unity's trilight: sky, equator and ground colours by the surface's facing, projected to
        // the per-object spherical harmonics (render/AmbientGradient.h); the sky's image still
        // gives reflections, no longer the diffuse ambient
        GRADIENT
    };

    // Shadow quality, uniform-driven (no shader rebuild). Stored as ints: append only.
    // 3D shadows (shadowQuality) pick the quality tier (ShadowTiers.h): AUTO the platform's
    // (project graphics.shadowTier.<platform>), LOW, MEDIUM, HIGH, ULTRA that tier, NONE ("Hard
    // Only") the platform's tier with every light's shadows hard.
    // 2D shadows (shadow2DQuality): NONE = 1 tap, LOW = 5, MEDIUM = 9, HIGH (and ULTRA) = 13 taps
    // along the 1D polar map, smoothing the penumbra set by Light2D shadowSoftness (AUTO = LOW).
    enum class ShadowQuality {
        NONE,   // 3D: Hard Only; 2D: 1 tap, no filtering (hard edges)
        LOW,
        MEDIUM,
        HIGH,
        AUTO,
        ULTRA
    };

    // The Scene view's shadow debug views (editor only, never saved): what the shading of lit
    // surfaces is replaced with
    enum class ShadowDebugView {
        NONE,
        CASCADES,       // the cascade of each pixel tinted, the blend band hatched
        SHADOW_FACTOR,  // the main light's lit fraction, grey
        TEXEL_DENSITY,  // a checker of its shadow texels
        CACHE,          // green skipped, yellow restored, red redrawn this frame
        ATLAS           // the shadow atlases and static caches drawn over the view
    };

    // Screen space ambient occlusion. The cooked settings store these numbers, append only.
    enum class SSAOMethod {
        CLASSIC = 0,
        CORTAO = 1
    };

    enum class SSAOQuality {
        LOW = 0,
        MEDIUM = 1,
        HIGH = 2
    };

    // How Lit combines screen visibility with material and baked vertex occlusion.
    enum class SSAOCombine {
        MULTIPLY = 0,
        MINIMUM = 1
    };

    // Shading quality of the built-in Lit (docs/specs/S11-materials-lighting.md). STANDARD is the
    // shader as it always was; HIGH adds geometric specular anti-aliasing (roughness widened by
    // the normal's screen-space variance, against shimmering highlights) and multiscatter energy
    // compensation of the direct lights (rough metals keep their energy). One variant bit.
    enum class LitQuality {
        STANDARD,
        HIGH
    };

    // Planar reflections (shaders requiring planarreflection: library:water's PLANAR_REFLECTION):
    // the resolution of their reflection passes, per axis of the camera pass; OFF draws none
    // (those shaders show their fallback, the environment). Stored as ints: append only.
    enum class PlanarReflectionResolution {
        OFF,
        QUARTER,
        HALF,
        FULL
    };

    // The side of the scene's wake map (Water Wakes, WaterInteractionSystem): AUTO is MEDIUM on
    // desktop and LOW on Android, iOS and the web. Stored as ints: append only.
    enum class WaterWakeResolution {
        AUTO,
        LOW,        // 128 texels
        MEDIUM,     // 256
        HIGH        // 512
    };

    // Where the scene's screen HTML UI documents composite (Unity's Canvas Render Mode): OVERLAY
    // after post-processing, at the output resolution (Screen Space - Overlay); CAMERA in the
    // camera pass, before post, at the render scale (Screen Space - Camera); OVERLAY_ABOVE_LAYERS
    // as OVERLAY, after every scene of the frame has drawn, so over the scene layers added after
    // it (a UI scene's on-screen controls under a pause menu), which its documents also take
    // input before. Stored as ints: append only.
    enum class UIRenderMode {
        OVERLAY,
        CAMERA,
        OVERLAY_ABOVE_LAYERS
    };

    // Resolution of the scene-colour copy sampled by shaders requiring scenecolor.
    enum class SceneColorScale {
        FULL,   // the camera pass's resolution
        HALF    // half of it (cheaper; mobile)
    };

    // Tone mapping curve of the post-processing colour (PostProcessingSettings::tonemap), baked
    // with the exposure and the colour grade into the colour LUT
    enum class TonemapMode : int {
        NONE,       // clamp: today's output
        ACES,       // Narkowicz's ACES fitted curve
        NEUTRAL,    // Khronos PBR Neutral (base colours stay as authored)
        REINHARD,   // c / (1 + c)
        AGX         // AgX approximation (minimal AgX, as Filament and three.js)
    };

    // Grayscale or sepia (PostProcessingSettings::monochromeMode), a colour transform baked
    // into the colour LUT
    enum class MonochromeMode : int {
        GRAYSCALE,
        SEPIA
    };

    // The pattern of the film grain (PostProcessingSettings::filmGrainType): the uber pass's
    // classic per-pixel hash, or one of the film simulation's (S13), held per film frame
    enum class FilmGrainType : int {
        CLASSIC,    // a new hash per pixel and frame (the original grain)
        LENS,       // FidelityFX Lens-derived simplex cells of filmGrainSize pixels
        FILMIC      // a 5x5 lattice of grain particles (desktop / high-end)
    };

    // What Cavity computes (PostProcessingSettings::cavityType, S100): Screen is Blender's
    // "curvature" (thin lines from neighbouring normals), World its "cavity" (a soft bevel from
    // depth samples within a world radius), Both multiplies the two
    enum class CavityType : int {
        SCREEN,
        WORLD,
        BOTH
    };

    // Palette Quantize (S43 R19, PostProcessingSettings::palette*): the ordered dither of the
    // pick between a cell's two palette colours, the distance the table is baked by, and its
    // grid (32^3 cells, or 64^3: slower to bake, for palettes of many close shades)
    enum class PaletteDither : int {
        NONE,
        BAYER2,
        BAYER4,
        BAYER8
    };
    enum class PaletteDistance : int {
        OKLAB,
        RGB
    };
    enum class PalettePrecision : int {
        NORMAL,     // 32^3 cells
        HIGH        // 64^3 cells
    };

    // The frame of the film gate (PostProcessingSettings::filmGateMask): the image's aspect
    // ratio inside the output, black outside it, with a feathered edge
    enum class FilmGateMask : int {
        NONE,
        ROUNDED,         // the output's frame with rounded corners
        ACADEMY_137,     // 1.37:1
        WIDESCREEN_185,  // 1.85:1
        ANAMORPHIC_239   // 2.39:1
    };

    // What the colour of a .cube LUT's input is (PostProcessingSettings::lutInputEncoding).
    // Display encodings apply the LUT to the graded display colour, scene encodings to the
    // exposed linear scene colour before the tone mapping (CubeLut.h)
    enum class LutInputEncoding : int {
        AUTO,                   // proposed from the LUT's title and input range
        SRGB,                   // display: sRGB / Rec. 709
        LINEAR,                 // display with an input range up to 1, else scene-linear
        LOGC3,                  // scene: ARRI LogC3 (EI 800), ARRI Wide Gamut 3
        ACESCCT,                // scene: ACEScct, AP1
        CINEON,                 // scene: Cineon film log, Rec. 709 primaries
        DAVINCI_INTERMEDIATE,   // scene: DaVinci Intermediate, DaVinci Wide Gamut
        GAMMA22                 // display: pow 1/2.2, the engine's own encoding (a strip baked for
                                // the reading before strips followed sRGB)
    };

    // How the vignette falls off (PostProcessingSettings::vignetteFalloff, S94 F19): SMOOTHNESS
    // from vignetteSmoothness (the engine's original maths), RADII smoothstep(vignetteStart,
    // vignetteEnd, r), r the roundness-scaled radius, 1 at the screen edge's midpoint
    enum class VignetteFalloff : int {
        SMOOTHNESS,
        RADII
    };

    // Fast post-processing of the main camera (shader library phase 4). Every effect has an
    // enable flag (or a neutral value: exposure 0, tonemap NONE, render scale 1, MSAA 1) and
    // costs nothing while off; a default-constructed struct draws exactly what the engine drew
    // before it existed. Tiers (docs/superpowers/specs/2026-10-10-shader-library-phase4-design.md):
    // T0 (exposure, tonemap, grade, monochrome, vignette, dither) runs at the end of every mesh,
    // library, sky, points and lines shader (no pass); T1 (FXAA, chromatic aberration, pixelate,
    // CRT, edge detect, film grain, sharpen, render scale) adds one fullscreen pass, the uber
    // pass, which then takes the grade, vignette and dither too; T2 (bloom, blur) adds a small
    // quarter-resolution chain composited by the uber pass. Colours are sRGB (as the colour
    // pickers show them). RenderSystem::getPostProcessingTiers tells what a set turns on.
    struct JASPERENGINE_API PostProcessingSettings {
        // colour (T0): exposure in stops (0 = none), then the tone mapping curve
        float exposure = 0.0f;
        TonemapMode tonemap = TonemapMode::NONE;

        // colour grade after the tone mapping, in this order: white balance (temperature, tint:
        // -1..1, on the linear colour), then on the display-encoded colour contrast around mid
        // grey, lift / gamma / gain per channel (lift adds to the shadows, gain scales, gamma
        // bends the midtones), saturation, and the LUT strip (lutTexture: a project image laid
        // out N*N x N, Unity's layout with green 0 at the bottom row, display colour in and out)
        // mixed in by lutContribution
        bool colorGradingEnabled = false;
        float temperature = 0.0f;
        float tint = 0.0f;
        float contrast = 1.0f;
        float saturation = 1.0f;
        Vector3 lift = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 gamma = Vector3(1.0f, 1.0f, 1.0f);
        Vector3 gain = Vector3(1.0f, 1.0f, 1.0f);
        AssetRef lutTexture;
        float lutContribution = 1.0f;
        // what the LUT's input is (AUTO: a .cube's from its title and input range, a PNG strip's
        // sRGB display colour; any other value holds for both)
        LutInputEncoding lutInputEncoding = LutInputEncoding::AUTO;
        // size of the engine's colour LUT (16 or 32 per side): 16 is lighter on low-end GPUs and
        // bands under strong grades
        int lutSize = 32;
        // an image strip laid out with green 0 at the top row (not Unity's layout): its rows are
        // flipped as the LUT is built (a .cube is unaffected)
        bool lutFlipGreen = false;

        // grayscale / sepia, mixed in by intensity (a colour transform: baked into the LUT, so a
        // T0 effect although it reads like a filter)
        bool monochromeEnabled = false;
        MonochromeMode monochromeMode = MonochromeMode::GRAYSCALE;
        float monochromeIntensity = 1.0f;

        // vignette: darkens (towards vignetteColor) away from the centre. intensity 0..1, the
        // amount at the corners; smoothness 0..1, the falloff width; roundness 0..1, 1 a circle
        // whatever the aspect, 0 follows the screen's shape
        bool vignetteEnabled = false;
        float vignetteIntensity = 0.35f;
        float vignetteSmoothness = 0.5f;
        float vignetteRoundness = 1.0f;
        Vector3 vignetteColor = Vector3(0.0f, 0.0f, 0.0f);
        // the falloff: from smoothness, or between two radii (VignetteFalloff); start and end
        // are radii where 1 is the screen edge's midpoint (end above start)
        VignetteFalloff vignetteFalloff = VignetteFalloff::SMOOTHNESS;
        float vignetteStart = 0.5f;
        float vignetteEnd = 1.2f;

        // +-0.5/255 noise before the 8-bit write, against banding in gradients
        bool ditherEnabled = false;

        // T1 (the uber pass)
        bool fxaaEnabled = false;                   // FXAA 3.11 console quality, luma from green

        bool chromaticAberrationEnabled = false;
        float chromaticAberrationIntensity = 0.5f;  // 0..1, red and blue shift at the screen edge

        bool pixelateEnabled = false;
        float pixelateSize = 4.0f;                  // block size in output pixels

        bool crtEnabled = false;
        float crtScanlines = 0.5f;                  // 0..1 scanline darkening
        float crtMask = 0.3f;                       // 0..1 aperture-grille mask
        float crtCurvature = 0.2f;                  // 0..1 barrel curvature of the screen
        float crtVignette = 0.3f;                   // 0..1 darkening of the tube's edges

        bool edgeDetectEnabled = false;             // Sobel on luma, aspect-correct
        float edgeDetectThreshold = 0.1f;           // 0..1 luma gradient where edges start
        float edgeDetectIntensity = 1.0f;           // 0..1 mix of the edge colour
        Vector3 edgeDetectColor = Vector3(0.0f, 0.0f, 0.0f);

        // Cavity (S100): lightens convex edges (ridges) and darkens creases (valleys) of the opaque
        // 3D scene, like Blender's viewport Cavity; one multiply draw in the colour pass after the
        // opaque queue, reading the scene depth and view-space normals (not a T0-T2 tier).
        // Widths in pixels are at a 1080-pixel-high target and scale with the target's height
        bool cavityEnabled = false;
        CavityType cavityType = CavityType::BOTH;
        float cavityScreenRidge = 1.0f;             // 0..2 brightening of convex edges (lines)
        float cavityScreenValley = 1.0f;            // 0..2 darkening of creases (lines)
        float cavityScreenWidth = 1.0f;             // 1..4 line width, pixels at 1080p
        float cavityWorldRadius = 0.25f;            // 0.01..5 world-space width of the soft bevel
        float cavityWorldRidge = 1.0f;              // 0..2.5 brightening of convex edges (bevel)
        float cavityWorldValley = 1.0f;             // 0..2.5 darkening of creases (bevel)
        int cavityWorldSamples = 8;                 // 4, 8 or 16 depth samples per pixel
        float cavityMaxPixelRadius = 24.0f;         // 0..64 cap of the bevel's on-screen radius, pixels at 1080p (0: none)
        bool cavityDebug = false;                   // shows the cavity factor alone as grey (0.5 neutral)

        bool filmGrainEnabled = false;
        float filmGrainIntensity = 0.2f;            // 0..1
        float filmGrainResponse = 0.8f;             // 0..1, less grain in bright areas
        // the film simulation's grain (S13): LENS and FILMIC are cells of about filmGrainSize
        // pixels, held for a film frame (filmFrameRate, shared with the film damage), and never
        // push a pixel past black or white; FILMIC may be coloured (one grain per channel)
        FilmGrainType filmGrainType = FilmGrainType::CLASSIC;
        float filmGrainSize = 1.5f;                 // 0.25..8 pixels
        bool filmGrainColored = false;
        float filmFrameRate = 24.0f;                // 1..120 film frames per second

        // VHS tape (T1, S13): replaces the scene tap with the tape's colour bleed, warps the
        // lines (wobble, tracking) and adds tape noise, chroma streaks, dropouts and scanlines;
        // FXAA and sharpen do not run with it. Each part 0..2 (1 the tape's own amount),
        // intensity 0..1 mixes the whole, speed 0..4 scales its animation
        bool vhsEnabled = false;
        float vhsIntensity = 1.0f;
        float vhsWobble = 0.5f;
        float vhsTracking = 0.5f;
        float vhsColorBleed = 1.0f;
        float vhsTapeNoise = 0.6f;
        float vhsChromaStreaks = 0.4f;
        float vhsDropouts = 0.3f;
        float vhsScanlines = 0.5f;
        float vhsInterference = 0.0f;
        float vhsGlitches = 0.0f;
        float vhsSpeed = 1.0f;

        // film damage (T1, S13): hairs, scratches and dust (each up to 8 candidates per film
        // frame, 0 none), the gate's weave (0..1 of a projector's) and its mask
        bool filmDamageEnabled = false;
        float filmDamageIntensity = 1.0f;           // 0..4
        float filmHairAmount = 0.1f;
        float filmScratchAmount = 0.25f;
        float filmDustAmount = 2.5f;
        float filmDustSize = 3.0f;                  // 0.5..24 pixels
        float filmGateWeave = 0.3f;
        FilmGateMask filmGateMask = FilmGateMask::NONE;
        float filmGateMaskFeather = 3.0f;           // 0..256 pixels

        bool sharpenEnabled = false;
        float sharpenIntensity = 0.5f;              // 0..1

        // T2: dual-filter bloom from quarter resolution, composited by the uber pass. threshold
        // and knee on the display colour (0..1), intensity, tint, scatter 0..1 (radius). LDR:
        // the scene target is 8-bit, so a full-white surface blooms like a light
        bool bloomEnabled = false;
        float bloomThreshold = 0.8f;
        float bloomKnee = 0.5f;
        float bloomIntensity = 1.0f;
        Vector3 bloomTint = Vector3(1.0f, 1.0f, 1.0f);
        float bloomScatter = 0.7f;

        // T2: the same chain without threshold: a blurred copy of the scene (UI backgrounds of
        // layer scenes drawn after it can sample it), shown on screen by blurIntensity (0 = only
        // the texture, 1 = full screen blur)
        bool blurEnabled = false;
        float blurRadius = 1.0f;
        float blurIntensity = 1.0f;

        // T2 (docs/specs/depth-of-field.md): depth of field, a blur of what lies away from the
        // focus distance (metres from the camera). Sharp within focusRange around it, fully blurred
        // focusFalloff beyond that; radius as blurRadius (0..4: each step doubles the reach). The
        // chain weights each pixel by its own blur, so a sharp object leaves no halo on a blurred
        // background; the near blur stays inside a near object's outline. Reads the scene depth
        bool depthOfFieldEnabled = false;
        float depthOfFieldFocusDistance = 10.0f;    // 0.1..1000 metres
        float depthOfFieldFocusRange = 2.0f;        // 0..1000 metres, fully sharp around the focus
        float depthOfFieldFalloff = 10.0f;          // 0.01..1000 metres from sharp to fully blurred
        float depthOfFieldRadius = 2.0f;            // 0..4 the full blur's size
        bool depthOfFieldNearBlur = true;           // what is nearer than the sharp range blurs too

        // T2 (S13): halation, the red-orange glow film shows around bright highlights.
        // threshold on the display brightness (0..1; bloom's when bloom is on, whose chain it
        // reuses), radius 0..1 mixes the 1/4 and 1/8 levels, tint sRGB. LDR like bloom
        bool halationEnabled = false;
        float halationIntensity = 0.6f;             // 0..2
        float halationThreshold = 0.85f;
        float halationRadius = 0.5f;
        Vector3 halationTint = Vector3(1.0f, 0.25f, 0.08f);

        // resolution of the 3D scene, 0.5..1 of the output, upscaled by the uber pass (UI the main
        // camera draws is part of its image and scales too; a layer scene's HUD stays at the
        // output's resolution)
        float renderScale = 1.0f;
        // multisampling of the main camera's scene target (1, 2 or 4, clamped to what the device
        // has): resolved at the end of the scene pass into the target the effects read; with
        // nothing else offscreen an exported game blits that target to the screen (one pass)
        int msaaSamples = 1;

        // dynamic resolution (S13): in Play and exported games the main camera's render scale
        // moves between dynamicResolutionMinScale and renderScale to hold the target frame
        // rate (0: the display's refresh rate, else 60). Off with fixed resolution; the scale
        // it applies is never written back here
        bool dynamicResolutionEnabled = false;
        float dynamicResolutionMinScale = 0.6f;     // 0.5..1
        int dynamicResolutionTargetFps = 0;         // 0..240

        // Palette Quantize (S43 R19-R21): the frame forced onto a palette in the uber pass, after
        // the grade, edges and vignette and before the display emulations (CRT, film, grain);
        // the dither is per art pixel (the source texel, or the pixelate block)
        bool paletteEnabled = false;
        AssetRef palette;                           // a .palette asset
        PaletteDither paletteDither = PaletteDither::BAYER4;
        float paletteDitherStrength = 1.0f;         // 0..1
        PaletteDistance paletteDistance = PaletteDistance::OKLAB;
        PalettePrecision palettePrecision = PalettePrecision::NORMAL;

        // Glitch (S48 R18): digital corruption in bursts, in the uber pass: torn rows shifted
        // sideways, an RGB split and interlaced rows, all in source texels (art pixels with a
        // Pixel Perfect Camera). The schedule is a pure function of floor(time * glitchFps) and
        // the seed. glitchEnabled alone compiles the variant: at intensity 0 only scripted
        // bursts (PixelFX.glitch) show
        bool glitchEnabled = false;
        float glitchIntensity = 1.0f;               // 0..1
        float glitchRgbSplit = 2.0f;                // source texels 0..8
        int glitchTears = 3;                        // rows torn per burst frame 0..8
        float glitchTearShift = 8.0f;               // source texels 0..32
        float glitchInterlace = 0.3f;               // chance per burst frame 0..1
        float glitchBurstRate = 0.5f;               // bursts per second 0..8 (0: continuous at the intensity)
        float glitchBurstLength = 0.25f;            // seconds 0.05..1
        float glitchFps = 30.0f;                    // the corruption's frame rate 1..60
        int glitchSeed = 0;                         // 0..65535

        bool operator==(const PostProcessingSettings& o) const;
        bool operator!=(const PostProcessingSettings& o) const { return !(*this == o); }

        // the field table (name, type, accessor) every consumer iterates: serialization,
        // exported scene code, the editor's Catalog paths (post_processing.<snake name>) and MCP
        enum class FieldType { Bool, Int, Float, Vector3, Enum, String, Asset };
        struct Field {
            const char* name;       // camelCase, the member and YAML key
            const char* snakeName;  // snake_case, the Catalog path after "post_processing."
            FieldType type;
            void* (*ref)(PostProcessingSettings& settings);
            const char* const* enumNames;   // Enum: lower-case value names, null-terminated
            const char* enumType;           // Enum: the C++ type (TonemapMode)
            const char* const* enumValues;  // Enum: the C++ value names (NONE, ACES...)
            float minValue;                 // Int / Float: the valid range
            float maxValue;
            const char* help;
        };
        static const std::vector<Field>& getFields();
        static const Field* findField(const std::string& name); // camelCase or snake_case
        const void* getFieldRef(const Field& field) const { return field.ref(const_cast<PostProcessingSettings&>(*this)); }
        // clamps the Int / Float fields to their ranges (lutSize to 16 or 32, msaaSamples to 1, 2, 4)
        void clamp();
    };

    // One user post-process pass (tier T3 of phase 4): a fullscreen shader run after the scene
    // colour (and SSR), before the engine's uber pass. It reads the previous pass's colour
    // (u_sceneColorTexture), and may declare u_originalSceneTexture (the scene before the chain),
    // u_depthTexture, u_gbufferTexture, u_ssaoTexture and its own textures. Uniforms are keyed by
    // the name reflected from the shader's u_fs_postParams block, so a renamed or removed member
    // just drops and an unset one takes the manifest's default (zero without one).
    struct JASPERENGINE_API PostProcessPass {
        // a project fork base path, "library:<name>" (a library post-process shader,
        // @shader postprocess), or empty: the built-in passthrough
        ShaderRef shader;
        bool enabled = true;
        ShaderUniformValues uniforms;
        // the shader's textures by uniform (its manifest's @texture, or any it declares when it
        // has no manifest); one it declares and has none of binds the manifest default (white)
        std::vector<std::pair<std::string, Texture>> textures;
        // u_fs_postParams members that follow a global shader value (Shader.setGlobal*):
        // member -> global name, over uniforms and the manifest default
        ShaderGlobalBindings shaderGlobalBindings;
        // the pass's output resolution, a fraction of the chain's (0.1..1): the next pass (or a
        // copy to the destination, after the last) samples it bilinearly
        float scale = 1.0f;

        // applied by Scene::setPostProcessPasses (Scene::setPostProcessUniform edits a live pass)
        void setUniform(const std::string& name, const Vector4& value) { ShaderUniforms::set(uniforms, name, value); }
        void setUniform(const std::string& name, const Vector3& value) { setUniform(name, Vector4(value.x, value.y, value.z, 0.0f)); }
        void setUniform(const std::string& name, const Vector2& value) { setUniform(name, Vector4(value.x, value.y, 0.0f, 0.0f)); }
        void setUniform(const std::string& name, float value) { setUniform(name, Vector4(value, 0.0f, 0.0f, 0.0f)); }
        Vector4 getUniform(const std::string& name) const { return ShaderUniforms::get(uniforms, name); }
        bool removeUniform(const std::string& name) { return ShaderUniforms::remove(uniforms, name); }
        // a texture by uniform from a project image path (empty: removed, the default binds)
        bool setTexture(const std::string& uniform, const std::string& path);
        std::string getTexture(const std::string& uniform) const;
        // the scale as the engine applies it (0.1..1)
        float getAppliedScale() const { return scale < 0.1f ? 0.1f : (scale > 1.0f ? 1.0f : scale); }
    };

    // Plain-data scene configuration whose member initializers are the engine's factory
    // defaults. This is the single source of truth for scene-setting defaults: Scene embeds
    // one and delegates its getters/setters to it (keeping side effects and color-space
    // conversions in Scene), and the editor reads a default-constructed SceneSettings to show
    // and reset "default" values without building a full Scene (which owns a physics runtime).
    struct SceneSettings {
        Vector4 backgroundColor = Vector4(0.0, 0.0, 0.0, 1.0); // sRGB
        ShadowQuality shadowQuality = ShadowQuality::AUTO;
        // directional shadows end this far from the camera (metres; 0: the quality tier's), fading
        // to lit over its last shadowFadeFraction; cascades blend into each other over a band
        // before each split (dithered on the Low tier) unless shadowCascadeBlend is off
        float shadowDistance = 0.0f;
        float shadowFadeFraction = 0.1f;
        bool shadowCascadeBlend = true;

        // off builds no levels at all; a detail level is drawn once its error projects below this many pixels
        bool meshLodEnabled = true;
        float meshLodThreshold = 1.0f;
        // level changes cross-fade with a dither over this many seconds (spec S54 R6); off builds
        // and ships no fade shader
        bool meshLodCrossFade = true;
        float meshLodCrossFadeDuration = 0.5f;

        // depth-only pass before the opaque draws; pays off with heavy overdraw
        bool depthPrepassEnabled = false;

        // resolution of the scene-colour copy that shaders requiring scenecolor sample (shader
        // library phase 3): FULL = the camera pass's resolution, HALF = half of it (default; mobile)
        SceneColorScale sceneColorScale = SceneColorScale::HALF;

        // the screen HTML UI documents (S92): where they composite, and their target's MSAA samples
        // (0: the project's htmlUiMsaaSamples, else 1, 2, 4 or 8)
        UIRenderMode htmlUiRenderMode = UIRenderMode::OVERLAY;
        int htmlUiMsaaSamples = 0;

        // Planar reflections (RenderSystem's water reflection passes, one per water height and
        // viewing camera): their resolution, the layers they draw (with the viewer's culling
        // mask), whether they sample the viewer's shadow maps, their far clip (0: the viewer's),
        // how far above the water's rest level they start (Unity's Clip Plane Offset), and the
        // most heights reflected per camera (the others show the environment)
        PlanarReflectionResolution planarReflectionResolution = PlanarReflectionResolution::HALF;
        uint32_t planarReflectionLayers = 0xFFFFFFFFu;
        bool planarReflectionShadows = true;
        float planarReflectionFarClip = 0.0f;
        float planarReflectionClipOffset = 0.05f;
        int maxPlanarReflections = 2;

        // the wake map of Water Wakes (one per scene, around the main camera): its resolution, the
        // metres it spans and the seconds a wake takes to fade (an eighth of its foam left)
        WaterWakeResolution waterWakeResolution = WaterWakeResolution::AUTO;
        float waterWakeArea = 64.0f;
        float waterWakeFade = 8.0f;

        LightState lightState = LightState::AUTO;
        Vector3 globalIllumColor = Vector3(1.0, 1.0, 1.0);    // stored linear
        // as set (sRGB): what is read back and saved, so a load and save keep its digits
        Vector3 globalIllumColorSRGB = Vector3(1.0, 1.0, 1.0);
        float globalIllumIntensity = 0.1f;
        // a scene file without the key keeps COLOR (as it was drawn); the gradient's colours are
        // used as they are, as Unity's (its Intensity Multiplier is the Skybox source's), stored
        // linear (Color::sRGBToLinear, gamma 2.2, so the Inspector shows Unity's defaults)
        AmbientMode ambientMode = AmbientMode::COLOR;
        Vector3 ambientSkyColor = Vector3(0.0328759f, 0.0384727f, 0.0511221f);       // sRGB (54, 58, 66)
        Vector3 ambientEquatorColor = Vector3(0.0083731f, 0.0103978f, 0.0118813f);   // sRGB (29, 32, 34)
        Vector3 ambientGroundColor = Vector3(0.0012017f, 0.0009924f, 0.0006382f);    // sRGB (12, 11, 9)

        // Baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md R83): the scene's
        // .lightbake (empty: none) and the settings its next bake runs with. Every key is
        // optional in a scene file and omitted at its default.
        AssetRef bakedLighting;
        float bakeTexelsPerMeter = 32.0f;   // 1..256
        int bakeMaxAtlasSize = 2048;        // 512, 1024, 2048 or 4096
        int bakeMaskChannels = 8;           // 4, 8, 12 or 16: Mixed lights that may overlap at a texel
        int bakeBounceChannels = 4;         // 0, 4 or 8: bounce lights that may overlap at a texel
        int bakeBounceSamples = 32;         // 16..256
        int bakeDepthTileSize = 64;         // 32, 64 or 128
        // docs/specs/baked-probes-and-indirect.md R1, R10, R23: Baked Indirect, Light Probes and the
        // Baked Reflection Probes' passes, editor data like the rest (a player never bakes)
        bool bakeIndirect = false;
        int bakeIndirectBounces = 2;        // 0..4
        int bakeSkySamples = 128;           // 16..1024
        float bakeIndirectResolution = 4.0f;    // 0.5..32 gather points a metre
        int bakeLightProbes = 0;            // LightProbeBakeMode: 0 off, 1 groups, 2 auto
        float bakeProbeSpacing = 2.0f;      // 0.5..16 m
        int bakeMaxProbes = 2048;           // 64..16384
        int bakeReflectionBounces = 1;      // 1..3

        // lights evaluated per object (1..16); the rest of the lights reaching it are folded
        // into its spherical-harmonics ambient
        int maxLightsPerObject = 8;

        // new scenes shade at HIGH; a scene file without the key is STANDARD (as it was drawn)
        LitQuality litQuality = LitQuality::HIGH;
        // Capsule shadows (spec S57 R2): the main directional light's soft occlusion by the
        // capsules of the Capsule Shadow Casters nearest the camera (at most 4), on every lit
        // receiver; intensity scales it, softness widens the penumbra per metre along the light
        bool capsuleShadowsEnabled = false;
        float capsuleShadowIntensity = 1.0f;
        float capsuleShadowSoftness = 0.25f;

        // the camera exposure lights authored in physical units (lux, candela, lumen) are drawn
        // at (util/LightPhotometry.h): Sunny 15, Overcast 12, Interior 7, Night 2. Lights in
        // engine units ignore it.
        float physicalLightEV100 = 15.0f;

        // default 1.0 keeps 2D scenes visually unchanged until the user dims it
        Vector3 ambientLight2DColor = Vector3(1.0, 1.0, 1.0); // stored linear
        float ambientLight2DIntensity = 1.0f;
        // Light Steps (S78 R1, R2): each Light 2D's light quantized into this many bands, 0..16;
        // 0 is off (smooth light, the variants of before)
        int light2DSteps = 0;
        // a tinting Ambient Light 2D multiplies the unlit 2D-lit materials of a scene without a
        // Light 2D too (S78 R6); new scenes have it on, a scene file without the key (and a cooked
        // record before 1.8) is off, as it was drawn before S78
        bool ambientLight2DWithoutLights = true;
        ShadowQuality shadow2DQuality = ShadowQuality::LOW;

        bool ssaoEnabled = false;
        float ssaoRadius = 0.5f;
        float ssaoIntensity = 1.0f;
        float ssaoBias = 0.025f;   // Classic only
        SSAOMethod ssaoMethod = SSAOMethod::CLASSIC;
        SSAOCombine ssaoCombine = SSAOCombine::MULTIPLY;
        // CORTAO options stay authored when switching to Classic or disabling AO.
        SSAOQuality ssaoQuality = SSAOQuality::MEDIUM;
        bool ssaoBentNormals = false;
        bool ssaoTemporal = false;
        bool ssaoHalfResolution = false;
        bool ssaoDepthPyramid = false;
        bool ssaoDebug = false;   // preview only, never saved

        bool ssrEnabled = false;
        float ssrMaxDistance = 8.0f;   // max ray length in view-space units
        float ssrThickness = 0.5f;     // depth-compare tolerance (view-space units)
        int ssrMaxSteps = 48;          // linear march sample count
        float ssrIntensity = 1.0f;     // reflection strength multiplier
        float ssrBlur = 0.0f;          // glossy blur amount [0..1] (0 = sharp/mirror)
        int ssrDebugMode = 0;          // 0=off,1=reflection,2=normal,3=roughness,4=metallic,5=albedo,6=environment specular,7=reflection source,8=occlusion

        // Initial physics gravity. The live value is owned by PhysicsSystem (it must be pushed
        // to the Box2D/Jolt worlds on change); this is the default it initializes from.
        Vector2 gravity2D = Vector2(0.0f, -9.81f);
        Vector3 gravity3D = Vector3(0.0f, -9.81f, 0.0f);
        // bodies drawn between their last two fixed steps (owned by PhysicsSystem as gravity)
        bool physicsInterpolation = true;
        // Box2D sub-steps of each fixed step, 1..16 (more: stiffer joint chains and stacks)
        int physics2DSubSteps = 4;
        // the fixed step (seconds) while this is the main scene; 0 = Project Settings > Time's
        // (a load applies it: Engine::applySceneUpdateTime)
        float fixedTimestep = 0.0f;
        // the 2D world's units, rotation cap and tuning and the 3D solver (owned by PhysicsSystem
        // as gravity; saved as flat keys, physicsWorldSettingFields)
        ScenePhysics2DSettings physics2DWorld;
        ScenePhysics3DSettings physics3DWorld;

        // fixed game resolution: when enabled and this scene is the Engine main scene, the main
        // camera renders into an offscreen framebuffer of this size, upscaled to the view rect
        // by RenderSystem
        bool fixedResolutionEnabled = false;
        unsigned int fixedResolutionWidth = 640;
        unsigned int fixedResolutionHeight = 360;
        TextureFilter fixedResolutionFilter = TextureFilter::NEAREST;

        // the UI's own space (Canvas Scaler): the project default (Engine::setDefaultCanvasScaler)
        // unless this scene overrides it
        bool canvasScalerUseProjectDefault = true;
        CanvasScalerSettings canvasScaler;

        // scene-wide custom shaders, used when a component's customShader is empty
        // (project-relative base or "a.vert|b.frag"; empty = engine built-in)
        ShaderRef defaultMeshShader;
        ShaderRef defaultUIShader;
        ShaderRef defaultSkyShader;
        ShaderRef defaultPointsShader;
        ShaderRef defaultLinesShader;

        // property values of the default shaders, inherited by the components (and mesh
        // materials) that use them, under their own values (ShaderUniforms::resolve)
        ShaderUniformValues defaultMeshShaderUniforms;
        ShaderUniformValues defaultUIShaderUniforms;
        ShaderUniformValues defaultSkyShaderUniforms;
        ShaderUniformValues defaultPointsShaderUniforms;
        ShaderUniformValues defaultLinesShaderUniforms;

        // ordered user post-process chain (main camera only), applied after SSR
        std::vector<PostProcessPass> postProcess;

        // the engine's fast post-processing (main camera only; phase 4)
        PostProcessingSettings postProcessing;
    };

}

#endif //SCENESETTINGS_H
