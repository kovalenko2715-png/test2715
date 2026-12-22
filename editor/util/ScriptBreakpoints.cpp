// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "util/ScriptBreakpoints.h"

#include "Project.h"
#include "script/LuaBreakpoints.h"
#include "util/FileUtils.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    bool readBreakpointFile(const fs::path& path, std::string& text) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream out;
        out << in.rdbuf();
        text = out.str();
        return true;
    }

    // the lines with code of a project file; false with why when it cannot be read or compiled
    bool breakpointCodeLines(const ScriptBreakpoints::Roots& roots, const std::string& file, std::set<int>& lines, std::string& error,
                             std::string* source = nullptr) {
        std::string text;
        if (roots.project.empty() || !readBreakpointFile(roots.project / editor::FileUtils::pathFromUtf8(file), text)) {
            error = "cannot read " + file + ": give a .lua file of the project (project-relative, as get_script_status lists them)";
            return false;
        }
        if (!LuaBreakpoints::codeLines(text, "@" + file, lines, error)) {
            error = file + " does not compile (" + error + "): fix it before setting a breakpoint";
            return false;
        }
        if (source) *source = std::move(text);
        return true;
    }

    std::string trimmedBreakpointLine(std::string_view text) {
        const size_t begin = text.find_first_not_of(" \t\r");
        if (begin == std::string_view::npos) return "";
        const size_t end = text.find_last_not_of(" \t\r");
        return std::string(text.substr(begin, end - begin + 1));
    }

    std::vector<std::string_view> breakpointFileLines(const std::string& source) {
        std::vector<std::string_view> lines;
        size_t start = 0;
        while (start <= source.size()) {
            const size_t end = source.find('\n', start);
            if (end == std::string::npos) {
                lines.emplace_back(source.data() + start, source.size() - start);
                break;
            }
            lines.emplace_back(source.data() + start, end - start);
            start = end + 1;
        }
        return lines;
    }

    std::string breakpointLineText(const std::string& source, int line) {
        const std::vector<std::string_view> lines = breakpointFileLines(source);
        if (line < 1 || line > static_cast<int>(lines.size())) return "";
        return trimmedBreakpointLine(lines[static_cast<size_t>(line - 1)]);
    }

}

ScriptBreakpointDraft ScriptBreakpointDraft::of(const ScriptBreakpoint& breakpoint) {
    ScriptBreakpointDraft draft;
    draft.enabled = breakpoint.enabled;
    std::snprintf(draft.condition, sizeof(draft.condition), "%s", breakpoint.condition.c_str());
    std::snprintf(draft.logMessage, sizeof(draft.logMessage), "%s", breakpoint.logMessage.c_str());
    draft.hitCount = breakpoint.hitCount;
    return draft;
}

ScriptBreakpoint ScriptBreakpointDraft::toBreakpoint(const std::string& file, int line) const {
    ScriptBreakpoint breakpoint;
    breakpoint.file = file;
    breakpoint.line = line;
    breakpoint.condition = condition;
    breakpoint.logMessage = logMessage;
    breakpoint.hitCount = std::max(0, hitCount);
    breakpoint.enabled = enabled;
    return breakpoint;
}

ScriptBreakpoints::Roots ScriptBreakpoints::rootsOf(const Project* project) {
    Roots roots;
    if (project) {
        roots.project = project->getProjectPath();
        roots.lua = project->getLuaPath();
    }
    return roots;
}

bool ScriptBreakpoint::operator==(const ScriptBreakpoint& other) const {
    return id == other.id && file == other.file && line == other.line && condition == other.condition &&
           logMessage == other.logMessage && hitCount == other.hitCount && enabled == other.enabled && lineText == other.lineText;
}

const ScriptBreakpoint* ScriptBreakpoints::find(const std::string& file, int line) const {
    for (const ScriptBreakpoint& breakpoint : breakpoints) {
        if (breakpoint.file == file && breakpoint.line == line) return &breakpoint;
    }
    return nullptr;
}

std::string ScriptBreakpoints::normalizeFile(const Roots& roots, const std::string& file) {
    if (roots.project.empty() || file.empty()) return "";
    fs::path path = editor::FileUtils::pathFromUtf8(file);
    if (path.is_absolute()) {
        std::error_code ec;
        const fs::path relative = fs::relative(path, roots.project, ec);
        if (ec || relative.empty() || *relative.begin() == "..") return "";
        path = relative;
    }
    std::string out = path.lexically_normal().generic_string();
    if (out.rfind("./", 0) == 0) out.erase(0, 2);
    if (out.rfind("../", 0) == 0) return "";
    return out;
}

std::vector<std::string> ScriptBreakpoints::chunkNames(const Roots& roots, const std::string& file) {
    std::vector<std::string> names{"@" + file};
    if (roots.project.empty() || roots.lua.empty()) return names;
    std::error_code ec;
    const fs::path absolute = roots.project / editor::FileUtils::pathFromUtf8(file);
    const fs::path underLua = fs::relative(absolute, roots.lua, ec);
    if (!ec && !underLua.empty() && *underLua.begin() != "..") {
        const std::string name = "@" + underLua.lexically_normal().generic_string();
        if (std::find(names.begin(), names.end(), name) == names.end()) names.insert(names.begin(), name);
    }
    return names;
}

bool ScriptBreakpoints::set(const Roots& roots, const ScriptBreakpoint& wanted, std::string& error, ScriptBreakpoint* stored) {
    ScriptBreakpoint breakpoint = wanted;
    breakpoint.file = normalizeFile(roots, wanted.file);
    if (breakpoint.file.empty()) {
        error = "file: '" + wanted.file + "' is not in the project; give a project-relative path such as scripts/Player.lua";
        return false;
    }
    if (fs::path(breakpoint.file).extension() != ".lua") {
        error = "file: " + breakpoint.file + " is not a Lua script (.lua); breakpoints are for Lua scripts";
        return false;
    }
    std::set<int> lines;
    std::string source;
    if (!breakpointCodeLines(roots, breakpoint.file, lines, error, &source)) return false;
    if (breakpoint.line < 1 || !lines.count(breakpoint.line)) {
        const int nearest = LuaBreakpoints::nearestCodeLine(lines, std::max(1, breakpoint.line));
        error = "line " + std::to_string(breakpoint.line) + " of " + breakpoint.file + " has no code" +
                (nearest > 0 ? "; the nearest line with code is " + std::to_string(nearest) : "; the file has no code");
        return false;
    }
    breakpoint.lineText = breakpointLineText(source, breakpoint.line);
    if (breakpoint.hitCount < 0) {
        error = "hit_count must be 0 (every hit) or more";
        return false;
    }
    if (!breakpoint.condition.empty()) {
        std::set<int> ignored;
        std::string syntax;
        if (!LuaBreakpoints::codeLines("return (" + breakpoint.condition + ")", "=condition", ignored, syntax)) {
            error = "condition: not a Lua expression (" + syntax + ")";
            return false;
        }
    }
    for (ScriptBreakpoint& existing : breakpoints) {
        if (existing.file == breakpoint.file && existing.line == breakpoint.line) {
            breakpoint.id = existing.id;
            existing = breakpoint;
            if (stored) *stored = existing;
            apply(roots);
            return true;
        }
    }
    breakpoint.id = nextId++;
    breakpoints.push_back(breakpoint);
    if (stored) *stored = breakpoint;
    apply(roots);
    return true;
}

bool ScriptBreakpoints::remove(const std::string& file, int line) {
    const size_t before = breakpoints.size();
    breakpoints.erase(std::remove_if(breakpoints.begin(), breakpoints.end(),
                                     [&](const ScriptBreakpoint& b) { return b.file == file && b.line == line; }),
                      breakpoints.end());
    changes++;
    return breakpoints.size() != before;
}

size_t ScriptBreakpoints::removeFile(const std::string& file) {
    const size_t before = breakpoints.size();
    breakpoints.erase(std::remove_if(breakpoints.begin(), breakpoints.end(), [&](const ScriptBreakpoint& b) { return b.file == file; }),
                      breakpoints.end());
    changes++;
    return before - breakpoints.size();
}

void ScriptBreakpoints::clear() {
    breakpoints.clear();
    changes++;
}

bool ScriptBreakpoints::toggle(const Roots& roots, const std::string& file, int line, std::string& error) {
    const std::string normalized = normalizeFile(roots, file);
    if (remove(normalized, line)) {
        apply(roots);
        return true;
    }
    ScriptBreakpoint breakpoint;
    breakpoint.file = file;
    breakpoint.line = line;
    return set(roots, breakpoint, error);
}

bool ScriptBreakpoints::verified(const Roots& roots, const ScriptBreakpoint& breakpoint) const {
    std::set<int> lines;
    std::string error;
    std::string source;
    if (!breakpointCodeLines(roots, breakpoint.file, lines, error, &source) || !lines.count(breakpoint.line)) return false;
    return breakpoint.lineText.empty() || breakpointLineText(source, breakpoint.line) == breakpoint.lineText;
}

int ScriptBreakpoints::followLine(const std::string& source, int line, const std::string& lineText) {
    if (lineText.empty()) return line;
    const std::vector<std::string_view> lines = breakpointFileLines(source);
    const int count = static_cast<int>(lines.size());
    const auto holds = [&](int candidate) {
        return candidate >= 1 && candidate <= count && trimmedBreakpointLine(lines[static_cast<size_t>(candidate - 1)]) == lineText;
    };
    if (holds(line)) return line;
    for (int distance = 1; distance < count + line; distance++) {
        // lines inserted above push it down more often than deletions pull it up
        if (holds(line + distance)) return line + distance;
        if (holds(line - distance)) return line - distance;
    }
    return 0;
}

bool ScriptBreakpoints::follow(const std::string& file, const std::string& source) {
    bool moved = false;
    for (ScriptBreakpoint& breakpoint : breakpoints) {
        if (breakpoint.file != file) continue;
        const int line = followLine(source, breakpoint.line, breakpoint.lineText);
        if (line <= 0 || line == breakpoint.line || find(file, line)) continue;
        breakpoint.line = line;
        moved = true;
    }
    if (moved) changes++;
    return moved;
}

bool ScriptBreakpoints::followFiles(const Roots& roots) {
    std::set<std::string> files;
    for (const ScriptBreakpoint& breakpoint : breakpoints) files.insert(breakpoint.file);
    bool moved = false;
    for (const std::string& file : files) {
        std::string source;
        if (!roots.project.empty() && readBreakpointFile(roots.project / editor::FileUtils::pathFromUtf8(file), source)) {
            moved = follow(file, source) || moved;
        }
    }
    return moved;
}

void ScriptBreakpoints::apply(const Roots& roots) const {
    changes++;
    std::vector<LuaBreakpoint> engine;
    engine.reserve(breakpoints.size());
    for (const ScriptBreakpoint& breakpoint : breakpoints) {
        LuaBreakpoint item;
        item.id = breakpoint.id;
        item.file = breakpoint.file;
        item.sources = chunkNames(roots, breakpoint.file);
        item.line = breakpoint.line;
        item.condition = breakpoint.condition;
        item.logMessage = breakpoint.logMessage;
        item.hitCount = breakpoint.hitCount;
        item.enabled = breakpoint.enabled;
        engine.push_back(std::move(item));
    }
    LuaBreakpoints::set(engine);
}

void ScriptBreakpoints::load(const Roots& roots, const std::vector<ScriptBreakpoint>& list) {
    breakpoints.clear();
    nextId = 1;
    for (ScriptBreakpoint breakpoint : list) {
        if (breakpoint.file.empty() || breakpoint.line < 1) continue;
        breakpoint.id = nextId++;
        breakpoints.push_back(std::move(breakpoint));
    }
    followFiles(roots);
    apply(roots);
}

YAML::Node ScriptBreakpoints::encode(const std::vector<ScriptBreakpoint>& list) {
    YAML::Node node(YAML::NodeType::Sequence);
    for (const ScriptBreakpoint& breakpoint : list) {
        YAML::Node entry;
        entry["file"] = breakpoint.file;
        entry["line"] = breakpoint.line;
        if (!breakpoint.condition.empty()) entry["condition"] = breakpoint.condition;
        if (!breakpoint.logMessage.empty()) entry["logMessage"] = breakpoint.logMessage;
        if (breakpoint.hitCount > 0) entry["hitCount"] = breakpoint.hitCount;
        if (!breakpoint.enabled) entry["enabled"] = false;
        if (!breakpoint.lineText.empty()) entry["text"] = breakpoint.lineText;
        node.push_back(entry);
    }
    return node;
}

std::vector<ScriptBreakpoint> ScriptBreakpoints::decode(const YAML::Node& node) {
    std::vector<ScriptBreakpoint> list;
    if (!node.IsSequence()) return list;
    for (const YAML::Node& entry : node) {
        if (!entry.IsMap() || !entry["file"] || !entry["line"]) continue;
        ScriptBreakpoint breakpoint;
        breakpoint.file = entry["file"].as<std::string>();
        breakpoint.line = entry["line"].as<int>();
        if (entry["condition"]) breakpoint.condition = entry["condition"].as<std::string>();
        if (entry["logMessage"]) breakpoint.logMessage = entry["logMessage"].as<std::string>();
        if (entry["hitCount"]) breakpoint.hitCount = std::max(0, entry["hitCount"].as<int>());
        if (entry["enabled"]) breakpoint.enabled = entry["enabled"].as<bool>();
        if (entry["text"]) breakpoint.lineText = entry["text"].as<std::string>();
        list.push_back(std::move(breakpoint));
    }
    return list;
}
