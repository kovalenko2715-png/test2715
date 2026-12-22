// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R79, AC33, AC34; modelled on `title-library`)
// - Purpose: the Visual Effects library from a shell:
//     vfx-library bake-thumbnails [--only <glob>[,<glob>...]] [--check] [--out <dir>] [--scratch <dir>]
//         Renders every built-in Starter, Kit and Layer Preset (a preset inside the host effect of
//         vfx/VfxLibraryVerify.h) in one one-shot headless editor on a scratch project (bake_vfx
//         sequences through CallCommand::runCalls, so the CLI captures as the editor does) and writes
//         <out>/<kind>.<slug>.png (240 x 135, the busiest frame) and <kind>.<slug>.hover.png (8 frames),
//         each carrying its recipe hash. --check renders nothing: it lists the missing and stale
//         thumbnails. <out> defaults to editor/resources/vfx/thumbnails (run from the repository root).
//         A glob matches an id ("blast/*") or a file stem ("layer_presets.*").
//     vfx-library verify [--thumbnails <dir> | --no-thumbnails] [--pixels] [--platform <p>] [--scratch <dir>]
//         Every built-in entry loads clean, has a name and a provenance, holds no denied term, and
//         passes the analytic checks at default thresholds (desktop); its thumbnails are current.
//         --pixels also renders each through preview_vfx in a one-shot headless editor (GPU) and
//         fails on any FAIL among the pixel checks (AC33's other half).
// - Exit codes: 0 ok, 1 findings (stale or missing thumbnails, verify findings, a failed render),
//   2 usage or I/O errors.
// - Thread-safety: the process's main thread.

#pragma once

namespace jasperengine::editor {

    class VfxLibraryCli {
    public:
        // argv[0] is "vfx-library"
        static int run(int argc, char** argv, const char* executableName);
    };

}
