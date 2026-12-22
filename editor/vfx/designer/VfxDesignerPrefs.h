// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R78, R79)
// - Purpose: what the Visual Effect Designer remembers that is not the document, per user and
//   project: `.jasperengine/user/visual-effect-designer.yaml` beside the editor's workspace file,
//   never committed. Region sizes and collapses, the view toggles, whether the window was open and
//   on which effect, and string lists the Designer's parts keep (the Library panel's favourites and
//   recents) under keys of their own.
// - A flat map of keys ("region.left", "view.grid", "library.favorites"): a part picks a prefix of
//   its own. Reads of a missing key or of another type give the fallback; old files load; keys
//   this build does not know are kept on save.
// - Writes: save() writes the file atomically (DocumentFiles::write) when something changed.
// - Thread-safety: main thread.

#pragma once

#include "yaml-cpp/yaml.h"

#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor::vfxedit {

    class VfxDesignerPrefs {
    public:
        // the editor's one instance: the Designer loads it for the open project (parts read it too)
        static VfxDesignerPrefs& editor();

        // reads <project>/.jasperengine/user/visual-effect-designer.yaml (none: empty); an empty
        // path empties it and makes save() a no-op
        void load(const std::filesystem::path& projectPath);
        // writes the file when a set changed it; false when the write failed (logged)
        bool save();
        void clear();
        const std::filesystem::path& file() const { return path; }
        // the project the file belongs to ("" none)
        const std::filesystem::path& projectPath() const { return project; }

        std::vector<std::string> strings(const std::string& key) const;
        void setStrings(const std::string& key, const std::vector<std::string>& values);
        float number(const std::string& key, float fallback) const;
        void setNumber(const std::string& key, float value);
        bool flag(const std::string& key, bool fallback) const;
        void setFlag(const std::string& key, bool value);
        std::string text(const std::string& key, const std::string& fallback = std::string()) const;
        void setText(const std::string& key, const std::string& value);

    private:
        std::filesystem::path project;
        std::filesystem::path path;
        YAML::Node root = YAML::Node(YAML::NodeType::Map);
        bool dirty = false;
    };

    // the Library panel's two calls: a string list by key, saved at once
    inline std::vector<std::string> vfxDesignerPrefList(const std::string& key) {
        return VfxDesignerPrefs::editor().strings(key);
    }
    inline void setVfxDesignerPrefList(const std::string& key, const std::vector<std::string>& values) {
        VfxDesignerPrefs::editor().setStrings(key, values);
        VfxDesignerPrefs::editor().save();
    }

}
