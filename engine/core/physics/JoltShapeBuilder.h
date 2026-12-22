// SPDX-License-Identifier: MIT
//
// Jolt shapes from scene data, shared by the scene's PhysicsSystem and the edit-time
// PlacementWorld: the process-wide Jolt setup, the mesh geometry a shape reads in body space
// (its submesh views and triangles come from util/MeshTriangles) and the builders of every
// Collider3D type.
//
// Engine-internal, not installed: Jolt is a static library linked into the shared engine, so
// only libjasperengine may call it.

#pragma once

#include "Export.h"
#include "Entity.h"
#include "buffer/Buffer.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "Jolt/Jolt.h"
#include "Jolt/Core/JobSystemThreadPool.h"
#include "Jolt/Core/TempAllocator.h"
#include "Jolt/Physics/PhysicsSettings.h"
#include "Jolt/Physics/Collision/Shape/Shape.h"
#include "Jolt/Physics/Collision/PhysicsMaterial.h"
#endif

#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

namespace jasperengine {

    class Scene;
    struct MeshComponent;
    struct TerrainComponent;
    struct Collider3D;

    class JASPERENGINE_API JoltShapeBuilder {
    public:
        // Source vertices are in their own entity's space, which is the body's only when one
        // entity owns both. Brings them into body-local (rotation-free, world-scaled) space.
        static Matrix4 meshToBodyMatrix(Scene* scene, Entity bodyEntity, Entity meshEntity);

        // The linear part of the entity's modelMatrix with its world rotation taken out: entity
        // space into a frame at the entity's world position and rotation, scale and any shear (a
        // turned child of a non-uniformly scaled parent) included, as the renderer draws it
        static Matrix4 entityLinearMatrix(Scene* scene, Entity entity);

        // Transform::worldScale is the entity's accumulated scale, resolved by
        // RenderSystem::updateTransform. Identity when there is no Transform, matching an
        // unscaled body.
        static Vector3 entityWorldScale(Scene* scene, Entity entity);

        // Every vertex of meshEntity's source meshes in bodyEntity's space, a shared vertex range
        // once. False when meshEntity has no mesh geometry.
        static bool appendHullPoints(Scene* scene, Entity bodyEntity, Entity meshEntity, std::vector<Vector3>& points);
        // The triangles of meshEntity's source meshes in bodyEntity's space; meshes without an
        // index buffer are plain triangle lists. False when meshEntity has no mesh geometry.
        // triangleSlots (optional): each triangle's submesh slot, numbered over the source's mesh
        // nodes in order (docs/specs/physics-gameplay-volumes.md R19)
        static bool appendTriangles(Scene* scene, Entity bodyEntity, Entity meshEntity,
                                    std::vector<Vector3>& vertices, std::vector<uint32_t>& indices,
                                    std::vector<uint32_t>* triangleSlots = nullptr);
        // One heightfield sample per heightmap texel (the smaller side), at least 4 and at most
        // MAX_HEIGHTFIELD_SAMPLES (a larger heightmap is resampled through sampleTerrainSurface)
        static constexpr unsigned int MAX_HEIGHTFIELD_SAMPLES = 1025;
        static unsigned int defaultHeightFieldSamples(const TerrainComponent& terrain);
        // The terrain-local heights a heightfield of samplesSize x samplesSize holds at samples
        // [x0, x0 + w) x [y0, y0 + h), row by row: the one per-sample function of a build and of a
        // refresh after an edit (T1 R79), so the two agree. A negative scale mirrors as the build does.
        static void sampleHeightField(Scene* scene, TerrainComponent& terrain, const Vector3& scale, unsigned int samplesSize,
                                      unsigned int x0, unsigned int y0, unsigned int w, unsigned int h, float* out);

#ifdef JASPERENGINE_PHYSICS_3D
        // Jolt's global allocator/factory/type registration is process-wide; run once.
        static void ensureJoltGlobalInit();

        // One temp allocator + job system shared by every 3D world (the scenes' and the placement
        // worlds'). Updates run one at a time, so a single allocator avoids a 10 MiB buffer per
        // world. Physics jobs run on the engine's job system (one CPU budget for the engine and
        // Jolt; JE_JOLT_OWN_POOL keeps Jolt's own pool as a fallback). Intentionally leaked,
        // like Jolt's Factory. Past the 10 MiB (a world made with a large maxContactConstraints
        // asks its step for maxContactConstraints x ~450 bytes) the allocator falls back to
        // malloc instead of aborting.
        static JPH::TempAllocator& sharedPhysicsTempAllocator();
        static JPH::JobSystem& sharedPhysicsJobSystem();
        // The shared job system once a world made it, else null (never makes it)
        static JPH::JobSystem* existingPhysicsJobSystem();
        // A job system that runs every job on the thread updating the world: for a step whose
        // callbacks must answer on it (a Lua shouldCollide3D runs on the Lua thread only)
        static JPH::JobSystem& callingThreadPhysicsJobSystem();

        // The builders return null and set *error (when there is something to say) on failure.
        // hullTolerance: how far a point may lie outside the hull Jolt builds (its default 1 mm,
        // too coarse for a body a few millimetres thick)
        static JPH::ShapeRefC buildConvexHullShape(const std::vector<Vector3>& points, std::string* error,
                                                   float maxConvexRadius = JPH::cDefaultConvexRadius, float hullTolerance = 1.0e-3f);
        // material: every triangle's (null: Jolt's default). With slot materials (one per submesh
        // slot, null: `material`) each triangle takes its slot's (triangleSlots)
        static JPH::ShapeRefC buildMeshShape(const std::vector<Vector3>& vertices, const std::vector<uint32_t>& indices,
                                             std::string* error, const JPH::PhysicsMaterial* material = nullptr,
                                             const std::vector<uint32_t>* triangleSlots = nullptr,
                                             const std::vector<const JPH::PhysicsMaterial*>* slotMaterials = nullptr);
        // The rendered terrain surface (MeshSystem::sampleTerrainSurface) in terrain-local space,
        // scaled by scale (the entity's world scale, a negative x or z mirroring it):
        // samplesSize x samplesSize samples spanning the whole terrain, edge to edge.
        // samplesSize 0 is defaultHeightFieldSamples. A terrain without a heightmap is flat.
        // With layer materials (one per surface layer, null: `material`) each square takes its
        // dominant layer's (PhysicsSurfaces::cellLayers)
        static JPH::ShapeRefC buildHeightFieldShape(Scene* scene, TerrainComponent& terrain, const Vector3& scale,
                                                    unsigned int samplesSize, std::string* error, const JPH::PhysicsMaterial* material = nullptr,
                                                    const std::vector<const JPH::PhysicsMaterial*>* layerMaterials = nullptr);
        // The material list of a shape with parts: `material` (or Jolt's default) first, then the
        // parts that have one; partIndex maps a part to its place in it (0: the base). Past
        // maxEntries (a MeshShape holds 32) parts with the same .physicsmaterial share one entry
        // (the first such part's, which hits then report); parts still past it take the base and
        // `overflow` gets the error naming the fix. The shape is always made.
        static constexpr size_t MESH_MATERIALS_MAX = 32;
        static JPH::PhysicsMaterialList partMaterialList(const JPH::PhysicsMaterial* material,
                                                         const std::vector<const JPH::PhysicsMaterial*>& parts, std::vector<uint8_t>& partIndex,
                                                         size_t maxEntries = 255, std::string* overflow = nullptr);

        // One collider of entity's Rigidbody, sized by the entity's world scale, in the entity's
        // body space (its own position and rotation not applied). Source NONE reads the entity's
        // own mesh or heightfield. The collider itself is not changed. material: the surface of
        // the whole leaf (every triangle of a mesh or heightfield), null for Jolt's default.
        static JPH::ShapeRefC buildColliderShape(Scene* scene, Entity entity, const Collider3D& collider, std::string* error,
                                                 const JPH::PhysicsMaterial* material = nullptr);

    private:
        static JPH::ShapeRefC buildColliderLeaf(Scene* scene, Entity entity, const Collider3D& collider, std::string* error,
                                                const JPH::PhysicsMaterial* material);
#endif
    };

}
