// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R65, R66, R70, R72, R81, R82, R85, R87, R92, R98)
// - Purpose: the editing logic of a Visual Effect, without a window or a file: edit_vfx's op batch
//   (applyOps) and the typed calls the Designer makes for a gesture (retimeLayers, moveLayer, ...).
//   Callers commit the result through the editor document (one undo step per batch or gesture).
// - applyOps runs every op on a copy of the document and replaces the document only when all of
//   them succeed: on a refusal the document is untouched and `result.error` says which op, which
//   member, why, what is valid there and the nearest valid name (R98); vfxOpErrorText() is the
//   sentence, to which the caller appends VFX_NOTHING_APPLIED. An op that leaves the document with
//   a validation error it did not have before (vfx::validate) is refused too.
// - Ops are objects {"op": "<name>", ...}; an unknown op or member is refused. Layers are named by
//   id ("id:<id>" or a bare id) or by name; an ambiguous name is refused with the matches. The
//   grammar, member by member, is VFX_OP_GRAMMAR below (the guide and get_vfx can print it).
// - R70 (add_layer): a Ribbon is drawn along the active path (the context's, else the first one;
//   with none an Arc path is added in the same batch); a Particles layer's Path is the active path;
//   Overlay and Lettering start at the playhead (at 0 within 0.3 s of the end); others start at 0;
//   durations are the kind's default (vfx::layerDefaultDuration), shortened to end with the effect;
//   names are unique ("Base", "Base 2"); the layer goes on top. When the playhead would not show
//   the new layer, result.playhead says where to move it.
// - Lettering from text (R17): add_layer {type: lettering, text, template} names a new title next
//   to the effect and returns it in result.titleRequests; the caller creates that .titleart in the
//   same undo step (TitleSfx.h planSfxTitle). Nothing here touches Title Art.
// - use (R81, R82): a Starter's or Kit's layers, paths, roles, markers and exposed parameters are
//   merged with fresh ids (an id already taken gets a number), its anchor marker placed at `at`
//   (a marker of the effect or seconds; default the playhead), its path slot and role slot mapped
//   onto `path` and `role` when given, positions and sizes scaled by `scale`; it is drawn on top.
//   Existing layers are not changed; the effect lengthens to hold the merged layers.
// - Thread-safety: pure functions.

#pragma once

#include "VfxLibrary.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // what every refusal ends with (the caller appends it)
    inline constexpr const char* VFX_NOTHING_APPLIED = "Nothing was applied.";

    // One line per op: its members, `?` when optional, `|` between alternatives.
    inline constexpr const char* VFX_OP_GRAMMAR =
        "set {layer?, values}\n"
        "add_layer {type | preset, name?, after?, values?, text?, template?}\n"
        "remove_layer {layer}\n"
        "duplicate_layer {layer, name?}\n"
        "move_layer {layer, to | before | after}\n"
        "retime {layer, start?, duration?, scale?}\n"
        "add_path {id?, template, params? | knots, type?, closed? | stroke {points, tolerance?, smooth?, closed?}}\n"
        "set_path {id, template?, params? | knots, type?, closed? | stroke {points, tolerance?, smooth?, closed?}}\n"
        "remove_path {id}\n"
        "set_marker {id, time?, sound?}\n"
        "remove_marker {id}\n"
        "set_gradient {id, gradient | preset}\n"
        "remove_gradient {id}\n"
        "set_exposed {id, value}\n"
        "remove_exposed {id}\n"
        "set_preview {values}\n"
        "use {starter | kit, at?, path?, scale?, role?}\n"
        "apply_style {layer, style}\n"
        "apply_color_scheme {scheme | hue, saturation?, include_ink?}\n"
        "randomize {seed, amount?, fields?, locked?}\n";

    // the op names, in VFX_OP_GRAMMAR's order
    const std::vector<std::string>& vfxOpNames();

    struct VfxOpError {
        int opIndex = -1;                   // the op's index in the batch (-1: the batch itself)
        std::string op;                     // its name ("" when it has none)
        std::string field;                  // the member at fault: "layer", "values.widht", "stroke.points"
        std::string code;                   // unknown_op, unknown_member, missing, bad_value, unknown_layer,
                                            // ambiguous_layer, unknown_field, unknown_path, unknown_marker,
                                            // unknown_role, unknown_preset, unknown_style, unknown_scheme,
                                            // unknown_starter, unknown_kit, unknown_template, unknown_type,
                                            // exists, not_applicable, no_library, invalid (a new validation error)
        std::string message;                // one sentence, without the valid names
        std::vector<std::string> validHere;
        std::string nearest;                // "" when nothing is close
    };
    // "ops[2] set values.widht: Ribbon layers have no field "widht". Valid here: width, ... Did you
    // mean "width"?" (without VFX_NOTHING_APPLIED)
    std::string vfxOpErrorText(const VfxOpError& error);

    // a .titleart the caller creates for a Lettering layer added from text (R17)
    struct VfxTitleRequest {
        std::string layer;                  // the new layer's id (its Title already names `title`)
        std::string text;
        std::string templateRef;            // "sfx/impact"
        std::string path;                   // project-relative, next to the effect: where the file is written
        std::string title;                  // the same file assets-relative, as the layer's Title names it
        std::string animation;              // the layer's Animation ("SFX", TitleSfx's)
    };

    enum class VfxUseSource : uint8_t {
        Starter,
        Kit
    };

    struct VfxOpContext {
        std::string activePath;             // the Designer's active path id ("" none)
        float playhead = 0.0f;              // seconds
        std::string effectPath;             // the .vfx's project-relative path ("assets/Effects/slash.vfx")
        // its assets-relative path ("Effects/slash.vfx"), the form a layer's asset paths take; "" when it
        // equals effectPath
        std::string effectAssetPath;
        // Layer Presets, Surface Styles, element Gradients, Color Schemes, and Starters and Kits
        // when resolveDocument is not set; null: ops that need the library are refused
        VfxLibrary* library = nullptr;
        // the document a `use` op merges; false with `error` filled when there is none
        std::function<bool(VfxUseSource source, const std::string& id, vfx::VfxDocument& out, VfxLookupError& error)> resolveDocument;
    };

    struct VfxOpResult {
        bool changed = false;               // the document differs from the input
        std::vector<std::string> notes;     // what was adjusted ("ops[0] values.width: clamped to 0 to 100")
        std::vector<std::string> addedLayers, removedLayers, addedPaths, addedMarkers, addedGradients;
        std::vector<VfxTitleRequest> titleRequests;
        // where the Designer moves its playhead so a new layer shows
        std::optional<float> playhead;
        VfxOpError error;                   // when applyOps returns false
    };

    // Runs `ops` (a JSON array of op objects) on `document`, all or nothing (see the contract)
    bool applyOps(vfx::VfxDocument& document, const vfx::Json& ops, const VfxOpContext& context, VfxOpResult& result);

    // ---- the typed calls of the Designer (each one gesture; false changes nothing)

    // the layer a reference names (id:<id>, a bare id, or a unique name); null when none or ambiguous
    const vfx::Layer* findLayerRef(const vfx::VfxDocument& doc, std::string_view ref);

    struct VfxLayerTiming {
        std::string layer;                  // id
        std::optional<float> start;         // resolved seconds: a marker-attached layer keeps its marker, its offset changes
        std::optional<float> duration;      // seconds, above 0
    };
    // bar drags and edge drags of one or several bars
    bool retimeLayers(vfx::VfxDocument& doc, const std::vector<VfxLayerTiming>& timings, std::string* error = nullptr);
    // a row drag: the layer to that index of the draw order (0 drawn first, at the back); every
    // layer's `order` becomes its index
    bool moveLayer(vfx::VfxDocument& doc, const std::string& layerId, size_t drawIndex);
    // one Properties row: a field of the layer's kind or a placement member (position, rotation,
    // path, at, from, to, ease, align), checked and clamped as vfx::setValue does
    vfx::FieldSetResult setLayerValue(vfx::VfxDocument& doc, const std::string& layerId, std::string_view key, const vfx::Value& value);
    // a marker drag: the layers attached to it move with it (they name it)
    bool setMarkerTime(vfx::VfxDocument& doc, const std::string& marker, float time);
    // Alt-drag: the layer keeps its resolved start as seconds
    bool detachFromMarker(vfx::VfxDocument& doc, const std::string& layerId);
    // R65: the effect's duration changes and every bar past it is pulled inside (a bar starting
    // past the end moves to end there, a bar running past it is shortened); false when nothing
    // changed or the duration is not above 0
    bool clampToDuration(vfx::VfxDocument& doc, float duration);

    struct VfxMergeOptions {
        std::string atMarker;               // the effect's marker the source's anchor lands on ("" none)
        float atTime = 0.0f;                // seconds, when atMarker is empty
        std::string path;                   // the effect's path the source's path slot maps to ("" none)
        std::string role;                   // the effect's role the source's role slot maps to ("" none)
        float scale = 1.0f;                 // above 0
    };
    struct VfxMergeResult {
        bool ok = false;
        std::string error;
        std::vector<std::string> layers, paths, markers, gradients, exposed;    // the ids added
    };
    // R81 Add To Effect (see the contract's `use`)
    VfxMergeResult mergeDocument(vfx::VfxDocument& target, const vfx::VfxDocument& source, const VfxMergeOptions& options);

    // "Base", else "Base 2", "Base 3"... (R70)
    std::string uniqueLayerName(const vfx::VfxDocument& doc, const std::string& base);
    // a Surface Style on a Ribbon or Mesh layer (see VfxLibrary.h's formats); false for another kind
    bool applySurfaceStyle(vfx::Layer& layer, const VfxSurfaceStyle& style);
    // R70, R74: the one rule that attaches a layer to the path `pathId` (add_layer's smart default
    // and the Designer's Draw Path). A Particles layer has two paths: its Emitter Path (the `path`
    // field, what its Path shape and Follow Path read) becomes `pathId`, and its placement (where
    // the emitter sits) moves onto `pathId` only when it already sits on a path, pinned or
    // travelling as its preset said, keeping its `at`; an emitter placed without a path stays
    // where it is. Every other kind that follows a path (Ribbon, Mesh, Lettering, Media, Occluder)
    // follows `pathId` through its placement. False, with the layer untouched, for a kind that
    // takes no path (Screen, Overlay).
    bool attachLayerToPath(vfx::Layer& layer, const std::string& pathId);

}
