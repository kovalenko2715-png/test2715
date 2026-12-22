// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/BuildGlob.h"

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    bool buildGlobSegment(const char* glob, const char* text) {
        for (; *glob; glob++, text++) {
            if (*glob == '*') {
                for (const char* rest = text;; rest++) {
                    if (buildGlobSegment(glob + 1, rest)) return true;
                    if (!*rest) return false;
                }
            }
            if (!*text || (*glob != '?' && *glob != *text)) return false;
        }
        return !*text;
    }

    std::vector<std::string> buildGlobSplit(const std::string& path) {
        std::vector<std::string> parts;
        size_t begin = 0;
        while (begin <= path.size()) {
            const size_t slash = path.find('/', begin);
            const size_t end = slash == std::string::npos ? path.size() : slash;
            if (end > begin) parts.push_back(path.substr(begin, end - begin));
            if (slash == std::string::npos) break;
            begin = slash + 1;
        }
        return parts;
    }

    bool buildGlobParts(const std::vector<std::string>& glob, size_t g, const std::vector<std::string>& path, size_t p) {
        if (g == glob.size()) return p == path.size();
        if (glob[g] == "**") {
            for (size_t k = p; k <= path.size(); k++)
                if (buildGlobParts(glob, g + 1, path, k)) return true;
            return false;
        }
        return p < path.size() && buildGlobSegment(glob[g].c_str(), path[p].c_str()) && buildGlobParts(glob, g + 1, path, p + 1);
    }

}

bool editor::buildglob::matches(const std::string& glob, const std::string& projectRelative) {
    std::string pattern = glob;
    while (!pattern.empty() && pattern.back() == '/') pattern.pop_back();
    if (pattern.empty()) return false;
    if (pattern.find_first_of("*?") == std::string::npos) {
        return projectRelative == pattern ||
               (projectRelative.size() > pattern.size() && projectRelative.compare(0, pattern.size(), pattern) == 0 && projectRelative[pattern.size()] == '/');
    }
    return buildGlobParts(buildGlobSplit(pattern), 0, buildGlobSplit(projectRelative), 0);
}

const std::string* editor::buildglob::firstMatch(const std::vector<std::string>& globs, const std::string& projectRelative) {
    for (const std::string& glob : globs)
        if (matches(glob, projectRelative)) return &glob;
    return nullptr;
}

std::string editor::buildglob::forSelection(const std::string& projectRelative, bool folder) {
    return folder ? projectRelative + "/**" : projectRelative;
}

bool editor::buildglob::isValid(const std::string& glob, std::string& error) {
    if (glob.empty()) error = "an empty glob: give a project-relative path such as \"assets/levels/**\"";
    else if (glob.find('\\') != std::string::npos) error = "\"" + glob + "\" has a backslash: use '/'";
    else if (glob[0] == '/' || (glob.size() > 1 && glob[1] == ':')) error = "\"" + glob + "\" is absolute: give it relative to the project folder";
    else if (glob == ".." || glob.rfind("../", 0) == 0 || glob.find("/../") != std::string::npos) error = "\"" + glob + "\" leaves the project folder";
    else return true;
    return false;
}
