// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The bar timeline widget (docs/specs/VFX-visual-effects.md R64-R67, D13): a ruler in seconds, a
// markers lane with draggable flags, and one row per host item (eye, solo, colour chip, name, a bar
// with resize edges, a thin tail and a marker link glyph), with the playhead, the loop range, a
// marquee and the snap guide over them. It edits the host's Model in place during a gesture and
// reports every change as timelinebars::Edits with the FieldEdit phases, so the host makes one undo
// step per gesture; it keeps nothing of the document between frames, only the view and the gesture
// in flight. Keys are the host's catalogue commands, run through request(): the widget reads no key
// but Esc during its own drag. The edits are timelinebars' (TimelineBarsOps.h).

#include "widget/TimelineBarsOps.h"

#include "imgui.h"

#include <string>
#include <vector>

namespace jasperengine::editor::ui {

    // what a frame of the timeline did
    struct TimelineBarsResult {
        std::vector<timelinebars::Edit> edits;  // in order; apply them to the document
        bool selectionChanged = false;          // the rows' `selected` changed: read them back
        bool playheadChanged = false;           // Model::playhead moved (scrub, step, Home, End, a click)
        bool scrubbing = false;                 // the playhead is held on the ruler
        std::string eyeToggled;                 // the row whose eye was clicked (Row::visible is flipped)
        std::string soloToggled;                // the row whose solo was clicked (Row::solo is flipped)
        std::string contextRow;                 // right-clicked: the host opens its menu for it now
        bool hovered = false;
    };

    class TimelineBars {
    public:
        // what the host's catalogue commands ask of it
        enum class Command : uint8_t { DeleteSelection, SelectAll, StepBack, StepForward, Home, End, ZoomToFit, AddMarker };

        // the whole widget in `size` (0: the rest of the region on that axis)
        TimelineBarsResult draw(const char* id, timelinebars::Model& model, ImVec2 size);
        // whether the command has something to act on now (never during a drag or a rename)
        bool canRun(Command command, const timelinebars::Model& model) const;
        // runs in the next draw
        void request(Command command) { requested.push_back(command); }
        // a drag or a rename is in flight
        bool busy() const;

        const timelinebars::View& getView() const { return view; }
        // the view's left time and pixels per second (per-user view state the host saves)
        void setView(float t0, float scale);
        float getScrollY() const { return scrollY; }
        void setScrollY(float y) { scrollY = y; }
        // the header column's width before the UI scale (default 180)
        void setHeaderWidth(float width) { headerWidth = width; }
        // the marker the last click selected ("" none): Delete removes it before any row
        const std::string& selectedMarker() const { return markerSelection; }
        // UIProbe names: "<name>.ruler", "<name>.row.<id>", "<name>.bar.<id>", "<name>.marker.<id>" (default: the draw id)
        void setProbeName(const std::string& name) { probe = name; }

    private:
        enum class Drag : uint8_t { None, Bars, Marker, Reorder, Marquee, Scrub, Pan };
        enum class RenameTarget : uint8_t { None, Row, Marker };

        timelinebars::View view;
        bool framed = false;
        float scrollY = 0.0f;
        float headerWidth = 180.0f;
        timelinebars::Gesture gesture;
        Drag drag = Drag::None;
        ImVec2 dragStart;
        bool dragMoved = false;
        // a press on a selected bar or name without modifiers: on release without a move, it alone
        int clickRow = -1;
        std::vector<bool> marqueeBefore;
        timelinebars::MarqueeMode marqueeMode = timelinebars::MarqueeMode::Replace;
        int marqueeRow = -1;
        int reorderGap = -1;
        int anchor = -1;
        std::string markerSelection;
        uint32_t nextGesture = 1;
        std::vector<Command> requested;

        RenameTarget renameTarget = RenameTarget::None;
        std::string renameId;
        char renameBuffer[256] = {};
        bool renameOpening = false;
        ImVec2 renamePos;
        float renameWidth = 0.0f;

        float menuTime = 0.0f;
        std::string menuMarker;
        std::string probe;

        void runCommand(Command command, timelinebars::Model& model, TimelineBarsResult& result);
        void startRename(RenameTarget target, const std::string& id, const std::string& name, ImVec2 pos, float width);
        void finishRename(timelinebars::Model& model, TimelineBarsResult& result);
        void deleteMarker(timelinebars::Model& model, const std::string& id, TimelineBarsResult& result);
        void drawRename(timelinebars::Model& model, TimelineBarsResult& result);
        void drawMenus(timelinebars::Model& model, TimelineBarsResult& result);
    };

}
