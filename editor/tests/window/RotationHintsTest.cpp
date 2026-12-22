// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Inspector's rotation fields keep the Euler angles last edited while the stored quaternion is
// the one they made (#108): dragging one axis leaves the other two as they were shown.

#include "window/RotationHints.h"

#include <gtest/gtest.h>

#include <string>

namespace RotationHintsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(RotationHints, DraggingOneAxisKeepsTheOthers) {
    RotationHints hints;
    const std::string key = "1:5:0:rotation";
    const RotationOrder order = RotationOrder::ZYX;
    // the issue's object, and a drag of Y through the decomposition's +-90 degree limit
    Quaternion stored(55.95f, 54.87f, -151.38f, order);
    Vector3 shown = hints.display(key, stored, stored.getEulerAngles(order));
    const float x = shown.x;
    const float z = shown.z;
    for (int step = 1; step <= 100; step++) {
        const Vector3 edited(shown.x, shown.y + 2.0f, shown.z);
        stored = Quaternion(edited.x, edited.y, edited.z, order);
        hints.remember(key, stored, edited);
        shown = hints.display(key, stored, stored.getEulerAngles(order));
        ASSERT_FLOAT_EQ(shown.x, x) << "step " << step;
        ASSERT_FLOAT_EQ(shown.z, z) << "step " << step;
        ASSERT_FLOAT_EQ(shown.y, edited.y) << "step " << step;
    }
}

TEST(RotationHints, ARotationChangedElsewhereIsDecomposedAgain) {
    RotationHints hints;
    const RotationOrder order = RotationOrder::ZYX;
    const Vector3 edited(10.0f, 100.0f, 20.0f);
    const Quaternion made(edited.x, edited.y, edited.z, order);
    hints.remember("a", made, edited);

    // the same rotation, its sign flipped: still the hint
    const Quaternion negated(-made.w, -made.x, -made.y, -made.z);
    EXPECT_EQ(hints.display("a", negated, Vector3(1.0f, 2.0f, 3.0f)), edited);
    // undo, a gizmo or a script set another rotation: what the quaternion gives
    const Quaternion other(10.0f, 101.0f, 20.0f, order);
    EXPECT_EQ(hints.display("a", other, Vector3(1.0f, 2.0f, 3.0f)), Vector3(1.0f, 2.0f, 3.0f));
    // another field or object has no hint
    EXPECT_EQ(hints.display("b", made, Vector3(1.0f, 2.0f, 3.0f)), Vector3(1.0f, 2.0f, 3.0f));
    hints.clear();
    EXPECT_EQ(hints.display("a", made, Vector3(1.0f, 2.0f, 3.0f)), Vector3(1.0f, 2.0f, 3.0f));
}

}  // namespace RotationHintsTest_cpp
