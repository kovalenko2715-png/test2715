// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "DebugOverlay.h"

// The overlay is an HTML UI document: a build without the module has none (docs/specs/S34-player-size.md,
// and editor/players/ModuleUsage keeps the module for a project that ships the overlay)
#if JASPERENGINE_HTMLUI

#include "DebugOverlayResources.h"
#include "DebugStats.h"

#include "Engine.h"
#include "Input.h"
#include "Log.h"
#include "log/LogSinks.h"
#include "Scene.h"
#include "Screen.h"
#include "System.h"
#include "component/Transform.h"
#include "component/UIDocumentComponent.h"
#include "input/InputControlNames.h"
#include "io/FileUtils.h"
#include "manager/SceneManager.h"
#include "math/Rect.h"
#include "script/LuaBinding.h"
#include "subsystem/UIDocumentSystem.h"
#include "util/CanvasScaler.h"

#include "lua.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>

using namespace jasperengine;

namespace {

    using Stats = DebugOverlaySettings::Stats;

    constexpr double holdSeconds = 0.75;        // three fingers held this long toggle the console
    constexpr double tapSeconds = 0.5;          // four fingers down and up within it toggle it
    constexpr double textInterval = 0.25;       // stats text, 4 Hz
    constexpr double graphInterval = 0.1;       // the frame-time graph, 10 Hz
    constexpr size_t graphBars = 120;
    constexpr float graphHeight = 40.0f;        // px of the graph (overlay px), 50 ms at the top
    constexpr float graphMaxMs = 50.0f;
    constexpr size_t rowTextLimit = 300;        // characters of a message's first line in its row
    constexpr float remPx = 13.0f;              // overlay px of 1rem (the sheet's lengths are in rem)
    constexpr size_t windowMargin = 8;          // rows made above and below those in view
    constexpr double rowsInterval = 0.1;        // a burst of lines updates the list at 10 Hz
    constexpr uint64_t burstLines = 20;         // more lines than this waiting is a burst
    constexpr double searchDelay = 0.15;        // the search applies once typing pauses

    constexpr size_t historyLines = 32;         // command lines Up/Down walk
    constexpr double doubleTabSeconds = 1.0;    // a second Tab within this lists the candidates
    constexpr size_t chipCount = 8;             // suggestion chips under the field (touch devices)
    constexpr double sliderInterval = 0.25;     // a dragged variable slider applies at 4 Hz

    const Rml::EventId capturedEvents[] = {Rml::EventId::Change, Rml::EventId::Scroll, Rml::EventId::Mousedown,
                                           Rml::EventId::Dragstart, Rml::EventId::Drag, Rml::EventId::Dragend,
                                           Rml::EventId::Keydown};

    // one row of the console list: a line of the log, or (collapsed) every buffered line with
    // its text. Every row the filters let through is kept; those in view have an element.
    struct Row {
        uint64_t id = 0;            // the (first) line's id
        uint64_t lastId = 0;        // the newest line it stands for
        LogLevel level = LogLevel::Info;
        std::string message;
        std::string stackTrace;
        double time = 0.0;
        size_t count = 1;
        // collapsed: the buffered lines it stands for (id, time), oldest first; they leave with
        // the buffer (null when not collapsed: one line a row)
        std::unique_ptr<std::deque<std::pair<uint64_t, double>>> lines;
        bool expanded = false;
        float height = 0.0f;        // expanded: its measured height (layout px)
        uint64_t serial = 0;        // unique: the window keeps the element of a row it still shows
        bool dirty = false;         // its text changed (count, time): its element is made again
    };
    using RowPtr = std::unique_ptr<Row>;

    class OverlayListener : public Rml::EventListener {
    public:
        void ProcessEvent(Rml::Event& event) override;
    };

    // Screen's safe area (feature safe-area): the insets of the canvas, extras (a banner ad)
    // included; the overlay's document is laid out in canvas px, so they apply as they are
    void screenSafeAreaInsets(float& left, float& top, float& right, float& bottom){
        const EdgeInsets insets = Screen::getSafeAreaInsets();
        left = insets.left;
        top = insets.top;
        right = insets.right;
        bottom = insets.bottom;
    }

    struct OverlayState {
        DebugOverlaySettings settings;
        bool enabled = false;
        bool consoleVisible = false;
        Stats statsMode = Stats::Off;
        bool warnedDisabled = false;
        // the document could not load: the overlay turned itself off
        bool loadFailed = false;
        int toggleKey = D_KEY_UNKNOWN;
        int statsKey = D_KEY_UNKNOWN;

        // the overlay Scene and its document
        std::unique_ptr<Scene> scene;
        Entity entity = NULL_ENTITY;
        Rml::ElementDocument* document = nullptr;
        OverlayListener listener;
        std::vector<Rml::Element*> bars;
        std::vector<std::pair<std::string, Rml::Element*>> statValues;

        // the console's view
        bool showInfo = true, showWarn = true, showError = true;
        bool collapse = false;
        bool fullHeight = false;
        std::string search;             // lower case
        std::string pendingSearch;      // typed, applied searchDelay after the last keystroke
        double searchAt = -1.0;
        // the rows, oldest first (owned: a Row stays where it is while the list changes)
        std::deque<RowPtr> rows;
        size_t expandedRows = 0;        // rows expanded (their heights are their own)
        // collapsed: the row of each text, and the row of each buffered line in id order (the
        // lines that leave the buffer find their rows at the front)
        std::unordered_map<std::string, Row*> collapsedRows;
        std::deque<std::pair<uint64_t, Row*>> collapsedLines;
        // the list's scroll moves up by this (rows above the view went or got shorter) while
        // the list does not follow the newest line, so the rows in view stay
        double scrollShift = 0.0;
        // the scroll the overlay set last: another one is the reader's (scroll events come with
        // the next layout, after the rows of this frame)
        float appliedScrollTop = -1.0f;
        size_t firstVisible = 0;        // the first row in view at the last window
        uint64_t lastSeenId = 0;        // the newest line the list has looked at
        uint64_t trimmedBefore = 0;     // the oldest buffered line the rows were trimmed to
        double nextRowsUpdate = 0.0;
        // the window: rows [windowFrom, windowTo) have the elements shownElements (in order)
        std::vector<Rml::Element*> shownElements;
        std::vector<uint64_t> shownSerials;
        uint64_t nextSerial = 1;
        size_t windowFrom = 0, windowTo = 0;
        bool windowDirty = true;
        float rowHeight = 0.0f;             // a row's measured height (layout px), 0 until then
        float estimatedRowHeight = 24.0f;   // from the font size until measured
        std::string appliedTopSpacer, appliedBottomSpacer;
        bool rebuild = true;
        bool stickToBottom = true;
        bool scrollToBottom = false;
        size_t warnAtOpen = 0, errorAtOpen = 0;
        size_t errorsAtEnable = 0;
        bool openedOnError = false;

        // the clock of the overlay (unscaled, runs while the game is held)
        double clock = 0.0;
        double nextText = 0.0, nextGraph = 0.0;
        bool layoutChanged = true;

        // gestures
        struct TouchPoint { float x, y; };
        std::map<int, TouchPoint> touches;
        std::map<int, TouchPoint> touchStarts;
        double holdStart = -1.0;
        bool holdFired = false;
        bool tapArmed = false;
        double tapStart = 0.0;

        // the command field (session only): the lines run, oldest first; the one Up/Down shows
        // (history.size(): the line being typed, kept in historyDraft); the last Tab
        std::vector<std::string> history;
        size_t historyAt = 0;
        std::string historyDraft;
        double lastTab = -10.0;
        // the suggestion chips shown, and the part of the line a tapped one replaces
        std::vector<std::string> chips;
        size_t chipsStart = 0, chipsEnd = 0;
        // the command bar shows for this state of console::commandsEnabled (-1: a new document)
        int commandBarShown = -1;

        // the Variables tab (docs/specs/console-variables-and-remote-console.md R12): the variables
        // of its rows in row order (a control's id ends with the row's index), the registry
        // counters the rows were made and filled at, the filter (lower case)
        bool variablesTab = false;
        std::vector<std::string> varNames;
        uint64_t varsGeneration = 0, varsValueGeneration = 0;
        bool varsDirty = true;
        int varsCommands = -1;          // the rows show for this state of console::commandsEnabled
        std::string varsFilter;
        // what each row shows ("*" when off its default, then the value): a row is filled only
        // when this differs; the last refused edit's reason (shown in the tab)
        std::vector<std::string> varShown;
        std::string varsMessage;
        // the overlay sets a control's value: the change event that follows is its own
        bool settingVars = false;
        // a slider being dragged: its row and value, applied at sliderInterval
        int pendingVar = -1;
        std::string pendingValue;
        double pendingAt = 0.0;

        // the popup's place (fraction of the height) and its drag
        float popupTop = 0.45f;
        bool popupDragging = false;
        float popupDragStartY = 0.0f;
        float popupDragStartTop = 0.0f;
        bool popupDragged = false;
        float appliedPopupTop = -1.0f;

        DebugOverlay::InsetsFunction safeArea = &screenSafeAreaInsets;
        std::string appliedInsets;
    };

    OverlayState& state(){
        static OverlayState* instance = new OverlayState();
        return *instance;
    }

    // ---- small helpers

    std::string lower(std::string text){
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // S09's levels (log/LogCategory.h); Fatal counts and filters with the errors
    const char* levelName(LogLevel level){
        switch (level){
            case LogLevel::Trace: return "TRACE";
            case LogLevel::Debug: return "DEBUG";
            case LogLevel::Warn: return "WARN";
            case LogLevel::Error: return "ERROR";
            case LogLevel::Fatal: return "FATAL";
            default: return "INFO";
        }
    }

    const char* levelClass(LogLevel level){
        switch (level){
            case LogLevel::Trace: return "lvl-trace";
            case LogLevel::Debug: return "lvl-debug";
            case LogLevel::Warn: return "lvl-warn";
            case LogLevel::Error:
            case LogLevel::Fatal: return "lvl-error";
            default: return "lvl-info";
        }
    }

    size_t errorCount(){
        return Log::getCount(LogLevel::Error) + Log::getCount(LogLevel::Fatal);
    }

    // a line's text as the console lists it: the category first where S09's text output names
    // it (logShowsCategory: not engine, editor, lua or build), "[render] draws dropped"
    std::string shownMessage(const LogEntry& entry){
        if (entry.category && logShowsCategory(*entry.category))
            return std::string("[") + entry.category->name + "] " + entry.message;
        return entry.message;
    }

    // mm:ss.mmm since the app started
    std::string formatTime(double seconds){
        if (seconds < 0.0) seconds = 0.0;
        const long long millis = static_cast<long long>(seconds * 1000.0);
        char text[32];
        snprintf(text, sizeof(text), "%02lld:%02lld.%03lld", millis / 60000, (millis / 1000) % 60, millis % 1000);
        return text;
    }

    std::string countText(size_t count){
        return count > 999 ? std::string("999+") : std::to_string(count);
    }

    std::string formatBytes(uint64_t bytes){
        char text[32];
        if (bytes >= 1024ull * 1024ull * 1024ull)
            snprintf(text, sizeof(text), "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
        else if (bytes >= 1024ull * 1024ull)
            snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024.0));
        else
            snprintf(text, sizeof(text), "%.0f KB", bytes / 1024.0);
        return text;
    }

    std::string firstLine(const std::string& text){
        const size_t end = text.find('\n');
        std::string line = end == std::string::npos ? text : text.substr(0, end);
        if (line.size() > rowTextLimit){
            // not inside a UTF-8 sequence
            size_t cut = rowTextLimit;
            while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80)
                cut--;
            line = line.substr(0, cut) + "...";
        }
        return line;
    }

    // `[00:12.345] ERROR message` and the trace under it
    std::string rowText(const Row& row){
        std::string text = "[" + formatTime(row.time) + "] " + levelName(row.level) + " " + row.message;
        if (row.count > 1)
            text += " (x" + std::to_string(row.count) + ")";
        if (!row.stackTrace.empty())
            text += "\n" + row.stackTrace;
        return text;
    }

    std::string entryText(const LogEntry& entry){
        std::string text = "[" + formatTime(entry.time) + "] " + levelName(entry.level) + " " + shownMessage(entry);
        if (!entry.stackTrace.empty())
            text += "\n" + entry.stackTrace;
        return text;
    }

    Rml::Element* byId(const char* id){
        OverlayState& s = state();
        return s.document ? s.document->GetElementById(id) : nullptr;
    }

    // overlay px as the sheet's unit: the document scales with the root font size
    std::string rem(float overlayPx){
        char text[32];
        snprintf(text, sizeof(text), "%.4frem", overlayPx / remPx);
        return text;
    }

    void setHidden(Rml::Element* element, bool hidden){
        if (element)
            element->SetClass("hidden", hidden);
    }

    // replaces the element's content with a text node; nothing when it already shows the text
    // (a change dirties the layout: counts and stats are set every frame)
    void setText(Rml::Element* element, const std::string& text){
        if (!element || !state().document)
            return;
        if (element->GetNumChildren() == 1){
            if (auto* node = rmlui_dynamic_cast<Rml::ElementText*>(element->GetChild(0))){
                if (node->GetText() == text)
                    return;
            }
        }
        while (element->GetNumChildren() > 0)
            element->RemoveChild(element->GetChild(0));
        element->AppendChild(state().document->CreateTextNode(text));
    }

    void setText(const char* id, const std::string& text){
        setText(byId(id), text);
    }

    std::string inputValue(const char* id){
        Rml::Element* element = byId(id);
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(element))
            return control->GetValue();
        return std::string();
    }

    void setInputValue(const char* id, const std::string& value){
        Rml::Element* element = byId(id);
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(element))
            control->SetValue(value);
    }

    bool popupWanted(){
        const OverlayState& s = state();
        if (!s.enabled || s.consoleVisible)
            return false;
        switch (s.settings.popup){
            case DebugOverlaySettings::Popup::AllDevices: return true;
            case DebugOverlaySettings::Popup::TouchDevices: return System::hasInstance() && System::instance().isTouchDevice();
            default: return false;
        }
    }

    // something of the overlay shows
    bool anythingVisible(){
        const OverlayState& s = state();
        return s.enabled && (s.consoleVisible || s.statsMode != Stats::Off || popupWanted());
    }

    uint32_t levelMask(){
        const OverlayState& s = state();
        uint32_t mask = 0;
        if (s.showInfo) mask |= logLevelBit(LogLevel::Info) | logLevelBit(LogLevel::Trace) | logLevelBit(LogLevel::Debug);
        if (s.showWarn) mask |= logLevelBit(LogLevel::Warn);
        if (s.showError) mask |= logLevelBit(LogLevel::Error) | logLevelBit(LogLevel::Fatal);
        return mask;
    }

    bool matchesSearch(const LogEntry& entry){
        const std::string& search = state().search;
        if (search.empty())
            return true;
        return lower(shownMessage(entry)).find(search) != std::string::npos || lower(entry.stackTrace).find(search) != std::string::npos;
    }

    // ---- console rows

    // As few elements as can be: the level is the row's border (its class), the time a span,
    // the message's first line a text node, the count a span only past 1
    void fillRow(const Row& row, Rml::Element* element){
        OverlayState& s = state();
        while (element->GetNumChildren() > 0)
            element->RemoveChild(element->GetChild(0));
        element->SetClassNames(std::string("row ") + levelClass(row.level) + (row.expanded ? " expanded" : ""));
        Rml::Element* time = element->AppendChild(s.document->CreateElement("span"));
        time->SetClass("time", true);
        time->AppendChild(s.document->CreateTextNode(formatTime(row.time)));
        element->AppendChild(s.document->CreateTextNode(firstLine(row.message)));
        if (row.count > 1){
            Rml::Element* count = element->AppendChild(s.document->CreateElement("span"));
            count->SetClass("count", true);
            count->AppendChild(s.document->CreateTextNode(countText(row.count)));
        }
        if (row.expanded){
            Rml::Element* detail = element->AppendChild(s.document->CreateElement("div"));
            detail->SetClass("detail", true);
            detail->AppendChild(s.document->CreateTextNode(row.message));
            if (!row.stackTrace.empty()){
                Rml::Element* trace = detail->AppendChild(s.document->CreateElement("div"));
                trace->SetClass("trace", true);
                trace->AppendChild(s.document->CreateTextNode(row.stackTrace));
            }
        }
    }

    // ---- the list's window: every row the filters let through scrolls (spacers stand for the
    // rows out of view), only the rows in view and a margin have elements, so a rebuild or a
    // line added lays out a few dozen rows whatever the buffer size

    float standardRowHeight(){
        const OverlayState& s = state();
        return s.rowHeight > 0.0f ? s.rowHeight : s.estimatedRowHeight;
    }

    // a row's height in layout px: measured (an expanded one its own), estimated until then
    float rowHeight(const Row& row){
        if (row.expanded && row.height > 0.0f)
            return row.height;
        return standardRowHeight();
    }

    void setSpacer(const char* id, double height, std::string& applied){
        char text[32];
        snprintf(text, sizeof(text), "%.1fpx", std::max(0.0, height));
        if (applied == text)
            return;
        applied = text;
        if (Rml::Element* spacer = byId(id))
            spacer->SetProperty("height", text);
    }

    void clearWindow(){
        OverlayState& s = state();
        if (Rml::Element* box = byId("list-rows")){
            while (box->GetNumChildren() > 0)
                box->RemoveChild(box->GetChild(box->GetNumChildren() - 1));
        }
        s.shownElements.clear();
        s.shownSerials.clear();
        s.windowFrom = s.windowTo = 0;
        s.firstVisible = 0;
        s.windowDirty = true;
    }

    // the offset of row `index` from the top of the list's content (fast without expanded rows)
    double offsetOf(size_t index){
        const OverlayState& s = state();
        if (s.expandedRows == 0)
            return (double)index * standardRowHeight();
        double offset = 0.0;
        for (size_t i = 0; i < index && i < s.rows.size(); i++)
            offset += rowHeight(*s.rows[i]);
        return offset;
    }

    // the row at a content offset
    size_t rowAt(double offset){
        const OverlayState& s = state();
        const size_t count = s.rows.size();
        if (s.expandedRows == 0){
            const double height = standardRowHeight();
            return std::min(count, (size_t)std::max(0.0, std::floor(offset / height)));
        }
        size_t index = 0;
        double at = 0.0;
        while (index < count && at + rowHeight(*s.rows[index]) <= offset){
            at += rowHeight(*s.rows[index]);
            index++;
        }
        return index;
    }

    // The rows in view (the list's scroll, or its end when it follows the newest line) get their
    // elements, the spacers the height of the rest. Made anew when the range or the rows change.
    void syncWindow(){
        OverlayState& s = state();
        Rml::Element* list = byId("list");
        Rml::Element* box = byId("list-rows");
        if (!list || !box)
            return;
        const size_t count = s.rows.size();
        const double total = offsetOf(count);
        const double client = std::max<double>(list->GetClientHeight(), standardRowHeight());
        double viewTop = std::max(0.0, (double)list->GetScrollTop());
        if (s.scrollToBottom){
            viewTop = std::max(0.0, total - client);
        }else if (s.scrollShift != 0.0){
            // reading older lines: what is in view stays in view
            if (!s.stickToBottom){
                viewTop = std::max(0.0, viewTop - s.scrollShift);
                list->SetScrollTop((float)viewTop);
                s.appliedScrollTop = list->GetScrollTop();
            }
        }
        s.scrollShift = 0.0;

        const size_t first = rowAt(viewTop);
        const size_t from = first > windowMargin ? first - windowMargin : 0;
        size_t to = std::max(first, rowAt(viewTop + client) + 1);
        to = std::min(count, to + windowMargin);

        setSpacer("list-top", offsetOf(from), s.appliedTopSpacer);
        setSpacer("list-bottom", total - offsetOf(to), s.appliedBottomSpacer);
        s.firstVisible = first;
        if (!s.windowDirty && from == s.windowFrom && to == s.windowTo)
            return;
        // the elements of rows still shown and unchanged stay (a line added at the end makes one
        // element, not the window); the others go
        std::unordered_map<uint64_t, Rml::Element*> kept;
        for (size_t i = from; i < to; i++){
            if (!s.rows[i]->dirty)
                kept[s.rows[i]->serial] = nullptr;
        }
        for (size_t k = 0; k < s.shownElements.size(); k++){
            auto found = kept.find(s.shownSerials[k]);
            if (found != kept.end())
                found->second = s.shownElements[k];
            else
                box->RemoveChild(s.shownElements[k]);
        }
        // what is left is in row order: new elements go between
        std::vector<Rml::Element*> elements;
        std::vector<uint64_t> serials;
        int position = 0;
        for (size_t i = from; i < to; i++){
            Row& row = *s.rows[i];
            auto found = kept.find(row.serial);
            Rml::Element* element = found != kept.end() ? found->second : nullptr;
            if (!element){
                Rml::ElementPtr made = s.document->CreateElement("div");
                Rml::Element* next = position < box->GetNumChildren() ? box->GetChild(position) : nullptr;
                element = next ? box->InsertBefore(std::move(made), next) : box->AppendChild(std::move(made));
                element->SetAttribute("data-id", std::to_string(row.id));
                fillRow(row, element);
            }
            row.dirty = false;
            elements.push_back(element);
            serials.push_back(row.serial);
            position++;
        }
        s.shownElements = std::move(elements);
        s.shownSerials = std::move(serials);
        s.windowFrom = from;
        s.windowTo = to;
        s.windowDirty = false;
        list->SetAttribute("data-rows", std::to_string(count));
    }

    // after the layout: the heights the window used, measured (a change moves the spacers next;
    // one above the view moves the scroll by as much)
    void measureWindow(){
        OverlayState& s = state();
        for (size_t k = 0; k < s.shownElements.size() && s.windowFrom + k < s.rows.size(); k++){
            Row& row = *s.rows[s.windowFrom + k];
            const float height = s.shownElements[k]->GetOffsetHeight();
            if (height <= 0.0f)
                continue;
            const float before = rowHeight(row);
            if (row.expanded){
                if (std::fabs(row.height - height) > 0.5f){
                    row.height = height;
                    s.windowDirty = true;
                }
            }else if (std::fabs(s.rowHeight - height) > 0.5f){
                s.rowHeight = height;
                s.windowDirty = true;
            }
            if (s.windowFrom + k < s.firstVisible)
                s.scrollShift += before - rowHeight(row);
        }
    }

    void clearRows(){
        OverlayState& s = state();
        clearWindow();
        s.rows.clear();
        s.expandedRows = 0;
        s.collapsedRows.clear();
        s.collapsedLines.clear();
    }

    std::string collapseKey(LogLevel level, const std::string& message, const std::string& stackTrace){
        std::string key;
        key.reserve(message.size() + stackTrace.size() + 2);
        key += static_cast<char>('0' + static_cast<int>(level));
        key += message;
        key += '\0';
        key += stackTrace;
        return key;
    }

    // a line into the rows; true when it is listed (the window is made again)
    bool addEntry(const LogEntry& entry){
        OverlayState& s = state();
        if (!(levelMask() & logLevelBit(entry.level)) || !matchesSearch(entry))
            return false;
        std::string key;
        if (s.collapse){
            key = collapseKey(entry.level, shownMessage(entry), entry.stackTrace);
            auto found = s.collapsedRows.find(key);
            if (found != s.collapsedRows.end()){
                Row& row = *found->second;
                row.lines->push_back({entry.id, entry.time});
                row.count = row.lines->size();
                row.lastId = entry.id;
                row.dirty = true;
                s.collapsedLines.push_back({entry.id, &row});
                return true;
            }
        }
        RowPtr row = std::make_unique<Row>();
        row->serial = s.nextSerial++;
        row->id = entry.id;
        row->lastId = entry.id;
        row->level = entry.level;
        row->message = shownMessage(entry);
        row->stackTrace = entry.stackTrace;
        row->time = entry.time;
        Row* added = row.get();
        s.rows.push_back(std::move(row));
        if (s.collapse){
            added->lines = std::make_unique<std::deque<std::pair<uint64_t, double>>>();
            added->lines->push_back({entry.id, entry.time});
            s.collapsedRows[std::move(key)] = added;
            s.collapsedLines.push_back({entry.id, added});
        }
        return true;
    }

    // a row out of the list: the scroll keeps the rows in view when it was above them
    void eraseRow(size_t index){
        OverlayState& s = state();
        const Row& row = *s.rows[index];
        if (index < s.firstVisible){
            s.scrollShift += rowHeight(row);
            s.firstVisible--;
        }
        if (row.expanded && s.expandedRows > 0)
            s.expandedRows--;
        s.rows.erase(s.rows.begin() + (std::ptrdiff_t)index);
    }

    // Lines that left the buffer (trimmed, Log.clear) leave the rows: a row goes with its last
    // line, a collapsed row's count drops with each. True when a row went or changed. The cost
    // is that of the lines that left (they are at the front, in order).
    bool trimRows(uint64_t firstBuffered){
        OverlayState& s = state();
        if (firstBuffered <= s.trimmedBefore)
            return false;
        s.trimmedBefore = firstBuffered;
        bool changed = false;
        if (!s.collapse){
            // one line a row, in order
            while (!s.rows.empty() && s.rows.front()->lastId < firstBuffered){
                eraseRow(0);
                changed = true;
            }
            return changed;
        }
        while (!s.collapsedLines.empty() && s.collapsedLines.front().first < firstBuffered){
            Row* row = s.collapsedLines.front().second;
            s.collapsedLines.pop_front();
            changed = true;
            // its oldest line (a row's lines are in id order, as the log's)
            if (!row->lines->empty())
                row->lines->pop_front();
            if (!row->lines->empty()){
                row->count = row->lines->size();
                row->id = row->lines->front().first;
                row->time = row->lines->front().second;
                row->dirty = true;
                continue;
            }
            s.collapsedRows.erase(collapseKey(row->level, row->message, row->stackTrace));
            // the oldest rows are at the front: found there at once, as a rule
            for (size_t i = 0; i < s.rows.size(); i++){
                if (s.rows[i].get() == row){
                    eraseRow(i);
                    break;
                }
            }
        }
        return changed;
    }

    bool listAtBottom(Rml::Element* list){
        return list->GetScrollTop() + list->GetClientHeight() >= list->GetScrollHeight() - 4.0f;
    }

    void updateRows(){
        OverlayState& s = state();
        Rml::Element* list = byId("list");
        if (!list)
            return;
        // scrolled since: follows the newest line only at the bottom
        if (s.appliedScrollTop >= 0.0f && std::fabs(list->GetScrollTop() - s.appliedScrollTop) > 1.0f){
            s.stickToBottom = listAtBottom(list);
            s.appliedScrollTop = list->GetScrollTop();
        }

        if (s.rebuild){
            const uint64_t firstBuffered = Log::getFirstBufferedId();
            std::set<uint64_t> expanded;
            for (const RowPtr& row : s.rows){
                if (row->expanded) expanded.insert(row->id);
            }
            clearRows();
            const std::vector<LogEntry> entries = Log::getEntries();
            for (const LogEntry& entry : entries)
                addEntry(entry);
            if (!expanded.empty()){
                for (RowPtr& row : s.rows){
                    row->expanded = expanded.count(row->id) > 0;
                    if (row->expanded) s.expandedRows++;
                }
            }
            // a line another thread logs meanwhile comes with the next update
            s.lastSeenId = entries.empty() ? firstBuffered - 1 : entries.back().id;
            s.trimmedBefore = firstBuffered;
            s.rebuild = false;
            s.scrollShift = 0.0;
            s.scrollToBottom = s.stickToBottom;
            s.nextRowsUpdate = s.clock + rowsInterval;
        }else{
            // a burst of lines: the list follows at 10 Hz, not every frame
            if (Log::getLastId() - s.lastSeenId > burstLines && s.clock < s.nextRowsUpdate)
                return;
            const bool atBottom = listAtBottom(list);
            bool changed = trimRows(Log::getFirstBufferedId());
            const std::vector<LogEntry> added = Log::getEntries(0, LOG_LEVELS_ALL, s.lastSeenId);
            for (const LogEntry& entry : added)
                changed = addEntry(entry) || changed;
            if (changed)
                s.windowDirty = true;
            if (!added.empty()){
                s.lastSeenId = added.back().id;
                s.nextRowsUpdate = s.clock + rowsInterval;
                if (atBottom || s.stickToBottom)
                    s.scrollToBottom = true;
            }
        }
        setHidden(byId("empty"), !s.rows.empty());
    }

    // ---- the static parts of the document

    void buildDocument(){
        OverlayState& s = state();
        s.bars.clear();
        s.statValues.clear();
        if (Rml::Element* bars = byId("graph-bars")){
            for (size_t i = 0; i < graphBars; i++){
                Rml::Element* bar = bars->AppendChild(s.document->CreateElement("div"));
                bar->SetClass("bar", true);
                bar->SetProperty("left", rem(i * 2.0f));
                bar->SetProperty("height", "0rem");
                s.bars.push_back(bar);
            }
        }
        // the 16.7 ms (60 FPS) and 33.3 ms (30 FPS) lines
        if (Rml::Element* graph = byId("graph")){
            for (int i = 0; i < graph->GetNumChildren(); i++){
                Rml::Element* child = graph->GetChild(i);
                if (child->IsClassSet("l60"))
                    child->SetProperty("bottom", rem(std::round(16.7f / graphMaxMs * graphHeight)));
                else if (child->IsClassSet("l30"))
                    child->SetProperty("bottom", rem(std::round(33.3f / graphMaxMs * graphHeight)));
            }
        }
        if (Rml::Element* table = byId("stats-table")){
            static const char* const names[] = {"Frame ms", "1% low", "Draw calls", "SetPass calls", "Instances", "Triangles", "Memory", "Lua",
                                                "Audio", "Bodies 2D/3D", "Entities", "Scenes", "Coroutines", "HTML UI"};
            for (const char* name : names){
                Rml::Element* row = table->AppendChild(s.document->CreateElement("div"));
                row->SetClass("stat-row", true);
                Rml::Element* label = row->AppendChild(s.document->CreateElement("span"));
                label->SetClass("stat-name", true);
                label->AppendChild(s.document->CreateTextNode(name));
                Rml::Element* value = row->AppendChild(s.document->CreateElement("span"));
                value->SetClass("stat-value", true);
                value->AppendChild(s.document->CreateTextNode("-"));
                s.statValues.push_back({name, value});
            }
        }
        // clicks bubble up to the document; the others are caught on their way down (scroll
        // does not bubble)
        s.document->AddEventListener(Rml::EventId::Click, &s.listener);
        for (Rml::EventId id : capturedEvents)
            s.document->AddEventListener(id, &s.listener, true);
        s.rebuild = true;
        s.commandBarShown = -1;
        s.varsDirty = true;
        s.varsCommands = -1;
        s.varNames.clear();
        s.pendingVar = -1;
        s.layoutChanged = true;
        s.nextText = 0.0;
        s.nextGraph = 0.0;
    }

    void setStatValue(const char* name, const std::string& text){
        for (auto& [label, element] : state().statValues){
            if (label == name){
                setText(element, text);
                return;
            }
        }
    }

    void updateStatsText(){
        OverlayState& s = state();
        const DebugStatsSnapshot stats = DebugStats::sample();
        char line[64];
        snprintf(line, sizeof(line), "%.0f FPS  %.1f ms", stats.fps, stats.frameMsAvg);
        if (Rml::Element* element = byId("stats-line")){
            setText(element, line);
            element->SetClass("slow", stats.frameMsAvg > 17.5f && stats.frameMsAvg <= 34.0f);
            element->SetClass("very-slow", stats.frameMsAvg > 34.0f);
        }
        if (s.statsMode != Stats::Full)
            return;
        char text[96];
        snprintf(text, sizeof(text), "%.1f  (%.1f - %.1f)", stats.frameMsAvg, stats.frameMsMin, stats.frameMsMax);
        setStatValue("Frame ms", text);
        snprintf(text, sizeof(text), "%.1f ms", stats.frameMs1PercentLow);
        setStatValue("1% low", text);
        setStatValue("Draw calls", std::to_string(stats.drawCalls));
        setStatValue("SetPass calls", std::to_string(stats.setPassCalls));
        setStatValue("Instances", std::to_string(stats.instances));
        setStatValue("Triangles", std::to_string(stats.triangles));
        setStatValue("Memory", stats.processMemoryBytes ? formatBytes(stats.processMemoryBytes) : std::string("-"));
        setStatValue("Lua", formatBytes(stats.luaMemoryBytes));
        setStatValue("Audio", std::to_string(stats.audioVoices) + " / " + std::to_string(stats.audioVoicesMax) + " voices" +
                              (stats.audioVoiceTails ? ", " + std::to_string(stats.audioVoiceTails) + " tails" : std::string()));
        setStatValue("Bodies 2D/3D", std::to_string(stats.bodies2D) + " / " + std::to_string(stats.bodies3D));
        setStatValue("Entities", std::to_string(stats.entities));
        setStatValue("Scenes", std::to_string(stats.scenes));
        setStatValue("Coroutines", std::to_string(stats.coroutines) + " (" + std::to_string(stats.timers) + " timers)");
        setStatValue("HTML UI", std::to_string(stats.htmlUiDrawCalls) + " draws");
    }

    void updateGraph(){
        OverlayState& s = state();
        const std::vector<float> history = DebugStats::frameHistory();
        const size_t count = std::min(history.size(), graphBars);
        for (size_t i = 0; i < s.bars.size(); i++){
            // the newest frame at the right
            const size_t fromEnd = s.bars.size() - 1 - i;
            float ms = 0.0f;
            if (fromEnd < count)
                ms = history[history.size() - 1 - fromEnd];
            const float height = std::min(ms, graphMaxMs) / graphMaxMs * graphHeight;
            s.bars[i]->SetProperty("height", rem(std::ceil(height)));
            s.bars[i]->SetClass("slow", ms > 17.5f && ms <= 34.0f);
            s.bars[i]->SetClass("very-slow", ms > 34.0f);
        }
    }

    void updateCounts(){
        setText("count-info", countText(Log::getCount(LogLevel::Info) + Log::getCount(LogLevel::Trace) + Log::getCount(LogLevel::Debug)));
        setText("count-warn", countText(Log::getCount(LogLevel::Warn)));
        setText("count-error", countText(errorCount()));
    }

    void updatePopup(){
        OverlayState& s = state();
        const size_t warnings = Log::getCount(LogLevel::Warn);
        const size_t errors = errorCount();
        // a clear since the last open
        if (warnings < s.warnAtOpen) s.warnAtOpen = 0;
        if (errors < s.errorAtOpen) s.errorAtOpen = 0;
        setText("popup-warn", countText(warnings - s.warnAtOpen));
        setText("popup-error", countText(errors - s.errorAtOpen));
        if (s.popupTop != s.appliedPopupTop){
            if (Rml::Element* popup = byId("popup")){
                char top[32];
                snprintf(top, sizeof(top), "%.1f%%", s.popupTop * 100.0f);
                popup->SetProperty("top", top);
                s.appliedPopupTop = s.popupTop;
            }
        }
    }

    // the classes and inline styles that follow the state
    void applyLayout(){
        OverlayState& s = state();
        setHidden(byId("console"), !s.consoleVisible);
        setHidden(byId("popup"), !popupWanted());
        setHidden(byId("stats"), s.statsMode == Stats::Off);
        setHidden(byId("stats-table"), s.statsMode != Stats::Full);
        if (Rml::Element* stats = byId("stats")){
            using Corner = DebugOverlaySettings::Corner;
            const Corner corner = s.settings.statsCorner;
            stats->SetClass("corner-tl", corner == Corner::TopLeft);
            stats->SetClass("corner-tr", corner == Corner::TopRight);
            stats->SetClass("corner-bl", corner == Corner::BottomLeft);
            stats->SetClass("corner-br", corner == Corner::BottomRight);
            // the console covers the top half: the stats move under it (`top` is a share of the
            // height; a margin's would be of the width)
            if (s.consoleVisible && !s.fullHeight && (corner == Corner::TopLeft || corner == Corner::TopRight))
                stats->SetProperty("top", "50%");
            else
                stats->RemoveProperty("top");
            stats->SetProperty("margin-top", s.consoleVisible && !s.fullHeight && (corner == Corner::TopLeft || corner == Corner::TopRight)
                                              ? rem(4.0f) : std::string("0px"));
        }
        if (Rml::Element* console = byId("console")){
            console->SetClass("full", s.fullHeight);
            console->SetClass("half", !s.fullHeight);
        }
        setText("size", s.fullHeight ? "Half" : "Full");
        if (Rml::Element* button = byId("filter-info")) button->SetClass("on", s.showInfo);
        if (Rml::Element* button = byId("filter-warn")) button->SetClass("on", s.showWarn);
        if (Rml::Element* button = byId("filter-error")) button->SetClass("on", s.showError);
        if (Rml::Element* button = byId("collapse")) button->SetClass("on", s.collapse);
        // the tabs: the console's parts or the variables
        const bool variables = s.variablesTab;
        if (Rml::Element* tab = byId("tab-console")) tab->SetClass("on", !variables);
        if (Rml::Element* tab = byId("tab-variables")) tab->SetClass("on", variables);
        for (const char* id : {"toolbar", "searchbar", "list-box"})
            setHidden(byId(id), variables);
        if (variables){
            setHidden(byId("empty"), true);
            setHidden(byId("commandbar"), true);
            setHidden(byId("chips"), true);
        }
        setHidden(byId("vars"), !variables);
        s.layoutChanged = false;
    }

    // The document is laid out in the canvas (the context of the overlay's Scene is the canvas)
    // with every length in rem: the root font size makes 1 overlay px `scale` view pixels, so
    // the overlay looks the same whatever the canvas setting. The body's edges keep clear of
    // the safe area (feature safe-area), in canvas px. Set only when something changed (a
    // property set dirties the layout).
    void applyScale(float scale){
        OverlayState& s = state();
        float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
        if (s.safeArea)
            s.safeArea(left, top, right, bottom);
        const Rect view = Engine::getViewRect();
        const float canvasPerView = view.getWidth() > 0.0f ? (float)Engine::getCanvasWidth() / view.getWidth() : 1.0f;
        char fontSize[32];
        snprintf(fontSize, sizeof(fontSize), "%.3fpx", remPx * scale * canvasPerView);
        auto px = [](float v){ return std::to_string((int)std::round(std::max(0.0f, v))) + "px"; };
        const std::string applied = std::string(fontSize) + " " + px(left) + " " + px(top) + " " + px(right) + " " + px(bottom);
        if (applied == s.appliedInsets)
            return;
        s.appliedInsets = applied;
        // a row: its line (1.3077rem), padding (0.4615rem) and border (0.0769rem)
        s.estimatedRowHeight = remPx * scale * canvasPerView * 1.8461f;
        s.rowHeight = 0.0f;
        // expanded rows out of view too: measured again when shown
        for (RowPtr& row : s.rows)
            row->height = 0.0f;
        s.windowDirty = true;
        if (Rml::Element* body = byId("overlay-body")){
            body->SetProperty("font-size", fontSize);
            body->SetProperty("left", px(left));
            body->SetProperty("top", px(top));
            body->SetProperty("right", px(right));
            body->SetProperty("bottom", px(bottom));
        }
    }

    // View pixels per overlay px: text of 13 overlay px stays legible on any screen. Desktop:
    // the shorter side of the view / 720. Touch: 1/160 inch (Android's dp) from the screen's
    // DPI, at most the shorter side / 400 (also when the DPI is unknown or implausible), so a
    // tablet's larger screen shows more, not larger. The Web's DPI is devicePixelRatio * 96
    // (CSS px, not physical): 1.2 CSS px there.
    float overlayScale(){
        const Rect view = Engine::getViewRect();
        const float shorter = std::min(view.getWidth(), view.getHeight());
        const bool touch = System::hasInstance() && System::instance().isTouchDevice();
        if (!touch)
            return std::max(1.0f, shorter / 720.0f);
        const float bySize = shorter / 400.0f;
        const float dpi = Screen::getDpi();
        if (!(dpi >= 50.0f && dpi <= 1200.0f))
            return std::max(1.0f, bySize);
#if defined(__EMSCRIPTEN__)
        const float byDpi = dpi / 80.0f;
#else
        const float byDpi = dpi / 160.0f;
#endif
        return std::max(1.0f, std::min(byDpi, bySize));
    }

    // ---- the Scene

    void destroyScene(){
        OverlayState& s = state();
        if (s.document){
            s.document->RemoveEventListener(Rml::EventId::Click, &s.listener);
            for (Rml::EventId id : capturedEvents)
                s.document->RemoveEventListener(id, &s.listener, true);
        }
        s.document = nullptr;
        s.appliedInsets.clear();
        s.appliedPopupTop = -1.0f;
        s.bars.clear();
        s.statValues.clear();
        s.rows.clear();
        s.expandedRows = 0;
        s.collapsedRows.clear();
        s.collapsedLines.clear();
        s.shownElements.clear();
        s.shownSerials.clear();
        s.windowFrom = s.windowTo = 0;
        s.windowDirty = true;
        s.appliedTopSpacer.clear();
        s.appliedScrollTop = -1.0f;
        s.appliedBottomSpacer.clear();
        s.rebuild = true;
        s.entity = NULL_ENTITY;
        s.scene.reset();
    }

    void createScene(){
        OverlayState& s = state();
        s.scene = std::make_unique<Scene>();
        Scene& scene = *s.scene;
        s.entity = scene.createEntity();
        scene.addComponent<Transform>(s.entity, Transform{});
        UIDocumentComponent document;
        document.filename = EngineResources::overlayDocument;
        document.sortOrder = 1000;
        scene.addComponent<UIDocumentComponent>(s.entity, document);
        // laid out in the game canvas whatever the project's Canvas Scaler (applyScale sizes it
        // in canvas px): its own FollowGameCanvas, not the project default
        scene.setCanvasScaler(CanvasScalerSettings());
        scene.setCanvasScalerUseProjectDefault(false);
        // its default UI camera, sized to the canvas (Engine::systemViewChanged keeps it so); the
        // systems load with the view
        scene.load();
        scene.updateCameraSize();

        auto documents = scene.getSystem<UIDocumentSystem>();
        documents->loadDocumentNow(s.entity);
        s.document = documents->getDocument(s.entity);
        if (!s.document){
            Log::error("Debug overlay: its document (%s) could not be loaded; the overlay is off", EngineResources::overlayDocument);
            s.loadFailed = true;
            s.enabled = false;
            destroyScene();
            return;
        }
        buildDocument();
    }

    // ---- console actions

    void copyToClipboard(){
        OverlayState& s = state();
        std::string text;
        const bool anyExpanded = s.expandedRows > 0;
        size_t copied = 0;
        for (const RowPtr& row : s.rows){
            if (anyExpanded && !row->expanded)
                continue;
            if (!text.empty()) text += "\n";
            text += rowText(*row);
            copied++;
        }
        if (System::hasInstance())
            System::instance().setClipboardText(text);
        Log::print("Debug overlay: %zu line%s copied", copied, copied == 1 ? "" : "s");
    }

    void saveToFile(){
        std::string text;
        for (const LogEntry& entry : Log::getEntries()){
            text += entryText(entry);
            text += "\n";
        }
        const std::time_t now = std::time(nullptr);
        std::tm local = {};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char name[64];
        std::strftime(name, sizeof(name), "data://logs/log-%Y%m%d-%H%M%S.txt", &local);
        std::string error;
        if (!FileUtils::writeText(name, text, error)){
            Log::error("Debug overlay: the log could not be saved (%s)", error.c_str());
            return;
        }
        std::string normalized, systemPath;
        FileUtils::resolve(name, false, normalized, systemPath, error);
        Log::print("log saved to %s", systemPath.empty() ? name : systemPath.c_str());
    }

    // ---- the command field: completion, history, chips

    // RmlUi's text positions count characters; the console's count bytes (UTF-8)
    size_t byteOffset(const std::string& text, int characters){
        size_t at = 0;
        for (int n = 0; at < text.size() && n < characters; n++){
            at++;
            while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80)
                at++;
        }
        return at;
    }

    int characterCount(const std::string& text, size_t bytes){
        int count = 0;
        for (size_t i = 0; i < bytes && i < text.size(); i++){
            if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80)
                count++;
        }
        return count;
    }

    Rml::ElementFormControlInput* commandInput(){
        return rmlui_dynamic_cast<Rml::ElementFormControlInput*>(byId("command"));
    }

    // the bytes of the command line before the cursor
    size_t commandCursor(const std::string& line){
        Rml::ElementFormControlInput* input = commandInput();
        if (!input)
            return line.size();
        int start = 0, end = 0;
        input->GetSelection(&start, &end, nullptr);
        return byteOffset(line, end);
    }

    void setCommandLine(const std::string& line, size_t cursor){
        Rml::ElementFormControlInput* input = commandInput();
        if (!input)
            return;
        input->SetValue(line);
        const int at = characterCount(line, cursor);
        input->SetSelectionRange(at, at);
    }

    std::string chipWord(const std::string& candidate){
        if (candidate.find_first_of(" \t\"") == std::string::npos)
            return candidate;
        std::string out = "\"";
        for (char c : candidate){
            if (c == '"' || c == '\\')
                out += '\\';
            out += c;
        }
        return out + "\"";
    }

    void showChips(const std::vector<std::string>& candidates){
        OverlayState& s = state();
        Rml::Element* box = byId("chips");
        if (!box)
            return;
        s.chips.assign(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(std::min(candidates.size(), chipCount)));
        while (box->GetNumChildren() > 0)
            box->RemoveChild(box->GetChild(0));
        for (size_t i = 0; i < s.chips.size(); i++){
            Rml::Element* chip = box->AppendChild(s.document->CreateElement("div"));
            chip->SetId("chip-" + std::to_string(i));
            chip->SetClass("btn", true);
            chip->SetClass("chip", true);
            chip->AppendChild(s.document->CreateTextNode(s.chips[i]));
        }
        setHidden(box, s.chips.empty());
    }

    // touch devices: the candidates for the word being typed, as chips under the field
    void updateChips(){
        OverlayState& s = state();
        if (!System::hasInstance() || !System::instance().isTouchDevice())
            return;
        const std::string line = inputValue("command");
        const size_t cursor = commandCursor(line);
        const console::Completion completion = console::complete(line, cursor);
        s.chipsStart = completion.start;
        s.chipsEnd = cursor;
        showChips(line.empty() ? std::vector<std::string>() : completion.candidates);
    }

    void applyChip(size_t index){
        OverlayState& s = state();
        if (index >= s.chips.size())
            return;
        const std::string line = inputValue("command");
        const size_t start = std::min(s.chipsStart, line.size());
        const size_t end = std::min(std::max(s.chipsEnd, start), line.size());
        const std::string inserted = chipWord(s.chips[index]) + " ";
        setCommandLine(line.substr(0, start) + inserted + line.substr(end), start + inserted.size());
        if (Rml::Element* field = byId("command"))
            field->Focus();
        updateChips();
    }

    // Tab: the completion's replacement; a Tab that changes nothing, or a second one within a
    // second, lists the candidates as one console line
    void completeCommandField(){
        OverlayState& s = state();
        const std::string line = inputValue("command");
        const size_t cursor = commandCursor(line);
        const console::Completion completion = console::complete(line, cursor);
        const std::string completed = line.substr(0, completion.start) + completion.replacement + line.substr(cursor);
        const bool changed = completed != line;
        const bool again = s.clock - s.lastTab <= doubleTabSeconds;
        s.lastTab = s.clock;
        if (changed)
            setCommandLine(completed, completion.start + completion.replacement.size());
        if ((!changed || again) && !completion.candidates.empty()){
            std::string text;
            for (const std::string& candidate : completion.candidates)
                text += (text.empty() ? "" : "  ") + candidate;
            Log::print("%s", text.c_str());
            s.stickToBottom = true;
        }
        updateChips();
    }

    // Up (-1) and Down (+1) through the lines run; past the newest, the line being typed
    void walkHistory(int direction){
        OverlayState& s = state();
        if (s.history.empty())
            return;
        s.historyAt = std::min(s.historyAt, s.history.size());
        if (s.historyAt == s.history.size())
            s.historyDraft = inputValue("command");
        if (direction < 0){
            if (s.historyAt == 0)
                return;
            s.historyAt--;
        }else{
            if (s.historyAt == s.history.size())
                return;
            s.historyAt++;
        }
        const std::string& line = s.historyAt == s.history.size() ? s.historyDraft : s.history[s.historyAt];
        setCommandLine(line, line.size());
        updateChips();
    }

    void runCommandField(){
        OverlayState& s = state();
        const std::string line = inputValue("command");
        if (line.empty())
            return;
        setInputValue("command", "");
        if (s.history.empty() || s.history.back() != line){
            s.history.push_back(line);
            if (s.history.size() > historyLines)
                s.history.erase(s.history.begin());
        }
        s.historyAt = s.history.size();
        s.historyDraft.clear();
        showChips({});
        console::execute(line, console::Source::Overlay);
        s.stickToBottom = true;
    }

    // Console Commands off: no command field (the game may turn them on while it runs)
    void updateCommandBar(){
        OverlayState& s = state();
        const bool shown = console::commandsEnabled();
        // (a frame looks up nothing while the state stays)
        if (s.commandBarShown == (shown ? 1 : 0))
            return;
        Rml::Element* bar = byId("commandbar");
        if (!bar)
            return;
        s.commandBarShown = shown ? 1 : 0;
        setHidden(bar, !shown);
        if (!shown)
            showChips({});
    }


    // ---- the Variables tab

    // the row index at the end of a control's id ("varbool-3" -> 3), -1 when it is not one
    int variableRowOf(const std::string& id, const char* prefix){
        const size_t length = std::strlen(prefix);
        if (id.compare(0, length, prefix) != 0 || id.size() == length)
            return -1;
        const long index = std::strtol(id.c_str() + length, nullptr, 10);
        const OverlayState& s = state();
        return index >= 0 && static_cast<size_t>(index) < s.varNames.size() ? static_cast<int>(index) : -1;
    }

    std::string quotedValue(const std::string& text){
        if (text.find_first_of(" \t\"'\\") == std::string::npos && !text.empty())
            return text;
        std::string out = "\"";
        for (char c : text){
            if (c == '"' || c == '\\')
                out += '\\';
            out += c;
        }
        return out + "\"";
    }

    // Sets a variable through its own line, `name value` (the console's rules: gate, clamp, cheats,
    // callbacks, the echo). Never `reset` or `toggle`: a game command of that name would run instead
    // (a game command may shadow a built-in; nothing shadows a variable's own name). A refusal shows
    // in the tab, where the Console's warning line is out of sight.
    void setVariableFromTab(const std::string& name, const std::string& text){
        OverlayState& s = state();
        const console::Result result = console::execute(name + " " + quotedValue(text), console::Source::Overlay);
        s.varsMessage = result.ok() ? std::string() : result.error + (result.usage.empty() ? std::string() : " Usage: " + result.usage);
        if (Rml::Element* message = byId("vars-msg")){
            setText(message, s.varsMessage);
            setHidden(message, s.varsMessage.empty());
        }
    }

    // the value a toggle steps to: a bool flipped, an enum's next choice (wrapping); "" for another type
    std::string toggledText(const std::string& name){
        const console::ArgValue* value = console::variable(name);
        const console::CommandSpec* spec = console::find(name);
        if (!value || !spec || !spec->variable)
            return std::string();
        if (value->type == console::ArgType::Bool)
            return value->b ? "false" : "true";
        if (value->type != console::ArgType::Enum)
            return std::string();
        const nlohmann::json choices = console::describe(*spec)["variable"].value("choices", nlohmann::json::array());
        for (size_t i = 0; i < choices.size(); i++){
            if (choices[i].get<std::string>() == value->text)
                return choices[(i + 1) % choices.size()].get<std::string>();
        }
        return choices.empty() ? std::string() : choices[0].get<std::string>();
    }

    void resetVariableFromTab(const std::string& name){
        if (const console::ArgValue* fallback = console::variableDefault(name))
            setVariableFromTab(name, console::valueText(*fallback));
    }

    // what a typed field holds as the variable's word: a vector3's "1, 2, 3" as 1,2,3
    std::string variableFieldText(const std::string& name, std::string text){
        const console::ArgValue* value = console::variable(name);
        if (value && value->type == console::ArgType::Vector3)
            text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c){ return std::isspace(c) != 0; }), text.end());
        return text;
    }

    // a slider's value as the variable's word: an int slider says 3.000000 for 3
    std::string sliderText(const std::string& name, const std::string& text){
        const console::ArgValue* value = console::variable(name);
        if (!value || value->type != console::ArgType::Int)
            return text;
        char* end = nullptr;
        const double number = std::strtod(text.c_str(), &end);
        if (end == text.c_str())
            return text;
        return std::to_string(static_cast<long long>(std::llround(number)));
    }

    bool variableChanged(const console::ArgValue* value, const console::ArgValue* fallback){
        return value && fallback && console::valueJson(*value) != console::valueJson(*fallback);
    }

    // a row's dot and control from the variable's value (a field being typed in keeps its text)
    void fillVariableRow(size_t index){
        OverlayState& s = state();
        const std::string& name = s.varNames[index];
        const console::CommandSpec* spec = console::find(name);
        const console::ArgValue* value = console::variable(name);
        if (!spec || !value)
            return;
        const bool changed = variableChanged(value, console::variableDefault(name));
        const std::string text = console::valueText(*value);
        // a row whose value is what it shows is not touched (a script setting one variable every
        // frame updates that row alone)
        const std::string shown = (changed ? "*" : " ") + text;
        if (index < s.varShown.size() && s.varShown[index] == shown)
            return;
        if (index < s.varShown.size())
            s.varShown[index] = shown;
        const std::string suffix = std::to_string(index);
        if (Rml::Element* row = byId(("var-" + suffix).c_str()))
            row->SetClass("changed", changed);
        s.settingVars = true;
        if (Rml::Element* toggle = byId(("varbool-" + suffix).c_str())){
            setText(toggle, value->b ? "On" : "Off");
            toggle->SetClass("on", value->b);
        }
        if (Rml::Element* choice = byId(("varenum-" + suffix).c_str()))
            setText(choice, text);
        if (Rml::Element* label = byId(("varvalue-" + suffix).c_str()))
            setText(label, text);
        if (static_cast<int>(index) != s.pendingVar){
            if (auto* range = rmlui_dynamic_cast<Rml::ElementFormControl*>(byId(("varrange-" + suffix).c_str())))
                range->SetValue(text);
        }
        if (auto* field = rmlui_dynamic_cast<Rml::ElementFormControl*>(byId(("vartext-" + suffix).c_str()))){
            const bool typing = s.document && s.document->GetContext() && s.document->GetContext()->GetFocusElement() == field;
            if (!typing)
                field->SetValue(text);
        }
        s.settingVars = false;
    }

    // the rows anew: groups by dotted prefix ("player.jump" under player; no dot: General first),
    // the filter on names and descriptions
    void buildVariables(){
        OverlayState& s = state();
        Rml::Element* list = byId("vars-list");
        if (!list)
            return;
        while (list->GetNumChildren() > 0)
            list->RemoveChild(list->GetChild(list->GetNumChildren() - 1));
        s.varNames.clear();
        s.varShown.clear();
        s.pendingVar = -1;
        struct Entry {
            std::string group, name;
            const console::CommandSpec* spec;
        };
        std::vector<Entry> entries;
        for (const console::CommandSpec* spec : console::variables()){
            if (!s.varsFilter.empty() && lower(spec->name).find(s.varsFilter) == std::string::npos &&
                lower(spec->description).find(s.varsFilter) == std::string::npos)
                continue;
            const size_t dot = spec->name.rfind('.');
            entries.push_back({dot == std::string::npos ? std::string() : spec->name.substr(0, dot), spec->name, spec});
        }
        std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b){ return a.group < b.group; });
        std::string group = "\n";
        for (const Entry& entry : entries){
            if (entry.group != group){
                group = entry.group;
                Rml::Element* header = list->AppendChild(s.document->CreateElement("div"));
                header->SetClass("var-group", true);
                header->AppendChild(s.document->CreateTextNode(group.empty() ? "General" : group));
            }
            const std::string suffix = std::to_string(s.varNames.size());
            s.varNames.push_back(entry.name);
            const console::CommandSpec& spec = *entry.spec;
            const console::ArgValue* value = console::variable(entry.name);
            const nlohmann::json described = console::describe(spec);
            const nlohmann::json& variable = described["variable"];
            Rml::Element* row = list->AppendChild(s.document->CreateElement("div"));
            row->SetId("var-" + suffix);
            row->SetClass("var-row", true);
            if (!spec.description.empty())
                row->SetAttribute("title", spec.description);
            row->AppendChild(s.document->CreateElement("div"))->SetClass("var-dot", true);
            Rml::Element* label = row->AppendChild(s.document->CreateElement("div"));
            label->SetClass("var-name", true);
            label->AppendChild(s.document->CreateTextNode(group.empty() ? entry.name : entry.name.substr(group.size() + 1)));
            Rml::Element* control = row->AppendChild(s.document->CreateElement("div"));
            control->SetClass("var-control", true);
            const std::string type = variable.value("type", "");
            if (type == "bool" || type == "enum"){
                Rml::Element* button = control->AppendChild(s.document->CreateElement("div"));
                button->SetId((type == "bool" ? "varbool-" : "varenum-") + suffix);
                button->SetClass("btn", true);
                button->SetClass("toggle", type == "bool");
                button->AppendChild(s.document->CreateTextNode(value ? console::valueText(*value) : std::string()));
            }else if ((type == "int" || type == "float") && variable.contains("min") && variable.contains("max")){
                const double low = variable["min"].get<double>(), high = variable["max"].get<double>();
                Rml::ElementPtr made = s.document->CreateElement("input");
                made->SetAttribute("type", "range");
                made->SetAttribute("min", low);
                made->SetAttribute("max", high);
                made->SetAttribute("step", type == "int" ? 1.0 : (high - low) / 100.0);
                made->SetAttribute("value", value ? console::valueText(*value) : std::string());
                made->SetId("varrange-" + suffix);
                made->SetClass("range", true);
                control->AppendChild(std::move(made));
                Rml::Element* shown = control->AppendChild(s.document->CreateElement("div"));
                shown->SetId("varvalue-" + suffix);
                shown->SetClass("var-value", true);
                shown->AppendChild(s.document->CreateTextNode(value ? console::valueText(*value) : std::string()));
            }else{
                Rml::ElementPtr made = s.document->CreateElement("input");
                made->SetAttribute("type", "text");
                made->SetAttribute("value", value ? console::valueText(*value) : std::string());
                made->SetId("vartext-" + suffix);
                control->AppendChild(std::move(made));
            }
            Rml::Element* reset = row->AppendChild(s.document->CreateElement("div"));
            reset->SetId("varreset-" + suffix);
            reset->SetClass("btn", true);
            reset->AppendChild(s.document->CreateTextNode("Reset"));
        }
        s.varShown.assign(s.varNames.size(), std::string());
        for (size_t i = 0; i < s.varNames.size(); i++)
            fillVariableRow(i);
        setHidden(byId("vars-empty"), !s.varNames.empty() || !s.varsFilter.empty());
    }

    // once a frame while the tab shows: the rows follow the registry (only what changed), a
    // dragged slider applies at sliderInterval
    void updateVariables(){
        OverlayState& s = state();
        const bool commands = console::commandsEnabled();
        if (s.varsCommands != (commands ? 1 : 0)){
            s.varsCommands = commands ? 1 : 0;
            setHidden(byId("vars-off"), commands);
            setHidden(byId("vars-box"), !commands);
            setHidden(byId("vars-bar"), !commands);
            s.varsDirty = true;
        }
        if (!commands){
            setHidden(byId("vars-empty"), true);
            return;
        }
        if (s.pendingVar >= 0 && s.clock >= s.pendingAt){
            const size_t index = static_cast<size_t>(s.pendingVar);
            s.pendingVar = -1;
            if (index < s.varNames.size())
                setVariableFromTab(s.varNames[index], sliderText(s.varNames[index], s.pendingValue));
        }
        if (s.varsDirty || s.varsGeneration != console::generation()){
            s.varsDirty = false;
            s.varsGeneration = console::generation();
            s.varsValueGeneration = console::valueGeneration();
            buildVariables();
        }else if (s.varsValueGeneration != console::valueGeneration()){
            s.varsValueGeneration = console::valueGeneration();
            for (size_t i = 0; i < s.varNames.size(); i++)
                fillVariableRow(i);
        }
    }

    void showTab(bool variables){
        OverlayState& s = state();
        if (s.variablesTab == variables)
            return;
        s.variablesTab = variables;
        s.layoutChanged = true;
        s.commandBarShown = -1;
        s.varsCommands = -1;
        if (variables){
            s.varsDirty = true;
            showChips({});
        }else{
            // the rows catch up with what was logged meanwhile
            s.rebuild = true;
            s.windowDirty = true;
            s.scrollToBottom = s.stickToBottom;
        }
    }

    // the row of an element of the window (the rows do not change between two updates)
    Row* rowOf(Rml::Element* element, Rml::Element*& rowElement){
        OverlayState& s = state();
        for (Rml::Element* at = element; at; at = at->GetParentNode()){
            if (at->IsClassSet("row")){
                for (size_t k = 0; k < s.shownElements.size(); k++){
                    if (s.shownElements[k] == at && s.windowFrom + k < s.rows.size()){
                        rowElement = at;
                        return s.rows[s.windowFrom + k].get();
                    }
                }
                return nullptr;
            }
        }
        return nullptr;
    }

    // the id of the button an element is in ("" when none)
    std::string buttonOf(Rml::Element* element){
        for (Rml::Element* at = element; at; at = at->GetParentNode()){
            if (at->IsClassSet("btn") || at->GetId() == "popup")
                return at->GetId();
        }
        return std::string();
    }

    void OverlayListener::ProcessEvent(Rml::Event& event){
        OverlayState& s = state();
        Rml::Element* target = event.GetTargetElement();
        switch (event.GetId()){
            case Rml::EventId::Click: {
                const std::string button = buttonOf(target);
                if (button == "popup"){
                    if (!s.popupDragged)
                        DebugOverlay::showConsole();
                    s.popupDragged = false;
                }else if (button == "filter-info"){
                    s.showInfo = !s.showInfo;
                    s.rebuild = true;
                }else if (button == "filter-warn"){
                    s.showWarn = !s.showWarn;
                    s.rebuild = true;
                }else if (button == "filter-error"){
                    s.showError = !s.showError;
                    s.rebuild = true;
                }else if (button == "collapse"){
                    s.collapse = !s.collapse;
                    s.rebuild = true;
                }else if (button == "clear"){
                    Log::clearEntries();
                }else if (button == "copy"){
                    copyToClipboard();
                }else if (button == "save"){
                    saveToFile();
                }else if (button == "stats-button"){
                    DebugOverlay::cycleStatsMode();
                }else if (button == "size"){
                    s.fullHeight = !s.fullHeight;
                }else if (button == "close"){
                    DebugOverlay::hideConsole();
                }else if (button.compare(0, 5, "chip-") == 0){
                    applyChip(static_cast<size_t>(std::strtoul(button.c_str() + 5, nullptr, 10)));
                }else if (button == "tab-console" || button == "tab-variables"){
                    showTab(button == "tab-variables");
                }else if (button == "vars-reset-all"){
                    for (const console::CommandSpec* spec : console::variables()){
                        if (variableChanged(console::variable(spec->name), console::variableDefault(spec->name)))
                            resetVariableFromTab(spec->name);
                    }
                }else if (int toggled = variableRowOf(button, "varbool-"); toggled >= 0 || (toggled = variableRowOf(button, "varenum-")) >= 0){
                    const std::string& name = s.varNames[static_cast<size_t>(toggled)];
                    const std::string next = toggledText(name);
                    if (!next.empty())
                        setVariableFromTab(name, next);
                }else if (int resetRow = variableRowOf(button, "varreset-"); resetRow >= 0){
                    resetVariableFromTab(s.varNames[static_cast<size_t>(resetRow)]);
                }else if (Rml::Element* rowElement = nullptr; Row* row = rowOf(target, rowElement)){
                    row->expanded = !row->expanded;
                    if (row->expanded) s.expandedRows++;
                    else if (s.expandedRows > 0) s.expandedRows--;
                    fillRow(*row, rowElement);
                    s.windowDirty = true;
                    // reading an old line: the list stays where it is
                    s.stickToBottom = false;
                }
                s.layoutChanged = true;
                break;
            }
            case Rml::EventId::Change: {
                if (!target)
                    break;
                if (target->GetId() == "search"){
                    // applied once typing pauses (a rebuild reads the whole buffer)
                    s.pendingSearch = lower(inputValue("search"));
                    s.searchAt = s.clock + searchDelay;
                }else if (target->GetId() == "command"){
                    if (event.GetParameter<bool>("linebreak", false))
                        runCommandField();
                    else
                        updateChips();
                }else if (target->GetId() == "vars-filter"){
                    s.varsFilter = lower(inputValue("vars-filter"));
                    s.varsDirty = true;
                }else if (!s.settingVars){
                    const std::string id = target->GetId();
                    if (const int slider = variableRowOf(id, "varrange-"); slider >= 0){
                        // a drag: the label follows at once, the variable at sliderInterval
                        auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(target);
                        if (control){
                            if (s.pendingVar != slider)
                                s.pendingAt = s.clock + sliderInterval;
                            s.pendingVar = slider;
                            s.pendingValue = control->GetValue();
                            setText(byId(("varvalue-" + std::to_string(slider)).c_str()), s.pendingValue);
                        }
                    }else if (const int field = variableRowOf(id, "vartext-"); field >= 0 && event.GetParameter<bool>("linebreak", false)){
                        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(target))
                            setVariableFromTab(s.varNames[static_cast<size_t>(field)], variableFieldText(s.varNames[static_cast<size_t>(field)], control->GetValue()));
                    }
                }
                break;
            }
            case Rml::EventId::Keydown: {
                // the command field's Tab, Up and Down: caught on the way down, so the document
                // does not move the focus and the field does not move its cursor
                if (!target || target->GetId() != "command")
                    break;
                const int key = event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN);
                if (key == Rml::Input::KI_TAB){
                    completeCommandField();
                    event.StopPropagation();
                }else if (key == Rml::Input::KI_UP || key == Rml::Input::KI_DOWN){
                    walkHistory(key == Rml::Input::KI_UP ? -1 : 1);
                    event.StopPropagation();
                }
                break;
            }
            case Rml::EventId::Scroll: {
                if (target && target->GetId() == "list")
                    s.stickToBottom = listAtBottom(target);
                break;
            }
            case Rml::EventId::Mousedown: {
                // a press starts afresh: a drag before (one whose click never came) does not
                // eat this tap
                if (buttonOf(target) == "popup")
                    s.popupDragged = false;
                break;
            }
            case Rml::EventId::Dragstart: {
                if (target && target->GetId() == "popup"){
                    s.popupDragging = true;
                    s.popupDragged = false;
                    s.popupDragStartY = event.GetParameter<float>("mouse_y", 0.0f);
                    s.popupDragStartTop = s.popupTop;
                }
                break;
            }
            case Rml::EventId::Drag: {
                if (s.popupDragging && s.document){
                    const float height = std::max(1.0f, s.document->GetClientHeight());
                    const float dy = event.GetParameter<float>("mouse_y", 0.0f) - s.popupDragStartY;
                    if (std::fabs(dy) > 6.0f)
                        s.popupDragged = true;
                    s.popupTop = std::clamp(s.popupDragStartTop + dy / height, 0.0f, 0.9f);
                    updatePopup();
                }
                break;
            }
            case Rml::EventId::Dragend: {
                s.popupDragging = false;
                break;
            }
            default:
                break;
        }
    }

    void warnNotEnabled(const char* function){
        OverlayState& s = state();
        if (s.warnedDisabled)
            return;
        s.warnedDisabled = true;
        Log::warn("DebugOverlay.%s: the overlay is not enabled (Project Settings > Debug > Overlay, or DebugOverlay.enabled = true)", function);
    }

    int parseKeySetting(const std::string& name, const char* setting){
        if (name.empty())
            return D_KEY_UNKNOWN;
        const int key = InputControlNames::parseKey(name);
        if (key == D_KEY_UNKNOWN)
            Log::warn("Debug overlay: %s '%s' is not a key name (backquote, f3, f12...)", setting, name.c_str());
        return key;
    }

    void resetGestures(){
        OverlayState& s = state();
        s.touches.clear();
        s.touchStarts.clear();
        s.holdStart = -1.0;
        s.holdFired = false;
        s.tapArmed = false;
    }
}

// ---------------------------------------------------------------- settings and state

void DebugOverlay::configure(const DebugOverlaySettings& settings){
    OverlayState& s = state();
    s.settings = settings;
    s.toggleKey = parseKeySetting(settings.toggleKey, "the toggle key");
    s.statsKey = parseKeySetting(settings.statsKey, "the stats key");
    s.statsMode = settings.stats;
    console::setCommandsEnabled(settings.commands);
    s.consoleVisible = false;
    s.loadFailed = false;
    s.warnedDisabled = false;
    s.layoutChanged = true;
    setEnabled(settings.enabled);
}

void DebugOverlay::updateSettings(const DebugOverlaySettings& settings){
    OverlayState& s = state();
    const DebugOverlaySettings before = s.settings;
    s.settings = settings;
    if (settings.toggleKey != before.toggleKey)
        s.toggleKey = parseKeySetting(settings.toggleKey, "the toggle key");
    if (settings.statsKey != before.statsKey)
        s.statsKey = parseKeySetting(settings.statsKey, "the stats key");
    // what the game or the console changed stays, unless that setting changed
    if (settings.stats != before.stats)
        setStatsMode(settings.stats);
    if (settings.gesture != before.gesture)
        resetGestures();
    // turned on now: the errors from before do not count
    if (settings.openOnError && !before.openOnError){
        s.errorsAtEnable = errorCount();
        s.openedOnError = false;
    }
    if (settings.enabled != before.enabled)
        setEnabled(settings.enabled);
    if (settings.commands != before.commands)
        console::setCommandsEnabled(settings.commands);
    s.layoutChanged = true;
}

const DebugOverlaySettings& DebugOverlay::getSettings(){
    return state().settings;
}

void DebugOverlay::setEnabled(bool enabled){
    OverlayState& s = state();
    if (enabled && !s.enabled){
        s.errorsAtEnable = errorCount();
        s.openedOnError = false;
        s.loadFailed = false;
    }
    if (!enabled){
        // the Scene goes at the next update
        s.consoleVisible = false;
        resetGestures();
    }
    s.enabled = enabled;
    s.layoutChanged = true;
}

bool DebugOverlay::isEnabled(){
    return state().enabled;
}

void DebugOverlay::showConsole(){
    OverlayState& s = state();
    if (!s.enabled){
        warnNotEnabled("showConsole");
        return;
    }
    if (!s.consoleVisible){
        s.consoleVisible = true;
        s.warnAtOpen = Log::getCount(LogLevel::Warn);
        s.errorAtOpen = errorCount();
        s.stickToBottom = true;
        s.scrollToBottom = true;
        s.layoutChanged = true;
    }
}

void DebugOverlay::hideConsole(){
    OverlayState& s = state();
    if (!s.enabled){
        warnNotEnabled("hideConsole");
        return;
    }
    if (s.consoleVisible){
        s.consoleVisible = false;
        // the keys are the game's again
        if (s.document && s.document->GetContext()){
            if (Rml::Element* focus = s.document->GetContext()->GetFocusElement()){
                if (focus->GetOwnerDocument() == s.document)
                    focus->Blur();
            }
        }
        s.layoutChanged = true;
    }
}

void DebugOverlay::toggleConsole(){
    if (!state().enabled){
        warnNotEnabled("toggleConsole");
        return;
    }
    if (isConsoleVisible())
        hideConsole();
    else
        showConsole();
}

bool DebugOverlay::isConsoleVisible(){
    const OverlayState& s = state();
    return s.enabled && s.consoleVisible;
}

void DebugOverlay::setConsoleTab(ConsoleTab tab){
    showTab(tab == ConsoleTab::Variables);
}

DebugOverlay::ConsoleTab DebugOverlay::getConsoleTab(){
    return state().variablesTab ? ConsoleTab::Variables : ConsoleTab::Console;
}

void DebugOverlay::setStatsMode(DebugOverlaySettings::Stats mode){
    OverlayState& s = state();
    if (mode != Stats::Off && mode != Stats::Fps && mode != Stats::Full){
        Log::warn("DebugOverlay::setStatsMode: %d is not a stats mode (Off, Fps or Full)", static_cast<int>(mode));
        return;
    }
    if (s.statsMode != mode){
        s.statsMode = mode;
        s.layoutChanged = true;
        s.nextText = 0.0;
        s.nextGraph = 0.0;
    }
}

DebugOverlaySettings::Stats DebugOverlay::getStatsMode(){
    return state().statsMode;
}

void DebugOverlay::cycleStatsMode(){
    switch (getStatsMode()){
        case Stats::Off: setStatsMode(Stats::Fps); break;
        case Stats::Fps: setStatsMode(Stats::Full); break;
        default: setStatsMode(Stats::Off); break;
    }
}

void DebugOverlay::setSafeAreaInsetsProvider(InsetsFunction provider){
    state().safeArea = provider;
    state().layoutChanged = true;
}

// ---------------------------------------------------------------- engine hooks

void DebugOverlay::handleKey(int key, int mods, bool down, bool repeat){
    (void)mods;
    OverlayState& s = state();
    if (!s.enabled || !down || repeat || key == D_KEY_UNKNOWN || (key != s.toggleKey && key != s.statsKey))
        return;
    // typed into a text field of the game: its character, not the overlay's key (the console's
    // own fields still close it with the key)
    if (!hasTextFocus() && Engine::isTextInputFocused())
        return;
    if (key == s.toggleKey)
        toggleConsole();
    else
        cycleStatsMode();
}

void DebugOverlay::cancelGestures(){
    resetGestures();
}

void DebugOverlay::handleTouch(int pointer, float x, float y, int phase){
    OverlayState& s = state();
    if (!s.enabled)
        return;
    using Gesture = DebugOverlaySettings::Gesture;
    const Gesture gesture = s.settings.gesture;
    if (gesture == Gesture::Off)
        return;

    // a finger that slides is not a hold: about 4% of the shorter side of the screen
    float slop = 24.0f;
    if (System::hasInstance())
        slop = std::max(slop, 0.04f * (float)std::min(System::instance().getScreenWidth(), System::instance().getScreenHeight()));

    switch (phase){
        case 0: {
            s.touches[pointer] = {x, y};
            s.touchStarts[pointer] = {x, y};
            const size_t count = s.touches.size();
            if (gesture == Gesture::ThreeFingerHold){
                if (count == 3){
                    s.holdStart = s.clock;
                    s.holdFired = false;
                }else{
                    s.holdStart = -1.0;
                }
            }else if (gesture == Gesture::FourFingerTap){
                if (count == 1){
                    s.tapStart = s.clock;
                    s.tapArmed = false;
                }
                if (count == 4)
                    s.tapArmed = s.clock - s.tapStart <= tapSeconds;
                else if (count > 4)
                    s.tapArmed = false;
            }
            break;
        }
        case 1: {
            auto it = s.touches.find(pointer);
            if (it == s.touches.end())
                break;
            it->second = {x, y};
            const OverlayState::TouchPoint start = s.touchStarts[pointer];
            if (std::hypot(x - start.x, y - start.y) > slop){
                s.holdStart = -1.0;
                s.tapArmed = false;
            }
            break;
        }
        default: {
            s.touches.erase(pointer);
            s.touchStarts.erase(pointer);
            if (phase == 3)
                s.tapArmed = false;
            if (gesture == Gesture::ThreeFingerHold && s.touches.size() < 3)
                s.holdStart = -1.0;
            if (gesture == Gesture::FourFingerTap && s.touches.empty()){
                if (s.tapArmed && s.clock - s.tapStart <= tapSeconds)
                    toggleConsole();
                s.tapArmed = false;
            }
            break;
        }
    }
}

bool DebugOverlay::needsUpdate(){
    const OverlayState& s = state();
    return s.enabled || s.scene != nullptr;
}

void DebugOverlay::update(double unscaledDelta){
    OverlayState& s = state();
    if (!s.enabled){
        // turned off at runtime: the Scene goes
        if (s.scene)
            destroyScene();
        return;
    }
    s.clock += std::max(0.0, unscaledDelta);

    // the three-finger hold
    if (s.holdStart >= 0.0 && !s.holdFired && s.touches.size() == 3 && s.clock - s.holdStart >= holdSeconds){
        s.holdFired = true;
        toggleConsole();
    }

    // the first error opens the console
    if (s.settings.openOnError && !s.openedOnError && errorCount() > s.errorsAtEnable){
        s.openedOnError = true;
        showConsole();
    }

    const bool visible = anythingVisible();
    if (!s.scene){
        if (!visible || s.loadFailed || !Engine::isViewLoaded())
            return;
        createScene();
        if (!s.scene)
            return;
    }

    // the panels follow the state even when nothing shows, so a panel hidden now does not
    // come back with the next one shown
    if (s.layoutChanged)
        applyLayout();

    // nothing shows: the document is hidden and nothing is drawn
    UIDocumentComponent* component = s.scene->findComponent<UIDocumentComponent>(s.entity);
    if (component && component->enabled != visible){
        component->enabled = visible;
        // hidden now: once, so the document stops drawing
        if (!visible)
            s.scene->getSystem<UIDocumentSystem>()->update(0.0);
    }
    if (!visible)
        return;

    applyScale(overlayScale());
    if (s.searchAt >= 0.0 && s.clock >= s.searchAt){
        s.searchAt = -1.0;
        if (s.pendingSearch != s.search){
            s.search = s.pendingSearch;
            s.rebuild = true;
        }
    }
    if (s.consoleVisible && s.variablesTab){
        updateVariables();
    }else if (s.consoleVisible){
        updateRows();
        syncWindow();
        updateCounts();
        updateCommandBar();
    }
    if (popupWanted())
        updatePopup();
    if (s.statsMode != Stats::Off){
        if (s.clock >= s.nextText){
            updateStatsText();
            s.nextText = s.clock + textInterval;
        }
        if (s.clock >= s.nextGraph){
            updateGraph();
            s.nextGraph = s.clock + graphInterval;
        }
    }

    s.scene->update(unscaledDelta);
    const bool consoleTab = s.consoleVisible && !s.variablesTab;
    if (consoleTab)
        measureWindow();

    // after the layout: the newest line in view
    if (consoleTab && s.scrollToBottom){
        if (Rml::Element* list = byId("list")){
            list->SetScrollTop(std::max(0.0f, list->GetScrollHeight() - list->GetClientHeight()));
            s.appliedScrollTop = list->GetScrollTop();
        }
        s.scrollToBottom = false;
    }
}

bool DebugOverlay::isDrawn(){
    const OverlayState& s = state();
    return s.scene && s.enabled && anythingVisible();
}

void DebugOverlay::draw(){
    OverlayState& s = state();
    if (isDrawn())
        s.scene->draw();
}

Scene* DebugOverlay::getScene(){
    return state().scene.get();
}

Entity DebugOverlay::getDocumentEntity(){
    return state().scene ? state().entity : NULL_ENTITY;
}

bool DebugOverlay::hasTextFocus(){
    OverlayState& s = state();
    if (!s.document || !s.consoleVisible || !s.document->GetContext())
        return false;
    Rml::Element* focus = s.document->GetContext()->GetFocusElement();
    if (!focus || focus->GetOwnerDocument() != s.document)
        return false;
    const std::string& id = focus->GetId();
    return id == "search" || id == "command" || id == "vars-filter" || id.compare(0, 8, "vartext-") == 0;
}

void DebugOverlay::viewDestroyed(){
    destroyScene();
    resetGestures();
}

void DebugOverlay::shutdown(){
    OverlayState& s = state();
    destroyScene();
    resetGestures();
    console::endSession();
    s.history.clear();
    s.historyAt = 0;
    s.historyDraft.clear();
    s.chips.clear();
    s.enabled = false;
    s.consoleVisible = false;
    s.statsMode = Stats::Off;
    s.search.clear();
    s.pendingSearch.clear();
    s.searchAt = -1.0;
    s.showInfo = s.showWarn = s.showError = true;
    s.collapse = false;
    s.fullHeight = false;
    s.variablesTab = false;
    s.varsFilter.clear();
    s.loadFailed = false;
    s.warnedDisabled = false;
}

#else // !JASPERENGINE_HTMLUI

using namespace jasperengine;

namespace {

    DebugOverlaySettings& settingsOfNoOverlay(){
        static DebugOverlaySettings settings;
        return settings;
    }

}

void DebugOverlay::configure(const DebugOverlaySettings& settings){
    settingsOfNoOverlay() = settings;
    console::setCommandsEnabled(settings.commands);
}
void DebugOverlay::updateSettings(const DebugOverlaySettings& settings){
    if (settings.commands != settingsOfNoOverlay().commands)
        console::setCommandsEnabled(settings.commands);
    settingsOfNoOverlay() = settings;
}
const DebugOverlaySettings& DebugOverlay::getSettings(){ return settingsOfNoOverlay(); }
void DebugOverlay::setEnabled(bool){}
bool DebugOverlay::isEnabled(){ return false; }
void DebugOverlay::showConsole(){}
void DebugOverlay::hideConsole(){}
void DebugOverlay::toggleConsole(){}
bool DebugOverlay::isConsoleVisible(){ return false; }
void DebugOverlay::setConsoleTab(ConsoleTab){}
DebugOverlay::ConsoleTab DebugOverlay::getConsoleTab(){ return ConsoleTab::Console; }
void DebugOverlay::setStatsMode(DebugOverlaySettings::Stats){}
DebugOverlaySettings::Stats DebugOverlay::getStatsMode(){ return DebugOverlaySettings::Stats::Off; }
void DebugOverlay::cycleStatsMode(){}
void DebugOverlay::setSafeAreaInsetsProvider(InsetsFunction){}
void DebugOverlay::handleKey(int, int, bool, bool){}
void DebugOverlay::handleTouch(int, float, float, int){}
void DebugOverlay::cancelGestures(){}
bool DebugOverlay::needsUpdate(){ return false; }
void DebugOverlay::update(double){}
void DebugOverlay::draw(){}
bool DebugOverlay::isDrawn(){ return false; }
Scene* DebugOverlay::getScene(){ return nullptr; }
Entity DebugOverlay::getDocumentEntity(){ return NULL_ENTITY; }
bool DebugOverlay::hasTextFocus(){ return false; }
void DebugOverlay::viewDestroyed(){}
void DebugOverlay::shutdown(){ console::endSession(); }

#endif // JASPERENGINE_HTMLUI

// ---------------------------------------------------------------- commands (every build: the
// registry is debug/ConsoleCommands, which needs no HTML UI)

bool DebugOverlay::addCommand(const std::string& name, const std::string& description,
                              std::function<void(const std::vector<std::string>&)> function, const std::string& ownerTag){
    console::CommandSpec spec;
    spec.name = name;
    spec.description = description;
    spec.ownerTag = ownerTag;
    if (function){
        spec.run = [function = std::move(function)](console::Call& call){ function(call.words()); };
    }
    return console::add(std::move(spec));
}

void DebugOverlay::removeCommand(const std::string& name){
    console::remove(name);
}

bool DebugOverlay::hasCommand(const std::string& name){
    return console::find(name) != nullptr;
}

std::vector<std::pair<std::string, std::string>> DebugOverlay::getCommands(){
    std::vector<std::pair<std::string, std::string>> out;
    for (const console::CommandSpec* spec : console::list())
        out.push_back({spec->name, spec->description});
    return out;
}

console::Result DebugOverlay::executeCommand(const std::string& line){
    return console::execute(line, console::Source::Game);
}

void DebugOverlay::removeCommandsByTag(const std::string& substring){
    console::removeByTag(substring);
}

void DebugOverlay::removeOwnedCommands(){
    console::removeOwned();
}
