// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector's mesh (docs/specs/decal-projector.md): the triangles of the surfaces in the
// projector's box that face it, clipped to the box on the CPU, as positions and normals in the
// projector's local space and UVs from the box (u along +x, v down +y: the image upright seen from
// +Z, where the projector looks from). Pure maths, no scene: MeshSystem gathers the surfaces.

#ifndef DECAL_GEOMETRY_H
#define DECAL_GEOMETRY_H

#include "Export.h"
#include "math/AABB.h"
#include "math/Matrix4.h"
#include "math/Vector2.h"
#include "math/Vector3.h"

#include <cstdint>
#include <vector>

namespace jasperengine{

    class JASPERENGINE_API DecalGeometry{
    public:
        struct Projector{
            Matrix4 model;                      // the projector's world matrix
            Vector3 size = Vector3(1.0f, 1.0f, 1.0f);
            float maxAngle = 80.0f;             // degrees from facing it a surface may turn
            float surfaceOffset = 0.002f;       // world units off the surface, along its normal
        };

        struct Mesh{
            std::vector<Vector3> positions;     // the projector's local space
            std::vector<Vector3> normals;       // the projector's local space, unit
            std::vector<Vector2> uvs;
            std::vector<uint32_t> indices;
            size_t triangles() const { return indices.size() / 3; }
        };

        // the world-space bounds of the projector's box
        static AABB worldBounds(const Matrix4& model, const Vector3& size);

        // a surface's triangles (world-space vertices, three indices each), the parts inside the
        // box that face the projector, appended to out
        static void appendSurface(const Projector& projector, const std::vector<Vector3>& worldVertices,
                                  const std::vector<uint32_t>& indices, Mesh& out);
    };

}

#endif //DECAL_GEOMETRY_H
