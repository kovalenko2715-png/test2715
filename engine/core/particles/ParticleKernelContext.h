// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef PARTICLES_PARTICLEKERNELCONTEXT_H
#define PARTICLES_PARTICLEKERNELCONTEXT_H

// What a kernel sees (docs/specs/S20-particles.md D3): channel pointers and a range, never an
// index list. Ranges start at 0 or on a chunk boundary (a multiple of 4); lanes past the end
// are unused slots a kernel may overwrite. Spawning goes through a staging area that starts at
// 0, so spawn kernels and the spawn pre-advance follow the same rule.

#include "particles/ParticleProgram.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace jasperengine { namespace particles {

    struct ParticlePath;
    struct SkinnedEmitFrame;

    inline constexpr uint32_t kChunkSize = 4096;       // particles per update work unit
    inline constexpr uint32_t kSpawnBatch = 1024;      // particles per spawn staging batch

    // A force field the External Forces module samples, in simulation space (ParticleWorld
    // gathers them from ForceFieldComponents, each emitter keeps those that overlap it)
    enum class ForceFieldShape : uint8_t { Sphere, Box, Cylinder, Infinite };
    enum class ForceFieldType : uint8_t { Directional, Radial, Vortex, Turbulence, Drag };

    struct ForceFieldSample {
        ForceFieldShape shape = ForceFieldShape::Sphere;
        ForceFieldType type = ForceFieldType::Directional;
        uint8_t pad[2] = {0, 0};
        uint32_t layers = 1;
        // simulation space to the field's unit space (the shape is the unit sphere, cube or
        // cylinder there), column-major 3x4
        float toField[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        float center[3] = {0, 0, 0};
        float axis[3] = {0, 1, 0};         // vortex axis / wind direction (unit, simulation space)
        float strength = 1.0f;             // this tick's (a pulsing wind's strength already applied)
        float turbulence = 0.0f;           // Directional: noise added to the wind
        float frequency = 1.0f;            // Turbulence, and the Directional turbulence
        float falloff[17] = {};            // strength over the normalized distance 0..1 (17 samples)
        float aabbMin[3] = {0, 0, 0};
        float aabbMax[3] = {0, 0, 0};
        uint32_t seed = 0;
    };

    // A hit a collision provider reports (simulation space)
    struct CollisionHit {
        float position[3] = {0, 0, 0};
        float normal[3] = {0, 1, 0};
    };

    // The queries a collision provider answers. Terrain is answered inline in the kernels (it
    // must be thread-safe); rays are batched per chunk and cast by the collision stage.
    struct CollisionProvider {
        // the terrain surface under a point (simulation space): a point on it and its normal;
        // false when no terrain covers the point
        bool (*terrain)(const void* context, const float point[3], float surface[3], float normal[3]) = nullptr;
        // a ray (or swept sphere of `radius`) from `from` to `to`: the first hit
        bool (*ray)(const void* context, const float from[3], const float to[3], float radius, uint32_t layers, CollisionHit& hit) = nullptr;
        const void* context = nullptr;
    };

    // A contact plane found by a world query, shared by the particles of a grid cell (world
    // collision, R8): normal and d (dot(n, p) + d = 0), and the tick it was found (0: none)
    struct CachedPlane {
        float plane[4] = {0, 1, 0, 0};
        uint32_t tick = 0;
        uint32_t key = 0;
    };
    inline constexpr uint32_t kPlaneGridSize = 4096;
    // a particle's cached plane after a probe found its path clear: never hit (dot(n, p) + d > 0)
    inline constexpr float kEmptyPlaneD = 1.0e30f;
    // World 2D: how far (a share of the radius) a particle may sink into a surface at the start of
    // a tick and still collide with it (resting contact); deeper, it started inside and ignores it
    inline constexpr float kStartInsideTolerance = 0.05f;

    struct RayRequest {
        uint32_t particle = 0;
        float from[3] = {0, 0, 0};
        float to[3] = {0, 0, 0};
        float radius = 0.0f;
    };

    struct CollisionEvent {
        float position[3] = {0, 0, 0};
        float normal[3] = {0, 1, 0};
        float velocity[3] = {0, 0, 0};
        uint32_t particleId = 0;      // the spawn index
        uint32_t index = 0;           // the particle's slot when it hit
        bool killed = false;
    };

    // Per-thread scratch of the kernels (one chunk's worth)
    struct ChunkScratch {
        alignas(16) float ax[kChunkSize];
        alignas(16) float ay[kChunkSize];
        alignas(16) float az[kChunkSize];
        alignas(16) float vx[kChunkSize];   // animated velocity
        alignas(16) float vy[kChunkSize];
        alignas(16) float vz[kChunkSize];
        alignas(16) float dt[kChunkSize];   // per-particle dt (spawn pre-advance)
        // the Noise module's 8-wide path: the field summed over the octaves, one octave's sample
        alignas(32) float noiseX[kChunkSize];
        alignas(32) float noiseY[kChunkSize];
        alignas(32) float noiseZ[kChunkSize];
        alignas(32) float curlX[kChunkSize];
        alignas(32) float curlY[kChunkSize];
        alignas(32) float curlZ[kChunkSize];
        bool hasAccel = false;
        bool hasAnimated = false;
    };

    // What one chunk's update produced
    struct ChunkOutput {
        uint32_t deadCount = 0;
        uint32_t* dead = nullptr;          // kChunkSize entries: absolute indices, ascending
        uint32_t rayCount = 0;
        RayRequest* rays = nullptr;        // kChunkSize entries
        uint32_t eventCount = 0;
        CollisionEvent* events = nullptr;  // up to maxEvents
        uint32_t maxEvents = 0;
        float boundsMin[3] = {3.0e38f, 3.0e38f, 3.0e38f};
        float boundsMax[3] = {-3.0e38f, -3.0e38f, -3.0e38f};
    };

    struct KernelContext {
        float* ch[ChCount] = {};             // channel bases (nullptr: absent)
        const ParticleProgram* program = nullptr;
        const unsigned char* pool = nullptr;  // the program's parameter pool
        uint32_t seed = 0;
        uint32_t tick = 0;                    // ticks since the start (per-tick randomness)
        float dt = 0.0f;                      // the tick's step
        const float* dtLanes = nullptr;       // per-particle steps (pre-advance), indexed from the range's 0
        float emitterTime = 0.0f;             // the emitter's time over its duration (0 to 1)
        float time = 0.0f;                    // seconds simulated (noise scroll, pulses)
        float gravity[3] = {0, 0, 0};         // in simulation space
        // emitter space to simulation space (identity in Local simulation space), 3x4 column-major
        float emitterToSim[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        // world directions to simulation space (identity in World simulation space), 3x3
        float worldToSimDir[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        // emitter directions to simulation space (the emitter's rotation in World space)
        float emitterToSimDir[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        // the same rotation as a quaternion (x, y, z, w): mesh particles' orientation
        float emitterToSimQuat[4] = {0, 0, 0, 1};
        float sizeScale = 1.0f;               // the scaling mode's factor on sizes
        const ForceFieldSample* fields = nullptr;
        uint32_t fieldCount = 0;
        const CollisionProvider* collision = nullptr;
        float collisionPlanes[kMaxCollisionPlanes][4] = {};   // the program's planes and the component's
        uint32_t collisionPlaneCount = 0;
        // world collision: the planes of the grid cells (read-only during the update)
        const CachedPlane* planeGrid = nullptr;
        float planeCellInv = 1.0f;
        ChunkScratch* scratch = nullptr;
        ChunkOutput* out = nullptr;
        // spawn: the staged particles' emitter transform blend (0 previous tick, 1 this one)
        const float* spawnFraction = nullptr;
        float prevEmitterToSim[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        float prevEmitterToSimDir[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        float emitterVelocity[3] = {0, 0, 0};  // simulation space, units per second
        // the change of the emitter's velocity over this tick (Inherit Velocity's Current mode)
        float emitterVelocityDelta[3] = {0, 0, 0};
        bool preAdvance = false;               // the update ops run over just-spawned particles
        // the shape's Loop / Ping-Pong phases at the tick's start and their rates over it: arc
        // in degrees (one arc length a wrap), radius in radius lengths
        float arcPhase = 0.0f, arcRate = 0.0f;
        float radiusPhase = 0.0f, radiusRate = 0.0f;
        // a burst being spawned: the batch's first particle's index in it and its size (0: not a
        // burst, Burst Spread picks at random)
        uint32_t spreadBase = 0, spreadCount = 0;
        // the noise field's scroll so far (a scroll speed that is not a constant)
        float noiseScroll = 0.0f;
        // the path the Path shape and Follow Path read (VFX R11; null: the unit segment), and the
        // emitter's time in its cycle at the tick's start (the Path shape's Loop and Ping-Pong
        // phase is that of the birth, so a loop repeats)
        const ParticlePath* path = nullptr;
        float cycleTime = 0.0f;
        // the bound path's end in simulation space, for Distance to Path End (set only when the
        // program uses it; docs/specs/particle-limits-paths-skinned-shape.md R11)
        float pathEnd[3] = {0, 0, 0};
        // the Skinned Mesh Renderer shape's surface this tick (null: none bound, births at the
        // emitter's origin; R14)
        const SkinnedEmitFrame* skin = nullptr;
    };

    // ---------------------------------------------------------------- the skinned surface
    // The Skinned Mesh Renderer shape's surface (docs/specs/particle-limits-paths-skinned-shape.md
    // R14, D6): the target mesh in bind pose, built once by the host, and a frame's pose of it (the
    // joints' skin matrices). A birth skins only the vertices it picks, with the vertex shader's
    // linear blend (shaderlib includes/skinning.glsl: the weighted sum of the joints' matrices, the
    // position divided by its w, a joint past the palette contributing nothing), so its cost never
    // depends on the mesh's size.
    struct SkinnedEmitSource {
        std::vector<float> positions;     // mesh space, x y z per vertex
        std::vector<float> normals;       // x y z per vertex (0 when the mesh has none)
        std::vector<int32_t> boneIds;     // 4 per vertex
        std::vector<float> boneWeights;   // 4 per vertex
        std::vector<uint32_t> triangles;  // 3 vertices each
        std::vector<float> areaCdf;       // the triangles' cumulative bind-pose areas, normalized

        uint32_t vertexCount() const { return (uint32_t)(positions.size() / 3); }
        uint32_t triangleCount() const { return (uint32_t)(triangles.size() / 3); }
        bool empty() const { return positions.empty(); }

        // the area table of `triangles`
        void computeAreas(){
            areaCdf.clear();
            float total = 0.0f;
            for (size_t t = 0; t + 2 < triangles.size(); t += 3){
                const float* a = &positions[triangles[t] * 3];
                const float* b = &positions[triangles[t + 1] * 3];
                const float* c = &positions[triangles[t + 2] * 3];
                const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float x = e1[1] * e2[2] - e1[2] * e2[1], y = e1[2] * e2[0] - e1[0] * e2[2], z = e1[0] * e2[1] - e1[1] * e2[0];
                total += std::sqrt(x * x + y * y + z * z);
                areaCdf.push_back(total);
            }
            for (float& v : areaCdf) v = total > 0.0f ? v / total : 1.0f;
        }
    };

    // A frame's pose in simulation space: per joint its skin matrix (column-major 3x4: the mesh's
    // world matrix times its palette entry, then world to simulation space), and the mesh's own
    // matrix for a vertex without weights
    struct SkinnedEmitFrame {
        const SkinnedEmitSource* source = nullptr;
        const float (*joints)[12] = nullptr;
        uint32_t jointCount = 0;
        float meshToSim[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        // vertices skinned so far (the runtime's count; births are spawned on one thread)
        uint64_t* skinnedVertices = nullptr;
    };

    // What the host hands an emitter each frame (EmitterInput::skin): the surface and the joints'
    // skin matrices in world space (the mesh's world matrix times its palette entry), 3x4
    struct SkinnedEmitInput {
        const SkinnedEmitSource* source = nullptr;
        const float (*joints)[12] = nullptr;
        uint32_t jointCount = 0;
        float meshWorld[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    };

    // the joints a birth's vertices are bound to and their summed weights: at most 3 vertices of 4
    // joints each, whatever the rig's size
    struct SkinnedJointWeights {
        uint32_t joint[12];
        float weight[12];
        uint32_t count = 0;
        void add(uint32_t j, float w){
            for (uint32_t k = 0; k < count; k++){
                if (joint[k] == j){ weight[k] += w; return; }
            }
            if (count < 12){ joint[count] = j; weight[count] = w; count++; }
        }
        // the heaviest (the first of equals); kNoBone without a weight
        uint32_t dominant() const {
            uint32_t best = 0xffffffffu;
            float most = 0.0f;
            for (uint32_t k = 0; k < count; k++){
                if (weight[k] > most){ most = weight[k]; best = joint[k]; }
            }
            return best;
        }
    };

    // a vertex under the frame's pose: position and (unit) normal in simulation space; `jointWeight`
    // (if given) gets `scale` times each of its weights
    inline void skinVertex(const SkinnedEmitFrame& frame, uint32_t vertex, float position[3], float normal[3],
                           SkinnedJointWeights* jointWeight = nullptr, float scale = 1.0f){
        const SkinnedEmitSource& s = *frame.source;
        const float* p = &s.positions[vertex * 3];
        const float* n = &s.normals[vertex * 3];
        float m[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        float total = 0.0f;
        for (int k = 0; k < 4; k++){
            const int32_t id = s.boneIds[vertex * 4 + k];
            const float w = s.boneWeights[vertex * 4 + k];
            if (w == 0.0f || id < 0 || (uint32_t)id >= frame.jointCount)
                continue;
            for (int e = 0; e < 12; e++) m[e] += frame.joints[id][e] * w;
            total += w;
            if (jointWeight)
                jointWeight->add((uint32_t)id, w * scale);
        }
        const float* t = frame.meshToSim;
        float inv = 1.0f;
        if (total > 0.0f){
            t = m;
            inv = 1.0f / total;
        }
        for (int c = 0; c < 3; c++){
            position[c] = (t[c] * p[0] + t[3 + c] * p[1] + t[6 + c] * p[2] + t[9 + c]) * inv;
            normal[c] = t[c] * n[0] + t[3 + c] * n[1] + t[6 + c] * n[2];
        }
        const float len = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
        if (len > 1.0e-12f){
            for (int c = 0; c < 3; c++) normal[c] /= len;
        }else{
            normal[0] = 0.0f; normal[1] = 1.0f; normal[2] = 0.0f;
        }
        if (frame.skinnedVertices)
            (*frame.skinnedVertices)++;
    }

    // One birth on the posed surface: a vertex (vertexMode), or a triangle picked by its
    // bind-pose area (u) and a uniform point on it (v, w). Returns the joint the point is most
    // bound to (its weights summed over the picked vertices, by their barycentric share), or
    // 0xffffffff for a point without weights (it moves with the mesh, no bone). The source must
    // not be empty.
    inline uint32_t sampleSkinned(const SkinnedEmitFrame& frame, bool vertexMode, float u, float v, float w, float position[3], float normal[3]){
        const SkinnedEmitSource& s = *frame.source;
        SkinnedJointWeights weights;
        if (vertexMode || s.triangleCount() == 0){
            uint32_t vi = (uint32_t)(u * (float)s.vertexCount());
            if (vi >= s.vertexCount()) vi = s.vertexCount() - 1;
            skinVertex(frame, vi, position, normal, &weights);
        }else{
            uint32_t lo = 0, hi = s.triangleCount() - 1;
            while (lo < hi){
                const uint32_t mid = (lo + hi) / 2;
                if (s.areaCdf[mid] < u) lo = mid + 1; else hi = mid;
            }
            float a = v, b = w;
            if (a + b > 1.0f){ a = 1.0f - a; b = 1.0f - b; }
            const float bary[3] = {1.0f - a - b, a, b};
            position[0] = position[1] = position[2] = 0.0f;
            normal[0] = normal[1] = normal[2] = 0.0f;
            for (int corner = 0; corner < 3; corner++){
                float cp[3], cn[3];
                skinVertex(frame, s.triangles[lo * 3 + corner], cp, cn, &weights, bary[corner]);
                for (int c = 0; c < 3; c++){
                    position[c] += cp[c] * bary[corner];
                    normal[c] += cn[c] * bary[corner];
                }
            }
            const float len = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
            if (len > 1.0e-12f){
                for (int c = 0; c < 3; c++) normal[c] /= len;
            }else{
                normal[0] = 0.0f; normal[1] = 1.0f; normal[2] = 0.0f;
            }
        }
        return weights.dominant();
    }

    // a 3x4 affine matrix's inverse (column-major); false (and the identity) when singular
    inline bool inverseAffine34(const float m[12], float out[12]){
        const float a = m[0], b = m[3], c = m[6];
        const float d = m[1], e = m[4], f = m[7];
        const float g = m[2], h = m[5], i = m[8];
        const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
        const float det = a * A + b * B + c * C;
        if (std::fabs(det) < 1.0e-20f){
            const float identity[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
            std::memcpy(out, identity, sizeof(identity));
            return false;
        }
        const float inv = 1.0f / det;
        // rows of the inverse 3x3, stored column-major
        const float r[9] = {A * inv, -(b * i - c * h) * inv, (b * f - c * e) * inv,
                            B * inv, (a * i - c * g) * inv, -(a * f - c * d) * inv,
                            C * inv, -(a * h - b * g) * inv, (a * e - b * d) * inv};
        // r is row-major [row][col]: out column-major col*3+row
        for (int row = 0; row < 3; row++)
            for (int col = 0; col < 3; col++) out[col * 3 + row] = r[row * 3 + col];
        for (int row = 0; row < 3; row++)
            out[9 + row] = -(out[row] * m[9] + out[3 + row] * m[10] + out[6 + row] * m[11]);
        return true;
    }

    // a * b, both 3x4 affine, column-major
    inline void multiplyAffine34(const float a[12], const float b[12], float out[12]){
        float r[12];
        for (int col = 0; col < 4; col++){
            for (int row = 0; row < 3; row++){
                float v = a[row] * b[col * 3] + a[3 + row] * b[col * 3 + 1] + a[6 + row] * b[col * 3 + 2];
                if (col == 3) v += a[9 + row];
                r[col * 3 + row] = v;
            }
        }
        std::memcpy(out, r, sizeof(r));
    }

    // The kernels of one back end (ParticleKernels.h instantiates them per back end)
    struct KernelTable {
        const char* backend = "";
        void (*spawn)(const KernelContext& ctx, const Op& op, uint32_t begin, uint32_t end) = nullptr;
        void (*update)(const KernelContext& ctx, const Op& op, uint32_t begin, uint32_t end) = nullptr;
    };

    // the widest back end of the build (or Scalar when particles.forceScalar / JASPERENGINE_SIMD_DISABLE)
    JASPERENGINE_API const KernelTable& nativeKernels();
    JASPERENGINE_API const KernelTable& scalarKernels();
    // the table the runtime uses now: native unless forced to scalar
    JASPERENGINE_API const KernelTable& activeKernels();
    JASPERENGINE_API void setForceScalarKernels(bool forceScalar);
    JASPERENGINE_API bool forceScalarKernels();

}}

#endif // PARTICLES_PARTICLEKERNELCONTEXT_H
