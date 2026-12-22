// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R105, AC53)
// - Purpose: what an exported game ships of a `.vfx`: its canonical text without the `preview` and
//   `library` members, which only the editor's previews and library read; the files of its bake
//   beside it (`<name>.vfxbake.png`, `<name>.vfxbake.json`, R44) only while the bake is current
//   (vfx::bakeRecipeHash, the rule VfxEffectAsset::hasCurrentBake applies at run time): a stale one
//   is left out and reported; and the built-in images it names (VfxBuiltinResources.h), which ship
//   as the project's textures, written from the editor's own when the project never got them.
// - Thread-safety: any thread (text, file names and the export's own files).

#pragma once

#include "vfx/VfxDocument.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // The text an export ships for `text`: the canonical document without `preview` and `library`.
    // False (and `out` untouched) when it does not read or comes from a newer version of the format:
    // the export then ships the file as it is.
    bool strippedForExport(std::string_view text, std::string& out);

    // the bake files of the effect at `vfxPath` (siblings named after its stem), as names relative to
    // its folder: "<stem>.vfxbake.png", "<stem>.vfxbake.json"
    std::vector<std::string> bakeFileNames(const std::filesystem::path& vfxPath);

    // Whether a bake index (`<name>.vfxbake.json`'s text) is current for `document`; false with
    // `why` (a sentence) when it does not read or records another recipe
    bool bakeIsCurrent(const vfx::VfxDocument& document, std::string_view indexText, std::string* why = nullptr);

    // An export's work on one shipped effect: `relative` is the .vfx under both assets folders
    // (`assetsSrc` the project's, `assetsDst` the export's, which holds the copied file). Strips it,
    // writes the built-in images it names that `assetsDst` lacks, and ships its bake beside it when
    // the project has a current one (a stale one is removed from the export and named in
    // `warnings`). False with `error` when a file cannot be written.
    bool exportVisualEffect(const std::filesystem::path& assetsSrc, const std::filesystem::path& assetsDst, const std::filesystem::path& relative,
                            std::vector<std::string>& warnings, std::string& error);

}
