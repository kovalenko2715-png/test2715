// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxRandom.h"

#include <cstdint>

namespace VfxRandomTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

// R23: values are in [0, 1), the same for the same inputs, and change with every input alone
TEST(VfxRandom, HashesAreStableAndIndependent){
    const uint32_t blade = layerIdHash("blade");
    EXPECT_EQ(blade, layerIdHash("blade"));
    EXPECT_NE(blade, layerIdHash("blade2"));
    EXPECT_NE(layerIdHash("ab"), layerIdHash("ba"));

    const float v = hashFloat(1, blade, 3, 0);
    EXPECT_EQ(v, hashFloat(1, blade, 3, 0));
    EXPECT_NE(v, hashFloat(2, blade, 3, 0));
    EXPECT_NE(v, hashFloat(1, layerIdHash("edge"), 3, 0));
    EXPECT_NE(v, hashFloat(1, blade, 4, 0));
    EXPECT_NE(v, hashFloat(1, blade, 3, 1));
    // swapping index and channel gives another value
    EXPECT_NE(hashFloat(1, blade, 2, 5), hashFloat(1, blade, 5, 2));

    // spread over [0, 1): the mean of many values is near a half, and each tenth is visited
    double sum = 0.0;
    int bins[10] = {};
    const int count = 20000;
    for (int i = 0; i < count; i++){
        const float x = hashFloat(7, blade, (uint32_t)i, 2);
        ASSERT_GE(x, 0.0f);
        ASSERT_LT(x, 1.0f);
        sum += x;
        bins[(int)(x * 10.0f)]++;
    }
    EXPECT_NEAR(sum / count, 0.5, 0.01);
    for (int b = 0; b < 10; b++)
        EXPECT_NEAR(bins[b], count / 10, count / 50) << "tenth " << b;

    const float r = hashRange(1, blade, 0, 0, -2.0f, 3.0f);
    EXPECT_GE(r, -2.0f);
    EXPECT_LT(r, 3.0f);
}

}
