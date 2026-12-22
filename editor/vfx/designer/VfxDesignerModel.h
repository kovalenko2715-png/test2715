// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R64-R71, R77)
// - Purpose: the Visual Effect Designer's logic without a window: the timeline's model built from a
//   document, the timeline's edits applied to a document through the typed ops (VfxOps.h), the
//   Properties rows a selection shows (by the layer field table: groups, visibility, search,
//   non-default and mixed values), the warnings that name their fix, a group's copy and paste, and
//   the layers clipboard (add_layer ops as JSON, so a paste into another effect is an op batch).
// - Pure: no ImGui state, no files, no undo; the window commits what these return.
// - Thread-safety: pure functions (the timing resolver reads ParticleEffectLibrary: main thread).

#pragma once

#include "vfx/VfxTiming.h"
#include "widget/TimelineBarsOps.h"

#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // the type colour of a layer kind (IM_COL32 packing): the timeline's chips and bars
    uint32_t vfxLayerTypeColor(vfx::LayerType type);

    // What the timeline shows besides the document: preview-only state (the eye, solo), the
    // selection and the playhead
    struct VfxTimelineState {
        std::vector<std::string> selected;      // layer ids
        std::vector<std::string> hidden;        // the eye off (preview only)
        std::string solo;                       // "" none
        float playhead = 0.0f;
        float fps = 30.0f;                      // frame steps and scrub snap
    };

    // One row per layer, front first (the reverse of the draw order), bars at the resolved starts,
    // a Particles bar's tail for how long its particles outlive it, marker links; the markers lane
    timelinebars::Model vfxTimelineModel(const vfx::VfxDocument& doc, const VfxTiming& timing, const VfxTimelineState& state);

    // Applies one timeline edit to `doc` through the typed ops. `shown` is the model as it was
    // before the widget drew (a bar's duration is written only when the edit changes it, so a
    // Particles layer without a duration keeps none). False with `error` when nothing could be
    // applied; true also when the document did not change (the caller's commit makes no step).
    bool vfxApplyTimelineEdit(vfx::VfxDocument& doc, const timelinebars::Edit& edit, const timelinebars::Model& shown, std::string* error = nullptr);

    // ---- Properties (R68)

    enum class VfxRowKind : uint8_t {
        Name,
        Enabled,
        Start,
        Duration,
        Placement,
        Field
    };

    struct VfxPropertyRow {
        VfxRowKind kind = VfxRowKind::Field;
        std::string group;                      // "Layer", "Placement", then the kind's groups
        std::string key;                        // "name" "enabled" "start" "duration", a placement member or a field key
        std::string label;
        const vfx::FieldDesc* field = nullptr;  // Placement and Field rows
        bool isDefault = true;                  // every selected layer holds the default
        bool mixed = false;                     // the selected layers differ
    };

    // The rows of the selected layers (the primary one, `layers.back()`, decides the kind's groups;
    // a field shows when every selected layer has it and it is visible on the primary one), in
    // field-table order. `search` (case-insensitive) keeps the rows whose label, key or group holds
    // it; a group whose name holds it keeps all its rows.
    std::vector<VfxPropertyRow> vfxPropertyRows(const vfx::VfxDocument& doc, const std::vector<std::string>& layers, const std::string& search);

    // a row's value on one layer as JSON (the codec's form), null when the layer has no such row
    vfx::Json vfxRowValue(const vfx::VfxDocument& doc, const vfx::Layer& layer, const VfxPropertyRow& row);
    // the default of a Placement or Field row as JSON (null for the structural rows)
    vfx::Json vfxRowDefault(const VfxPropertyRow& row);

    // The layer's problems as sentences that name their fix ("A Ribbon needs a path. Pick one under
    // Placement, or use Draw Path."), from validate()
    std::vector<std::string> vfxLayerWarnings(const vfx::VfxDocument& doc, const std::string& layerId);

    // A group's values as a clipboard object {format, type, group, values} (every field of the
    // group, defaults too, so a paste sets the group exactly); null for a layer without that group
    vfx::Json vfxCopyGroup(const vfx::Layer& layer, const std::string& group);
    // Sets the fields of `clip` the layer's kind has; false when it is not a group clipboard or sets nothing
    bool vfxPasteGroup(vfx::Layer& layer, const vfx::Json& clip);

    // ---- the layers clipboard (R77)

    // {"format": "jasperengine.vfx.layers", "ops": [add_layer ops, back to front]} of `ids`
    vfx::Json vfxLayersClipboard(const vfx::VfxDocument& doc, const std::vector<std::string>& ids);
    // the ops of a clipboard made ready for `doc`: a start on a marker the effect lacks becomes
    // seconds, a path or role it lacks is left out. False when the text is not a layers clipboard.
    bool vfxPasteOps(const vfx::VfxDocument& doc, const std::string& clipboardText, vfx::Json& ops);

    // ---- curves (R69)

    // the built-in "Visual Effects" curve preset of that name, null when none
    const Curve* vfxCurveChip(const std::string& name);
    // the layer's local time u at the clip's `time` (0 to 1, clamped): the Curve window's playhead
    float vfxLayerU(const vfx::VfxDocument& doc, const vfx::Layer& layer, float time);

}
