// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R14, R20, R55, R105, D7)
// - Purpose: the built-in images of Visual Effects (vfx/VfxPatterns.h: the Surface patterns and the
//   particle sprites, embedded in the editor, vfxBuiltinResource) as ordinary project textures.
//   An effect names them by assets-relative path ("vfx/patterns/clouds.png"); the first committed
//   edit that names one the project lacks writes it, with its .meta, in the same undo step
//   (VisualEffectDocument::commit and VisualEffectDocuments::create call missingBuiltinWriteItems),
//   as the Title Library copies its fonts into a project on first use (S84 R29). From then on it
//   is a texture like any other: the referrer index, the asset stripping and the export see it.
// - Import settings of a written image (its .meta): a pattern is a tileable single-channel mask,
//   uncompressed R8 (a block format would blur the cutoff edges the shader thresholds) and
//   linear; a sprite is a white shape in alpha (alpha is transparency). Wrap is the sampler's:
//   PatternCache samples patterns with repeat; a sprite's border is transparent, so its wrap
//   never shows.
// - Previews of a document outside any project (the library's hover, the built-in starters'
//   thumbnails) write nothing: primeBuiltinTextures(document) loads the embedded images into the
//   engine's texture caches under their paths (PatternCache for patterns, TextureDataPool for any
//   Texture of the path: particle sprites, Media), which every Texture of that path then reads.
// - Thread-safety: main thread.

#pragma once

#include "VisualEffectDocument.h"
#include "vfx/VfxDocument.h"

#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    // The built-in images `document` names, each once, sorted: a Ribbon's or Mesh's Pattern token
    // (vfx::builtinPatternPath), the shown Asset fields of every layer (Pattern Texture, Media
    // Source) and every string of a Particles layer's inline emitter and of its overrides that
    // vfx::isBuiltinResourcePath accepts. Disabled layers count: enabling one draws it.
    std::vector<std::string> collectBuiltinResources(const vfx::VfxDocument& document);

    // Appends to `items` the files that put the built-in images `document` names into the
    // project's assets: each image the assets folder lacks (and `items` does not write yet), then
    // its .meta. An image the editor does not have is left out (the effect reports it missing).
    void missingBuiltinWriteItems(const Project& project, const vfx::VfxDocument& document, std::vector<VfxFileWrite>& items);

    // The .meta text a built-in image is written with: a new GUID and its import settings
    std::string builtinResourceMeta(std::string_view resourcePath);

    // Loads the built-in images `document` names into the texture caches under their paths,
    // without writing a file; again after the caches dropped one. Call it before a preview of a
    // document that is not in a project makes its effect asset.
    void primeBuiltinTextures(const vfx::VfxDocument& document);

}
