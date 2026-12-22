// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R44, R107, D20, AC24, AC25)
// - Purpose: the CPU half of a Visual Effect bake, whatever renders its frames (same-size straight
//   RGBA8 images, VfxBakeAlpha): the four outputs as files to write, and their commit.
//   - Sprite Sheet: `<name>@<W>x<H>.png`, W x H the cell size in pixels, a plain row-major grid of
//     every frame with no gutters, which SpriteSheetSources' grid naming slices as it is (it skips
//     empty cells: an empty frame is reported in `warnings`). Columns keep the sheet near square.
//   - PNG Sequence `<name>_<NNNN>.png` from 0000, and Still `<name>.png`.
//   - Baked data: `<name>.vfxbake.png`, the frames trimmed to their union alpha bounds (one cell
//     size, so a frame index is enough) packed by the title flipbook's packer (packTitleFlipbook:
//     4 px aligned cells, 4 px gutters, identical frames once) on one page as small and square as
//     holds them; and `<name>.vfxbake.json` (engine/core/vfx/VfxBaked.h reads it).
//   At most MAX_FRAMES frames and MAX_SIDE pixels a side: past either, the refusal names the limit.
// - Files are project-relative (`folder/name...`) and pure until committed: toWriteItems checks
//   each is inside the assets folder (and new unless overwrite) for a caller's own command, and
//   commit writes them as one WriteFilesCmd undo step whose undo removes them (R44, as
//   ParticleSheetBake's writes are). PNGs are encoded with PoseImage::encodePng.
// - The size estimate is the title flipbook's per-platform cook bytes against its budgets.
// - Thread-safety: everything but commit is pure; commit runs on the main thread.

#pragma once

#include "command/type/WriteFilesCmd.h"
#include "pose/PoseImage.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
    struct TitleFlipbookBudget;
}

namespace jasperengine::editor::vfxedit {

    // a file of a bake: project-relative path (forward slashes) and its bytes
    struct VfxBakeFile {
        std::string path;
        std::string content;
    };

    // a sheet's cook bytes on one platform family ("desktop", "mobile", "android_etc2", "web")
    struct VfxBakeSizeRow {
        std::string family;
        uint64_t bytes = 0;
        double mib = 0.0;
        double budgetMiB = 0.0;
        bool over = false;
    };

    struct VfxSpriteSheetLayout {
        int columns = 0, rows = 0;
        int cellWidth = 0, cellHeight = 0;
        int width() const { return columns * cellWidth; }
        int height() const { return rows * cellHeight; }
    };

    // what the caller knows of the frames, for the Baked index
    struct VfxBakedInfo {
        double fps = 30.0;
        // where the effect's origin falls in an untrimmed frame, pixels from its top-left
        float originX = 0.0f, originY = 0.0f;
        float worldSize = 1.0f;     // world units an untrimmed frame's width spans
        bool additive = false;      // every baked layer is additive
        std::string recipe;         // vfx::bakeRecipeHash of the document: what makes the bake stale
        // R44: the options it was made with, written as the index's `options`; none of them makes
        // the bake stale
        std::string view = "front";
        int cellWidth = 0, cellHeight = 0;
        std::string look;           // the Look baked in ("" without Include Look)
    };

    // the Baked sheet: one page, its cells and the frame order
    struct VfxBakedPacking {
        PoseImage image;
        int cellWidth = 0, cellHeight = 0;      // the trimmed frame
        int sourceWidth = 0, sourceHeight = 0;  // the untrimmed frame
        int trimX = 0, trimY = 0;               // the trimmed frame's top-left in the untrimmed one (may be -1: 1 px of margin)
        float pivotX = 0.0f, pivotY = 0.0f;     // the origin in a cell, 0..1 from its top-left
        std::vector<std::array<int, 4>> cells;  // x, y, width, height in the image, distinct frames in first-seen order
        std::vector<int> frames;                // per frame, its index into cells
    };

    class VfxSheetWriter {
    public:
        static constexpr int MAX_FRAMES = 256;
        static constexpr int MAX_SIDE = 4096;   // pixels, every sheet
        static constexpr int GUTTER = 4;        // the Baked sheet's gutters, and the grid its cells sit on

        // why frames cannot be baked (empty: they can): 1 to MAX_FRAMES non-empty images of one size,
        // each at most MAX_SIDE a side
        static std::string validateFrames(const std::vector<PoseImage>& frames);
        // a valid output name: not empty, no folder separators or characters a file system refuses
        static std::string validateName(const std::string& name);

        // the grid of frameCount cells: columns giving the smallest longest side (ties: fewer empty
        // cells, then more columns); false when no grid fits MAX_SIDE
        static bool spriteSheetLayout(int frameCount, int cellWidth, int cellHeight, VfxSpriteSheetLayout& out, std::string& error);
        // "<name>@<W>x<H>.png"
        static std::string spriteSheetFileName(const std::string& name, int cellWidth, int cellHeight);
        // the frames row by row from the top left, the cells past the last frame transparent
        static bool composeSpriteSheet(const std::vector<PoseImage>& frames, PoseImage& sheet, VfxSpriteSheetLayout& layout, std::string& error);

        // the Baked sheet of the frames (see the contract)
        static bool packBaked(const std::vector<PoseImage>& frames, const VfxBakedInfo& info, VfxBakedPacking& out, std::string& error);
        // `<name>.vfxbake.json`'s text; imageName: the PNG's file name beside it
        static std::string bakedIndexJson(const VfxBakedPacking& packing, const VfxBakedInfo& info, const std::string& imageName);

        // the files of each output, appended to `files` (folder: project-relative, "" for the project root)
        static bool spriteSheetFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames,
                                     std::vector<VfxBakeFile>& files, std::vector<std::string>& warnings, std::string& error);
        static bool sequenceFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames,
                                  std::vector<VfxBakeFile>& files, std::string& error);
        static bool stillFiles(const std::string& folder, const std::string& name, const PoseImage& frame, std::vector<VfxBakeFile>& files,
                               std::string& error);
        // packing: the sheet it wrote, when given (for its size and the report)
        static bool bakedFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames, const VfxBakedInfo& info,
                               std::vector<VfxBakeFile>& files, VfxBakedPacking* packing, std::string& error);

        // a width x height sheet's cook bytes per family against `budget` (MiB), for bake_size
        static std::vector<VfxBakeSizeRow> sizeReport(int width, int height, const TitleFlipbookBudget& budget);

        // the files as WriteFilesCmd items (absolute paths) for a caller's own command: each inside
        // the project's assets folder, listed once, and new unless overwrite
        static bool toWriteItems(Project* project, const std::vector<VfxBakeFile>& files, bool overwrite, std::vector<WriteFilesCmd::Item>& items,
                                 std::string& error);
        // the files written as one undo step of the project's history ("Bake Visual Effect" when
        // stepName is empty): all or nothing, its undo removes what it created
        static bool commit(Project* project, const std::vector<VfxBakeFile>& files, bool overwrite, const std::string& stepName, std::string& error);
    };

}
