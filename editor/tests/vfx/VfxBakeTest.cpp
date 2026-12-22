// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R44-R46, R89, AC25: the one bake bake_vfx and the Designer's Bake panel share, without a
// renderer: its options resolve (names, folders, fps from frames, a video's container and even
// sides) or refuse naming the fix; captured frames make each output's file list, the sheet shown
// before writing and the size per platform; a Baked index is current for the document it was made
// from and stale once the document changes.

#include "vfx/VfxBake.h"

#include "json.hpp"
#include "titleart/anim/TitleFlipbookBaker.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxTiming.h"
#include "vfx/VfxEffectAsset.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace VfxBakeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace ev = jasperengine::editor::vfxedit;

namespace {

    const char* const kVfxBakeEffect = R"({"format": "jasperengine.vfx", "version": 1, "duration": 2, "seed": 1,
        "paths": {"arc": {"template": "arc"}},
        "layers": {"blade": {"name": "Blade", "type": "ribbon", "order": 0, "duration": 1, "placement": {"path": "arc"}}}})";

    vfx::VfxDocument vfxBakeDoc(){
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        EXPECT_TRUE(vfx::VfxCodec::read(kVfxBakeEffect, doc, issues));
        return doc;
    }

    // what a capture of `count` frames of 32 x 32 holds: a square that moves
    ev::VfxCapture vfxBakeCapture(int count){
        ev::VfxCapture capture;
        for (int f = 0; f < count; f++){
            PoseImage frame(32, 32);
            frame.fillRect(4 + f, 8, 10, 10, PoseColor(255, 160, 40, 255));
            capture.frames.push_back(frame);
        }
        capture.originX = 16.0f;
        capture.originY = 16.0f;
        capture.recipe = vfx::bakeRecipeHash(vfxBakeDoc());
        capture.warnings.push_back("\"Hit\" (Screen) is not captured: Screen, Overlay and Screen-space Lettering layers stay live.");
        return capture;
    }

    ev::VfxBakePlan vfxBakePlan(ev::VfxBakeSettings settings){
        ev::VfxBakePlan plan;
        std::string error;
        EXPECT_TRUE(ev::planVfxBake(vfxBakeDoc(), "assets/fx/slash.vfx", settings, plan, error)) << error;
        return plan;
    }

}

TEST(VfxBake, PlanResolvesOrRefusesNamingTheFix){
    ev::VfxBakeSettings settings;
    settings.output = "sprite_sheet";
    ev::VfxBakePlan plan = vfxBakePlan(settings);
    EXPECT_EQ(plan.relative, "assets/fx/slash.vfx");
    EXPECT_EQ(plan.settings.name, "slash") << "the effect's file name";
    EXPECT_EQ(plan.settings.folder, "assets/fx") << "beside the effect";
    EXPECT_TRUE(plan.capture.hasDocument);
    EXPECT_FALSE(plan.capture.opaque);
    EXPECT_DOUBLE_EQ(plan.capture.fps, 30.0);
    EXPECT_LT(plan.capture.end, 0.0) << "the whole effect";
    EXPECT_TRUE(plan.notes.empty());

    // frames over the range: fps follows
    settings.hasFrames = true;
    settings.frames = 16;
    plan = vfxBakePlan(settings);
    EXPECT_DOUBLE_EQ(plan.capture.fps, 8.0);
    EXPECT_DOUBLE_EQ(plan.capture.end, 2.0);

    // a Baked output elsewhere than beside the effect says the Baked mode will not find it
    settings = ev::VfxBakeSettings();
    settings.output = "baked";
    settings.name = "other";
    plan = vfxBakePlan(settings);
    ASSERT_EQ(plan.notes.size(), 1u);
    EXPECT_NE(plan.notes[0].find("slash.vfxbake.json"), std::string::npos) << plan.notes[0];

    // a video: its ending picks the container, its sides are even, it is opaque
    settings = ev::VfxBakeSettings();
    settings.output = "video";
    settings.name = "clip.mov";
    settings.cellWidth = 641;
    settings.cellHeight = 361;
    plan = vfxBakePlan(settings);
    EXPECT_TRUE(plan.settings.mov);
    EXPECT_EQ(plan.settings.name, "clip");
    EXPECT_EQ(plan.capture.cellWidth, 642);
    EXPECT_EQ(plan.capture.cellHeight, 362);
    EXPECT_TRUE(plan.capture.opaque);

    const auto refusal = [](ev::VfxBakeSettings s){
        ev::VfxBakePlan p;
        std::string error;
        EXPECT_FALSE(ev::planVfxBake(vfxBakeDoc(), "assets/fx/slash.vfx", s, p, error));
        return error;
    };
    settings = ev::VfxBakeSettings();
    settings.output = "gif";
    EXPECT_NE(refusal(settings).find("sprite_sheet, sequence, still, baked or video"), std::string::npos);
    settings.output = "sequence";
    settings.fps = 90.0;
    EXPECT_EQ(refusal(settings), "fps is 1 to 60.");
    settings.fps = 60.0;
    settings.end = 5.0;
    EXPECT_NE(refusal(settings).find("at most 256"), std::string::npos);
    settings.end = -1.0;
    settings.cellWidth = 8;
    EXPECT_EQ(refusal(settings), "cell is 16 to 1024 pixels.");
    settings.cellWidth = 256;
    settings.view = "below";
    EXPECT_EQ(refusal(settings), "view is front, three_quarter, side or top.");
    settings.view = "front";
    settings.name = "fx/slash";
    EXPECT_EQ(refusal(settings).rfind("name: ", 0), 0u);
    settings.name.clear();
    settings.start = 1.0;
    settings.end = 0.5;
    EXPECT_EQ(refusal(settings), "start and end are seconds of the clip, end after start.");
}

TEST(VfxBake, CapturedFramesMakeEachOutputsFiles){
    const TitleFlipbookBudget budget;
    const ev::VfxCapture capture = vfxBakeCapture(6);
    std::string error;
    const auto made = [&](const char* output, ev::VfxBakeOutputFiles& out){
        ev::VfxBakeSettings settings;
        settings.output = output;
        return ev::vfxBakeFiles(vfxBakePlan(settings), capture, budget, out, error);
    };

    ev::VfxBakeOutputFiles out;
    ASSERT_TRUE(made("", out)) << error;
    EXPECT_TRUE(out.files.empty()) << "no output: the sheet only, nothing to write";
    EXPECT_FALSE(out.sheet.isEmpty());
    EXPECT_EQ(out.frames, 6);
    EXPECT_EQ(out.width, 32);
    EXPECT_FALSE(out.sizes.empty());
    ASSERT_EQ(out.warnings.size(), 1u) << "the capture's warnings are the result's";

    ASSERT_TRUE(made("sprite_sheet", out)) << error;
    ASSERT_EQ(out.files.size(), 1u);
    EXPECT_EQ(out.files[0].path, "assets/fx/slash@32x32.png");
    EXPECT_EQ(out.sizedWidth, out.layout.width());
    EXPECT_EQ(out.sizes.size(), 4u) << "one row per platform family";

    ASSERT_TRUE(made("sequence", out)) << error;
    ASSERT_EQ(out.files.size(), 6u);
    EXPECT_EQ(out.files[5].path, "assets/fx/slash_0005.png");
    EXPECT_TRUE(out.sizes.empty()) << "a sequence has no one sheet to size";

    ASSERT_TRUE(made("still", out)) << error;
    ASSERT_EQ(out.files.size(), 1u);
    EXPECT_EQ(out.files[0].path, "assets/fx/slash.png");
    EXPECT_EQ(out.sheet.getPixels(), capture.frames.front().getPixels());

    ASSERT_TRUE(made("baked", out)) << error;
    ASSERT_EQ(out.files.size(), 2u);
    EXPECT_EQ(out.files[0].path, "assets/fx/slash.vfxbake.png");
    EXPECT_EQ(out.files[1].path, "assets/fx/slash.vfxbake.json");
    EXPECT_TRUE(out.baked);
    EXPECT_EQ(out.distinctFrames, 6u);
    EXPECT_EQ(out.sizedWidth, out.bakedWidth);

    // a video is encoded, never written as sheets; no frames is no bake
    EXPECT_FALSE(made("video", out));
    ev::VfxBakeSettings settings;
    settings.output = "still";
    EXPECT_FALSE(ev::vfxBakeFiles(vfxBakePlan(settings), ev::VfxCapture(), budget, out, error));
    EXPECT_NE(error.find("Nothing was written"), std::string::npos) << error;
}

// R43: a bake's default range is the whole run: a one-shot's particles outliving its duration
// are in it, and `frames` spreads over it
TEST(VfxBake, DefaultRangeIsTheWholeRun){
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    vfx::Layer sparks;
    sparks.id = "sparks";
    sparks.name = "Sparks";
    sparks.type = vfx::LayerType::Particles;
    sparks.hasDuration = false;
    sparks.inlineEmitter = vfx::Json::parse(R"({"version": 1, "duration": 1, "looping": false, "maxParticles": 64,
        "simulationMode": "analytic", "modules": [{"type": "main", "startLifetime": 0.5, "startSpeed": 0, "startSize": 0.1},
        {"type": "emission", "rateOverTime": 10}]})");
    doc.layers.set(sparks.id, sparks);
    const double runEnd = ev::vfxRunEnd(ev::VfxTimingTable::compute(doc));
    EXPECT_GT(runEnd, 1.4) << "the tail of the last particles";

    ev::VfxBakeSettings settings;
    settings.output = "sequence";
    settings.hasFrames = true;
    settings.frames = 12;
    ev::VfxBakePlan plan;
    std::string error;
    ASSERT_TRUE(ev::planVfxBake(doc, "assets/fx/sparks.vfx", settings, plan, error)) << error;
    EXPECT_NEAR(plan.capture.end, runEnd, 1e-6);
    EXPECT_NEAR(plan.capture.fps, 12.0 / runEnd, 1e-6);
}

TEST(VfxBake, ABakeIsStaleOnceTheDocumentChanges){
    vfx::VfxDocument doc = vfxBakeDoc();
    EXPECT_EQ(ev::vfxBakeStatus(doc, false, ""), ev::VfxBakeStatus::None);
    EXPECT_EQ(ev::vfxBakeStatus(doc, true, "not json"), ev::VfxBakeStatus::Unreadable);

    ev::VfxBakeSettings settings;
    settings.output = "baked";
    ev::VfxBakeOutputFiles out;
    std::string error;
    ASSERT_TRUE(ev::vfxBakeFiles(vfxBakePlan(settings), vfxBakeCapture(4), TitleFlipbookBudget(), out, error)) << error;
    const std::string index = out.files[1].content;
    EXPECT_EQ(ev::vfxBakeStatus(doc, true, index), ev::VfxBakeStatus::Current);

    // preview settings bake nothing: still current
    doc.preview.look = "look/noir";
    EXPECT_EQ(ev::vfxBakeStatus(doc, true, index), ev::VfxBakeStatus::Current);
    doc.duration = 3.0f;
    EXPECT_EQ(ev::vfxBakeStatus(doc, true, index), ev::VfxBakeStatus::Stale);

    // R44: a bake with a Look, another view and another cell size is current all the same; the
    // index says how it was made in `options`, apart from the recipe
    ev::VfxBakeSettings looked;
    looked.output = "baked";
    looked.includeLook = true;
    looked.view = "side";
    looked.cellWidth = 128;
    looked.cellHeight = 64;
    looked.fps = 24.0;
    ev::VfxCapture lookCapture = vfxBakeCapture(4);
    lookCapture.look = "look/noir";
    ev::VfxBakeOutputFiles lookOut;
    ASSERT_TRUE(ev::vfxBakeFiles(vfxBakePlan(looked), lookCapture, TitleFlipbookBudget(), lookOut, error)) << error;
    ASSERT_EQ(lookOut.files.size(), 2u);
    const std::string lookIndex = lookOut.files[1].content;
    EXPECT_EQ(ev::vfxBakeStatus(vfxBakeDoc(), true, lookIndex), ev::VfxBakeStatus::Current) << lookIndex;
    const nlohmann::json written = nlohmann::json::parse(lookIndex);
    EXPECT_EQ(written.value("recipe", ""), vfx::bakeRecipeHash(vfxBakeDoc()));
    ASSERT_TRUE(written.contains("options")) << lookIndex;
    EXPECT_EQ(written["options"].value("look", ""), "look/noir");
    EXPECT_EQ(written["options"].value("view", ""), "side");
    EXPECT_EQ(written["options"]["cell"], nlohmann::json::array({128, 64}));
    EXPECT_DOUBLE_EQ(written["options"].value("fps", 0.0), 24.0);

    EXPECT_EQ(std::string(ev::vfxBakeStepName("video")), "Record Visual Effect Video");
    EXPECT_EQ(std::string(ev::vfxBakeStepName("baked")), "Bake Visual Effect");
    EXPECT_TRUE(ev::isVfxBakeOutput(""));
    EXPECT_FALSE(ev::isVfxBakeOutput("gif"));
}

}  // namespace VfxBakeTest_cpp
