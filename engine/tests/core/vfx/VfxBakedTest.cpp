// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R37 / R44: the runtime reader of `<name>.vfxbake.json` and its frame blending. A frame
// shows alone at its own time (k / fps, rounding included), mixes into the next one between
// frames, holds the last frame at the end of a one-shot and blends the last into the first on a
// loop; a broken index is refused with the member that is wrong. The editor's writer round trips
// through this reader in editor/tests/vfx/VfxSheetWriterTest.cpp.

#include <gtest/gtest.h>

#include "vfx/VfxBaked.h"

#include <string>

namespace VfxBakedTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

namespace {

    // a 64 x 32 sheet of three 16 x 16 cells, four frames at 10 fps (frame 3 reuses cell 1)
    const char* const VFX_BAKED_INDEX = R"({
 "format": "jasperengine.vfxbake", "version": 1, "image": "spark.vfxbake.png", "size": [64, 32],
 "fps": 10, "frame_count": 4, "cell_size": [16, 16], "source_size": [40, 40], "pivot": [0.25, 0.75],
 "world_size": 2.5, "additive": true, "recipe": "abc",
 "options": {"fps": 10, "view": "side", "cell": [16, 16], "look": "look/noir"},
 "cells": [[0, 0, 16, 16], [20, 0, 16, 16], [40, 0, 16, 16]],
 "frames": [0, 1, 2, 1]
})";

    BakedSheet vfxBakedSheet(){
        BakedSheet sheet;
        std::string error;
        EXPECT_TRUE(readBakedSheet(VFX_BAKED_INDEX, sheet, &error)) << error;
        return sheet;
    }

    std::string vfxBakedRefusal(const std::string& from, const std::string& to){
        std::string text = VFX_BAKED_INDEX;
        const size_t at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        if (at != std::string::npos) text.replace(at, from.size(), to);
        BakedSheet sheet;
        std::string error;
        EXPECT_FALSE(readBakedSheet(text, sheet, &error)) << "accepted with " << to;
        EXPECT_TRUE(sheet.empty());
        return error;
    }

}

TEST(VfxBaked, ReadsTheIndex){
    const BakedSheet sheet = vfxBakedSheet();
    EXPECT_EQ(sheet.image, "spark.vfxbake.png");
    EXPECT_EQ(sheet.width, 64);
    EXPECT_EQ(sheet.height, 32);
    EXPECT_DOUBLE_EQ(sheet.fps, 10.0);
    EXPECT_EQ(sheet.cellWidth, 16);
    EXPECT_EQ(sheet.sourceWidth, 40);
    EXPECT_FLOAT_EQ(sheet.pivotX, 0.25f);
    EXPECT_FLOAT_EQ(sheet.pivotY, 0.75f);
    EXPECT_FLOAT_EQ(sheet.worldSize, 2.5f);
    EXPECT_TRUE(sheet.additive);
    EXPECT_EQ(sheet.recipe, "abc") << "the options beside it are not part of the recipe";
    ASSERT_EQ(sheet.cells.size(), 3u);
    EXPECT_EQ(sheet.frames, (std::vector<int>{0, 1, 2, 1}));
    EXPECT_EQ(sheet.frameCount(), 4);
    EXPECT_DOUBLE_EQ(sheet.duration(), 0.4);
    const BakedUvRect r = sheet.frameUv(2);
    EXPECT_FLOAT_EQ(r.u0, 40.0f / 64.0f);
    EXPECT_FLOAT_EQ(r.v0, 0.0f);
    EXPECT_FLOAT_EQ(r.u1, 56.0f / 64.0f);
    EXPECT_FLOAT_EQ(r.v1, 0.5f);
}

TEST(VfxBaked, FrameAtExactTimesShowsThatFrameAlone){
    const BakedSheet sheet = vfxBakedSheet();
    for (int k = 0; k < 4; k++){
        // k / 10 times 10 is not always k in doubles (3 / 10.0 * 10 is 2.9999999999999996)
        for (bool loop : {false, true}){
            const BakedFrameSample s = sheet.frameAt(k / 10.0, loop);
            EXPECT_EQ(s.frame, k) << "loop " << loop;
            EXPECT_FLOAT_EQ(s.blend, 0.0f) << "frame " << k << " loop " << loop;
        }
    }
    const BakedFrameSample s = sheet.frameAt(0.1, false);
    EXPECT_EQ(s.nextFrame, 2);
    EXPECT_FLOAT_EQ(s.cell.u0, 20.0f / 64.0f) << "frame 1 is cell 1";
}

TEST(VfxBaked, FrameAtBetweenFramesBlendsIntoTheNext){
    const BakedSheet sheet = vfxBakedSheet();
    const BakedFrameSample s = sheet.frameAt(0.225, false);
    EXPECT_EQ(s.frame, 2);
    EXPECT_EQ(s.nextFrame, 3);
    EXPECT_NEAR(s.blend, 0.25f, 1e-5);
    EXPECT_FLOAT_EQ(s.cell.u0, 40.0f / 64.0f);
    EXPECT_FLOAT_EQ(s.next.u0, 20.0f / 64.0f) << "frame 3 shares cell 1";
}

TEST(VfxBaked, FrameAtTheEndHoldsOnceAndWrapsALoop){
    const BakedSheet sheet = vfxBakedSheet();
    // once: the last frame from its time on, and before 0 the first
    for (double t : {0.3, 0.35, 0.4, 10.0}){
        const BakedFrameSample s = sheet.frameAt(t, false);
        EXPECT_EQ(s.frame, 3) << t;
        EXPECT_EQ(s.nextFrame, 3) << t;
        EXPECT_FLOAT_EQ(s.blend, 0.0f) << t;
    }
    const BakedFrameSample before = sheet.frameAt(-1.0, false);
    EXPECT_EQ(before.frame, 0);
    EXPECT_FLOAT_EQ(before.blend, 0.0f);

    // a loop: the last frame blends into the first, the duration is frame 0 again
    const BakedFrameSample seam = sheet.frameAt(0.35, true);
    EXPECT_EQ(seam.frame, 3);
    EXPECT_EQ(seam.nextFrame, 0);
    EXPECT_NEAR(seam.blend, 0.5f, 1e-5);
    const BakedFrameSample wrapped = sheet.frameAt(0.4, true);
    EXPECT_EQ(wrapped.frame, 0);
    EXPECT_FLOAT_EQ(wrapped.blend, 0.0f);
    EXPECT_EQ(sheet.frameAt(0.4 * 3 + 0.1, true).frame, 1) << "the third pass";
    const BakedFrameSample negative = sheet.frameAt(-0.05, true);
    EXPECT_EQ(negative.frame, 3);
    EXPECT_NEAR(negative.blend, 0.5f, 1e-5);

    EXPECT_EQ(BakedSheet().frameAt(0.0, true).frame, -1) << "an empty sheet has no frame";
}

TEST(VfxBaked, BrokenIndexIsRefusedNamingWhatIsWrong){
    std::string error;
    BakedSheet sheet;
    EXPECT_FALSE(readBakedSheet("[]", sheet, &error));
    EXPECT_NE(error.find("not a Visual Effect bake index"), std::string::npos) << error;
    EXPECT_NE(vfxBakedRefusal("jasperengine.vfxbake", "jasperengine.titleanim").find("format"), std::string::npos);
    EXPECT_NE(vfxBakedRefusal("\"version\": 1", "\"version\": 2").find("newer JasperEngine"), std::string::npos);
    EXPECT_NE(vfxBakedRefusal("[40, 0, 16, 16]", "[50, 0, 16, 16]").find("cells[2]"), std::string::npos);
    EXPECT_NE(vfxBakedRefusal("[0, 1, 2, 1]", "[0, 3, 2, 1]").find("frames[1]"), std::string::npos);
    EXPECT_NE(vfxBakedRefusal("\"frame_count\": 4", "\"frame_count\": 5").find("frame_count"), std::string::npos);
    EXPECT_NE(vfxBakedRefusal("\"fps\": 10", "\"fps\": 0").find("fps"), std::string::npos);
}

}  // namespace VfxBakedTest_cpp
