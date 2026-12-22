// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxSheetWriter.h"

#include "json.hpp"

#include "Project.h"
#include "texsynth/SynthImage.h"
#include "titleanim/TitleAnimDataIO.h"
#include "titleart/anim/TitleFlipbookBaker.h"
#include "util/FileUtils.h"
#include "util/ProjectFileWrites.h"
#include "vfx/VfxBaked.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr int VFX_SHEET_ALIGN = 4;

    int vfxSheetAlignUp(int v){
        return (v + VFX_SHEET_ALIGN - 1) / VFX_SHEET_ALIGN * VFX_SHEET_ALIGN;
    }

    // 4,096 as the refusals write it
    std::string vfxSheetPixels(long long v){
        std::string digits = std::to_string(v);
        for (int i = (int)digits.size() - 3; i > 0; i -= 3) digits.insert((size_t)i, ",");
        return digits;
    }

    std::string vfxSheetJoin(const std::string& folder, const std::string& file){
        if (folder.empty()) return file;
        if (folder.back() == '/') return folder + file;
        return folder + "/" + file;
    }

    bool vfxSheetPng(const PoseImage& image, const std::string& path, std::vector<VfxBakeFile>& files, std::string& error){
        std::vector<uint8_t> png;
        if (!image.encodePng(png)){
            error = "the PNG of " + path + " could not be encoded.";
            return false;
        }
        files.push_back({path, std::string(png.begin(), png.end())});
        return true;
    }

    texsynth::Image vfxSheetToSynth(const PoseImage& image){
        texsynth::Image out = texsynth::Image::make(image.getWidth(), image.getHeight(), 4, 8);
        if (!out.data.empty()) std::memcpy(out.data.data(), image.data(), out.data.size());
        return out;
    }

    // a path the bake may write: inside the project's assets (ParticleSheetBake.cpp's rule)
    bool vfxSheetTarget(Project* project, const std::string& relative, bool overwrite, std::filesystem::path& out, std::string& error){
        namespace fs = std::filesystem;
        if (relative.empty() || fs::path(relative).is_absolute() || relative.find("..") != std::string::npos){
            error = "\"" + relative + "\" is not a project-relative path inside assets.";
            return false;
        }
        out = (project->getProjectPath() / FileUtils::pathFromUtf8(relative)).lexically_normal();
        if (!project->isInsideAssetsPath(out)){
            error = "\"" + relative + "\" is outside the assets folder (e.g. assets/fx/spark).";
            return false;
        }
        std::error_code ec;
        if (!overwrite && fs::exists(out, ec)){
            error = "\"" + relative + "\" exists: pass overwrite (one undo step puts it back) or choose another output.";
            return false;
        }
        return true;
    }

}

std::string VfxSheetWriter::validateFrames(const std::vector<PoseImage>& frames){
    if (frames.empty()) return "there are no frames to bake: a frame range of at least one frame.";
    if ((int)frames.size() > MAX_FRAMES)
        return "a bake holds at most " + std::to_string(MAX_FRAMES) + " frames (" + std::to_string(frames.size()) +
               " asked): a shorter frame range or a lower fps.";
    const int w = frames.front().getWidth(), h = frames.front().getHeight();
    if (frames.front().isEmpty()) return "frame 0 is an empty image.";
    if (w > MAX_SIDE || h > MAX_SIDE)
        return "a frame is " + std::to_string(w) + "x" + std::to_string(h) + " px, over " + vfxSheetPixels(MAX_SIDE) + " px a side: a smaller cell size.";
    for (size_t k = 1; k < frames.size(); k++){
        if (frames[k].getWidth() != w || frames[k].getHeight() != h)
            return "frame " + std::to_string(k) + " is " + std::to_string(frames[k].getWidth()) + "x" + std::to_string(frames[k].getHeight()) +
                   " px, frame 0 " + std::to_string(w) + "x" + std::to_string(h) + ": every frame of a bake is one size.";
    }
    return std::string();
}

std::string VfxSheetWriter::validateName(const std::string& name){
    if (name.empty() || name == "." || name == "..") return "the output name is empty: a file name such as \"spark\".";
    if (name.find_first_of("/\\:*?\"<>|") != std::string::npos)
        return "the output name \"" + name + "\" holds a folder separator or a character file systems refuse: a plain name; the folder is separate.";
    return std::string();
}

bool VfxSheetWriter::spriteSheetLayout(int frameCount, int cellWidth, int cellHeight, VfxSpriteSheetLayout& out, std::string& error){
    out = VfxSpriteSheetLayout();
    if (frameCount < 1 || cellWidth < 1 || cellHeight < 1){
        error = "a sprite sheet needs at least one frame of at least 1x1 px.";
        return false;
    }
    long long bestSide = 0, bestEmpty = 0;
    for (int columns = 1; columns <= frameCount; columns++){
        const int rows = (frameCount + columns - 1) / columns;
        const long long side = std::max((long long)columns * cellWidth, (long long)rows * cellHeight);
        const long long empty = (long long)columns * rows - frameCount;
        if (out.columns == 0 || side < bestSide || (side == bestSide && empty <= bestEmpty)){
            out.columns = columns;
            out.rows = rows;
            bestSide = side;
            bestEmpty = empty;
        }
    }
    out.cellWidth = cellWidth;
    out.cellHeight = cellHeight;
    if (bestSide > MAX_SIDE){
        error = "the sprite sheet of " + std::to_string(frameCount) + " frames of " + std::to_string(cellWidth) + "x" + std::to_string(cellHeight) +
                " px is at least " + vfxSheetPixels(bestSide) + " px a side, over " + vfxSheetPixels(MAX_SIDE) +
                " px: a smaller cell size or fewer frames.";
        out = VfxSpriteSheetLayout();
        return false;
    }
    return true;
}

std::string VfxSheetWriter::spriteSheetFileName(const std::string& name, int cellWidth, int cellHeight){
    return name + "@" + std::to_string(cellWidth) + "x" + std::to_string(cellHeight) + ".png";
}

bool VfxSheetWriter::composeSpriteSheet(const std::vector<PoseImage>& frames, PoseImage& sheet, VfxSpriteSheetLayout& layout, std::string& error){
    if (const std::string why = validateFrames(frames); !why.empty()){
        error = why;
        return false;
    }
    const int w = frames.front().getWidth(), h = frames.front().getHeight();
    if (!spriteSheetLayout((int)frames.size(), w, h, layout, error)) return false;
    sheet.create(layout.width(), layout.height(), PoseColor(0, 0, 0, 0));
    for (size_t k = 0; k < frames.size(); k++){
        sheet.blit(frames[k], (int)k % layout.columns * w, (int)k / layout.columns * h);
    }
    return true;
}

bool VfxSheetWriter::packBaked(const std::vector<PoseImage>& frames, const VfxBakedInfo& info, VfxBakedPacking& out, std::string& error){
    out = VfxBakedPacking();
    if (const std::string why = validateFrames(frames); !why.empty()){
        error = why;
        return false;
    }
    if (!(info.fps > 0.0) || !std::isfinite(info.fps)){
        error = "the bake's fps must be above 0.";
        return false;
    }
    if (!(info.worldSize > 0.0f) || !std::isfinite(info.worldSize)){
        error = "the bake's world size must be above 0.";
        return false;
    }
    std::vector<texsynth::Image> renders;
    renders.reserve(frames.size());
    for (const PoseImage& f : frames) renders.push_back(vfxSheetToSynth(f));

    // the title packer fills rows of a page up to its side: first at the limit, for the distinct
    // frames and the cell, then on the smallest square-ish page that holds them all
    TitleFlipbookPacking packed;
    std::string packError;
    if (!packTitleFlipbook(renders, MAX_SIDE, packed, packError)){
        error = "a frame does not fit a " + vfxSheetPixels(MAX_SIDE) + " px sheet (" + packError + "): a smaller cell size.";
        return false;
    }
    if (packed.pages.size() != 1){
        error = "the Baked sheet's " + std::to_string(packed.unique) + " distinct frames of " + std::to_string(packed.frameWidth) + "x" +
                std::to_string(packed.frameHeight) + " px do not fit one " + vfxSheetPixels(MAX_SIDE) + " px page: fewer frames or a smaller cell size.";
        return false;
    }
    const int cellW = vfxSheetAlignUp(packed.frameWidth) + GUTTER, cellH = vfxSheetAlignUp(packed.frameHeight) + GUTTER;
    int side = std::max(vfxSheetAlignUp(packed.frameWidth), vfxSheetAlignUp(packed.frameHeight));
    while (side < MAX_SIDE && ((side + GUTTER) / cellW) * ((side + GUTTER) / cellH) < packed.unique) side += VFX_SHEET_ALIGN;
    if (side < MAX_SIDE){
        TitleFlipbookPacking square;
        if (packTitleFlipbook(renders, side, square, packError) && square.pages.size() == 1) packed = std::move(square);
    }

    out.cellWidth = packed.frameWidth;
    out.cellHeight = packed.frameHeight;
    out.sourceWidth = frames.front().getWidth();
    out.sourceHeight = frames.front().getHeight();
    out.trimX = packed.bounds.x;
    out.trimY = packed.bounds.y;
    out.pivotX = (info.originX - (float)packed.bounds.x) / (float)packed.frameWidth;
    out.pivotY = (info.originY - (float)packed.bounds.y) / (float)packed.frameHeight;
    for (const titleanim::FlipbookFrame& f : packed.frames){
        int index = -1;
        for (size_t c = 0; c < out.cells.size(); c++){
            if (out.cells[c][0] == f.x && out.cells[c][1] == f.y){
                index = (int)c;
                break;
            }
        }
        if (index < 0){
            index = (int)out.cells.size();
            out.cells.push_back(std::array<int, 4>{{f.x, f.y, packed.frameWidth, packed.frameHeight}});
        }
        out.frames.push_back(index);
    }
    texsynth::Image& page = packed.pages.front();
    if (!out.image.assign(page.width, page.height, std::move(page.data))){
        error = "the Baked sheet could not be composed.";
        out = VfxBakedPacking();
        return false;
    }
    return true;
}

std::string VfxSheetWriter::bakedIndexJson(const VfxBakedPacking& packing, const VfxBakedInfo& info, const std::string& imageName){
    using Ordered = nlohmann::ordered_json;
    Ordered cells = Ordered::array();
    for (const std::array<int, 4>& c : packing.cells) cells.push_back(Ordered::array({c[0], c[1], c[2], c[3]}));
    Ordered json = Ordered::object();
    json["format"] = ::jasperengine::vfx::VFX_BAKE_FORMAT;
    json["version"] = ::jasperengine::vfx::VFX_BAKE_VERSION;
    json["image"] = imageName;
    json["size"] = Ordered::array({packing.image.getWidth(), packing.image.getHeight()});
    json["fps"] = titleanim::roundToFloat(info.fps);
    json["frame_count"] = (int)packing.frames.size();
    json["cell_size"] = Ordered::array({packing.cellWidth, packing.cellHeight});
    json["source_size"] = Ordered::array({packing.sourceWidth, packing.sourceHeight});
    json["pivot"] = Ordered::array({titleanim::roundToFloat(packing.pivotX), titleanim::roundToFloat(packing.pivotY)});
    json["world_size"] = titleanim::roundToFloat(info.worldSize);
    json["additive"] = info.additive;
    json["recipe"] = info.recipe;
    Ordered options = Ordered::object();
    options["fps"] = titleanim::roundToFloat(info.fps);
    options["view"] = info.view;
    options["cell"] = Ordered::array({info.cellWidth, info.cellHeight});
    options["look"] = info.look;
    json["options"] = std::move(options);
    json["cells"] = std::move(cells);
    json["frames"] = packing.frames;
    return json.dump(1, ' ') + "\n";
}

bool VfxSheetWriter::spriteSheetFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames,
                                      std::vector<VfxBakeFile>& files, std::vector<std::string>& warnings, std::string& error){
    if (const std::string why = validateName(name); !why.empty()){
        error = why;
        return false;
    }
    PoseImage sheet;
    VfxSpriteSheetLayout layout;
    if (!composeSpriteSheet(frames, sheet, layout, error)) return false;
    // the name@WxH slicer skips empty cells, so the frames after an empty one would be numbered one less
    for (size_t k = 0; k < frames.size(); k++){
        const std::vector<uint8_t>& px = frames[k].getPixels();
        bool any = false;
        for (size_t i = 3; i < px.size() && !any; i += 4) any = px[i] != 0;
        if (!any){
            warnings.push_back("frame " + std::to_string(k) + " is empty: the sprite sheet's grid naming skips empty cells, so the frames after it "
                               "slice one number lower; trim the frame range or use the Baked data.");
        }
    }
    return vfxSheetPng(sheet, vfxSheetJoin(folder, spriteSheetFileName(name, layout.cellWidth, layout.cellHeight)), files, error);
}

bool VfxSheetWriter::sequenceFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames,
                                   std::vector<VfxBakeFile>& files, std::string& error){
    if (const std::string why = validateName(name); !why.empty()){
        error = why;
        return false;
    }
    if (const std::string why = validateFrames(frames); !why.empty()){
        error = why;
        return false;
    }
    for (size_t k = 0; k < frames.size(); k++){
        char suffix[32];
        std::snprintf(suffix, sizeof(suffix), "_%04u.png", (unsigned)k);
        if (!vfxSheetPng(frames[k], vfxSheetJoin(folder, name + suffix), files, error)) return false;
    }
    return true;
}

bool VfxSheetWriter::stillFiles(const std::string& folder, const std::string& name, const PoseImage& frame, std::vector<VfxBakeFile>& files,
                                std::string& error){
    if (const std::string why = validateName(name); !why.empty()){
        error = why;
        return false;
    }
    if (const std::string why = validateFrames({frame}); !why.empty()){
        error = why;
        return false;
    }
    return vfxSheetPng(frame, vfxSheetJoin(folder, name + ".png"), files, error);
}

bool VfxSheetWriter::bakedFiles(const std::string& folder, const std::string& name, const std::vector<PoseImage>& frames, const VfxBakedInfo& info,
                                std::vector<VfxBakeFile>& files, VfxBakedPacking* packing, std::string& error){
    if (const std::string why = validateName(name); !why.empty()){
        error = why;
        return false;
    }
    VfxBakedPacking packed;
    if (!packBaked(frames, info, packed, error)) return false;
    const std::string image = name + ::jasperengine::vfx::VFX_BAKE_PNG_SUFFIX;
    if (!vfxSheetPng(packed.image, vfxSheetJoin(folder, image), files, error)) return false;
    files.push_back({vfxSheetJoin(folder, name + ::jasperengine::vfx::VFX_BAKE_JSON_SUFFIX), bakedIndexJson(packed, info, image)});
    if (packing) *packing = std::move(packed);
    return true;
}

std::vector<VfxBakeSizeRow> VfxSheetWriter::sizeReport(int width, int height, const TitleFlipbookBudget& budget){
    TitleFlipbookBytes bytes;
    if (width > 0 && height > 0) bytes.add(width, height);
    std::vector<VfxBakeSizeRow> rows;
    for (const char* family : TITLE_FLIPBOOK_FAMILIES){
        VfxBakeSizeRow row;
        row.family = family;
        row.bytes = bytes.of(family);
        row.mib = (double)row.bytes / (1024.0 * 1024.0);
        row.budgetMiB = budget.of(family);
        row.over = row.mib > row.budgetMiB;
        rows.push_back(row);
    }
    return rows;
}

bool VfxSheetWriter::toWriteItems(Project* project, const std::vector<VfxBakeFile>& files, bool overwrite, std::vector<WriteFilesCmd::Item>& items,
                                  std::string& error){
    if (!project){
        error = "no project is open.";
        return false;
    }
    if (files.empty()){
        error = "the bake has no files to write.";
        return false;
    }
    std::vector<WriteFilesCmd::Item> out;
    for (const VfxBakeFile& file : files){
        std::filesystem::path path;
        if (!vfxSheetTarget(project, file.path, overwrite, path, error)) return false;
        for (const WriteFilesCmd::Item& item : out){
            if (item.path == path){
                error = "\"" + file.path + "\" is listed twice in one bake.";
                return false;
            }
        }
        out.push_back({path, file.content});
    }
    for (WriteFilesCmd::Item& item : out) items.push_back(std::move(item));
    return true;
}

bool VfxSheetWriter::commit(Project* project, const std::vector<VfxBakeFile>& files, bool overwrite, const std::string& stepName, std::string& error){
    std::vector<WriteFilesCmd::Item> items;
    if (!toWriteItems(project, files, overwrite, items, error)) return false;
    return ProjectFileWrites::writeUndoable(project, std::move(items), error, nullptr, nullptr, {}, false,
                                            stepName.empty() ? std::string("Bake Visual Effect") : stepName);
}

}
