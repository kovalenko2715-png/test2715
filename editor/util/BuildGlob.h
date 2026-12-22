// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The project-relative globs of Exclude From Build, Always Include (S98 REQ-8) and Excluded Folders
// (docs/specs/excluded-folders.md): one syntax for every list of project paths.

#include <string>
#include <vector>

namespace jasperengine::editor::buildglob {

    // A project-relative glob: '*' within one path segment, '**' across segments, '?' one
    // character. A glob without wildcards names that file, or everything below that folder.
    bool matches(const std::string& glob, const std::string& projectRelative);
    // The first of `globs` that matches, or nullptr
    const std::string* firstMatch(const std::vector<std::string>& globs, const std::string& projectRelative);
    // What the Project window adds for a selected file ("assets/ui/logo.png") or folder
    // ("assets/levels/**")
    std::string forSelection(const std::string& projectRelative, bool folder);
    // false with the fix in error: empty, absolute, "..", a backslash
    bool isValid(const std::string& glob, std::string& error);

}
