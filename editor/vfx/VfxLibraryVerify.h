// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R79, AC33, AC34; the Title Library's
// TitleLibraryVerify.h is the precedent)
// - Purpose: what `vfx-library bake-thumbnails`, `vfx-library verify`, the Library panel and the
//   library tests share, with no GPU:
//   - the pre-rendered thumbnails of the built-in Starters, Kits and Layer Presets (R79): their file
//     names (`<kind>.<slug>.png`, the busiest frame at 240 x 135, and `<kind>.<slug>.hover.png`, a
//     strip of 8 frames over the run side by side), the folder they are staged in beside the editor,
//     the document each shows (a Layer Preset inside a minimal host effect: an arc path and default
//     main, accent and smoke roles), and the recipe hash each PNG carries in a `tEXt` chunk
//     (`jasper.vfx.thumb`): FNV-1a 64 of that document's canonical text, the kind, the id, the size
//     and VFX_THUMBNAIL_RENDERER_VERSION, so an edit to the entry, to its host or to the renderer
//     marks it stale;
//   - the stills and strips made from opaque preview frames (renderVfxStill's renderer, screen
//     layers on, on one background): the frames cropped to the union of what differs from the
//     background, widened to the thumbnail's 16:9 around it, fitted (at most 2x enlarged, the rest
//     background) and box-filtered; an effect with screen layers keeps its whole 16:9 view. The
//     still is the frame at the effect's busiest time (most live layers, then most particles);
//   - verifyVfxLibrary: every built-in entry reads clean, has a name and a provenance, holds no
//     denied term, and (Starters, Kits, Layer Presets, Surface Styles and element gradients, in the
//     host for the last three) validates and passes the analytic checks at default thresholds on a
//     platform (AC33's CPU half; the pixel checks need a renderer: `vfx-library verify --pixels`);
//     with thumbnails on, every pre-rendered thumbnail is present and current.
// - Thread-safety: main thread (the checks read ParticleEffectLibrary).

#pragma once

#include "VfxLibrary.h"

#include "pose/PoseImage.h"
#include "vfx/VfxDocument.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor::vfxedit {

    inline constexpr int VFX_THUMBNAIL_WIDTH = 240;
    inline constexpr int VFX_THUMBNAIL_HEIGHT = 135;
    inline constexpr int VFX_THUMBNAIL_HOVER_FRAMES = 8;
    inline constexpr const char* VFX_THUMBNAIL_TEXT_KEY = "jasper.vfx.thumb";
    // raise when the preview renderer or the thumbnail framing changes what a thumbnail shows
    inline constexpr int VFX_THUMBNAIL_RENDERER_VERSION = 3;

    // Starters, Kits and Layer Presets have pre-rendered thumbnails
    bool vfxHasPrerenderedThumbnail(VfxLibraryKind kind);
    // "starters.blast.cartoon_fireball" (the kind's name, the id with '/' as '.')
    std::string vfxThumbnailStem(const VfxLibraryEntry& entry);
    std::string vfxThumbnailFileName(const VfxLibraryEntry& entry);         // <stem>.png
    std::string vfxThumbnailHoverFileName(const VfxLibraryEntry& entry);    // <stem>.hover.png
    // the staged folder beside the editor (macOS: Contents/Resources/vfx/thumbnails);
    // JASPERENGINE_VFX_THUMBNAILS_DIR overrides
    std::filesystem::path vfxThumbnailsDir();
    // in the repository: editor/resources/vfx/thumbnails (what bake-thumbnails writes by default)
    inline constexpr const char* VFX_THUMBNAILS_SOURCE_DIR = "editor/resources/vfx/thumbnails";

    // the minimal effect a Layer Preset, a Surface Style or an element gradient is shown and checked in
    vfx::VfxDocument vfxLibraryHostEffect();
    // The document an entry shows and is checked as: a Starter's or Kit's own; a Layer Preset added to
    // the host; a Surface Style on a Ribbon in the host; an element gradient as the host's main role
    // on a Ribbon. False with `error` for a Color Scheme (it has no document) or an entry that does not apply.
    bool vfxLibraryEntryDocument(const VfxLibraryEntry& entry, VfxLibrary& library, vfx::VfxDocument& out, std::string& error);

    std::string vfxThumbnailRecipe(const VfxLibraryEntry& entry, VfxLibrary& library);
    // the value of a PNG's tEXt chunk of `key` ("" when none or not a PNG)
    std::string vfxPngText(std::string_view png, std::string_view key);
    // the recipe a thumbnail file carries ("" when missing)
    std::string vfxReadThumbnailRecipe(const std::filesystem::path& png);
    // the image as a PNG with a tEXt chunk; false for an empty image
    bool vfxEncodePngWithText(const PoseImage& image, std::string_view key, std::string_view value, std::string& png);

    // The still from the busiest frame and the hover strip from the hover frames (the middle of each
    // eighth of the run), all opaque and of one size (see the contract); `whole` keeps the whole view
    // (an effect with screen layers). `drawn` (x0, y0, x1, y1, max exclusive), when given, is where
    // the effect drew in the frames, measured without the Look: a Look's vignette or grain leaves no
    // flat background to find it by. False with `error` when every frame is the bare background.
    bool vfxThumbnailImages(const PoseImage& busiest, const std::vector<PoseImage>& hover, bool whole, PoseImage& still, PoseImage& strip,
                            std::string& error, const int* drawn = nullptr);

    struct VfxLibraryFinding {
        std::string item;           // "<kind name>:<id>", or the file for a load problem
        std::string code;           // invalid, missing_name, no_provenance, denied_term, check_failed, thumbnail_missing, thumbnail_stale
        std::string message;
    };
    struct VfxLibraryVerifyOptions {
        std::string platform = "desktop";   // the checks' platform (AC33: desktop)
        bool thumbnails = false;            // check the pre-rendered thumbnails in thumbnailsDir
        std::filesystem::path thumbnailsDir;
    };
    // the built-in entries' findings (see the contract); empty when every entry is clean
    std::vector<VfxLibraryFinding> verifyVfxLibrary(VfxLibrary& library, const VfxLibraryVerifyOptions& options);

}
