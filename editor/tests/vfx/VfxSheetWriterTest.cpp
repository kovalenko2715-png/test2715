// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R44 / D20 / AC24 / AC25: the CPU half of the bake on small synthetic frames. The Sprite
// Sheet is sliced by the engine's own name@WxH rule (SpriteSheetSources::buildTextureSheet) and
// compared cell by cell; the Baked sheet keeps 4 px gutters on a 4 px grid, stores identical frames
// once, maps every frame to its cell and keeps the pivot through the trim, and its index reads back
// through the engine's reader; the limits refuse naming themselves; each output's file list; the
// commit is one undo step whose undo removes the files. Runs a headless project for the commit, as
// ParticleChecksPanelTest does.

#include "AppSettings.h"
#include "JasperEngine.h"
#include "Platform.h"
#include "Project.h"
#include "ScriptDataTestSupport.h"
#include "command/CommandHistory.h"
#include "sprite/SpriteSheetSources.h"
#include "titleart/anim/TitleFlipbookBaker.h"
#include "vfx/VfxBaked.h"
#include "vfx/VfxSheetWriter.h"

#include "json.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include "support/PosixCompat.h"
#include "support/EditorTestSupport.h"

namespace VfxSheetWriterTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace ev = jasperengine::editor::vfxedit;
namespace rv = jasperengine::vfx;
namespace fs = std::filesystem;

namespace {

    struct VfxSheetWriterHeadless {
        fs::path dir;
        bool ready = false;
        std::unique_ptr<Project> project;
        std::unique_ptr<editor::Platform> platform;
    };

    VfxSheetWriterHeadless& vfxSheetWriterHeadless(){
        static VfxSheetWriterHeadless h = [](){
            VfxSheetWriterHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-vfx-sheet-writer-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: vfxsheetwriter\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::releaseAtExit(out.project.get());
            out.platform.reset(new editor::Platform(out.project.get()));
            headlesssystem::use(out.platform.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            return out;
        }();
        headlesssystem::use(h.platform.get());
        if (h.project) jasperengine::editor::test::finishAssetWorkAtTestEnd(h.project.get());
        return h;
    }

    // a w x h transparent frame with an opaque rect of colour c
    PoseImage vfxSheetFrame(int w, int h, int x, int y, int rw, int rh, PoseColor c){
        PoseImage f(w, h, PoseColor(0, 0, 0, 0));
        for (int yy = y; yy < y + rh; yy++){
            for (int xx = x; xx < x + rw; xx++) f.setPixel(xx, yy, c);
        }
        return f;
    }

    PoseImage vfxSheetDecode(const std::string& bytes){
        PoseImage out;
        EXPECT_TRUE(PoseImage::decodePng(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), out));
        return out;
    }

    // the Baked test frames: 32 x 32, a 4 x 3 block whose place and colour follow `ids`
    // (equal ids: identical frames)
    std::vector<PoseImage> vfxSheetBakedFrames(const std::vector<int>& ids){
        std::vector<PoseImage> frames;
        for (int id : ids) frames.push_back(vfxSheetFrame(32, 32, 16 + id * 2, 8, 4, 3, PoseColor((uint8_t)(50 + 50 * id), 20, 200, 255)));
        return frames;
    }

}

TEST(VfxSheetWriter, SpriteSheetSlicesByItsName){
    std::vector<PoseImage> frames;
    for (int k = 0; k < 7; k++) frames.push_back(vfxSheetFrame(8, 6, 0, 0, 8, 6, PoseColor((uint8_t)(30 * k + 10), (uint8_t)k, 0, 255)));
    std::vector<ev::VfxBakeFile> files;
    std::vector<std::string> warnings;
    std::string error;
    ASSERT_TRUE(ev::VfxSheetWriter::spriteSheetFiles("assets/fx", "spark", frames, files, warnings, error)) << error;
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].path, "assets/fx/spark@8x6.png");
    EXPECT_TRUE(warnings.empty());

    // the name says the cell size, which is what the slicer reads
    int cellW = 0, cellH = 0;
    std::string base;
    ASSERT_TRUE(SpriteSheetSources::parseCellSize(files[0].path, cellW, cellH, &base));
    EXPECT_EQ(cellW, 8);
    EXPECT_EQ(cellH, 6);
    EXPECT_EQ(base, "spark");

    // near square: 7 cells of 8 x 6 are 2 columns by 4 rows (16 x 24)
    ev::VfxSpriteSheetLayout layout;
    ASSERT_TRUE(ev::VfxSheetWriter::spriteSheetLayout(7, 8, 6, layout, error)) << error;
    EXPECT_EQ(layout.columns, 2);
    EXPECT_EQ(layout.rows, 4);

    const PoseImage sheet = vfxSheetDecode(files[0].content);
    ASSERT_EQ(sheet.getWidth(), layout.columns * 8);
    ASSERT_EQ(sheet.getHeight(), layout.rows * 6);
    const SpriteSheetSources::OpaqueProbe opaque = [&sheet](int x, int y, int w, int h){
        for (int yy = y; yy < y + h; yy++){
            for (int xx = x; xx < x + w; xx++) if (sheet.getPixel(xx, yy).a > 0) return true;
        }
        return false;
    };
    std::vector<std::string> sliceWarnings;
    const SpriteSheetData sliced = SpriteSheetSources::buildTextureSheet(files[0].path, sheet.getWidth(), sheet.getHeight(),
                                                                         SpriteSheetSources::cellSizeSettings(cellW, cellH, base), opaque, &sliceWarnings);
    EXPECT_TRUE(sliceWarnings.empty()) << sliceWarnings.front();
    ASSERT_EQ(sliced.frameCount(), 7) << "every frame present, the empty cell after them skipped";
    for (int k = 0; k < 7; k++){
        const SpriteFrame& f = sliced.frames[(size_t)k];
        EXPECT_EQ(f.name, "spark_" + std::to_string(k));
        EXPECT_EQ((int)f.rect.getX(), (k % layout.columns) * 8) << "frame " << k;
        EXPECT_EQ((int)f.rect.getY(), (k / layout.columns) * 6) << "frame " << k;
        EXPECT_EQ((int)f.rect.getWidth(), 8);
        EXPECT_EQ((int)f.rect.getHeight(), 6);
        EXPECT_EQ(sheet.getPixel((int)f.rect.getX() + 3, (int)f.rect.getY() + 2), frames[(size_t)k].getPixel(3, 2)) << "frame " << k;
    }

    // an empty frame would renumber the slices after it: said
    frames[3] = PoseImage(8, 6);
    files.clear();
    ASSERT_TRUE(ev::VfxSheetWriter::spriteSheetFiles("assets/fx", "spark", frames, files, warnings, error)) << error;
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("frame 3 is empty"), std::string::npos) << warnings[0];
}

TEST(VfxSheetWriter, LimitsRefuseNamingThem){
    std::string error;
    const std::vector<PoseImage> many(257, PoseImage(1, 1, PoseColor(255, 255, 255, 255)));
    std::vector<ev::VfxBakeFile> files;
    std::vector<std::string> warnings;
    EXPECT_FALSE(ev::VfxSheetWriter::spriteSheetFiles("assets/fx", "spark", many, files, warnings, error));
    EXPECT_NE(error.find("256"), std::string::npos) << error;
    error.clear();
    EXPECT_FALSE(ev::VfxSheetWriter::bakedFiles("assets/fx", "spark", many, ev::VfxBakedInfo(), files, nullptr, error));
    EXPECT_NE(error.find("256"), std::string::npos) << error;
    EXPECT_TRUE(files.empty());

    // 256 cells of 512 px: 16 x 16 at best, 8,192 px a side
    ev::VfxSpriteSheetLayout layout;
    EXPECT_FALSE(ev::VfxSheetWriter::spriteSheetLayout(256, 512, 512, layout, error));
    EXPECT_NE(error.find("4,096"), std::string::npos) << error;
    EXPECT_TRUE(ev::VfxSheetWriter::spriteSheetLayout(64, 512, 512, layout, error)) << error;
    EXPECT_EQ(layout.width(), 4096);
    EXPECT_EQ(layout.height(), 4096);

    // a frame over 4,096 px a side
    error.clear();
    EXPECT_FALSE(ev::VfxSheetWriter::stillFiles("assets/fx", "wide", PoseImage(4097, 1, PoseColor(255, 255, 255, 255)), files, error));
    EXPECT_NE(error.find("4,096"), std::string::npos) << error;

    // three distinct 2100 x 1400 frames: two fit a 4,096 px page, the third does not
    std::vector<PoseImage> large;
    for (int k = 0; k < 3; k++){
        PoseImage f(2100, 1400, PoseColor(0, 0, 0, 0));
        f.setPixel(0, 0, PoseColor(255, 255, 255, 255));
        f.setPixel(2099, 1399, PoseColor(255, 255, 255, 255));
        f.setPixel(10 + k, 10, PoseColor(255, 0, 0, 255));
        large.push_back(std::move(f));
    }
    error.clear();
    EXPECT_FALSE(ev::VfxSheetWriter::bakedFiles("assets/fx", "large", large, ev::VfxBakedInfo(), files, nullptr, error));
    EXPECT_NE(error.find("4,096 px page"), std::string::npos) << error;
    EXPECT_TRUE(files.empty());
}

TEST(VfxSheetWriter, FileListOfEachOutput){
    const std::vector<PoseImage> frames = vfxSheetBakedFrames({0, 1, 2});
    std::vector<ev::VfxBakeFile> files;
    std::vector<std::string> warnings;
    std::string error;
    ASSERT_TRUE(ev::VfxSheetWriter::sequenceFiles("assets/fx", "spark", frames, files, error)) << error;
    ASSERT_EQ(files.size(), 3u);
    EXPECT_EQ(files[0].path, "assets/fx/spark_0000.png");
    EXPECT_EQ(files[1].path, "assets/fx/spark_0001.png");
    EXPECT_EQ(files[2].path, "assets/fx/spark_0002.png");
    EXPECT_EQ(vfxSheetDecode(files[1].content).getPixels(), frames[1].getPixels()) << "the frame as it is";

    files.clear();
    ASSERT_TRUE(ev::VfxSheetWriter::stillFiles("", "spark", frames[2], files, error)) << error;
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].path, "spark.png");

    files.clear();
    ASSERT_TRUE(ev::VfxSheetWriter::spriteSheetFiles("assets/fx/", "spark", frames, files, warnings, error)) << error;
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].path, "assets/fx/spark@32x32.png");

    files.clear();
    ASSERT_TRUE(ev::VfxSheetWriter::bakedFiles("assets/fx", "spark", frames, ev::VfxBakedInfo(), files, nullptr, error)) << error;
    ASSERT_EQ(files.size(), 2u);
    EXPECT_EQ(files[0].path, "assets/fx/spark.vfxbake.png");
    EXPECT_EQ(files[1].path, "assets/fx/spark.vfxbake.json");

    files.clear();
    EXPECT_FALSE(ev::VfxSheetWriter::stillFiles("assets", "fx/spark", frames[0], files, error));
    EXPECT_NE(error.find("folder separator"), std::string::npos) << error;
    EXPECT_FALSE(ev::VfxSheetWriter::stillFiles("assets", "", frames[0], files, error));
    EXPECT_TRUE(files.empty());
}

TEST(VfxSheetWriter, BakedSheetKeepsGuttersStoresIdenticalFramesOnceAndKeepsThePivot){
    // frames 0, 1 and 3 are one image, 2 and 5 another
    const std::vector<int> ids = {0, 0, 1, 0, 2, 1};
    const std::vector<PoseImage> frames = vfxSheetBakedFrames(ids);
    ev::VfxBakedInfo info;
    info.fps = 24.0;
    info.originX = 16.0f;
    info.originY = 16.0f;
    info.worldSize = 2.0f;
    info.additive = true;
    info.recipe = "abc123";
    ev::VfxBakedPacking packing;
    std::string error;
    ASSERT_TRUE(ev::VfxSheetWriter::packBaked(frames, info, packing, error)) << error;

    EXPECT_EQ(packing.frames, (std::vector<int>{0, 0, 1, 0, 2, 1}));
    ASSERT_EQ(packing.cells.size(), 3u) << "identical frames stored once";
    // the union of the blocks (x 16..23, y 8..10) with the packer's 1 px of margin
    EXPECT_EQ(packing.trimX, 15);
    EXPECT_EQ(packing.trimY, 7);
    EXPECT_EQ(packing.cellWidth, 10);
    EXPECT_EQ(packing.cellHeight, 5);
    EXPECT_EQ(packing.sourceWidth, 32);
    EXPECT_EQ(packing.sourceHeight, 32);
    const int width = packing.image.getWidth(), height = packing.image.getHeight();
    EXPECT_EQ(width % 4, 0);
    EXPECT_EQ(height % 4, 0);
    EXPECT_LE(std::max(width, height), 28) << "as small and square as holds three cells";

    for (size_t a = 0; a < packing.cells.size(); a++){
        const std::array<int, 4>& c = packing.cells[a];
        EXPECT_EQ(c[0] % 4, 0) << "cell " << a << " on the 4 px grid";
        EXPECT_EQ(c[1] % 4, 0) << "cell " << a << " on the 4 px grid";
        EXPECT_EQ(c[2], 10);
        EXPECT_EQ(c[3], 5);
        EXPECT_LE(c[0] + c[2], width);
        EXPECT_LE(c[1] + c[3], height);
        for (size_t b = a + 1; b < packing.cells.size(); b++){
            const std::array<int, 4>& d = packing.cells[b];
            const int gapX = std::max(d[0] - (c[0] + c[2]), c[0] - (d[0] + d[2]));
            const int gapY = std::max(d[1] - (c[1] + c[3]), c[1] - (d[1] + d[3]));
            EXPECT_GE(std::max(gapX, gapY), 4) << "cells " << a << " and " << b << " are " << std::max(gapX, gapY) << " px apart";
        }
    }
    // every frame's cell holds that frame's trimmed pixels
    for (size_t k = 0; k < frames.size(); k++){
        const std::array<int, 4>& c = packing.cells[(size_t)packing.frames[k]];
        for (int y = 0; y < packing.cellHeight; y++){
            for (int x = 0; x < packing.cellWidth; x++){
                ASSERT_EQ(packing.image.getPixel(c[0] + x, c[1] + y), frames[k].getPixel(packing.trimX + x, packing.trimY + y))
                    << "frame " << k << " at " << x << ", " << y;
            }
        }
    }
    // the origin lands where it was in the untrimmed frame
    EXPECT_NEAR(packing.trimX + packing.pivotX * packing.cellWidth, info.originX, 1e-4);
    EXPECT_NEAR(packing.trimY + packing.pivotY * packing.cellHeight, info.originY, 1e-4);
    EXPECT_NEAR(packing.pivotX, 0.1f, 1e-6);
    EXPECT_NEAR(packing.pivotY, 1.8f, 1e-6);

    // the index, and the engine's reader agrees with it
    std::vector<ev::VfxBakeFile> files;
    ASSERT_TRUE(ev::VfxSheetWriter::bakedFiles("assets/fx", "spark", frames, info, files, nullptr, error)) << error;
    ASSERT_EQ(files.size(), 2u);
    const nlohmann::json index = nlohmann::json::parse(files[1].content);
    EXPECT_EQ(index["format"], "jasperengine.vfxbake");
    EXPECT_EQ(index["version"], 1);
    EXPECT_EQ(index["image"], "spark.vfxbake.png");
    EXPECT_EQ(index["frame_count"], 6);
    EXPECT_EQ(index["frames"], nlohmann::json::array({0, 0, 1, 0, 2, 1}));
    EXPECT_EQ(index["cells"].size(), 3u);
    EXPECT_EQ(index["cell_size"], nlohmann::json::array({10, 5}));
    EXPECT_EQ(index["source_size"], nlohmann::json::array({32, 32}));
    EXPECT_EQ(index["additive"], true);
    EXPECT_EQ(index["recipe"], "abc123");
    EXPECT_DOUBLE_EQ(index["fps"].get<double>(), 24.0);
    EXPECT_DOUBLE_EQ(index["world_size"].get<double>(), 2.0);
    const PoseImage png = vfxSheetDecode(files[0].content);
    EXPECT_EQ(index["size"], nlohmann::json::array({png.getWidth(), png.getHeight()}));

    rv::BakedSheet sheet;
    ASSERT_TRUE(rv::readBakedSheet(files[1].content, sheet, &error)) << error;
    EXPECT_EQ(sheet.frames, packing.frames);
    EXPECT_EQ(sheet.cells, packing.cells);
    EXPECT_NEAR(sheet.pivotX, packing.pivotX, 1e-6);
    EXPECT_NEAR(sheet.pivotY, packing.pivotY, 1e-6);
    EXPECT_TRUE(sheet.additive);
}

TEST(VfxSheetWriter, SizeReportIsTheFlipbookBytesAgainstTheBudget){
    TitleFlipbookBudget budget;
    const std::vector<ev::VfxBakeSizeRow> rows = ev::VfxSheetWriter::sizeReport(256, 128, budget);
    ASSERT_EQ(rows.size(), 4u);
    EXPECT_EQ(rows[0].family, "desktop");
    EXPECT_EQ(rows[0].bytes, 64u * 32u * 16u) << "4 x 4 blocks of 16 bytes";
    EXPECT_EQ(rows[1].family, "mobile");
    EXPECT_EQ(rows[1].bytes, 43u * 22u * 16u) << "ASTC 6 x 6";
    for (const ev::VfxBakeSizeRow& row : rows) EXPECT_FALSE(row.over) << row.family;
    budget.desktop = 0.01;
    EXPECT_TRUE(ev::VfxSheetWriter::sizeReport(256, 128, budget)[0].over);
}

TEST(VfxSheetWriter, CommitIsOneUndoStepWhoseUndoRemovesTheFiles){
    VfxSheetWriterHeadless& h = vfxSheetWriterHeadless();
    ASSERT_TRUE(h.ready);
    Project* project = h.project.get();
    const std::vector<PoseImage> frames = vfxSheetBakedFrames({0, 1, 1, 2});
    std::vector<ev::VfxBakeFile> files;
    std::string error;
    ASSERT_TRUE(ev::VfxSheetWriter::bakedFiles("assets/vfxbake", "spark", frames, ev::VfxBakedInfo(), files, nullptr, error)) << error;
    ASSERT_TRUE(ev::VfxSheetWriter::stillFiles("assets/vfxbake", "spark", frames[0], files, error)) << error;
    ASSERT_EQ(files.size(), 3u);

    CommandHistory* history = project->getProjectCommandHistory();
    ASSERT_NE(history, nullptr);
    const size_t before = history->position();
    ASSERT_TRUE(ev::VfxSheetWriter::commit(project, files, false, std::string(), error)) << error;
    EXPECT_EQ(history->position(), before + 1) << "one undo step";
    for (const ev::VfxBakeFile& f : files){
        EXPECT_EQ(editor::test::readText(h.dir / f.path), f.content) << f.path;
    }

    // a second bake to the same files needs overwrite; a path out of the assets is refused
    std::vector<WriteFilesCmd::Item> items;
    EXPECT_FALSE(ev::VfxSheetWriter::toWriteItems(project, files, false, items, error));
    EXPECT_NE(error.find("exists"), std::string::npos) << error;
    EXPECT_TRUE(ev::VfxSheetWriter::toWriteItems(project, files, true, items, error)) << error;
    EXPECT_EQ(items.size(), 3u);
    items.clear();
    const std::vector<ev::VfxBakeFile> outside{ev::VfxBakeFile{"../outside.png", "x"}};
    EXPECT_FALSE(ev::VfxSheetWriter::toWriteItems(project, outside, true, items, error));
    EXPECT_TRUE(items.empty());

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(history->position(), before);
    for (const ev::VfxBakeFile& f : files){
        std::error_code ec;
        EXPECT_FALSE(fs::exists(h.dir / f.path, ec)) << f.path << " is still there after undo";
    }
}

}  // namespace VfxSheetWriterTest_cpp
