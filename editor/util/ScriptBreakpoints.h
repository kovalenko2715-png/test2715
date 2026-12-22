// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The user's Lua breakpoints and logpoints (docs/specs/script-debugging.md R22-R27, R37, R41, D9,
// D13): kept per user in .jasperengine/user/workspace.yaml (never in the project), set from the
// Code Editor's gutter and edit_breakpoints, checked against the file (a line must have code) and
// handed to the engine (LuaBreakpoints) whenever they change. No undo: as in Unity's and Visual
// Studio's editors, they are not project data.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace YAML { class Node; }

namespace jasperengine::editor {

    class Project;

    struct ScriptBreakpoint {
        uint32_t id = 0;
        std::string file;           // project-relative, '/' separated
        int line = 0;               // 1-based
        std::string condition;      // a Lua expression; empty: always
        std::string logMessage;     // not empty: a logpoint ({expressions} interpolated)
        int hitCount = 0;           // > 0: acts from that hit on
        bool enabled = true;
        std::string lineText;       // the line's text (trimmed) when set: the breakpoint follows it when the file changes

        bool operator==(const ScriptBreakpoint& other) const;
    };

    // the Code Editor gutter's settings popup (R37), one per open file: what it shows and edits
    struct ScriptBreakpointDraft {
        bool enabled = true;
        char condition[256] = {};
        char logMessage[256] = {};
        int hitCount = 0;

        static ScriptBreakpointDraft of(const ScriptBreakpoint& breakpoint);
        // what Apply asks ScriptBreakpoints::set for
        ScriptBreakpoint toBreakpoint(const std::string& file, int line) const;
    };

    class ScriptBreakpoints {
    public:
        // where a project's files are: its folder and its Lua root (Project::getLuaPath)
        struct Roots {
            std::filesystem::path project;
            std::filesystem::path lua;
        };
        static Roots rootsOf(const Project* project);

        const std::vector<ScriptBreakpoint>& list() const { return breakpoints; }
        // changes whenever the list does (a view caches what it derived from it)
        size_t revision() const { return changes; }
        const ScriptBreakpoint* find(const std::string& file, int line) const;

        // Adds one, or updates the one on that file and line. Fails (nothing changes) when the
        // file is not a .lua of the project or the line has no code: the error names the nearest
        // line that has code.
        bool set(const Roots& roots, const ScriptBreakpoint& breakpoint, std::string& error, ScriptBreakpoint* stored = nullptr);
        bool remove(const std::string& file, int line);
        size_t removeFile(const std::string& file);
        void clear();
        // the gutter's click: removes the one there, else sets a plain one
        bool toggle(const Roots& roots, const std::string& file, int line, std::string& error);

        // the file's line still has code and still holds the text the breakpoint was set on
        bool verified(const Roots& roots, const ScriptBreakpoint& breakpoint) const;

        // where a line holding `lineText` is in `source` now: `line` when it still is there, else the
        // nearest line with that text, 0 when no line has it (an empty `lineText` keeps `line`)
        static int followLine(const std::string& source, int line, const std::string& lineText);
        // moves the file's breakpoints to where their lines went in `source` (the file's new text);
        // one whose line is gone stays put, unverified. True when one moved (apply() then).
        bool follow(const std::string& file, const std::string& source);
        // follow() with every listed file as it is on disk
        bool followFiles(const Roots& roots);

        // the engine's list (LuaBreakpoints::set), with the chunk names each file loads as
        void apply(const Roots& roots) const;
        // replaces the list (the workspace's, at load), follows the files and applies it
        void load(const Roots& roots, const std::vector<ScriptBreakpoint>& list);

        // a project path as the list keeps it (project-relative, '/'), "" when outside the project
        static std::string normalizeFile(const Roots& roots, const std::string& file);
        // the chunk names a project file is loaded as: under the Lua root, and project-relative
        static std::vector<std::string> chunkNames(const Roots& roots, const std::string& file);

        // workspace.yaml's `breakpoints:` sequence
        static YAML::Node encode(const std::vector<ScriptBreakpoint>& list);
        static std::vector<ScriptBreakpoint> decode(const YAML::Node& node);

    private:
        std::vector<ScriptBreakpoint> breakpoints;
        uint32_t nextId = 1;
        mutable size_t changes = 0;
    };

}
