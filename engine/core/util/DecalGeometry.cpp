// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "DecalGeometry.h"

#include "math/Vector4.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace{

    // a polygon clipped by the half space where component axis, times sign, is at most 0.5
    // (Sutherland-Hodgman); positions in box units
    void clipPolygon(const std::vector<Vector3>& in, int axis, float sign, std::vector<Vector3>& out){
        out.clear();
        const size_t count = in.size();
        for (size_t i = 0; i < count; i++){
            const Vector3& a = in[i];
            const Vector3& b = in[(i + 1) % count];
            const float da = 0.5f - sign * a[axis];
            const float db = 0.5f - sign * b[axis];
            if (da >= 0.0f)
                out.push_back(a);
            if ((da >= 0.0f) != (db >= 0.0f)){
                const float t = da / (da - db);
                out.push_back(a + (b - a) * t);
            }
        }
    }

}

AABB DecalGeometry::worldBounds(const Matrix4& model, const Vector3& size){
    AABB bounds;
    for (int corner = 0; corner < 8; corner++){
        const Vector3 local((corner & 1 ? 0.5f : -0.5f) * size.x, (corner & 2 ? 0.5f : -0.5f) * size.y, (corner & 4 ? 0.5f : -0.5f) * size.z);
        bounds.merge(model * local);
    }
    return bounds;
}

void DecalGeometry::appendSurface(const Projector& projector, const std::vector<Vector3>& worldVertices,
                                  const std::vector<uint32_t>& indices, Mesh& out){
    const Vector3 size(std::max(projector.size.x, 1e-6f), std::max(projector.size.y, 1e-6f), std::max(projector.size.z, 1e-6f));
    const Matrix4 toLocal = projector.model.inverse();
    const Matrix4 normalToLocal = projector.model.transpose();
    // the direction the projector looks from (its +Z), in world space: surfaces facing it take the decal
    const Vector4 axis4 = projector.model * Vector4(0.0f, 0.0f, 1.0f, 0.0f);
    const Vector3 facing = Vector3(axis4.x, axis4.y, axis4.z).normalized();
    const float angle = std::clamp(projector.maxAngle, 0.0f, 90.0f) * 0.017453292519943295f;
    const float minFacing = std::cos(angle) - 1e-6f;

    std::vector<Vector3> polygon, clipped;
    polygon.reserve(9);
    clipped.reserve(9);
    for (size_t t = 0; t + 2 < indices.size(); t += 3){
        if (indices[t] >= worldVertices.size() || indices[t + 1] >= worldVertices.size() || indices[t + 2] >= worldVertices.size())
            continue;
        const Vector3& a = worldVertices[indices[t]];
        const Vector3& b = worldVertices[indices[t + 1]];
        const Vector3& c = worldVertices[indices[t + 2]];
        Vector3 normal = (b - a).crossProduct(c - a);
        const float area = normal.length();
        if (!(area > 1e-12f))
            continue;
        normal = normal * (1.0f / area);
        if (normal.dotProduct(facing) < minFacing)
            continue;

        // off the surface, then into box units ([-0.5, 0.5] on each axis inside the box)
        const Vector3 offset = normal * projector.surfaceOffset;
        polygon.clear();
        for (const Vector3* p : {&a, &b, &c}){
            const Vector3 local = toLocal * (*p + offset);
            polygon.push_back(Vector3(local.x / size.x, local.y / size.y, local.z / size.z));
        }
        // wholly outside one face of the box: nothing
        bool outside = false;
        for (int k = 0; k < 3 && !outside; k++){
            outside = (polygon[0][k] > 0.5f && polygon[1][k] > 0.5f && polygon[2][k] > 0.5f) ||
                      (polygon[0][k] < -0.5f && polygon[1][k] < -0.5f && polygon[2][k] < -0.5f);
        }
        if (outside)
            continue;
        for (int k = 0; k < 3 && polygon.size() >= 3; k++){
            for (float sign : {1.0f, -1.0f}){
                clipPolygon(polygon, k, sign, clipped);
                polygon.swap(clipped);
                if (polygon.size() < 3)
                    break;
            }
        }
        if (polygon.size() < 3)
            continue;

        const Vector4 n4 = normalToLocal * Vector4(normal.x, normal.y, normal.z, 0.0f);
        const Vector3 localNormal = Vector3(n4.x, n4.y, n4.z).normalized();
        const uint32_t base = (uint32_t)out.positions.size();
        for (const Vector3& q : polygon){
            out.positions.push_back(Vector3(q.x * size.x, q.y * size.y, q.z * size.z));
            out.normals.push_back(localNormal);
            out.uvs.push_back(Vector2(std::clamp(q.x + 0.5f, 0.0f, 1.0f), std::clamp(0.5f - q.y, 0.0f, 1.0f)));
        }
        // a fan: the clipped polygon is convex and keeps the triangle's winding
        for (uint32_t k = 1; k + 1 < (uint32_t)polygon.size(); k++){
            out.indices.push_back(base);
            out.indices.push_back(base + k);
            out.indices.push_back(base + k + 1);
        }
    }
}
