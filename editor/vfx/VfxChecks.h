// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R96, R97, AC29, AC58)
// - Purpose: the checks of a Visual Effect, in S35's row shape (util/QaChecks.h), pure: the same
//   inputs and estimates give the same rows (unit tests feed made-up ones).
// - Pixel checks (invisible, empty_window, blown_out, one_shot_end's last frame, loop_seam) judge
//   the renderer's VfxFrameStats and SKIP without them, except that `invisible` FAILs from the
//   document alone when no enabled layer draws (AC29's empty effect); the others are analytic, from
//   the document, its compiled form, the timing table and the estimates (VfxReport.h).
// - A row has a fix_hint whenever one edit fixes it; `fixes` holds that edit as a ready edit_vfx op
//   ({check, path, op}). Thresholds are the project's vfx.qa.* settings, never parameters.
// - Thread-safety: pure functions.

#pragma once

#include "util/QaChecks.h"
#include "vfx/VfxQaSettings.h"
#include "vfx/VfxReport.h"

#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    class VfxChecks {
    public:
        static const std::vector<std::string>& checkIds();

        // the rows, in checkIds() order (rounds not counted yet); `fixes` gets the single-edit fixes
        static qa::Json rows(const VfxRunInputs& inputs, const VfxEstimates& estimates, qa::Json& fixes);
        // thresholds{values, changed}
        static qa::Json thresholds(const VfxQaSettings& qa);

        static constexpr const char* CLOSING =
            "Report these numbers; cost is an estimate, not measured on a device, and never says an effect runs on a phone. "
            "A metric cannot judge the look: look at the filmstrip, or ask the user, before calling it done.";
    };

}
