// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R81-R84, R87, AC39, AC40): the Library panel's
// decisions without ImGui, a stage or a file, so they are tested on their own
// (editor/tests/vfx/VfxLibraryPanelTest.cpp):
// - Hover preview equals apply (R83): a hover shows the result of the very ops a click commits,
//   applied to a copy of the committed document; the document is never touched by a hover, and
//   the hover's end restores what the stage showed. A click commits the same ops' result once,
//   as one named step (nothing when it changes nothing or is refused).
// - Kits (R82): the slots a Kit asks for (marker, path, scale, colour role), filled from the
//   selection when they can be, and the `use` op they make.
// - Variations (R87): the fields a variant changes, by layer, with the names randomize locks.
// - Save To Library (R84): the request a form makes.
// - Thread-safety: pure, but for the callbacks it is given.

#pragma once

#include "vfx/VfxLibrary.h"
#include "vfx/VfxOps.h"

#include "vfx/VfxDocument.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    // ---- R83 hover preview

    class VfxHoverPreview {
    public:
        using ShowFn = std::function<void(const vfx::VfxDocument& copy)>;
        using RestoreFn = std::function<void()>;

        // Hovering `key`: the result of `ops` on a copy of `committed` goes to `show`, once per key
        // and committed text (a repeat call shows nothing new). A refused op shows nothing (the
        // previous hover, if any, is restored first) and fills `error`. False when nothing is shown.
        bool hover(const std::string& key, const vfx::VfxDocument& committed, const vfx::Json& ops, const VfxOpContext& context,
                   const ShowFn& show, const RestoreFn& restore, std::string& error);
        // the hover ends: `restore` once, when a copy was showing
        void end(const RestoreFn& restore);

        bool active() const { return showing; }
        const std::string& key() const { return hovered; }
        // the copy the stage shows
        const vfx::VfxDocument& shown() const { return preview; }

    private:
        std::string hovered;
        std::string baseText;       // the committed document's text the copy was made from
        vfx::VfxDocument preview;
        bool showing = false;
    };

    enum class VfxApplyOutcome : uint8_t { Committed, Unchanged, Refused };
    // a commit of the editor document: the next document as one named undo step; false with `error`
    using VfxCommitFn = std::function<bool(const vfx::VfxDocument& next, const std::string& stepName, std::string& error)>;
    // A click: `ops` on a copy of `committed`, committed once through `commit` when they change it
    // (Unchanged: no commit; Refused: no commit, `error` says why). `result`: the ops' result.
    VfxApplyOutcome vfxApplyLibraryOps(const vfx::VfxDocument& committed, const vfx::Json& ops, const VfxOpContext& context,
                                       const std::string& stepName, const VfxCommitFn& commit, std::string& error, VfxOpResult* result = nullptr);

    // ---- R81, R82 Add To Effect

    struct VfxKitSlots {
        std::string marker;     // the effect's marker the source's anchor lands on ("": the playhead)
        std::string path;       // the effect's path its path slot follows ("": its own path)
        std::string role;       // the effect's role its colour role takes ("": its own role)
        float scale = 1.0f;     // above 0
    };
    // the slots filled from the selection (its primary layer's marker, the active path, the primary
    // layer's gradient or colour role) when the effect has them
    VfxKitSlots vfxKitSlotsFromSelection(const vfx::VfxDocument& doc, const std::vector<std::string>& selectedLayers, const std::string& activePath);
    // the `use` op of a Starter or Kit with these slots (`at` the marker, else `playhead` seconds)
    vfx::Json vfxUseOp(const VfxLibraryEntry& entry, const VfxKitSlots& slots, double playhead);

    // ---- R87 Variations

    struct VfxVariationField {
        std::string lock;       // the name randomize locks: "<layer id>.<field key>"
        std::string label;      // "Width"
    };
    struct VfxVariationGroup {
        std::string layer;      // id
        std::string name;
        std::vector<VfxVariationField> fields;
    };
    // the fields a variant changes, per layer in draw order: those whose variation is not 0 (and
    // whose value is not 0: a zero stays zero), an inline emitter's varied values, and seeds
    std::vector<VfxVariationGroup> vfxVariationFields(const vfx::VfxDocument& doc);
    // the op that adopts the variant of `seed` (one undo step through vfxApplyLibraryOps)
    vfx::Json vfxRandomizeOp(uint32_t seed, float amount, const std::vector<std::string>& locked);

    // ---- R84 Save To Library

    struct VfxSaveForm {
        VfxLibraryKind kind = VfxLibraryKind::Starter;     // Starter, Kit or LayerPreset
        VfxLibraryScope scope = VfxLibraryScope::Project;  // Project or User
        std::string name;                                  // English
        std::string nameJa;
        std::string slug;                                  // "": from the name
        std::string tags;                                  // comma-separated
        bool overwrite = false;
    };
    // "Fire Burst 2" -> "fire_burst_2" ([a-z0-9_], at most 64; "" when nothing is left)
    std::string vfxLibrarySlug(const std::string& name);
    // "fire, Impact ,,big" -> {"fire", "impact", "big"} (trimmed, lower case, no repeats)
    std::vector<std::string> vfxSplitTags(const std::string& text);
    // the request the form makes; a Kit or Layer Preset takes the selected layers (draw order kept)
    VfxLibrarySaveRequest vfxSaveRequest(const VfxSaveForm& form, const std::vector<std::string>& selectedLayers);

}
