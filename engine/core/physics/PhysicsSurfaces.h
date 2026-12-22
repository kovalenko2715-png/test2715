// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/physics-gameplay-volumes.md R19-R25, D5, D6)
// - The physics material of a collider and of its parts: a Mesh Collider's submesh slots
//   (Collider3D::physicsMaterials), a heightfield's terrain layers (TerrainSurfaceLayer::
//   physicsMaterial, the dominant layer per cell). What the shape builders give each part, and
//   what hits and contacts report from a (body, collider, part).
// - Resolution of a part: its own material; else the collider's (a script's, its asset), else
//   the body's (a script's, its asset); else none.
// - cellLayers: the layer per heightfield cell (centre of the square between four samples, the
//   build's own lattice and mirroring), -1 where the base (1 - the layers' weights) is stronger
//   or where no blend map can be read. Reads the blend maps' CPU pixels.
// - Main thread (the pool), or any thread for cellLayers over pixels nobody writes meanwhile.

#ifndef PHYSICS_SURFACES_H
#define PHYSICS_SURFACES_H

#include "Export.h"
#include "ecs/Entity.h"
#include "physics/PhysicsMaterial.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    class Scene;
    class Vector3;
    struct Collider3D;
    struct RigidbodyComponent;
    struct Rigidbody2DComponent;
    struct Collider2D;
    struct TerrainComponent;
    namespace terraincore{
        struct WorldTile;
        struct WorldLattice;
    }

    namespace PhysicsSurfaces{

        // the collider's own material (a script's, else its asset), else the body's
        JASPERENGINE_API std::shared_ptr<PhysicsMaterialRuntime> colliderMaterial3D(const RigidbodyComponent& body, const Collider3D& collider);
        JASPERENGINE_API std::shared_ptr<PhysicsMaterialRuntime> colliderMaterial2D(const Rigidbody2DComponent& body, const Collider2D& collider);

        // the terrain a HEIGHTFIELD collider of `owner` reads (null: none)
        JASPERENGINE_API TerrainComponent* heightfieldTerrain(Scene* scene, Entity owner, const Collider3D& collider);
        // some layer of the terrain has a physics material
        JASPERENGINE_API bool hasLayerMaterials(const TerrainComponent& terrain);
        // the path of a part's own material ("" when it takes the collider's): a MESH's slot, a
        // HEIGHTFIELD's layer
        JASPERENGINE_API std::string partPath(Scene* scene, Entity owner, const Collider3D& collider, int part);
        // how many parts the collider has materials for (0: one surface, as before)
        JASPERENGINE_API size_t partCount(Scene* scene, Entity owner, const Collider3D& collider);

        // the layer of each cell of [x0, x0 + w) x [y0, y0 + h) (row by row) of a samples x samples
        // heightfield over the terrain, scaled (mirrored) as the build is. false: no blend map has
        // pixels on the CPU (not loaded yet, or released), every cell the base's
        JASPERENGINE_API bool cellLayers(TerrainComponent& terrain, const Vector3& scale, unsigned int samples,
                                         unsigned int x0, unsigned int y0, unsigned int w, unsigned int h, std::vector<int>& out);

        // A Terrain World chunk's layer per cell: `quads` x `quads` squares from the tile's sample
        // (firstX, firstZ), row by row along z, from the tile's own blend maps (bilinear at the square's
        // centre, as cellLayers); -1 where the base is stronger. false: no layer has a weight there
        // (the tile has no blend map), every cell the base's
        JASPERENGINE_API bool worldCellLayers(const terraincore::WorldTile& tile, const terraincore::WorldLattice& lattice, int layerCount,
                                              int firstX, int firstZ, int quads, std::vector<int>& out);

        // What a hit or a contact of a 3D body reports: the material of the part (-1: none) of the
        // collider at the body's combined index, else the collider's, else the body's; empty when none
        JASPERENGINE_API PhysicsMaterial materialOf3D(Scene* scene, Entity body, int collider, int part);
        JASPERENGINE_API PhysicsMaterial materialOf2D(Scene* scene, Entity body, int collider);
        // the MCP form: the asset path, "(script)" for one a script made, "" for none
        JASPERENGINE_API std::string describe(const PhysicsMaterial& material);
    }

}

#endif //PHYSICS_SURFACES_H
