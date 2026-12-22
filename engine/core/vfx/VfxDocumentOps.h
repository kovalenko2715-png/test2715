// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXDOCUMENTOPS_H
#define VFX_VFXDOCUMENTOPS_H

// Contract (docs/specs/VFX-visual-effects.md R2, R3, R7, R18, R51, AC3, AC48)
// - Purpose: pure operations on a VfxDocument that every consumer shares: a layer's resolved
//   start and end, the draw order, fresh ids and the document's validation.
// - Time: a layer's start is its seconds, or its marker's time plus its offset (R3), so moving a
//   marker moves every layer attached to it. A missing marker counts as time 0 (and validate()
//   reports it): a problem, never a crash.
// - Thread-safety: pure functions.

#include "Export.h"
#include "vfx/VfxDocument.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine { namespace vfx {

    // R51: the most vertices a Ribbon layer may have (strands x (segments + 1) x 2)
    inline constexpr uint32_t kRibbonMaxVertices = 8192;

    // the marker's time; false (out untouched) when the document has no such marker
    JASPERENGINE_API bool markerTime(const VfxDocument& doc, std::string_view marker, float& out);
    // the layer's start in seconds (R3)
    JASPERENGINE_API float resolveStart(const VfxDocument& doc, const Layer& layer);
    // the layer's duration: its own, else its kind's default (a Particles layer without one
    // takes the default here; its emitter decides when it really ends)
    JASPERENGINE_API float layerDuration(const Layer& layer);
    // resolveStart + layerDuration
    JASPERENGINE_API float layerEnd(const VfxDocument& doc, const Layer& layer);

    // the layers in draw order: by `order`, ties in file order. Pointers into doc.layers (valid
    // until it changes).
    JASPERENGINE_API std::vector<const Layer*> orderedLayers(const VfxDocument& doc);

    // `<prefix><n>` with the smallest n >= 1 that no layer (path) has: "layer1", "arc2"
    JASPERENGINE_API std::string uniqueLayerId(const VfxDocument& doc, std::string_view prefix = "layer");
    JASPERENGINE_API std::string uniquePathId(const VfxDocument& doc, std::string_view prefix = "path");

    // R51: strands x (segments + 1) x 2 for a Ribbon layer, 0 for any other kind
    JASPERENGINE_API uint32_t ribbonVertexCount(const Layer& layer);

    // Appends the document's problems (Issue::code):
    //   errors    bad_duration (duration not above 0), ribbon_vertex_cap (R51, names Strands and
    //             Segments), particles_travelling (a Particles layer on a travelling placement,
    //             AC48, names the fix)
    //   warnings  missing_marker (AC3), missing_path, missing_role, unknown_template,
    //             degenerate_path (a knots path of fewer than 2 knots), layer_out_of_range (a layer
    //             that never plays inside [0, duration]), marker_out_of_range, ribbon_needs_path,
    //             particles_emitter (neither or both of effect and inline), screen_placement (a
    //             placement on a layer that draws in screen space: Screen, a Screen-anchored
    //             Overlay, Screen-space Lettering; R18), exposed_target_missing,
    //             layer_id_mismatch, unknown_type
    // Returns true when no error was found (warnings allowed).
    JASPERENGINE_API bool validate(const VfxDocument& doc, std::vector<Issue>& issues);

}}

#endif // VFX_VFXDOCUMENTOPS_H
