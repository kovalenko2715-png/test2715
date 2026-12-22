// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKEINTERNAL_H
#define LIGHTBAKEINTERNAL_H

// The light baker's parts shared by its sources (LightBaker.cpp, LightBakeGeometry.cpp) and its
// tests: the occluder tree over the snapshot, the receivers' texels and the atlas packing. Not an
// API: LightBaker.h is.

#include "lighting/LightBakeInput.h"
#include "lighting/LightBaker.h"
#include "picking/MeshBvh.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace jasperengine::editor::lightbake {

    inline float dot(const Vector3& a, const Vector3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vector3 cross(const Vector3& a, const Vector3& b){
        return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
    }
    inline float length(const Vector3& a){ return std::sqrt(dot(a, a)); }
    inline Vector3 normalizeOr(const Vector3& a, const Vector3& fallback){
        const float l = length(a);
        return l > 0.0f && std::isfinite(l) ? a * (1.0f / l) : fallback;
    }
    inline Vector3 transformPoint(const float* m, const Vector3& p){
        return Vector3(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
                       m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                       m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]);
    }
    // an orthonormal pair perpendicular to the unit vector n
    void basis(const Vector3& n, Vector3& b1, Vector3& b2);

    // The triangles of every occluding contributor in world space, in one MeshBvh (the baker's own
    // immutable tree over the snapshot: SceneBvhTree is main-thread only). Blended submeshes are
    // left out; alpha-tested ones come last, so a hit below firstAlphaTriangle needs no test.
    class Occluders {
    public:
        struct Hit {
            float t = 0.0f;
            Vector3 normal;             // the triangle's, facing the ray's origin
            float albedo = 0.0f;        // its submesh's albedoLuminance
            // docs/specs/baked-probes-and-indirect.md: what the indirect light and the captures read
            bool backFace = false;      // the ray met the triangle's back (its winding faces away)
            uint32_t group = 0;         // its occluding submesh (surface())
            uint32_t triangle = 0;      // in the tree
            float u = 0.0f;             // barycentrics of the second and third corners
            float v = 0.0f;
        };

        // An occluding submesh as the indirect light and the reflection captures see it
        struct Surface {
            uint32_t contributor = 0;   // index into the input's contributors
            uint32_t submesh = 0;
            uint32_t firstTriangle = 0; // its first triangle in the tree
            Vector3 albedo;
            Vector3 emission;
            float metallic = 0.0f;
            float roughness = 1.0f;
            const LightBakeColorTexture* colorTexture = nullptr;
            const LightBakeColorTexture* emissionTexture = nullptr;
            bool emitsFromBack = false;
            float uvScale[2] = {1.0f, 1.0f};
            float uvOffset[2] = {0.0f, 0.0f};
            bool renderInProbes = true;
            uint32_t layerBit = 1u;
        };

        // An AO tree answers occluded() only. It needs no per-vertex shading data or surfaces.
        void build(const LightBakeInput& input, bool occlusionOnly = false);

        // anything accepted in (0, 1] along origin + t * delta (a shadow ray)
        bool occluded(const Vector3& origin, const Vector3& delta) const;
        // the nearest accepted hit in (0, tMax] along origin + t * direction
        bool closest(const Vector3& origin, const Vector3& direction, float tMax, Hit& hit) const;
        // the same, among the surfaces `accept` takes (a reflection capture's Render In Probes and
        // culling mask)
        bool closestOf(const Vector3& origin, const Vector3& direction, float tMax, Hit& hit,
                       bool (*accept)(const Surface& surface, const void* context), const void* context) const;

        uint32_t triangleCount() const { return bvh.getTriangleCount(); }
        bool hasAlphaTested() const { return firstAlphaTriangle < bvh.getTriangleCount(); }

        const Surface& surface(uint32_t group) const { return surfaces[group]; }
        bool hasEmission() const { return anyEmission; }
        // a hit's interpolated vertex normal (the face's without normals), facing the ray's origin
        Vector3 shadingNormal(const Hit& hit) const;
        // a hit's base colour: the texture at its UV0 times the factor, else the surface's albedo
        Vector3 albedoAt(const Hit& hit) const;
        // the light a hit's surface sends back of the light falling on it (what Lit's diffuse is):
        // its base colour with the metal part taken out (review: a gold floor bleeds no yellow light)
        Vector3 diffuseAt(const Hit& hit) const;
        // a hit's emitted radiance on the side it emits from (the emissive texture at its UV0 times the
        // emission, else the surface's emission), 0 on the other side
        Vector3 emissionAt(const Hit& hit) const;
        // a hit's lightmap UV; false when its contributor has no second UV set
        bool lightmapUv(const Hit& hit, Vector2& uv) const;

    private:
        struct AlphaGroup {
            float cutoff = 0.5f;
            float baseAlpha = 1.0f;
            const LightBakeAlphaTexture* texture = nullptr;
            std::shared_ptr<const LightBakeAOOpacity> opacity;
            uint32_t firstTriangle = 0;
            TextureWrap wrapU = TextureWrap::REPEAT;
            TextureWrap wrapV = TextureWrap::REPEAT;
            float uvScale[2] = {1.0f, 1.0f};
            float uvOffset[2] = {0.0f, 0.0f};
        };
        struct AlphaTriangle {
            float uv[3][2] = {};
            uint32_t group = 0;
        };

        MeshBvh bvh;
        std::vector<float> groupAlbedo;             // per occluding submesh, in the tree's submesh order
        std::vector<Surface> surfaces;              // the same order
        bool anyEmission = false;
        // per tree vertex: world normal (zero without normals), UV0 and lightmap UV
        std::vector<Vector3> vertexNormals;
        std::vector<Vector2> vertexUvs;
        std::vector<Vector2> vertexLightmapUvs;
        std::vector<uint8_t> vertexHasLightmapUv;
        std::vector<uint32_t> triangleCorners;      // 3 tree vertices a triangle
        uint32_t firstAlphaTriangle = 0;
        std::vector<AlphaGroup> alphaGroups;
        std::vector<AlphaTriangle> alphaTriangles;  // triangle - firstAlphaTriangle
        std::vector<std::shared_ptr<const LightBakeAlphaTexture>> textures;   // kept alive
        std::vector<std::shared_ptr<const LightBakeColorTexture>> colorTextures;

        static bool acceptHit(const void* context, uint32_t triangle, float u, float v);
        bool accepts(uint32_t triangle, float u, float v) const;
        // a texture at a hit's UV0 (with the surface's UV transform), nearest; `fallback` without one
        Vector3 textureAt(const Hit& hit, const LightBakeColorTexture* texture, const Vector3& fallback) const;
        void fillHit(const MeshBvhHit& found, const Vector3& direction, Hit& hit) const;
    };

    // One triangle of a receiver, in world space
    struct ReceiverTriangle {
        Vector3 normal;             // the face's, on the side the mesh's normals face
        Vector3 dPds;               // world position per texel along the atlas's x (the texel footprint)
        Vector3 dPdt;               // ... along its y
        float texelSize = 0.0f;     // the side of a square of a texel's world area
        uint32_t chart = 0;         // its UV chart (the lowest triangle index of the chart)
    };

    // A receiver texel some triangle covers (its centre inside the triangle in UV space)
    struct Texel {
        Vector3 position;           // world, at the texel centre
        uint32_t triangle = 0;      // into Receiver::triangles
        uint16_t i = 0;             // inner texel coordinates
        uint16_t j = 0;
    };

    // A receiving submesh with a valid lightmap UV set, its square and its texels
    struct Receiver {
        uint32_t contributor = 0;
        uint32_t submesh = 0;
        Entity entity = 0;
        double area = 0.0;          // world area
        int size = 0;               // the inner square's side (R20)
        int page = 0;
        int x = 0;
        int y = 0;
        Vector3 boundsMin;          // world, of its texels
        Vector3 boundsMax;
        std::vector<ReceiverTriangle> triangles;
        std::vector<Texel> texels;
        // per cell of the padded block ((size + 2 * RECEIVER_PADDING)^2, row after row): the texel
        // whose value the cell takes (its own, or the nearest covered texel out to the padding), -1: none
        std::vector<int32_t> fill;

        int blockSide() const { return size + 2 * bakedlighting::RECEIVER_PADDING; }
    };

    // R20's square for a world area (the density, the mesh's scale and R17's cap applied)
    int receiverSize(double area, float texelsPerMeter, float lightmapScale, uint32_t uvLevels, int maxAtlasSize);

    // The receivers of the input (by entity, then submesh) with their sizes, and the submeshes that
    // cannot receive for their UVs; texels and fills are left empty
    void collectReceivers(const LightBakeInput& input, std::vector<Receiver>& receivers,
                          std::vector<LightBakeUvFinding>& uvProblems);
    // Rasterizes the receiver's triangles at its size: triangles, texels and fill. False when two
    // triangles cover one texel centre (R15's overlap).
    bool rasterizeReceiver(const LightBakeContributor& contributor, Receiver& receiver);

    // Places the blocks (deterministic: larger first, then input order) on pages of pageSize; the
    // pages used, or 0 when they do not fit in MAX_PAGES
    int packBlocks(const std::vector<int>& blockSides, int pageSize, std::vector<int>& page,
                   std::vector<int>& x, std::vector<int>& y);
    // The page size and the placements of the receivers: the smallest page that holds everything
    // in one page, else maxAtlasSize. False when they do not fit.
    bool packReceivers(std::vector<Receiver>& receivers, int maxAtlasSize, int& pageSize, int& pageCount);
    // The largest texels per metre (to 0.1) at which the receivers fit, 0 when none does
    float largestFittingDensity(const LightBakeInput& input, const std::vector<Receiver>& receivers);

    // ---- gather points (S105 R46, docs/specs/baked-probes-and-indirect.md R6)

    // One sample point per step x step block of a receiver's square and UV chart: the chart's texel
    // nearest the block's centre
    struct GatherPoints {
        struct Point {
            uint32_t texel = 0;
            uint32_t chart = 0;
        };
        int step = 1;
        int blocksPerRow = 0;
        std::vector<uint32_t> blockStart;   // per block, into points (blocks + 1)
        std::vector<Point> points;
    };
    void chooseGatherPoints(const Receiver& receiver, int step, GatherPoints& out);
    // Every texel's value of `channels` values from the points' (`values`: points x channels): a
    // plane fitted by weighted least squares to the neighbouring blocks' points of the same chart and
    // facing (never across charts, S105 R48), else their weighted mean, else the texel's own block's
    // point. `wanted(texel, channel)` false leaves 0. `out`: texels x channels
    void upsampleGather(const Receiver& receiver, const GatherPoints& points, const std::vector<float>& values, size_t channels,
                        const std::function<bool(size_t texel, size_t channel)>& wanted, std::vector<float>& out);

    // ---- the indirect light's path tracer (docs/specs/baked-probes-and-indirect.md R3-R6, R14)

    // The radiance the sky sends along a direction (R4)
    Vector3 skyRadiance(const LightBakeSky& sky, const Vector3& direction);
    // The sky as the L1 SH ambient Lit gives a surface with no bake (what a reflection capture lights
    // a hit outside the bake with): dot(sh[c].xyz, n) + sh[c].w
    void skyAmbientSh(const LightBakeSky& sky, Vector4 sh[3]);
    // A cosine-weighted direction about the unit normal n, from two numbers in [0, 1)
    Vector3 cosineDirection(const Vector3& n, float a, float b);
    // The i-th of `count` directions spread over the sphere (a Fibonacci spiral), turned by `turn` (0..1)
    Vector3 sphereDirection(int i, int count, float turn);
    // a deterministic number in [0, 1) of a seed and an index
    float hashUnit01(uint64_t seed, int64_t index);
    uint64_t mixBakeSeed(uint64_t a, uint64_t b);
    // the ray offset of a point on a surface: enough above its float precision
    float pathOffset(const Vector3& p);

    // A light the paths sample at every hit (docs/specs/baked-probes-and-indirect.md R3, R14, R63)
    struct TracerLight {
        LightBakeCaptureLight::Type type = LightBakeCaptureLight::Type::POINT;
        Vector3 position;
        Vector3 direction = Vector3(0.0f, 0.0f, -1.0f);    // where it points, unit
        Vector3 color = Vector3(1.0f, 1.0f, 1.0f);         // linear colour * intensity (1: a bounce light's unit)
        float range = 0.0f;                                 // 0: unlimited
        float innerConeCos = -2.0f;
        float outerConeCos = -2.0f;
        int channel = -1;               // >= 0: summed apart in `channels` (an S105 bounce light), else into the radiance
    };

    // The capture lights (`input.captureLights`) as the paths' lights, except those `skip` names
    std::vector<TracerLight> tracerLightsOf(const LightBakeInput& input, const std::function<bool(Entity)>& skip);

    class PathTracer {
    public:
        PathTracer(const LightBakeSky& sky, const Occluders& occluders, const std::vector<TracerLight>* lights = nullptr):
            sky(sky), occluders(occluders), lights(lights) {}
        // The radiance arriving at `origin` from `direction`: the sky when the ray leaves the
        // geometry, else the hit's emission and the light it reflects of every light (a shadow ray
        // each) plus, while bounces remain, its diffuse colour times the light a cosine-weighted
        // continuation brings it. A light with a channel adds to channels[channel] instead.
        // `escaped` (optional): the first ray left the geometry. `rays` counts the rays cast
        Vector3 radiance(const Vector3& origin, const Vector3& direction, int bounces, uint64_t seed, bool* escaped, uint64_t& rays,
                         Vector3* channels = nullptr) const;
        // R6: the indirect light (irradiance / pi) and the sky visibility at a surface point, from
        // `samples` cosine-weighted paths; channels (channelCount, optional) the same per channel light
        void gather(const Vector3& origin, const Vector3& normal, int samples, int bounces, uint64_t seed,
                    Vector3& light, float& visibility, uint64_t& rays, Vector3* channels = nullptr, int channelCount = 0) const;
    private:
        const LightBakeSky& sky;
        const Occluders& occluders;
        const std::vector<TracerLight>* lights;
    };

    // R14: an L1 SH (light for a normal) of `count` radiance samples taken along sphereDirection
    void projectSh(const std::vector<Vector3>& radiance, const std::vector<Vector3>& directions, Vector4 sh[3]);

    // Runs body(i) over [0, count) on the bake's workers; false when cancelled
    using ParallelFn = std::function<bool(size_t count, const std::function<void(size_t)>& body)>;

    // ---- light probes (LightBakeProbes.cpp, docs/specs/baked-probes-and-indirect.md R12-R15)

    struct ProbeBake {
        std::vector<BakedLightProbe> probes;
        float spacing = 0.0f;           // the automatic grid's (the groups' largest without one)
        uint32_t dropped = 0;
        uint32_t pruned = 0;
    };
    // The bounds the automatic grid covers: every contributor's world triangles; false without any
    bool contributorBounds(const LightBakeInput& input, Vector3& boxMin, Vector3& boxMax);
    // The candidates of R12, the groups' flagged; false when the groups alone exceed maxProbes
    // (`overMax` gets them, sorted). `spacing` gets the grid's spacing after doubling
    bool placeProbes(const LightBakeInput& input, std::vector<BakedLightProbe>& candidates, float& spacing, std::vector<Entity>& overMax);
    // Places, drops (R13), traces (R14) and prunes (R15); false when cancelled
    bool bakeLightProbes(const LightBakeInput& input, const Occluders& occluders, const ParallelFn& parallel, ProbeBake& out,
                         std::vector<Entity>& overMax, std::atomic<uint64_t>& rays);

    // ---- reflection captures (LightBakeReflection.cpp, R24, R25)

    // Captures `probes` (indices into input.reflectionProbes) in input.settings.reflectionBounces
    // passes; `lighting` gives a hit its baked indirect light and the probes (the data being baked);
    // false when cancelled
    bool captureReflections(const LightBakeInput& input, const Occluders& occluders, const BakedLightingData& lighting,
                            const std::vector<size_t>& probes, const ParallelFn& parallel,
                            std::vector<LightBakeReflectionCapture>& captures, std::atomic<uint64_t>& rays);

}

#endif
