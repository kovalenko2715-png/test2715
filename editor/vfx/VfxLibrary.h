// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R21, R22, R80-R86, AC33, AC34, AC40)
// - Purpose: the Visual Effects data library and its single reader: Layer Presets, Surface
//   Styles, element Gradients, Color Schemes, Kits and Starters (the file formats are in
//   editor/resources/vfx/README.md). Looks are post-processing presets (editor/
//   PostProcessingPresets.h) and lettering templates are the Title Library's `sfx` family: not here.
// - Scopes (as the Title Library's, S84): Built-in (editor/resources/vfx/<kind folder>/, embedded
//   in the editor: vfx_library.h), Project (<project>/EditorSettings/VfxLibrary/<kind folder>/)
//   and User (<config dir>/vfx-library/<kind folder>/). Starters may sit in family folders
//   (starters/<family>/<slug>.vfx) in every scope, as the built-ins do. Each scope root has a
//   `.trash/` folder that deleted items move to (`.trash/<unix seconds>/<kind folder>/<file>`, its
//   family folder kept).
// - Ids: a built-in's is its file's `library.id` (`<family>/<slug>` for Starters and Kits, a flat
//   slug for the others; the file name when it has none); a project item is `project/<slug>`, a
//   user item `user/<slug>`, the slug its file name (`project/<family>/<slug>` in a family
//   folder, that folder its family). Lookups are exact; a miss names the nearest.
// - Scans: a scope's folder is listed again on each call and re-read when its listing (names,
//   sizes, times) changed; built-ins are parsed once. A file that does not read is left out and
//   listed in problems(); a built-in must also read without a warning.
// - Writes: none. save() and deleteToTrash() return the files to write (and remove);
//   writeVfxLibraryFiles writes them: a Project-scope save as one undo step (WriteFilesCmd), the
//   rest atomically now (io::writeFileAtomic).
// - Search: every word of the query (ASCII folded to lower case) must be in the id, a name (en,
//   ja), a tag, a synonym or the family; ranked names first (a name starting with the query
//   first), then by name.
// - Denied terms (AC34): the Title Library's list (tools/titleart/denied_terms.txt, franchise and
//   brand names) and ours (editor/resources/vfx/denied_terms.txt: the reference tool's product and
//   starter names), matched as whole words. They bind the built-ins (VfxLibrary tests walk them);
//   a project or user save takes any name.
// - Built-in images: the pattern textures and particle sprites (vfx/VfxPatterns.h) are embedded
//   with the library; vfxBuiltinResource gives their bytes for the caller to write into a
//   project's assets under the same path.
// - Thread-safety: main thread.

#pragma once

#include "VfxColorScheme.h"
#include "vfx/VfxDocument.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    enum class VfxLibraryKind : uint8_t {
        LayerPreset,
        SurfaceStyle,
        Gradient,
        ColorScheme,
        Kit,
        Starter
    };
    inline constexpr VfxLibraryKind VFX_LIBRARY_KINDS[] = {VfxLibraryKind::LayerPreset, VfxLibraryKind::SurfaceStyle,
                                                           VfxLibraryKind::Gradient, VfxLibraryKind::ColorScheme,
                                                           VfxLibraryKind::Kit, VfxLibraryKind::Starter};

    // "layer_presets" "surface_styles" "gradients" "color_schemes" "kits" "starters" (list_vfx_library's kinds)
    const char* vfxLibraryKindName(VfxLibraryKind kind);
    bool vfxLibraryKindFromName(std::string_view name, VfxLibraryKind& kind);
    // "Layer Preset" ...
    const char* vfxLibraryKindLabel(VfxLibraryKind kind);
    // the folder in every scope: "layer-presets" "surface-styles" "gradients" "color-schemes" "kits" "starters"
    const char* vfxLibraryKindFolder(VfxLibraryKind kind);
    // ".json", or ".vfx" for Kits and Starters
    const char* vfxLibraryKindExtension(VfxLibraryKind kind);
    // the "format" of a JSON kind's file ("jasperengine.vfx.layerPreset" ...); Kits and Starters are .vfx files
    const char* vfxLibraryKindFormat(VfxLibraryKind kind);

    enum class VfxLibraryScope : uint8_t {
        BuiltIn,
        Project,
        User
    };
    const char* vfxLibraryScopeName(VfxLibraryScope scope);       // "builtin" "project" "user"

    struct VfxLibraryEntry {
        std::string id;
        VfxLibraryKind kind = VfxLibraryKind::LayerPreset;
        VfxLibraryScope scope = VfxLibraryScope::BuiltIn;
        std::string family;                 // the id's part before '/', "" for a flat id
        std::string nameEn, nameJa;
        std::vector<std::string> tags;
        std::vector<std::string> synonyms;
        vfx::Json provenance;               // as written (null when missing)
        std::string builtinPath;            // built-ins: "layer-presets/shockwave.json"
        std::filesystem::path file;         // project and user items
        std::string text;                   // the file's text

        const std::string& name() const { return nameEn.empty() ? id : nameEn; }
    };

    // why a lookup missed: the sentence, the valid ids and the nearest one ("" when none is close)
    struct VfxLookupError {
        std::string message;
        std::vector<std::string> valid;
        std::string nearest;
    };

    // a Layer Preset's content: the layer (its id empty) and the roles it brings
    struct VfxLayerPreset {
        vfx::Layer layer;
        vfx::OrderedMap<Gradient> gradients;
    };

    // a Surface Style's values (Surface-group field keys) and whether it keeps the layer's gradient
    struct VfxSurfaceStyle {
        std::vector<std::pair<std::string, vfx::Value>> values;
        bool keepsGradient = true;
    };

    struct VfxLibraryQuery {
        std::string text;
        std::vector<std::string> tags;              // all must be present
        std::optional<VfxLibraryScope> scope;
        bool favoritesOnly = false;
        std::vector<std::string> favorites;         // ids
    };

    // one file a save or a delete writes (or removes, `remove`); paths absolute
    struct VfxLibraryWrite {
        std::filesystem::path path;
        std::string content;
        bool remove = false;
    };

    struct VfxLibrarySaveRequest {
        VfxLibraryKind kind = VfxLibraryKind::Starter;     // Starter, Kit or LayerPreset
        VfxLibraryScope scope = VfxLibraryScope::Project;  // Project or User
        std::string slug;                                  // [a-z0-9_-], 1 to 64
        std::string nameEn, nameJa;
        std::vector<std::string> tags, synonyms;
        std::vector<std::string> layers;                   // Kit: the selection; LayerPreset: exactly one
        vfx::Json provenance;                              // null: {"source": "user"}
        bool overwrite = false;
    };

    struct VfxLibraryWriteResult {
        bool ok = false;
        std::string error;                  // one sentence naming the fix
        std::string id;                     // the saved or deleted item
        std::vector<VfxLibraryWrite> writes;
    };

    class VfxLibrary {
    public:
        // the editor's library: the embedded built-ins, the user folder under the config directory
        static VfxLibrary& get();

        // the embedded built-ins; no project and no user folder until set
        VfxLibrary();

        void setProject(const std::filesystem::path& projectDir);
        void setUserDir(const std::filesystem::path& dir);
        const std::filesystem::path& userDir() const { return user; }
        // tests: the built-ins from these files (path in editor/resources/vfx -> text) instead of the
        // embedded ones
        void setBuiltinFiles(std::map<std::string, std::string> files);

        // <project>/EditorSettings/VfxLibrary or the user folder; "" for built-ins and unset scopes
        std::filesystem::path scopeRoot(VfxLibraryScope scope) const;
        std::filesystem::path scopeDir(VfxLibraryScope scope, VfxLibraryKind kind) const;

        // every item of a kind: built-ins, then the project's, then the user's
        const std::vector<VfxLibraryEntry>& entries(VfxLibraryKind kind);
        // the items matching a query, best first
        std::vector<const VfxLibraryEntry*> list(VfxLibraryKind kind, const VfxLibraryQuery& query);
        // the item with this id; null with `error` filled when none
        const VfxLibraryEntry* find(VfxLibraryKind kind, std::string_view id, VfxLookupError* error = nullptr);
        // "<path>: <why>" for every file the scans since the last invalidate() left out
        const std::vector<std::string>& problems() const { return loadProblems; }
        void invalidate();

        // an entry's content; false with `error` when it does not read as its kind
        static bool layerPreset(const VfxLibraryEntry& entry, VfxLayerPreset& out, std::string* error = nullptr);
        static bool surfaceStyle(const VfxLibraryEntry& entry, VfxSurfaceStyle& out, std::string* error = nullptr);
        static bool gradient(const VfxLibraryEntry& entry, Gradient& out, std::string* error = nullptr);
        static bool colorScheme(const VfxLibraryEntry& entry, VfxColorScheme& out, std::string* error = nullptr);
        // Kits and Starters
        static bool document(const VfxLibraryEntry& entry, vfx::VfxDocument& out, std::string* error = nullptr);
        // the edit_vfx op that uses the entry: use {kit|starter}, add_layer {preset},
        // apply_style {style} (the caller adds `layer`), set_gradient {id, preset}, apply_color_scheme {scheme}
        static vfx::Json useOp(const VfxLibraryEntry& entry);

        // R84: the open effect as a Starter, or its selected layers as a Kit or a Layer Preset
        VfxLibraryWriteResult save(const vfx::VfxDocument& doc, const VfxLibrarySaveRequest& request);
        // a project or user item moved to its scope's trash (built-ins refuse)
        VfxLibraryWriteResult deleteToTrash(VfxLibraryKind kind, std::string_view id, int64_t unixSeconds);

    private:
        struct ScopeState {
            std::vector<VfxLibraryEntry> entries;
            std::string signature;
            bool scanned = false;
        };
        struct KindState {
            std::vector<VfxLibraryEntry> builtins;
            bool builtinsRead = false;
            ScopeState project, userScope;
            std::vector<VfxLibraryEntry> all;
        };

        std::map<VfxLibraryKind, KindState> state;
        std::filesystem::path project;
        std::filesystem::path user;
        std::map<std::string, std::string> builtinFiles;
        std::vector<std::string> loadProblems;

        void readBuiltins(VfxLibraryKind kind, KindState& s);
        void scanScope(VfxLibraryKind kind, VfxLibraryScope scope, ScopeState& s);
        bool indexEntry(VfxLibraryKind kind, VfxLibraryScope scope, const std::string& text, VfxLibraryEntry& out, std::string& error) const;
    };

    // R80 New From Starter: the starter's copy without its library member, recording its id
    vfx::VfxDocument documentFromStarter(const vfx::VfxDocument& starter);

    // the denied term `text` holds (both lists), "" when none
    std::string vfxDeniedTerm(std::string_view text);
    // the denied terms of an entry's names, tags and synonyms, as "<where>: <term>"
    std::vector<std::string> vfxEntryDeniedTerms(const VfxLibraryEntry& entry);

    // The PNG bytes of a built-in image by its resource path ("vfx/patterns/clouds.png",
    // "vfx/sprites/star.png": vfx::builtinPatternPath, vfx::isBuiltinResourcePath); false when the
    // editor has none of that name
    bool vfxBuiltinResource(std::string_view resourcePath, std::string& bytes);

    // The Designer's personal library state (R78 keeps it in its per-user view state): favourites
    // ("<kind name>:<id>", starred order) and recents per kind (8, newest first).
    struct VfxLibraryPrefs {
        std::vector<std::string> favorites;
        std::map<std::string, std::vector<std::string>> recents;

        bool isFavorite(VfxLibraryKind kind, const std::string& id) const;
        void setFavorite(VfxLibraryKind kind, const std::string& id, bool favorite);
        // the favourite ids of a kind, starred order
        std::vector<std::string> favoritesOf(VfxLibraryKind kind) const;
        void recordUse(VfxLibraryKind kind, const std::string& id);
        const std::vector<std::string>& recentsOf(VfxLibraryKind kind) const;

        vfx::Json toJson() const;
        static VfxLibraryPrefs fromJson(const vfx::Json& json);
    };
    inline constexpr size_t VFX_LIBRARY_RECENTS = 8;

    // Writes what save() or deleteToTrash() returned (R84, R107). A Project-scope save lives inside
    // the project (EditorSettings/VfxLibrary): it is one undo step named `stepName` on the
    // project's history, whose undo removes the files (as the Title Library's project items). A
    // User-scope item lives outside every project, and a delete moves a file to its scope's
    // trash: those are written now, each file atomically (io::writeFileAtomic), with no undo
    // step. False with `error` naming the file (nothing is written for a refused undo step).
    bool writeVfxLibraryFiles(Project* project, VfxLibraryScope scope, const std::vector<VfxLibraryWrite>& writes, const std::string& stepName,
                              std::string& error);

}
