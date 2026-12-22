// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXRENDER_H
#define VFX_VFXRENDER_H

// Contract (docs/specs/VFX-visual-effects.md D2, D9, D15, R14, R18-R20, R34, R47-R53, R55-R57)
// - Purpose: the GPU services a Visual Effect instance calls. It holds plain data and draws; it
//   knows nothing of the evaluator, the component or the system. The draw structs carry
//   evaluated values named after the layer fields (VfxLayerFields.cpp); curves over u are
//   evaluated on the CPU (D9) and arrive as numbers.
// - Draws: an instance registers one transparent queue item per frame (VfxQueueItem through a
//   VfxQueueSource it gives RenderSystem::setVfxQueueSource); each camera that sees it calls its
//   VfxDrawable::drawVfx at the item's turn in the sorted queue, and the owner draws its layers
//   there in its own order through the VfxDrawContext: occluders first (R19), then surfaces,
//   ribbons, cards and emitters. No GameObject is made; an item of a spawned effect has
//   owner NULL_ENTITY, which never reaches an entity lookup.
// - Shaders: library:vfx_surface (Mesh, Occluder), library:vfx_ribbon (Ribbon), library:vfx_card
//   (Media, Lettering), and the screen pass ShaderType::VFX_SCREEN (vfx_screen.frag). Every draw
//   but the occluder uses one blend state, ONE / ONE_MINUS_SRC_ALPHA, the shader writing
//   (rgb x a, a x (1 - additive)): the additive slider changes no pipeline (AC8).
// - Vertex layouts:
//   * Mesh, Card, Occluder geometry: SurfaceVertex {position, normal, uv}, 8 floats, indexed
//     triangles (uint32). u goes around a closed shape, v across it (ring: inner 0 to outer 1;
//     cylinder: bottom to top; spikes: base to tip); a card's uv is (0, 0) at its top left.
//   * Ribbon: LineRibbonVertex (render/LineRibbonBuilder.h), indexed triangles (uint32):
//     position, tangentIn, tangentOut and params as LineRibbonBuilder makes them (camera-facing:
//     the vertex shader turns the strip to each camera); or already expanded by the CPU
//     (Flat, Upright, helix strands) with params.y (the half width) 0 and the tangents zero.
//     uv.x = s + 2 x strand (s: 0 at the head to 1 at the tail of the visible window; strand:
//     0..23), uv.y = 0..1 across; color.rgb multiplies the surface colour, color.a its coverage
//     (the alpha along the length, a strand's fade). At most kRibbonMaxVertices vertices.
// - Textures: a RampTexture per document (64 x rows RGBA8, a row per layer, display colours as the
//   gradient gives them, alpha the gradient's alpha), PatternCache entries (tileable R8 or any
//   texture whose red is the pattern, repeat wrap, linear filter), and card images or video
//   frames as Textures.
// - Screen: ScreenCollector, engine-level, holds this frame's Flash (the largest amount wins,
//   R34) and Overlays (four line overlays, one Screentone, one Impact Frame: the strongest by
//   opacity win, R18). The base scene's main camera draws them in one fullscreen draw after
//   post-processing and under the UI documents, only while one is live (R53).
// - Zero cost unused (R57): nothing here is made before an owner calls it; a project without
//   a Visual Effect requests no vfx_* variant, makes no texture and adds no draw or pass.
// - Thread-safety: main thread (the render thread of the frame), as RenderSystem.

#include "Export.h"
#include "ecs/Entity.h"
#include "math/AABB.h"
#include "math/Matrix4.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "render/BufferRender.h"
#include "render/LineRibbonBuilder.h"
#include "render/ObjectRender.h"
#include "render/Render.h"
#include "render/ShaderRender.h"
#include "render/TextureRender.h"
#include "shader/ShaderBuildTypes.h"
#include "shader/ShaderUniforms.h"
#include "texture/Material.h"
#include "texture/Texture.h"
#include "component/LineRendererComponent.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxFrame.h"

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace jasperengine {

    class RenderSystem;
    struct CameraComponent;
    struct Transform;
    namespace particles { struct ParticleSystemState; }

namespace vfx {

    struct Layer;
    struct VfxDocument;

    // ---------------------------------------------------------------- geometry

    // a vertex of Mesh, Card and Occluder geometry
    struct SurfaceVertex {
        Vector3 position;
        Vector3 normal;
        Vector2 uv;
    };
    static_assert(sizeof(SurfaceVertex) == 8 * sizeof(float), "SurfaceVertex is 8 packed floats");

    // Static geometry on the GPU (immutable buffers), shareable by the layers of every instance
    // of a document. set() replaces it; the next draw uploads it and the layers drawing it load
    // again (once per change, never per frame: R52).
    class JASPERENGINE_API SurfaceGeometry {
    public:
        SurfaceGeometry() = default;
        ~SurfaceGeometry();
        SurfaceGeometry(const SurfaceGeometry&) = delete;
        SurfaceGeometry& operator=(const SurfaceGeometry&) = delete;

        void set(const std::vector<SurfaceVertex>& vertices, const std::vector<uint32_t>& indices);
        // the GPU buffers go (made again by the next draw while the data is kept)
        void release();
        // the world bounds of the geometry under `model` (null when empty)
        AABB bounds(const Matrix4& model) const;

        // ---- RenderSystem's
        // the buffers exist with the current data: false when empty or not creatable
        bool upload();
        uint64_t getRevision() const { return revision; }
        uint32_t getIndexCount() const { return indexCount; }
        BufferRender& getVertexBuffer() { return vertexBuffer; }
        BufferRender& getIndexBuffer() { return indexBuffer; }

        // a unit quad in the XY plane (-0.5..0.5) facing +Z, uv (0, 0) at its top left: a card
        static void buildQuad(std::vector<SurfaceVertex>& outVertices, std::vector<uint32_t>& outIndices);

    private:
        std::vector<SurfaceVertex> vertices;
        std::vector<uint32_t> indices;
        BufferRender vertexBuffer;
        BufferRender indexBuffer;
        uint32_t indexCount = 0;
        uint64_t revision = 0;
        uint64_t uploadedRevision = 0;
    };

    // ---------------------------------------------------------------- textures

    // The ramp atlas of a document on the GPU (R50): 64 texels per row, one row per layer, RGBA8
    // display colours (VfxRamp.h's RampAtlas pixels, the gradient at i / 63) with the gradient's
    // alpha. Rows change on a gradient edit or an exposed gradient (R8), uploaded at most once a
    // frame (one per document is shared by its instances: two instances updating it in one frame
    // still upload once). Named apart from VfxRamp.h's CPU RampAtlas, which fills it.
    class JASPERENGINE_API RampTexture {
    public:
        static constexpr int WIDTH = 64;

        RampTexture() = default;
        ~RampTexture();
        RampTexture(const RampTexture&) = delete;
        RampTexture& operator=(const RampTexture&) = delete;

        // every row: rows x 64 x 4 bytes, rows top first
        void setPixels(int rows, const uint8_t* rgba);
        // one row (64 x 4 bytes); false for a row outside the atlas
        bool setRow(int row, const uint8_t* rgba);
        int getRows() const { return rows; }
        // the v a draw samples row `row` at: (row + 0.5) / rows
        float rowCoordinate(int row) const;
        // the texture, created and uploaded when its pixels changed (once a frame, retried the
        // next frame when the upload did not fit); null before it has rows
        TextureRender* getTexture();
        void release();

    private:
        std::vector<uint8_t> pixels;
        int rows = 0;
        int createdRows = 0;
        bool dirty = false;
        uint64_t uploadFrame = UINT64_MAX;
        TextureRender texture;
    };

    // The pattern textures of every effect (R55, D7), shared by path: loaded as ordinary texture
    // assets (the eight built-in patterns too, from the path the caller gives: the editor
    // generates them, an export cooks them, a player never generates one), sampled with repeat
    // wrap and linear filter. Nothing is made before the first acquire.
    class JASPERENGINE_API PatternCache {
    public:
        // the texture of an image path (loading on its first draw)
        static std::shared_ptr<Texture> acquire(const std::string& path);
        // a texture made elsewhere (the editor's generated pattern, a test) under a key that
        // acquire(key) then returns; replaces an entry of that key
        static std::shared_ptr<Texture> put(const std::string& key, const Texture& texture);
        // drops the entries nothing but the cache holds; how many went
        static size_t releaseUnused();
        static void clear();
        static size_t size();
    };

    // ---------------------------------------------------------------- shader variants

    enum class DrawKind : uint8_t {
        Surface,    // library:vfx_surface: a Mesh layer
        Occluder,   // library:vfx_surface#OCCLUDER: depth only
        Card,       // library:vfx_card: Media and Lettering quads
        Ribbon      // library:vfx_ribbon
    };

    // shader features (R57: a layer without one pays nothing for it)
    enum SurfaceFeature : uint32_t {
        SurfaceFeature_Pattern = 1u << 0,      // PATTERN: a pattern texture is sampled
        SurfaceFeature_Distortion = 1u << 1,   // DISTORTION: a distortion pattern displaces it
        SurfaceFeature_Soft = 1u << 2,         // SOFT: Soft Intersection reads the scene depth
        SurfaceFeature_Wobble = 1u << 3        // WOBBLE: the Mesh's vertex noise (Surface only)
    };
    enum CardFeature : uint32_t {
        CardFeature_LumaKey = 1u << 0,         // LUMA_KEY
        CardFeature_ChromaKey = 1u << 1,       // CHROMA_KEY
        CardFeature_Cutout = 1u << 2,          // CUTOUT: Hides Effects Behind It
        CardFeature_FrameBlend = 1u << 3       // FRAME_BLEND: two cells mixed (a Baked sheet's frame blending, R37)
    };
    // the screen pass's variant bits (ShaderType::VFX_SCREEN properties)
    enum ScreenFeature : uint32_t {
        ScreenFeature_Flash = 1u << 0,         // 'Fls'
        ScreenFeature_Impact = 1u << 1,        // 'Imp': reads the frame
        ScreenFeature_Lines = 1u << 2,         // 'Lin'
        ScreenFeature_Tone = 1u << 3           // 'Ton'
    };
    constexpr uint32_t kScreenFeatureCount = 4;

    // the library reference a draw of that kind and features loads ("library:vfx_surface#...")
    JASPERENGINE_API std::string shaderReferenceOf(DrawKind kind, uint32_t features);
    // the ShaderType::MESH or LINES property bits of that kind (the post colour bit with postColor)
    JASPERENGINE_API uint64_t shaderPropertiesOf(DrawKind kind, bool postColor);
    // the key a draw of that kind and features compiles (the one RenderSystem loads)
    JASPERENGINE_API ShaderKey shaderKeyOf(DrawKind kind, uint32_t features, bool postColor);
    JASPERENGINE_API ShaderKey screenShaderKey(uint32_t screenFeatures);

    // A layer's features from its authored values: the variant it draws with for its whole life,
    // so exposed values and curves never switch variants (R8). A field an exposed float targets
    // counts as non-zero. Ribbon and Mesh: Surface features; Media and Lettering: Card features;
    // others 0.
    JASPERENGINE_API uint32_t layerFeatures(const VfxDocument& document, const std::string& layerId, const Layer& layer);
    // the screen bits a document's Screen and Overlay layers may turn on
    JASPERENGINE_API uint32_t documentScreenFeatures(const VfxDocument& document);
    // Every variant a document draws with (R56): its layers' (both post colour states when
    // postColor is not known: pass both), and the screen variants its live combinations take.
    // The same list serves the runtime warm-up and the editor's shader lists (S64), so they
    // cannot drift. Particles layers are the particle system's own keys, not listed here.
    // currentBake: the effect has a current bake (VfxEffectAsset::hasCurrentBake), so an instance
    // may draw its Baked quad (library:vfx_card#FRAME_BLEND, R37)
    JASPERENGINE_API void collectShaderKeys(const VfxDocument& document, bool postColor, std::set<ShaderKey>& keys, bool currentBake = false);
    // S32: requests every key (ShaderPool::warmUp); how many are not ready yet (one that failed to
    // build is not counted: it is never made). Call again (once a frame) until 0; nothing that
    // draws waits for it.
    JASPERENGINE_API size_t requestWarmUp(const std::set<ShaderKey>& keys);

    // ---------------------------------------------------------------- draw values

    // (GradientSource, FlashBlend and OverlayKind are VfxFrame.h's, in the same order)

    // The Surface group (R14) of a Ribbon or Mesh layer as one frame evaluated it (VfxFrame.h
    // SurfaceUniforms mapped by VfxInstance; named apart from VfxCompiled.h's SurfaceParams)
    struct JASPERENGINE_API SurfaceDrawParams {
        // the features the layer was loaded with (layerFeatures); a texture a feature needs may
        // be null (drawn with a grey stand-in while it loads)
        uint32_t features = 0;
        Texture* pattern = nullptr;
        Vector2 tiling = Vector2(1.0f, 1.0f);
        Vector2 scroll = Vector2(0.0f, 0.0f);            // layer time x Scroll (whole tiles may be dropped)
        float contrast = 1.4f;
        float skew = 0.0f;
        Texture* distortionPattern = nullptr;
        float distortion = 0.0f;
        Vector2 distortionTiling = Vector2(1.0f, 1.0f);
        Vector2 distortionScroll = Vector2(0.0f, 0.0f);  // layer time x Distortion Scroll
        float cutoff = 0.2f;
        float fill = 0.4f;
        float softness = 0.03f;
        float edgeBoost = 1.0f;
        float edgeWidth = 0.1f;
        float core = 0.4f;
        float coreThreshold = 0.7f;
        float bands = 0.0f;
        GradientSource gradientSource = GradientSource::Pattern;
        float additive = 1.0f;
        float intensity = 2.4f;
        float softIntersection = 0.0f;                   // world units (SOFT)
        // the layer's opacity this frame (an exposed multiplier; 1 by default)
        float opacity = 1.0f;
        // the Visibility Curve at u: 1 whole, 0 dissolved away
        float visibility = 1.0f;
        // the layer's u (0..1)
        float life = 0.0f;
        // the gradient: a row of the document's atlas (null: white); rampRow the row's index
        // (SurfaceUniforms::rampRow), turned into its v by RampTexture::rowCoordinate
        RampTexture* ramp = nullptr;
        int rampRow = 0;
    };

    // A Mesh layer's draw (R13)
    struct JASPERENGINE_API SurfaceDraw {
        SurfaceDrawParams surface;
        // object to world: the placement, Size x Size Curve, rotation and Spin
        Matrix4 model;
        float twist = 0.0f;
        float wobble = 0.0f;
        float wobbleTiling = 3.0f;
        float wobbleSpeed = 0.0f;       // layer time x Wobble Speed (MeshUniforms::wobblePhase)
        float fresnel = 0.0f;
        float fresnelPower = 2.0f;
        float fadeStart = 0.12f;
        float fadeEnd = 0.3f;
    };

    // A Ribbon layer's draw (R12): the strip is the layer's RibbonLayerGpu geometry
    struct JASPERENGINE_API RibbonDraw {
        SurfaceDrawParams surface;
        // the strip's points to world (identity: world-space vertices)
        Matrix4 model;
        float edgePower = 2.0f;
        float edgeBias = 0.0f;
        float tailErode = 0.5f;
    };

    enum class CardKey : uint8_t { None, Luma, Chroma };

    // A Media or Lettering quad's draw (R16, R20)
    struct JASPERENGINE_API CardDraw {
        // the features the layer was loaded with (layerFeatures: Key and Hides Effects Behind It)
        uint32_t features = 0;
        // the image, a video's frame (Texture(framebuffer)) or a title's page; null: white
        Texture* texture = nullptr;
        // the part of it: xy offset, zw size (a sheet's frame)
        Vector4 uvRect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        // FRAME_BLEND: the next frame's part and its share (0: uvRect alone)
        Vector4 uvRect2 = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        float frameBlend = 0.0f;
        Matrix4 model;
        float opacity = 1.0f;
        float brightness = 1.0f;
        float additive = 0.0f;
        Vector4 keyColor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);    // display rgb
        float keyThreshold = 0.4f;
        float keySoftness = 0.08f;
        bool keyInvert = false;
    };

    // An Occluder layer's draw (R19): depth only, no colour
    struct JASPERENGINE_API OccluderDraw {
        Matrix4 model;
    };

    // ---------------------------------------------------------------- per-layer GPU state

    // One Mesh, Card or Occluder layer of one instance: its own render (bindings and blocks are
    // per layer: no two layers share one). Loaded by its first draw, again when its kind,
    // features, geometry or the post colour change.
    struct JASPERENGINE_API SurfaceLayerGpu {
        std::shared_ptr<SurfaceGeometry> geometry;

        // ---- RenderSystem's
        ObjectRender render;
        std::shared_ptr<ShaderRender> shader;
        uint64_t shaderProperties = 0;
        uint16_t customShaderId = 0;
        DrawKind kind = DrawKind::Surface;
        uint32_t features = 0;
        uint64_t geometryRevision = 0;
        bool loaded = false;
        bool failed = false;
        int slotVSParams = -1;
        unsigned int sizeVSParams = 0;
        CustomUniformBlock customVSParams;
        CustomUniformBlock customFSParams;
        ShaderLibraryBindings libraryBindings;
        std::pair<int, int> slotRamp = {-1, -1};
        std::pair<int, int> slotPattern = {-1, -1};
        std::pair<int, int> slotDistortion = {-1, -1};
        std::pair<int, int> slotCardTexture = {-1, -1};
        // the custom block members, by VfxRender.cpp's tables (-1: not in the variant)
        std::vector<int16_t> vsMembers;
        std::vector<int16_t> fsMembers;

        SurfaceLayerGpu() = default;
        ~SurfaceLayerGpu();
        SurfaceLayerGpu(const SurfaceLayerGpu&) = delete;
        SurfaceLayerGpu& operator=(const SurfaceLayerGpu&) = delete;

        void release();
        // the members' indices of the loaded blocks
        void resolveMembers();
        // the evaluated values into the blocks (no allocation)
        void write(const SurfaceDraw& draw);
        void write(const CardDraw& draw);
    };

    // One Ribbon layer of one instance: the members RenderSystem's ribbon templates read (as a
    // Line Renderer's), the strip the owner builds, and its GPU buffers (sized to the strip, at
    // most once a frame uploaded: every camera draws the same upload).
    struct JASPERENGINE_API RibbonLayerGpu {
        // ---- the members RenderSystem::loadRibbonRender / drawRibbon read
        ExternalBuffer buffer;
        LineRibbonData ribbon;
        ObjectRender render;
        std::shared_ptr<ShaderRender> shader;
        uint64_t shaderProperties = 0;
        ShaderRef customShader;
        uint16_t customShaderId = 0;
        int slotVSParams = -1;
        ShaderUniformValues shaderUniforms;
        bool needUpdateShaderUniforms = false;
        ShaderGlobalBindings shaderGlobalBindings;
        uint64_t globalsVersionSeen = 0;
        CustomUniformBlock customVSParams;
        CustomUniformBlock customFSParams;
        std::vector<std::pair<std::string, Texture>> shaderTextures;
        std::vector<std::string> shaderFeatures;
        MaterialBlendMode blendMode = MaterialBlendMode::PREMULTIPLIED;
        MaterialDepthWrite depthWrite = MaterialDepthWrite::AUTO;
        MaterialStencil stencil;
        int colorWrite = -1;
        std::shared_ptr<const ShaderManifest> shaderManifest;
        ShaderLibraryBindings libraryBindings;
        int queuePriority = 0;
        bool transparent = true;
        bool loaded = false;
        bool needUpdateBuffer = false;
        bool needReload = false;

        // ---- RenderSystem's
        uint32_t features = 0;
        uint16_t loadedPipelines = 0;
        bool failed = false;
        std::pair<int, int> slotRamp = {-1, -1};
        std::pair<int, int> slotPattern = {-1, -1};
        std::pair<int, int> slotDistortion = {-1, -1};
        std::vector<int16_t> fsMembers;

        RibbonLayerGpu();
        ~RibbonLayerGpu();
        RibbonLayerGpu(const RibbonLayerGpu&) = delete;
        RibbonLayerGpu& operator=(const RibbonLayerGpu&) = delete;

        // The strip for the next draws (copied into storage kept between frames: no allocation
        // once it reached its size). False (nothing changed) past kRibbonMaxVertices or with an
        // index past the vertices.
        bool setStrip(const std::vector<LineRibbonVertex>& vertices, const std::vector<uint32_t>& indices);
        // its GPU objects go (the strip stays)
        void release();
        void resolveMembers();
        void write(const RibbonDraw& draw);
    };

    // ---------------------------------------------------------------- the queue

    class VfxDrawContext;

    // What draws an instance at its turn in a camera's transparent queue
    class JASPERENGINE_API VfxDrawable {
    public:
        virtual ~VfxDrawable() = default;
        virtual void drawVfx(VfxDrawContext& context) = 0;
    };

    // One instance's entry for this frame: sorted among the other transparents as one item (D2)
    struct JASPERENGINE_API VfxQueueItem {
        VfxDrawable* drawable = nullptr;
        // the GameObject playing it (its layer culls it, its Sorting Layer sorts it), NULL_ENTITY
        // for a spawned effect
        Entity owner = NULL_ENTITY;
        // a spawned effect's layer (0..31), culled by each camera's mask
        int layer = 0;
        // world bounds of its world layers (null: drawn for every camera)
        AABB bounds;
        // where the camera's distance is measured (the bounds' centre, or the owner's position)
        Vector3 sortPoint = Vector3(0.0f, 0.0f, 0.0f);
        // the transparent queue order, lower first (as a renderer's sort priority)
        int sortPriority = 0;
        // ShaderRequire_SceneDepth when a layer reads the scene depth (Soft Intersection, a
        // particle shader's): the cameras that see it make the depth for it
        uint32_t sceneInputs = 0;
    };

    // The items of a scene, kept by its owner (the Visual Effect system) and read by its
    // RenderSystem in every camera pass and update. Unregister (setVfxQueueSource(nullptr))
    // before it goes.
    class JASPERENGINE_API VfxQueueSource {
    public:
        virtual ~VfxQueueSource() = default;
        // this frame's items (stable storage until the next update)
        virtual const std::vector<VfxQueueItem>& vfxQueueItems() const = 0;
        // an Impact Frame may play in this scene (a loaded document has one): an exported game
        // then keeps the pipelines that let the camera draw offscreen for its frame copy, so the
        // first one does not reload every object
        virtual bool mayDrawImpactFrames() const { return false; }
    };

    // The camera pass an item draws in, and the draws an owner makes there
    class JASPERENGINE_API VfxDrawContext {
    public:
        VfxDrawContext(RenderSystem& system, CameraComponent& passCamera, Transform& passCameraTransform,
                       PipelineType passPipeline, int passMsaaSamples);

        // R19: before the instance's other layers
        bool drawOccluder(SurfaceLayerGpu& layer, const OccluderDraw& draw);
        bool drawSurface(SurfaceLayerGpu& layer, const SurfaceDraw& draw);
        bool drawRibbon(RibbonLayerGpu& layer, const RibbonDraw& draw);
        bool drawCard(SurfaceLayerGpu& layer, const CardDraw& draw);
        // A Particles layer's emitter and its sub-emitters (loaded on first use, entity-free):
        // `layerTransform` gives the Mesh render mode's alignment and a fallback sort centre (its
        // worldPosition and worldRotation). The particles drawn in this camera.
        uint32_t drawEmitter(particles::ParticleSystemState& state, Transform& layerTransform);

        RenderSystem& getRenderSystem() const { return renderSystem; }
        CameraComponent& getCamera() const { return camera; }
        Transform& getCameraTransform() const { return cameraTransform; }
        PipelineType getPipeline() const { return pipeline; }
        int getMsaaSamples() const { return msaaSamples; }

    private:
        RenderSystem& renderSystem;
        CameraComponent& camera;
        Transform& cameraTransform;
        PipelineType pipeline;
        int msaaSamples;
    };

    // ---------------------------------------------------------------- the screen pass

    // A Screen layer's Flash this frame (R15), its curve and Reduce Flashing applied
    struct JASPERENGINE_API ScreenFlash {
        Vector4 flashColor = Vector4(0.81f, 0.91f, 1.0f, 1.0f);   // display rgb
        float flashAmount = 0.0f;
        FlashBlend flashBlend = FlashBlend::Add;
    };

    // An Overlay layer this frame (R18), its Visibility Curve (and for an Impact Frame Reduce
    // Flashing) folded into opacity. Screen anchored, or World anchored with the placement
    // projected by the owner into `center`.
    struct JASPERENGINE_API ScreenOverlay {
        OverlayKind kind = OverlayKind::FocusLines;
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);          // display rgb (ink)
        Vector4 color2 = Vector4(0.95f, 0.94f, 0.9f, 1.0f);       // Impact Frame: the paper
        float opacity = 1.0f;
        float density = 150.0f;
        float thickness = 0.5f;
        float innerRadius = 0.5f;
        float innerVariation = 0.35f;
        float skip = 0.25f;
        // the lines' seed, a whole number below 2^24 (the shader reads it as a uint): OverlayUniforms'
        // lineSeed, which re-rolls at the Boil Rate, masked to 24 bits so a float holds it exactly
        float seed = 1.0f;
        // layer time x Scroll (Speed Lines' dashes, Sunburst's rotation in cells)
        float scrollSpeed = 0.0f;
        float angle = 0.0f;                                        // degrees
        float dotSize = 1.0f;
        Vector2 gradientRange = Vector2(0.2f, 0.9f);
        float threshold = 0.35f;
        bool invert = true;
        // the lines' centre in the view, 0..1 with y up (0.5, 0.5 the middle)
        Vector2 center = Vector2(0.5f, 0.5f);
    };

    // The screen requests of every instance (engine-level: the screen pass is one) since the last
    // update phase began: Engine clears it as a frame's updates start, so a frame that draws
    // without updating (paused, held) redraws what its last update submitted, and an update that
    // submits nothing leaves nothing live. Caps (R18): four line overlays, one Screentone, one
    // Impact Frame, the strongest by opacity kept; one Flash, the largest amount (R34).
    class JASPERENGINE_API ScreenCollector {
    public:
        static constexpr int MAX_LINE_OVERLAYS = 4;

        static ScreenCollector& instance();

        void submitFlash(const ScreenFlash& flash);
        void submitOverlay(const ScreenOverlay& overlay);

        // something to draw
        bool anyLive() const;
        bool impactLive() const;
        // the ScreenFeature bits of the draw (0: none)
        uint32_t features() const;
        const ScreenFlash* getFlash() const;
        const ScreenOverlay* getImpact() const;
        const ScreenOverlay* getScreentone() const;
        // the line overlays kept, strongest first
        int getLineCount() const;
        const ScreenOverlay& getLine(int index) const;
        // overlays and flashes since the last clear that the caps (or a larger flash) left out
        uint32_t getDropped() const;
        void clear();

    private:
        bool hasFlash = false;
        ScreenFlash flash;
        bool hasImpact = false;
        ScreenOverlay impact;
        bool hasTone = false;
        ScreenOverlay tone;
        int lineCount = 0;
        ScreenOverlay lines[MAX_LINE_OVERLAYS];
        uint32_t dropped = 0;
    };

    // the screen pass's parameter block (vfx_screen.frag u_fs_vfxScreen), std140 vec4s
    struct vfx_screen_fs_t {
        Vector4 view;
        Vector4 flash;
        Vector4 flashMode;
        Vector4 impactInk;
        Vector4 impactPaper;
        Vector4 impactParams;
        Vector4 toneColor;
        Vector4 toneParams;
        Vector4 lineColor[ScreenCollector::MAX_LINE_OVERLAYS];
        Vector4 lineShape[ScreenCollector::MAX_LINE_OVERLAYS];
        Vector4 lineMore[ScreenCollector::MAX_LINE_OVERLAYS];
        Vector4 lineFrame[ScreenCollector::MAX_LINE_OVERLAYS];
    };
    // the block for a viewport of width x height pixels (flipRows: its rows run bottom-up)
    JASPERENGINE_API void fillScreenBlock(const ScreenCollector& collector, float width, float height, bool flipRows, vfx_screen_fs_t& block);

    // RenderSystem's programs of the screen pass, one per variant used
    struct JASPERENGINE_API ScreenPassGpu {
        struct Program {
            std::shared_ptr<ShaderRender> shader;
            ObjectRender render;
            int slotParams = -1;
            std::pair<int, int> slotFrame = {-1, -1};
            bool loaded = false;
            // its program did not load: logged once, not tried again until release()
            bool failed = false;
        };
        Program programs[1u << kScreenFeatureCount];

        ~ScreenPassGpu();
        // the program of these features, loaded on first use; null while its shader is not ready
        Program* get(uint32_t features);
        void release();
    };

}}

#endif // VFX_VFXRENDER_H
