// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPatterns.h"

#include <cstddef>
#include <initializer_list>
#include <string>

namespace VfxPatternsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

// R55, D7: every Pattern option of the Surface group but None and Texture names its built-in
// image, in a Ribbon's table as in a Mesh's
TEST(VfxPatterns, EveryPatternOptionHasItsImage){
    for (const LayerType type : {LayerType::Mesh, LayerType::Ribbon}){
        const FieldDesc* field = findField(type, "pattern");
        ASSERT_NE(field, nullptr);
        size_t images = 0;
        for (const EnumOption& option : field->options){
            SCOPED_TRACE(option.token);
            const std::string token = option.token;
            const char* path = builtinPatternPath(token);
            if (token == "none" || token == "texture"){
                EXPECT_EQ(path, nullptr);
                continue;
            }
            ASSERT_NE(path, nullptr);
            EXPECT_EQ(std::string(path), "vfx/patterns/" + token + ".png");
            EXPECT_TRUE(isBuiltinResourcePath(path));
            images++;
        }
        EXPECT_EQ(images, 7u);
    }
    EXPECT_EQ(builtinPatternPath("Clouds"), nullptr);
    EXPECT_EQ(builtinPatternPath(""), nullptr);
}

TEST(VfxPatterns, BuiltinResourcePaths){
    EXPECT_TRUE(isBuiltinResourcePath("vfx/sprites/star.png"));
    EXPECT_FALSE(isBuiltinResourcePath("vfx/sprites/"));
    EXPECT_FALSE(isBuiltinResourcePath("textures/vfx/patterns/clouds.png"));
    EXPECT_FALSE(isBuiltinResourcePath("vfx/clouds.png"));
}

}
