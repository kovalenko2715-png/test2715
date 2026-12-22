// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The values scenes are made of: vectors, quaternions, matrices, rectangles, boxes, stencils.
// Written as flow sequences of exact decimal text (a quaternion as a flow map of its named
// components), read back to the same floats; NaN and infinity never reach a file.

#include "StreamTestAccess.h"
#include "component/Transform.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <limits>

namespace StreamValueTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {
    // through text, as a file round-trips
    YAML::Node reread(const YAML::Node& node){
        return YAML::Load(YAML::Dump(node));
    }
    const float notANumber = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
}

TEST(StreamValue, Vector2RoundTrips){
    const Vector2 v(1.5f, -0.1f);
    EXPECT_EQ(StreamTestAccess::decodeVector2(reread(StreamTestAccess::encodeVector2(v))), v);
}

TEST(StreamValue, Vector3RoundTripsExactly){
    const Vector3 v(0.1f, -123456.789f, 3.0e-7f);
    EXPECT_EQ(StreamTestAccess::decodeVector3(reread(StreamTestAccess::encodeVector3(v))), v);
}

TEST(StreamValue, Vector3IsAFlowSequence){
    EXPECT_EQ(YAML::Dump(StreamTestAccess::encodeVector3(Vector3(1, 2.5f, -3))), "[1, 2.5, -3]");
}

TEST(StreamValue, Vector4RoundTrips){
    const Vector4 v(0.25f, 0.5f, 0.75f, 1.0f);
    EXPECT_EQ(StreamTestAccess::decodeVector4(reread(StreamTestAccess::encodeVector4(v))), v);
}

TEST(StreamValue, QuaternionRoundTrips){
    const Quaternion q(33.0f, Vector3(1, 2, 3).normalized());
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(reread(StreamTestAccess::encodeQuaternion(q))), q);
}

// #579 (owner decision 2026-12-08): files name a rotation's components, as Unity writes them, so
// nothing outside the editor can read four numbers in the wrong order
TEST(StreamValue, QuaternionIsWrittenByName){
    const Quaternion q(0.4823573f, 0.1215465f, -0.8648481f, -0.0677909f);   // (w, x, y, z)
    EXPECT_EQ(YAML::Dump(StreamTestAccess::encodeQuaternion(q)), "{x: 0.1215465, y: -0.8648481, z: -0.0677909, w: 0.4823573}");
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Load("{w: 0.4823573, z: -0.0677909, x: 0.1215465, y: -0.8648481}")), q)
        << "read by name, in any order";
}

// four numbers are no rotation in the current format: [w, x, y, z] (files before scene format 13)
// cannot be told from the tools' [x, y, z, w], so neither is guessed: the value keeps its fallback
// (the load report names it; StreamMigrations names the rotations of older files first)
TEST(StreamValue, FourNumbersAreNotARotation){
    const Quaternion base(0.9238795f, 0.0f, 0.3826834f, 0.0f);
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Load("[0.4823573, 0.1215465, -0.8648481, -0.0677909]"), base), base);
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Load("{x: 0, y: 0, z: 1}"), base), base) << "all four named";
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Load("{x: 0, y: 0, z: 0, w: 1, v: 2}"), base), base);
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Node(), base), base) << "absent";
    Quaternion legacy;
    ASSERT_TRUE(StreamTestAccess::decodeQuaternionWXYZ(YAML::Load("[0.4823573, 0.1215465, -0.8648481, -0.0677909]"), legacy));
    EXPECT_EQ(legacy, Quaternion(0.4823573f, 0.1215465f, -0.8648481f, -0.0677909f));
    EXPECT_FALSE(StreamTestAccess::decodeQuaternionWXYZ(YAML::Load("{x: 0, y: 0, z: 0, w: 1}"), legacy));
}

TEST(StreamValue, Matrix4RoundTrips){
    const Matrix4 m = Matrix4::translateMatrix(1, 2, 3) * Matrix4::rotateMatrix(17.0f, Vector3(0, 1, 0)) * Matrix4::scaleMatrix(0.3f);
    EXPECT_EQ(StreamTestAccess::decodeMatrix4(reread(StreamTestAccess::encodeMatrix4(m))), m);
}

TEST(StreamValue, RectRoundTrips){
    Rect rect(0.1f, 0.2f, 0.3f, 0.4f);
    Rect read = StreamTestAccess::decodeRect(reread(StreamTestAccess::encodeRect(rect)));
    EXPECT_TRUE(read == rect);
}

TEST(StreamValue, AABBRoundTrips){
    const AABB box(Vector3(-1, -2, -3), Vector3(4, 5, 6));
    EXPECT_TRUE(StreamTestAccess::decodeAABB(reread(StreamTestAccess::encodeAABB(box))) == box);
}

TEST(StreamValue, NonFiniteValuesAreWrittenAsZero){
    EXPECT_EQ(StreamTestAccess::decodeVector3(reread(StreamTestAccess::encodeVector3(Vector3(notANumber, infinity, -infinity)))), Vector3(0, 0, 0));
    EXPECT_FLOAT_EQ(StreamTestAccess::finiteOr(notANumber, 7.0f), 7.0f);
    EXPECT_FLOAT_EQ(StreamTestAccess::finiteOr(infinity, notANumber), 0.0f);
    EXPECT_FLOAT_EQ(StreamTestAccess::positiveFiniteOr(-2.0f, 3.0f), 3.0f);
    EXPECT_FLOAT_EQ(StreamTestAccess::positiveFiniteOr(0.0f, -1.0f), 1.0f);
    EXPECT_FLOAT_EQ(StreamTestAccess::positiveFiniteOr(2.0f, 3.0f), 2.0f);
}

TEST(StreamValue, MalformedVectorsGiveTheirDefaults){
    EXPECT_EQ(StreamTestAccess::decodeVector3(YAML::Load("[1, 2]")), Vector3());
    EXPECT_EQ(StreamTestAccess::decodeVector3(YAML::Load("text")), Vector3());
    EXPECT_EQ(StreamTestAccess::decodeQuaternion(YAML::Load("[1, 2, 3]")), Quaternion::IDENTITY);
    EXPECT_EQ(StreamTestAccess::decodeVector3(YAML::Node()), Vector3());
}

TEST(StreamValue, LayerMasksReadUnsignedAndMinusOne){
    EXPECT_EQ(StreamTestAccess::decodeLayerMask(YAML::Load("5"), 0), 5u);
    EXPECT_EQ(StreamTestAccess::decodeLayerMask(YAML::Load("4294967295"), 0), 0xFFFFFFFFu);
    EXPECT_EQ(StreamTestAccess::decodeLayerMask(YAML::Load("-1"), 0), 0xFFFFFFFFu);
    EXPECT_EQ(StreamTestAccess::decodeLayerMask(YAML::Load("lots"), 9), 9u);
    EXPECT_EQ(StreamTestAccess::decodeLayerMask(YAML::Node(), 3), 3u);
}

TEST(StreamValue, StencilWritesOnlyWhatDiffersFromTheDefaults){
    const YAML::Node defaults = StreamTestAccess::encodeStencil(MaterialStencil());
    EXPECT_EQ(defaults.size(), 1u);
    MaterialStencil stencil;
    stencil.compare = MaterialStencilCompare::EQUAL;
    stencil.ref = 3;
    stencil.pass = MaterialStencilOp::REPLACE;
    const YAML::Node node = StreamTestAccess::encodeStencil(stencil);
    EXPECT_EQ(node.size(), 3u);
    EXPECT_TRUE(StreamTestAccess::decodeStencil(reread(node)) == stencil);
}

TEST(StreamValue, TransformKeepsItsValues){
    Transform transform;
    transform.position = Vector3(1, 2, 3);
    transform.rotation = Quaternion(45.0f, Vector3::UNIT_Z);
    transform.scale = Vector3(1, 2, 1);
    const Transform read = Stream::decodeTransform(reread(Stream::encodeTransform(transform)));
    EXPECT_EQ(read.position, transform.position);
    EXPECT_EQ(read.rotation, transform.rotation);
    EXPECT_EQ(read.scale, transform.scale);
}

}  // namespace StreamValueTest_cpp
