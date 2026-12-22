// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Hierarchy's arrow keys over the rows it shows (window/HierarchyKeys.h), and the parents of
// the rows as the panel records them (HierarchyKeyParents, #104)

#include "window/HierarchyKeys.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>

namespace HierarchyKeysTest_cpp {

using namespace jasperengine::editor;

namespace {

    // 0 Player (open)
    // 1   Body
    // 2   Weapon (closed, has children)
    // 3 Ground
    std::vector<HierarchyKeyRow> rows() {
        std::vector<HierarchyKeyRow> list(4);
        list[0].hasChildren = true;
        list[0].open = true;
        list[1].parent = 0;
        list[2].parent = 0;
        list[2].hasChildren = true;
        list[2].open = false;
        return list;
    }

}

TEST(HierarchyKeys, UpDownHomeAndEndMoveTheSelection) {
    const std::vector<HierarchyKeyRow> list = rows();
    EXPECT_EQ(hierarchyKeyStep(list, 1, HierarchyKey::Down).select, 2);
    EXPECT_EQ(hierarchyKeyStep(list, 1, HierarchyKey::Up).select, 0);
    EXPECT_EQ(hierarchyKeyStep(list, 0, HierarchyKey::Up).select, -1) << "the first row stays";
    EXPECT_EQ(hierarchyKeyStep(list, 3, HierarchyKey::Down).select, -1) << "the last row stays";
    EXPECT_EQ(hierarchyKeyStep(list, 2, HierarchyKey::Home).select, 0);
    EXPECT_EQ(hierarchyKeyStep(list, 1, HierarchyKey::End).select, 3);
    // nothing selected: Down and Home take the first row, Up and End the last
    EXPECT_EQ(hierarchyKeyStep(list, -1, HierarchyKey::Down).select, 0);
    EXPECT_EQ(hierarchyKeyStep(list, -1, HierarchyKey::Up).select, 3);
    EXPECT_EQ(hierarchyKeyStep({}, -1, HierarchyKey::Down).select, -1);
}

TEST(HierarchyKeys, LeftAndRightFoldAndWalkTheTree) {
    const std::vector<HierarchyKeyRow> list = rows();
    // an open row closes; a closed or leaf row selects its parent
    HierarchyKeyStep step = hierarchyKeyStep(list, 0, HierarchyKey::Left);
    EXPECT_EQ(step.toggle, 0);
    EXPECT_FALSE(step.open);
    EXPECT_EQ(step.select, -1);
    EXPECT_EQ(hierarchyKeyStep(list, 2, HierarchyKey::Left).select, 0);
    EXPECT_EQ(hierarchyKeyStep(list, 1, HierarchyKey::Left).select, 0);
    EXPECT_EQ(hierarchyKeyStep(list, 3, HierarchyKey::Left).select, -1) << "a root row has no parent";
    // a closed row opens; an open one selects its first child; a leaf does nothing
    step = hierarchyKeyStep(list, 2, HierarchyKey::Right);
    EXPECT_EQ(step.toggle, 2);
    EXPECT_TRUE(step.open);
    EXPECT_EQ(hierarchyKeyStep(list, 0, HierarchyKey::Right).select, 1);
    step = hierarchyKeyStep(list, 1, HierarchyKey::Right);
    EXPECT_EQ(step.select, -1);
    EXPECT_EQ(step.toggle, -1);
}

// the parents HierarchyKeyParents gives are the scan back over the rows the panel did before
// (the nearest shallower row above, none past a row of another scene), on rows of every shape
TEST(HierarchyKeys, ParentsAreTheNearestShallowerRowOfTheScene) {
    auto scanned = [](const std::vector<unsigned int>& scenes, const std::vector<int>& depths, size_t at) {
        for (int i = static_cast<int>(at) - 1; i >= 0; i--) {
            if (scenes[static_cast<size_t>(i)] != scenes[at]) return -1;
            if (depths[static_cast<size_t>(i)] < depths[at]) return i;
        }
        return -1;
    };
    // 0 A (scene 1)   1   B   2     C   3   D   4 E   5 F (scene 2)   6   G   7 H (scene 1)   8   I
    const std::vector<unsigned int> scenes = {1, 1, 1, 1, 1, 2, 2, 1, 1};
    const std::vector<int> depths = {1, 2, 3, 2, 1, 1, 2, 2, 3};
    const std::vector<int> expected = {-1, 0, 1, 0, -1, -1, 5, -1, 7};
    HierarchyKeyParents parents;
    for (size_t i = 0; i < scenes.size(); i++)
        EXPECT_EQ(parents.add(scenes[i], depths[i]), expected[i]) << "row " << i;

    std::mt19937 random(104);
    for (int round = 0; round < 50; round++) {
        std::vector<unsigned int> s;
        std::vector<int> d;
        parents.clear();
        int depth = 1;
        for (int i = 0; i < 400; i++) {
            if (random() % 20 == 0) s.push_back(1 + random() % 3);
            else s.push_back(s.empty() ? 1u : s.back());
            depth = std::max(1, depth + static_cast<int>(random() % 3) - 1);
            d.push_back(depth);
            EXPECT_EQ(parents.add(s.back(), d.back()), scanned(s, d, s.size() - 1)) << "round " << round << ", row " << i;
        }
    }

    // 10,000 GameObjects at the root, then a child of the last: each its own parent lookup
    parents.clear();
    for (int i = 0; i < 10000; i++)
        ASSERT_EQ(parents.add(7, 1), -1);
    EXPECT_EQ(parents.add(7, 2), 9999);
}

}  // namespace HierarchyKeysTest_cpp
