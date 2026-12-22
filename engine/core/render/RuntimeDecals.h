// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Runtime decals (docs/specs/scene-rendering-controls.md R32-R46, D9): impacts, footprints and
// splats a game spawns (Lua Decals.spawn). The main thread gathers the receivers that meet the
// decal's box (opaque unskinned meshes, whose bytes it hands over, and Terrain, which it samples),
// a job culls the meshes' triangles to the box and clips them all with DecalGeometry, and every decal of one material is a range of one dynamic world-space mesh on a
// system entity of the scene (never saved): one draw per material, no shadows. A pool of Max Decals
// (Project Settings > Graphics > Decals, capped by the Device Tier's max_decals) recycles the oldest
// non-permanent decal once a new decal's clip is accepted; a decal whose receiver moves, turns off,
// goes or (a Terrain World tile) leaves memory is removed. A scene that never spawned one has no
// entity, no buffer and no per-frame work.

#ifndef RUNTIME_DECALS_H
#define RUNTIME_DECALS_H

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Vector3.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine{

    class Scene;

    struct DecalSpawn{
        // a .material asset path (on a mesh of the running scenes, as Material.load), or a texture
        // path drawn with the Decal Projector's default material (built-in Lit, alpha blended)
        std::string material;
        Vector3 point;
        Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);   // the decal's -Z looks along -normal
        Vector3 size = Vector3(1.0f, 1.0f, 1.0f);     // width, height, depth (world units)
        float rotation = 0.0f;      // degrees about the normal
        float lifetime = 0.0f;      // seconds of scene time; 0: until recycled or removed
        float fade = 0.0f;          // seconds at the end of the lifetime its alpha falls to 0
        float maxAngle = 80.0f;     // degrees a surface may turn from facing it (0..90)
        bool permanent = false;     // never recycled nor replaced by an overlapping decal
    };

    // one live decal, as edit_decals lists it
    struct RuntimeDecalInfo{
        uint32_t handle = 0;
        std::string material;
        Vector3 point;
        Vector3 normal;
        Vector3 size;
        float age = 0.0f;
        float lifetime = 0.0f;
        float fade = 0.0f;
        bool permanent = false;
        bool pending = false;       // its clip job has not come back yet
        uint32_t vertices = 0;
    };

    // get_render_stats' decals block (R44)
    struct RuntimeDecalStats{
        struct Material{
            std::string material;
            uint32_t count = 0;
            uint32_t vertices = 0;
        };
        uint32_t max = 0;
        uint32_t used = 0;                  // the pool: decals whose clip was taken
        uint64_t recycled = 0;              // since the scene's first decal
        uint32_t recycledLastFrame = 0;
        uint32_t recyclingFrames = 0;       // frames in a row, up to the last, that recycled
        std::vector<Material> byMaterial;
    };

    class JASPERENGINE_API RuntimeDecals{
    public:
        // a decal clipped to more vertices than this is refused with a warning (R33)
        static constexpr uint32_t MAX_VERTICES = 1024;
        // Project Settings > Graphics > Decals > Max Decals (R36)
        static constexpr uint32_t DEFAULT_MAX_DECALS = 256;
        static constexpr uint32_t MIN_MAX_DECALS = 1;
        static constexpr uint32_t MAX_MAX_DECALS = 4096;
        // the projector's (DecalProjectorComponent): off the surface, and the polygon offset
        static constexpr float SURFACE_OFFSET = 0.002f;
        static constexpr float DEPTH_BIAS = 2.0f;

        // R32: a handle (never 0), or 0 with the reason logged (and in error when given) when
        // nothing can receive it. The geometry comes from a job, taken by the next update: it is
        // drawn a frame later (at once without a job system); a decal whose clip covers no surface
        // or too many vertices goes then, having replaced or recycled nothing
        static uint32_t spawn(Scene* scene, const DecalSpawn& spawn, std::string* error = nullptr);
        // R39: false when the handle is not alive
        static bool remove(uint32_t handle);
        static bool remove(Scene* scene, uint32_t handle);
        // every decal of the scene and their meshes, at once (leaving Play calls it too)
        static void clear(Scene* scene);
        // R40: live decals of the scene (pending ones included)
        static size_t count(Scene* scene);
        static bool isAlive(uint32_t handle);
        // the pool size now: Max Decals under the Device Tier's max_decals
        static uint32_t maxDecals();
        static void setProjectMaxDecals(uint32_t max);
        static uint32_t getProjectMaxDecals();

        // waits for the scene's clip jobs and takes their results now (tests, edit_decals)
        static void finishPending(Scene* scene);
        // clip jobs the job system still holds, whatever became of their decal or scene (tests)
        static size_t clipsInFlight();
        // once a frame, from MeshSystem::update: results in, lifetimes, fades, moved receivers,
        // terrain edits, the material meshes rebuilt. Nothing when no scene has a decal
        static void update(Scene* scene);
        // the scene is deleted: its decals go with it (its entities are the scene's to free)
        static void forgetScene(Scene* scene);

        static std::vector<RuntimeDecalInfo> list(Scene* scene);
        // false when the scene has no decal (get_render_stats then leaves the block out)
        static bool getStats(Scene* scene, RuntimeDecalStats& out);
        // the system entity drawing a material's decals (NULL_ENTITY: none)
        static Entity getMeshEntity(Scene* scene, const std::string& material);

        // edit_decals' ray (R45): the nearest of a physics hit and a terrain hit, with its normal
        static bool raycast(Scene* scene, const Vector3& origin, const Vector3& direction, float maxDistance, Vector3& point, Vector3& normal);
    };

}

#endif //RUNTIME_DECALS_H
