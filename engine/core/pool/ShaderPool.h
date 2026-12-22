// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SHADERPOOL_H
#define SHADERPOOL_H

#include "terrain/TerrainQuality.h"
#include "Engine.h"
#include "render/ShaderRender.h"
#include "shader/ShaderBuildTypes.h"
#include <map>
#include <memory>
#include <functional>
#include <utility>
#include <vector>

namespace jasperengine{

    typedef std::map<ShaderKey, std::shared_ptr<ShaderRender>> shaders_t;

    using ShaderBuilderFn = std::function<ShaderBuildResult(ShaderKey)>;
    // how many variants the builder is still building (off the main thread)
    using ShaderBuildsPendingFn = std::function<size_t()>;

    // the exclusive variants of ShaderType::HTMLUI_POST, in property-bit order
    // YUV: <video> frames (phase 6), appended
    enum class HtmlUIPostVariant { PASSTHROUGH, COLOR_MATRIX, BLEND_MASK, DROP_SHADOW, BLUR, UNPREMULTIPLY, YUV, BLEND_MODE };
    static const int HTMLUI_POST_VARIANT_COUNT = 8;

    // what a particle system draw needs of its variant (ShaderType::PARTICLES)
    struct ParticlesShaderFlags {
        bool texture = false;        // HAS_TEXTURE: the sprite sheet
        bool mesh = false;           // PARTICLE_MESH: mesh particles (the mesh's vertices, a rotation per instance)
        bool trail = false;          // PARTICLE_TRAIL: trail and ribbon strips
        bool stretch = false;        // STRETCH: stretched billboards
        bool frameBlend = false;     // FRAME_BLEND: the next sprite frame blended in
        bool lit = false;            // LIT: per-vertex lighting
        bool sixWay = false;         // SIXWAY: six-way smoke lighting
        bool customData = false;     // CUSTOM_DATA: the Custom Data stream
        bool receiveShadows = false; // RECEIVE_SHADOWS: the main light's shadow
        bool fog = false;            // HAS_FOG: the scene fog
        // S49: the Pixel Art module or Render Mode Pixel (PARTICLE_PIXEL: the grid, the shapes,
        // the dither); Analytic simulation (PARTICLE_ANALYTIC: each particle from its slot)
        bool pixel = false;
        bool analytic = false;
        // PARTICLE_ALPHA_CLIP: a blended system that writes depth discards its nearly transparent
        // fragments, so the corners of its quads hide nothing behind them
        bool alphaClip = false;
        // PARTICLE_PATH: an Analytic effect with a Path shape or Follow Path reads the bound path
        // from its second block (docs/specs/VFX-visual-effects.md R11, D5)
        bool path = false;
    };

    class JASPERENGINE_API ShaderPool{
    private:
        static shaders_t& getMap();

        static ShaderBuilderFn shaderBuilderFn;
        static ShaderBuildsPendingFn shaderBuildsPendingFn;

        static std::string getShaderName(const std::string& shaderStr);

        static void addMissingShader(const std::string& shaderStr);

        // Loads the variant from what the build ships: the embedded headers, then the
        // shader directory
        static bool loadPrecompiledShader(ShaderKey shaderKey, const std::string& shaderStr, ShaderData& shaderData);

    public:
        // ShaderKey (shader/ShaderBuildTypes.h): the ShaderType, a 64-bit properties
        // bitfield and the customShaderId (0 = built-in)
        static ShaderKey getShaderKey(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        // A key in the packed uint64 layout files and tools stored before the properties
        // were widened to 64 bits (customId << 48 | ShaderType << 32 | 32 property bits)
        static ShaderKey unpackLegacyKey(uint64_t packed);
        // The key as text, for tools: the legacy packed hex ("0x10000001f", no leading
        // zeros) while the properties fit in 32 bits, so a key reads as it always did;
        // else "0x" and 24 hex digits, customId (4), type (4) and properties (16).
        // parseShaderKeyText reads both (and a decimal packed key).
        static std::string getShaderKeyText(ShaderKey key);
        static bool parseShaderKeyText(const std::string& text, ShaderKey& key);

        // A build without the runtime compiler (or with it off) that lacks a variant draws
        // with the nearest one it ships (a warning names both); none: reported missing
        static std::shared_ptr<ShaderRender> get(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        // The variants a missing one falls back to, nearest first: its optional features (SSAO,
        // fog, 2D shadows, shadows, mirror, IBL, normal map, tangents, UV sets; depth: alpha
        // mask, texture; G-buffer: metallic-roughness, base colour texture) given up, the
        // fewest first. Never a bit that changes a uniform block the draw uploads by its key.
        static std::vector<uint64_t> getFallbackProperties(ShaderType shaderType, uint64_t properties);
        static void remove(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);

        // True when the last get() attempt failed, either building the source or creating
        // the backend resource, or (a game without the editor's builder) the build does not
        // have the precompiled shader. The pool stops re-invoking the (expensive, error-spamming)
        // builder until the failure is cleared by remove()/destroyCustomShaders().
        static bool isShaderBuildFailed(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        // True when the key draws with another variant's program because the build lacks it
        // (getFallbackProperties: the "is not in this build" warning said it)
        static bool isBuildStandIn(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);

        // ---- Warm-up (Unity: ShaderVariantCollection.WarmUp, Shader.WarmupAllShaders) ----
        // A variant is ready once its GPU program exists. Asking for one that is not
        // starts what it takes: loading it from the build, or compiling it at runtime
        // (in the background, see RuntimeShaderCompiler). Call again (once a frame, say)
        // until it reports ready; nothing that draws with it waits for it.

        // Requests the variant; true once it is ready
        static bool warmUp(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        static bool warmUp(ShaderKey shaderKey);
        // Ready, without requesting it
        static bool isShaderReady(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        // NotStarted (never requested), Loading, Finished (ready) or Failed (not in the
        // build and not compilable, or it failed to compile or to create)
        static ResourceLoadState getShaderState(ShaderKey shaderKey);
        // Requests every built-in variant the build ships precompiled and every one a
        // previous run compiled into the runtime shader cache; how many are not ready yet
        static size_t warmUpAllShaders();
        // built-in variants the build ships precompiled for this backend
        static std::vector<ShaderKey> getPrecompiledShaderKeys();
        // The key of the variant whose GPU program has this backend handle id (the warm-up's
        // recording, spec S32); false when none has it
        static bool findKeyOfHandle(uint32_t handleId, ShaderKey& key);
        // A file the build embeds next to its shaders in the shader headers (the warm-up list,
        // "warmup"); empty when the build embeds none of that name
        static std::string getEmbeddedData(const std::string& name);

        // variants being compiled at runtime, or whose GPU program is being created (spec S32)
        static size_t getPendingShaderCount();
        // pipelines being created (spec S32: off the render thread on Vulkan and Metal)
        static size_t getPendingPipelineCount();
        // no shader, pipeline or GL warm draw is being created
        static bool isGpuCreationIdle();
        // Shaders created in the current creation run, which starts when a shader or pipeline
        // is pending and ends when none is (the last run's once idle; 0 before any). A loading
        // screen's bar is getCreatedShaderCount() / getShaderCreationTotal()
        static size_t getCreatedShaderCount();
        // The current run's created shaders plus those pending now: it grows while scenes still
        // ask for variants
        static size_t getShaderCreationTotal();
        // a creation run is in progress
        static bool isShaderCreationRunning();
        // Shaders this run loaded from the compiled-shader cache instead of compiling them (Project
        // Settings > Graphics > Shader Creation > Cache Compiled Shaders); 0 with it off
        static size_t getCachedShaderCount();
        // Removes the compiled-shader cache's entries of this device: the next launch compiles
        // every shader again (and caches it anew)
        static void clearShaderCache();
        // once a frame (Engine::updateGpuCreation): the run's counts, and its progress logged
        // when it is slow (render/ShaderCreationProgress.h)
        static void updateCreationProgress(double nowSeconds);
        // nothing a draw waits for is being made: no variant compiling at runtime or building in
        // the shader builder, and the GPU creation idle. What a screenshot waits for (spec S32: a
        // captured frame never shows a stand-in)
        static bool isCreationIdle();
        // variants the shader builder (the editor's) is still building
        static size_t getBuilderPendingCount();

        // ---- Runtime compilation of variants the build lacks (RuntimeShaderCompiler) ----
        // The build carries the compiler (export setting "Runtime shader compilation")
        static bool isRuntimeCompilationSupported();
        // On by default where supported; off, a missing variant is reported and skipped
        static void setRuntimeCompilationEnabled(bool enabled);
        static bool isRuntimeCompilationEnabled();
        // Compile on a worker thread (default; not on the web) or on the main thread,
        // one variant a frame: a hitch instead of the object showing up late
        static void setAsyncCompilation(bool async);
        static bool isAsyncCompilation();

        // "type[:Prop,Prop...]" or "type:<mask>", as in Build Settings and the editor's
        // shaders command ("mesh:Ult,Vc4", "depth:Ski", "mesh:0x41"). A custom shader is
        // given apart (customShader: its project-relative base path, "" for built-in).
        // UI effects (phase 5) name their effect: "uieffect/<name>[:Flt]" (a built-in effect of
        // the engine library, else a project effect the effect registry knows)
        static bool parseShaderSpec(const std::string& spec, ShaderKey& shaderKey, std::string* error = nullptr, const std::string& customShader = "");
        // parseShaderSpec, plus "uieffect/all": every effect of the engine library, a paint
        // effect in both forms, a filter (or internal) effect in the filter form
        static bool expandShaderSpec(const std::string& spec, std::vector<ShaderKey>& shaderKeys, std::string* error = nullptr);
        // a built-in getShaderStr() back into its key (UI effects: library effects, and project
        // effects through the custom shader name resolver)
        static bool parseShaderStr(const std::string& shaderStr, ShaderKey& shaderKey);
        // a UI effect's "<basename>[_<properties>]" (the part of its shader string after
        // "uieffect_") into its custom shader and properties (Flt, Stp, Sct); false when the
        // basename names no effect
        static bool splitUiEffectShaderStr(const std::string& basenameAndProperties, std::string& customShader, uint64_t& properties);

        static std::string getShaderStr(ShaderType shaderType, uint64_t properties, uint16_t customId = 0);
        static std::string getShaderTypeName(ShaderType shaderType, bool lowerCase = false);
        static bool parseShaderTypeToken(const std::string& typeToken, ShaderType& shaderType);
        static int getShaderPropertyCount(ShaderType shaderType);
        // the variant bit of the post-processing colour (USE_POST_COLOR, includes/post_color.glsl:
        // phase 4's in-shader tier) of a shader type, 0 for a type that never applies it (depth,
        // effects); UI's is a Text Mesh's alone (S107 R14)
        static uint64_t getPostColorProperty(ShaderType shaderType);
        // UI 'Wld': a Text Mesh's scene fog (HAS_FOG with HAS_HEIGHT_FOG, S107 R14)
        static uint64_t getUIWorldFogProperty();
        // 'Pxs': the pixel-snapped vertex stage of MESH, DEPTH, UI and PARTICLES (S41); 0 for the others
        static uint64_t getPixelSnapProperty(ShaderType shaderType);
        // the G-buffer's HAS_VOXEL ('Vox', T6 R49): Lit defines reach only colour shaders
        static uint64_t getGBufferVoxelProperty();
        // GBUFFER 'Trt': its UVs through the submesh's texture rect (a sprite frame, the material's
        // Tiling and Offset), as the colour pass reads its maps
        static uint64_t getGBufferTextureRectProperty();
        // GBUFFER 'Vao': SSR uses the same vertex colour occlusion as Lit
        static uint64_t getGBufferVertexOcclusionProperty();
        // S52's pixel-art batching inputs (after 'Pxs'): MESH 'Sfx' (the FX slots, a_spriteFx /
        // i_spriteFx), 'Sfr' (the frame rect, a_frameRect), 'Spv' (the snap pivot, a_snapPivot;
        // DEPTH too); 0 for a type without it
        enum class SpriteBatchInput { FX, FRAME_RECT, SNAP_PIVOT };
        static uint64_t getSpriteBatchProperty(ShaderType shaderType, SpriteBatchInput input);
        // 'Tcl': a Tilemap Layer's tiles clamp their UVs half a texel inside their frame (S50 R35)
        static uint64_t getTileClampProperty();
        // the mesh variant bit of the High and Ultra shadow filters (USE_SHADOWS_HQ: the Vogel
        // disk, PCSS and the raw-depth view of the atlas; docs/rendering/shadows.md), set on a
        // variant that receives shadows when the shadow tier is High or above (MESH bit 33)
        static uint64_t getShadowsHQProperty();
        // the variant bit of a Vertex Animation (includes/vat.glsl; HAS_VAT, with `bones`
        // HAS_VAT_BONES) of MESH, DEPTH and GBUFFER, 0 for another type; getVatProperties: both
        static uint64_t getVatProperty(ShaderType shaderType, bool bones);
        // MESH's LOD cross-fade bit ('Lfd', spec S54): the dithered variant of fading draws
        static uint64_t getLodFadeProperty();
        // MESH's Vertex Color Draw Mode bits (V1 R102: 'Vcv', 'Vcs', 'Vk1', 'Vk2'): the editor's
        // view variant of a mesh's shader, its raw vertex colour (channel: 0 RGB, 1-4 R, G, B, A),
        // and their mask
        static uint64_t getVertexColorViewProperties(int channel);
        static uint64_t getVertexColorViewMask();
        // MESH's material channel Draw Mode bits (scene-rendering-controls R29, D8): bit 63 ('Mcv')
        // the view, the channel (0 Unlit .. 8 Validate Albedo, materialChannelOf) in bits 56-59,
        // which the Vertex Color view's are not while 63 is set; the mask of all five, and the
        // channel of a key with the view (-1 without)
        static uint64_t getMaterialChannelViewProperties(int channel);
        static uint64_t getMaterialChannelViewMask();
        static int getMaterialChannel(uint64_t properties);
        // MESH's baked lighting bits (S105 R57): the 2-bit field at bits 60-61 ('Bk1', 'Bk2': 0
        // none, 1 depth tiles, 2 the shadow masks of a baked receiver, 3 the masks and bounce
        // light) and bit 62 ('Lpt') for light patterns; their mask.
        enum class BakedLighting { NONE, DEPTH_TILES, MASKS, MASKS_AND_BOUNCE };
        static uint64_t getBakedLightingProperty(BakedLighting field);
        static BakedLighting getBakedLighting(uint64_t properties);
        static uint64_t getLightPatternsProperty();
        static uint64_t getBakedLightingMask();
        static uint64_t getVatProperties(ShaderType shaderType);
        // the variant bit of automatic GPU instancing (HAS_AUTO_INSTANCING: the object block per
        // instance, spec S55) of MESH and DEPTH, 0 for another type
        static uint64_t getAutoInstancingProperty(ShaderType shaderType);
        // MESH's Water Excluder and Water Wake bits ('Wex' USE_WATER_EXCLUSION, 'Wwk'
        // USE_WATER_WAKE): a shader requiring waterexclusion / waterwake, in a scene with such
        // components (includes/water_interaction.glsl)
        static uint64_t getWaterExclusionProperty();
        static uint64_t getWaterWakeProperty();
        // S57's MESH bits: 'Til' (Light Mode Tiled), 'Cap' (capsule shadows), 'Cts' (contact
        // shadows) and 'Oit' (an alpha-blended submesh's OIT accumulation render)
        enum class LightingFeature { TILED_LIGHTS, CAPSULE_SHADOWS, CONTACT_SHADOWS, OIT };
        static uint64_t getLightingProperty(LightingFeature feature);
        // MESH's 'Dlo': the built-in Lit of a scene whose lights are all directional
        // (DIRECTIONAL_LIGHTS_ONLY: no point or spot path, spot mask or point shadow resources)
        static uint64_t getDirectionalOnlyProperty();
        // MESH's 'Lst': the scene's Light Steps on a 2D-lit variant (LIGHT2D_STEPS, S78 R3; the
        // count is u_fs_lighting2d's atlasInfo.z)
        static uint64_t getLight2DStepsProperty();
        // the variant bit of a terrain's holes (T3 R20: TERRAIN_HOLES) of MESH, DEPTH and GBUFFER, 0 for
        // another type. Never in getFallbackProperties: a dropped hole would draw over the hole.
        static uint64_t getTerrainHolesProperty(ShaderType shaderType);
        // the variant bit of a Terrain World (T4 R58: HAS_TERRAIN_WORLD, 'Twd') of MESH, DEPTH and GBUFFER,
        // 0 for another type. It widens u_vs_terrainParams, so no fallback drops it.
        static uint64_t getTerrainWorldProperty(ShaderType shaderType);
        // DEPTH's 'Cvn' (S100 R2, DEPTH_NORMALS): the program also writes the view-space normal into
        // a second attachment (includes/depth_normals.glsl). Never in getFallbackProperties: the
        // pipelines of a depth pre-pass with normals take two attachments
        static uint64_t getDepthNormalsProperty();
        // CAVITY's terms (S100): 'Scr' Screen, 'Wld' World, both for Both
        static uint64_t getCavityProperties(bool screen, bool world);
        // the GBUFFER bits of a terrain's tier and of its twelve layers (T3 D2: Lit defines do not reach
        // a G-buffer); High has no bit, so its keys stay
        static uint64_t getTerrainTierProperty(terraincore::TerrainQuality quality);
        static uint64_t getTerrainExtendedProperty();
        static std::string getShaderPropertyName(ShaderType shaderType, int bit, bool shortName = true);
        static ShaderType getShaderTypeFromKey(ShaderKey key);
        static uint64_t getPropertiesFromKey(ShaderKey key);
        static uint16_t getCustomIdFromKey(ShaderKey key);

        // Key used to validate a serialized .sdat/header blob. The customShaderId is a
        // session-local registry value (assigned in registration order) and is NOT
        // stable between the editor that exported the shader and the standalone runtime
        // that loads it. The unique filename already identifies the forked source, so
        // the on-disk validation key drops customId and keeps only type+properties.
        static ShaderKey getStorageKey(ShaderKey key);

        // Bitmask of the property positions that currently map to a real variant for
        // this shader type (derived from getShaderPropertyName, so retired/reserved
        // bits like MESH bit 5 are excluded). Used to normalize keys. A new property is
        // a case in getShaderPropertyName and a getShaderPropertyCount that covers it
        // (up to SHADER_PROPERTY_BITS); bits 32..63 work like the others.
        static uint64_t getValidPropertyMask(ShaderType shaderType);

        // Strips property bits that no longer map to a variant (retired features,
        // bits beyond the current count). Keeps type + customId. Persisted keys from
        // older editor versions collapse onto their current equivalent, so stale
        // variants stop being exported and looked up.
        static ShaderKey normalizeKey(ShaderKey key);

        // Custom (user-forked) shader registry. Interns a project-relative base path
        // (e.g. "shaders/myMesh", no extension) and returns a stable session id used
        // in the ShaderKey; an empty path returns 0 (built-in). The derived (sanitized)
        // basename is what makes editor build, disk cache, export and shipping-runtime
        // .sdat filenames line up. Thread-safe (ShaderBuilder runs on a thread pool).
        static uint16_t registerCustomShader(const std::string& baseName);
        static std::string getCustomShaderName(uint16_t customId);     // project-relative base, "" if none
        static std::string getCustomShaderBasename(uint16_t customId); // filesystem-safe token, "" if none
        // A custom name starting with '@' is a library id: its sources are in the engine
        // library, not in the project ("@effects/<name>", the UI effects of phase 5; basename
        // fx_<name>, '-' as '_'). Its variants are built-ins for caching, export and reload.
        static bool isLibraryCustomShader(uint16_t customId);
        // Project custom shaders whose basename cannot be mapped back by itself (a UI effect's
        // .frag): the effect registry resolves them (parseShaderStr, getPrecompiledShaderKeys)
        static void setCustomShaderNameResolver(std::function<std::string(const std::string& basename)> resolver);
        // the custom name of a UI effect named in a spec ("uieffect/<name>"), set by the effect
        // registry; "" when unknown (the library's own effects resolve without it)
        static void setUiEffectResolver(std::function<std::string(const std::string& effectName)> resolver);
        // the custom name a basename stands for ("" when unknown)
        static std::string resolveCustomShaderBasename(const std::string& basename);
        // "@effects/<name>" or a project effect's .frag for a UI effect name ("" when unknown)
        static std::string resolveUiEffect(const std::string& effectName);
        // the effect name of a UI effect's custom name (a project .frag: its stem)
        static std::string getUiEffectName(const std::string& customShader);
        // Bumped when the shaders are reset (clear, clearUnused) or the custom shader registry too
        // (clearCustomShaders): what holds a shader or a custom id resolves it again
        static uint32_t getCustomShaderGeneration();

        // Frees the GPU handle of every cached forked-shader variant (library ids excepted)
        // so the next get() rebuilds (used by the editor after a shader source is edited). The pool keeps
        // the ShaderRender objects, so meshes holding them stay valid and re-bind on
        // their needReload pass.
        static void destroyCustomShaders();
        // Only the forks `which` names by their custom shader name (a hot reload, S05)
        static void destroyCustomShaders(const std::function<bool(const std::string& name)>& which);

        static const std::vector<ShaderBackend>& getShaderBackends();
        // backend this runtime was built for
        static ShaderBackend getShaderBackend();
        static std::string getShaderBackendName(ShaderBackend backend);      // "Metal (iOS)"
        static std::string getShaderBackendCliToken(ShaderBackend backend);  // "metal-ios"
        static bool parseShaderBackend(const std::string& value, ShaderBackend& out);

        static std::string getShaderLangStr();
        static std::string getShaderLangStr(ShaderBackend backend);
        static std::string getShaderLangStr(ShaderLang lang, int version, bool es = false, Platform platform = Platform::Linux);
        static bool getShaderCliSpec(const std::string& shaderStr, std::string& cliSpec);
        static std::string getSuggestedCliBackend();
        static std::string getMissingShadersCliArgs();
        static std::string getMissingShadersDisplayList();
        // (a copy: a model loading off the main thread may add to them)
        static std::vector<std::string> getMissingShaders();

        // the builder of the variants (the editor's), and how many it is still building
        static void setShaderBuilder(ShaderBuilderFn fn, ShaderBuildsPendingFn pending = nullptr);

        static uint64_t getMeshProperties(bool unlit, bool uv1, bool uv2,
						bool punctual, bool shadows, bool normals, bool normalMap,
						bool tangents, bool vertexColorVec3, bool vertexColorVec4, bool textureRect,
                        bool fog, bool skinning, bool morphTarget, bool morphNormal, bool morphTangent,
                        bool terrain, bool instanced, bool ibl, bool mirror, bool ssao = false,
                        bool light2d = false, bool shadows2d = false,
                        bool alphaMask = false, bool alphaOpaque = false, bool instanceFade = false,
                        bool terrainPBR = false,
                        bool vertexLights = false, int lightCapacity = 8, bool stochasticTiling = false,
                        bool lattice = false, bool vat = false, bool vatBones = false);
        // foliage's bits of a MESH, DEPTH or GBUFFER key (T5 F3, F6, F8). They change a uniform block or
        // the inputs, so they are in no fallback list (R37).
        static uint64_t getFoliageProperties(ShaderType shaderType, bool compact, bool wind, bool dither);
        // normals, vertexColorVec3/4 and uv1: the inputs a library depth program requires
        // (vertexColorVec3/4 also a lattice's vertex colour mask); textureRect: the sprite
        // texture rect its UV (texture or uv1) goes through
        static uint64_t getDepthMeshProperties(bool texture, bool skinning, bool morphTarget, bool morphNormal, bool morphTangent, bool terrain, bool instanced, bool alphaMask = false, bool instanceFade = false,
                                               bool normals = false, bool vertexColorVec3 = false, bool vertexColorVec4 = false, bool uv1 = false,
                                               bool textureRect = false, bool stochasticTiling = false, bool lattice = false,
                                               bool vat = false, bool vatBones = false);
        // vertexColorVec3/4: the colour read by vertex occlusion, a lattice or foliage wind
        static uint64_t getGBufferMeshProperties(bool baseColorTexture, bool normals, bool skinning, bool morphTarget, bool morphNormal, bool morphTangent, bool terrain, bool instanced, bool metallicRoughnessTexture, bool terrainPBR = false,
                                                 bool stochasticTiling = false, bool lattice = false,
                                                 bool vertexColorVec3 = false, bool vertexColorVec4 = false,
                                                 bool vat = false, bool vatBones = false,
                                                 bool occlusionTexture = false, bool uvSet2 = false, bool instanceFade = false);
        // fontAtlasSdf: a Text with outline or shadow (with fontAtlasTexture only)
        static uint64_t getUIProperties(bool texture, bool fontAtlasTexture, bool vertexColorVec3, bool vertexColorVec4, bool fontAtlasSdf = false);
        static uint64_t getHtmlUIProperties(bool texture);
        // HTMLUI_POST: one property bit per (exclusive) variant
        static uint64_t getHtmlUIPostProperties(HtmlUIPostVariant variant);
        // every built-in variant an HTML UI document draws with (export and Build Settings
        // lists): HTMLUI untextured and textured, HTMLUI_GRADIENT, the seven HTMLUI_POST
        static std::vector<std::pair<ShaderType, uint64_t>> getHtmlUIVariants();
        // what a Video Player draws with: the HTMLUI_POST Yuv conversion and Passthrough blit
        static std::vector<std::pair<ShaderType, uint64_t>> getVideoPlayerVariants();
        static uint64_t getPointsProperties(bool texture, bool vertexColorVec3, bool vertexColorVec4, bool textureRect);
        // a particle draw's variant (the post-processing colour bit comes from getPostColorProperty)
        static uint64_t getParticlesProperties(const ParticlesShaderFlags& flags);
        // ribbon: a thick Line Renderer or a Trail Renderer ('Rib', LINE_RIBBON); texture: the
        // built-in shader samples its u_baseTexture ('Tex'); pixelWidth: widths in screen pixels
        // ('Pxw', LINE_PIXEL_WIDTH). The hairline is (false, true) as before
        static uint64_t getLinesProperties(bool vertexColorVec3, bool vertexColorVec4, bool ribbon = false, bool texture = false, bool pixelWidth = false);

		// the shaders (a view loss, Engine::clearPools); the custom shader registry stays, as the
		// keys made before (a ShaderVariantCollection's, a component's) still name its shaders
		static void clear();
		// the custom shader registry: every id registered before is stale (a project change, engine
		// shutdown)
		static void clearCustomShaders();
		// Destroys shaders no one else references and resets the missing/failed lists (a project
		// change, a low-memory warning); the custom shader registry stays (clearCustomShaders)
		static void clearUnused();
    };
}

#endif /* SHADERPOOL_H */
