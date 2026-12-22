// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R17; S84 §6.3, §6.5.3; S85 §6.1)
// - Purpose: comic sound-effect lettering from text. The Title Library family `sfx` holds
//   templates whose `template.sfx` member says how their letters scatter ({chaos, seed}) and which
//   pack face renders text their own fonts lack ({fallback_font}). apply_template scatters the
//   letters of whatever text an sfx template receives (every route: edit_title's create, the Title
//   Designer's Library). planSfxTitle makes a new `.titleart` from one of them with another text:
//   apply_template (the template's style, animation and outputs; its fonts imported as template
//   instantiation imports them), then the fallback face put first in the layer's fallback fonts
//   (imported too) when no face of the template renders a character, which `fallback` reports.
// - Writes: planSfxTitle writes nothing; its writeItems() are the imports and the document, the
//   items a caller's WriteFilesCmd folds into its own undo step (a Lettering layer added to a .vfx,
//   R17). Such a caller's afterChange calls sfxTitleFilesWritten. createSfxTitle commits the plan
//   alone through TitleArtDocument::create (one undo step, as edit_title's `create` does).
// - Scatter: per letter index, a seeded hash of (seed, index, channel), never a sequential stream,
//   so a longer text keeps the scatter of the letters it shares with a shorter one.
// - Thread-safety: main thread (the library store, the project).

#pragma once

#include "TitleLibraryFormats.h"
#include "command/type/WriteFilesCmd.h"
#include "titleart/TitleArtOps.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::titlelibrary {

    constexpr const char* SFX_FAMILY = "sfx";

    // a template's `sfx` member
    struct SfxStyle {
        double chaos = 0.0;                     // 0..1: per-letter tilt, scale and rise
        uint32_t seed = 1;
        std::string fallbackFont;               // a pack id; "" none
    };
    // false when the template has no `sfx` member (not an sfx template)
    bool sfxStyleOf(const TitleTemplate& tmpl, SfxStyle& out);
    // a text layer's `chars` for `count` letters (code points): each letter's rotation (deg),
    // scale and offset (% of the size); empty for chaos 0
    Json sfxChaosChars(const SfxStyle& style, size_t count);
    // the text layer an sfx template's text drives (the first target of its exposed `text`), null when none
    Json* sfxTextLayer(titleart::TitleArtDoc& doc);

    struct SfxTitleResult {
        bool ok = false;
        std::string code;                       // no_project, bad_path, exists, library_item_not_found, not_sfx, apply_failed
        std::string error;                      // one sentence naming the fix
        std::filesystem::path path;             // the new document, absolute
        std::string animation;                  // the animation it plays (the template's default)
        titleart::TitleArtDoc doc;              // normalized, with its own GUID
        std::string documentText;               // writeTitleArt(doc)
        std::vector<TitleOpFile> files;         // the imports (fonts, their OFL.txt and .meta), undoable
        Json fallback;                          // null, or {font, chars, missing}: the face added for characters the template's fonts lack
        Json warnings = Json::array();          // the template's apply warnings ({code, message, fix?})
        std::string undoName;                   // "Create Title Art from Template <name>"

        // the imports, then the document: what a caller's WriteFilesCmd writes in its own step
        std::vector<WriteFilesCmd::Item> writeItems() const;
    };

    // a new title at `path` (absolute or project-relative, a .titleart inside the project that does
    // not exist) from sfx template `templateRef` with `text` ("" keeps the template's own); writes nothing
    SfxTitleResult planSfxTitle(Project* project, const std::string& templateRef, const std::string& text, const std::string& path);
    // the same, written as one project undo step (TitleArtDocument::create)
    SfxTitleResult createSfxTitle(Project* project, const std::string& templateRef, const std::string& text, const std::string& path);
    // what a caller's WriteFilesCmd afterChange runs with the paths it wrote or restored: the asset
    // database learns the imported fonts, open Title Art documents reload
    void sfxTitleFilesWritten(Project* project, const std::vector<std::filesystem::path>& paths);

}
