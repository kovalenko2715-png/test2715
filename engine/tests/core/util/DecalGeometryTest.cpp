// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector's mesh maths (docs/specs/decal-projector.md AC1): the surfaces in the box that
// face the projector, clipped to the box, lifted off along their normals, with UVs from the box (the
// image upright seen from +Z). CPU only.

#include "util/DecalGeometry.h"

#include "math/Quaternion.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace DecalGeometryTest_cpp {

using namespace jasperengine;

namespace {

    // a square of side 2 s in the plane z = depth, facing +Z (counter-clockwise seen from +Z)
    void square(float s, float depth, std::vector<Vector3>& vertices, std::vector<uint32_t>& indices, bool facingAway = false){
        const uint32_t base = (uint32_t)vertices.size();
        vertices.push_back(Vector3(-s, -s, depth));
        vertices.push_back(Vector3(s, -s, depth));
        vertices.push_back(Vector3(s, s, depth));
        vertices.push_back(Vector3(-s, s, depth));
        if (facingAway)
            indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        else
            indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }

    float area(const DecalGeometry::Mesh& mesh){
        float total = 0.0f;
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3){
            const Vector3& a = mesh.positions[mesh.indices[t]];
            const Vector3& b = mesh.positions[mesh.indices[t + 1]];
            const Vector3& c = mesh.positions[mesh.indices[t + 2]];
            total += 0.5f * (b - a).crossProduct(c - a).length();
        }
        return total;
    }

}

// a wall larger than the box: the decal is the box's face on it, lifted by the offset, its UVs
// spanning 0..1 with u along +x and v down +y
TEST(DecalGeometry, ClipsTheSurfaceToTheBox){
    std::vector<Vector3> vertices;
    std::vector<uint32_t> indices;
    square(5.0f, 0.0f, vertices, indices);
    DecalGeometry::Projector projector;
    projector.model = Matrix4::translateMatrix(Vector3(0.0f, 0.0f, 0.25f));
    projector.size = Vector3(2.0f, 1.0f, 1.0f);
    projector.surfaceOffset = 0.01f;
    DecalGeometry::Mesh mesh;
    DecalGeometry::appendSurface(projector, vertices, indices, mesh);

    ASSERT_GT(mesh.triangles(), 0u);
    EXPECT_NEAR(area(mesh), 2.0f, 1e-4f);
    for (size_t v = 0; v < mesh.positions.size(); v++){
        const Vector3& p = mesh.positions[v];
        EXPECT_LE(std::fabs(p.x), 1.0f + 1e-5f);
        EXPECT_LE(std::fabs(p.y), 0.5f + 1e-5f);
        // the wall at z 0 is z -0.25 in the projector's frame, lifted by the offset
        EXPECT_NEAR(p.z, -0.24f, 1e-5f);
        EXPECT_NEAR(mesh.normals[v].z, 1.0f, 1e-5f);
        const Vector2& uv = mesh.uvs[v];
        EXPECT_NEAR(uv.x, p.x / 2.0f + 0.5f, 1e-5f);
        EXPECT_NEAR(uv.y, 0.5f - p.y, 1e-5f);
    }
}

// a surface behind the box, one facing away, and one turned past Max Angle take nothing; one
// turned less takes the decal
TEST(DecalGeometry, KeepsOnlySurfacesInTheBoxFacingIt){
    DecalGeometry::Projector projector;
    projector.size = Vector3(1.0f, 1.0f, 1.0f);
    {
        std::vector<Vector3> vertices;
        std::vector<uint32_t> indices;
        square(1.0f, -2.0f, vertices, indices);
        DecalGeometry::Mesh mesh;
        DecalGeometry::appendSurface(projector, vertices, indices, mesh);
        EXPECT_EQ(mesh.triangles(), 0u) << "a surface outside the box";
    }
    {
        std::vector<Vector3> vertices;
        std::vector<uint32_t> indices;
        square(1.0f, 0.0f, vertices, indices, true);
        DecalGeometry::Mesh mesh;
        DecalGeometry::appendSurface(projector, vertices, indices, mesh);
        EXPECT_EQ(mesh.triangles(), 0u) << "a surface facing away";
    }
    auto turned = [&](float degrees){
        std::vector<Vector3> vertices;
        std::vector<uint32_t> indices;
        square(1.0f, 0.0f, vertices, indices);
        Quaternion rotation;
        rotation.fromAngleAxis(degrees, Vector3(0.0f, 1.0f, 0.0f));
        const Matrix4 turn = rotation.getRotationMatrix();
        for (Vector3& v : vertices)
            v = turn * v;
        DecalGeometry::Mesh mesh;
        DecalGeometry::appendSurface(projector, vertices, indices, mesh);
        return mesh.triangles();
    };
    projector.maxAngle = 60.0f;
    EXPECT_GT(turned(45.0f), 0u) << "45 degrees is within Max Angle 60";
    EXPECT_EQ(turned(75.0f), 0u) << "75 degrees is past Max Angle 60";
}

// the projector's frame: turned and scaled, the decal is still its box's face, in its local space
TEST(DecalGeometry, FollowsTheProjectorsFrame){
    std::vector<Vector3> vertices;
    std::vector<uint32_t> indices;
    // a wall at x = 3 facing +X
    vertices = {Vector3(3.0f, -4.0f, 4.0f), Vector3(3.0f, -4.0f, -4.0f), Vector3(3.0f, 4.0f, -4.0f), Vector3(3.0f, 4.0f, 4.0f)};
    indices = {0, 1, 2, 0, 2, 3};
    // turned so its +Z faces the wall's +X
    Quaternion rotation;
    rotation.fromAngleAxis(90.0f, Vector3(0.0f, 1.0f, 0.0f));
    if ((rotation.getRotationMatrix() * Vector3(0.0f, 0.0f, 1.0f)).x < 0.0f)
        rotation.fromAngleAxis(-90.0f, Vector3(0.0f, 1.0f, 0.0f));
    DecalGeometry::Projector projector;
    projector.model = Matrix4::translateMatrix(Vector3(3.0f, 1.0f, 0.0f)) * rotation.getRotationMatrix() *
                      Matrix4::scaleMatrix(Vector3(2.0f, 2.0f, 2.0f));
    projector.size = Vector3(1.0f, 0.5f, 1.0f);
    projector.surfaceOffset = 0.0f;
    DecalGeometry::Mesh mesh;
    DecalGeometry::appendSurface(projector, vertices, indices, mesh);
    ASSERT_GT(mesh.triangles(), 0u);
    // the box's face in local units (1 x 0.5), so 2 x 1 world units on the wall
    EXPECT_NEAR(area(mesh), 0.5f, 1e-4f);
    for (const Vector3& p : mesh.positions)
        EXPECT_NEAR(p.z, 0.0f, 1e-4f);
    const AABB bounds = DecalGeometry::worldBounds(projector.model, projector.size);
    EXPECT_NEAR(bounds.getMinimum().y, 0.5f, 1e-4f);
    EXPECT_NEAR(bounds.getMaximum().y, 1.5f, 1e-4f);
}

}  // namespace DecalGeometryTest_cpp
