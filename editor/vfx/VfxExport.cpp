// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxExport.h"

#include "VfxBuiltinResources.h"
#include "VfxLibrary.h"
#include "io/AtomicFile.h"
#include "util/FileUtils.h"
#include "util/ProjectChecks.h"
#include "vfx/VfxBaked.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEffectAsset.h"

#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    bool vfxExportWrite(const fs::path& target, std::string_view bytes, std::string& error) {
        const io::WriteResult written = io::writeFileAtomic(target, bytes);
        if (written.ok()) return true;
        error = "Can't write " + FileUtils::pathToUtf8(target) + ": " + written.message;
        return false;
    }

}

bool vfxedit::strippedForExport(std::string_view text, std::string& out){
    vfx::VfxDocument document;
    std::vector<vfx::Issue> issues;
    if (!vfx::VfxCodec::read(text, document, issues) || !vfx::VfxCodec::canSave(document)) return false;
    // a default preview is not written; no library entry is written without hasLibrary
    document.preview = vfx::Preview();
    document.hasLibrary = false;
    document.library = vfx::LibraryInfo();
    out = vfx::VfxCodec::write(document);
    return true;
}

std::vector<std::string> vfxedit::bakeFileNames(const std::filesystem::path& vfxPath){
    const std::string stem = vfxPath.stem().string();
    return {stem + ".vfxbake.png", stem + ".vfxbake.json"};
}

bool vfxedit::bakeIsCurrent(const vfx::VfxDocument& document, std::string_view indexText, std::string* why){
    vfx::BakedSheet sheet;
    std::string error;
    if (!vfx::readBakedSheet(indexText, sheet, &error)){
        if (why) *why = "its bake does not read (" + error + ").";
        return false;
    }
    if (sheet.recipe != vfx::bakeRecipeHash(document)){
        if (why) *why = "its bake is older than the effect.";
        return false;
    }
    return true;
}

bool vfxedit::exportVisualEffect(const fs::path& assetsSrc, const fs::path& assetsDst, const fs::path& relative, std::vector<std::string>& warnings,
                                 std::string& error){
    const fs::path shipped = assetsDst / relative;
    std::string text;
    if (!ProjectChecks::readFile(shipped, text)){
        error = "Can't read " + FileUtils::pathToUtf8(shipped);
        return false;
    }
    // R105: the editor's preview and library members stay home
    std::string stripped;
    if (strippedForExport(text, stripped) && stripped != text && !vfxExportWrite(shipped, stripped, error)) return false;
    vfx::VfxDocument document;
    std::vector<vfx::Issue> issues;
    // a file that does not read (or of a newer format) ships as it is, with nothing beside it
    if (!vfx::VfxCodec::read(text, document, issues) || !vfx::VfxCodec::canSave(document)) return true;

    // R55, R105: the built-in images it names ship as the project's textures; one the project never
    // got (an effect older than the copy on first use) is written from the editor's own
    std::error_code ec;
    for (const std::string& path : collectBuiltinResources(document)){
        const fs::path target = assetsDst / FileUtils::pathFromUtf8(path);
        if (fs::exists(target, ec)) continue;
        std::string bytes;
        if (!vfxBuiltinResource(path, bytes)) continue;
        if (!vfxExportWrite(target, bytes, error)) return false;
    }

    // R37, R44: its bake ships beside it while current (the player would play a stale one Live)
    const std::vector<std::string> names = bakeFileNames(shipped);
    const fs::path sourceDir = (assetsSrc / relative).parent_path();
    std::string indexText;
    if (!ProjectChecks::readFile(sourceDir / names[1], indexText)){
        // no bake in the project: none ships (a copied leftover goes)
        for (const std::string& name : names) fs::remove(shipped.parent_path() / name, ec);
        return true;
    }
    std::string why;
    const bool current = bakeIsCurrent(document, indexText, &why);
    for (const std::string& name : names){
        const fs::path target = shipped.parent_path() / name;
        if (!current){
            fs::remove(target, ec);
            continue;
        }
        std::string bytes;
        if (fs::exists(target, ec) || !ProjectChecks::readFile(sourceDir / name, bytes)) continue;
        if (!vfxExportWrite(target, bytes, error)) return false;
    }
    if (!current){
        warnings.push_back(FileUtils::pathToGenericUtf8(relative) + ": " + why +
                           " It was left out of the build: the effect plays Live; bake it again (bake_vfx) to ship it.");
    }
    return true;
}
