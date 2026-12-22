// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R77, R92, R102, R105, R107, AC28, AC43)
// - Purpose: the editor's working copy of one `.vfx`, shared per path by everything that edits or
//   shows it (the Visual Effect Designer, the Inspector, MCP's edit_vfx, previews): the
//   TitleArtDocument design. Every edit is a commit: the document is validated, written as its
//   canonical text (VfxCodec::write) through the project command history (WriteFilesCmd: one
//   named undo step; a non-empty merge key folds a drag's commits into one step; a commit that
//   changes nothing makes no step) and read back, so doc() is what the file holds. Undo, redo and
//   outside changes reach documents through VisualEffectDocuments::filesChanged(), which reloads
//   them and notifies listeners with the origin.
// - rev() is the `rev` agents see: it rises with every new text the document holds, never falls.
// - Versions: an older file loads migrated in memory and is rewritten in the current version by
//   the next commit; a newer one opens read-only (editable() false, readOnlyReason() says why):
//   every commit is refused and the file is never written (R102, AC2).
// - Extra files: a commit may write other files in the same undo step (a .titleart a Lettering
//   layer creates, R17); undo puts every one of them back byte for byte (AC28).
// - Observers (VisualEffectDocuments::addObserver) hear about every .vfx that changed, open or
//   not (a commit, an undo or redo, an outside edit): previews and live instances reload from it.
// - Thread-safety: main thread.
// - Invariants: one document per normalized absolute path; a file that stops parsing keeps the
//   last good value and reports the error (loadError()); the GUID of an existing file never
//   changes on commit.

#pragma once

#include "vfx/VfxDocument.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    // who made a change (MCP's external_changes and the Designer's history tell them apart)
    enum class VfxChangeOrigin : uint8_t { Person, Agent, History, Disk };

    // a file written in the same undo step as the document
    struct VfxFileWrite {
        std::filesystem::path path;     // absolute, or project-relative; inside the project
        std::string content;
    };

    struct VfxCommitOptions {
        std::string stepName;           // the undo step's name; empty: "Edit Visual Effect <file>"
        std::string mergeKey;           // non-empty: merges with the previous step of the same key (drags)
        int64_t expectRev = -1;         // >= 0: refused (rev_mismatch) unless rev() equals it
        bool dryRun = false;            // validated and canonicalised only: nothing is written
        VfxChangeOrigin origin = VfxChangeOrigin::Person;
        std::vector<VfxFileWrite> files;
    };

    struct VfxCommitResult {
        bool ok = false;
        // why not ok: read_only, rev_mismatch, invalid (validate() found errors), bad_path (an
        // extra file outside the project), changed_on_disk (reloaded: make the edit again),
        // write_failed. Empty when ok.
        std::string code;
        std::string message;            // names the fix; a refusal ends "Nothing was applied."
        std::string text;               // the canonical text written, or that a dry run would write
        bool changed = false;           // the document's text differs from the file's
        std::vector<vfx::Issue> issues; // validate()'s findings on the committed document
        uint64_t rev = 0;               // the document's rev after the call
    };

    // The document Assets > Create > Visual Effect writes: two seconds, one arc path, no layers
    // (its GUID is given when it is created)
    vfx::VfxDocument makeNewVisualEffect();

    class VisualEffectDocument {
    public:
        const std::filesystem::path& absolutePath() const { return filePath; }
        const std::string& projectPath() const { return relativePath; }
        const std::string& assetPath() const { return assetRelative; }
        uint64_t rev() const { return documentRevision; }
        const vfx::VfxDocument& doc() const { return value; }
        const std::string& text() const { return fileText; }
        const std::string& guid() const { return value.guid; }
        // what the read found (migrations, unknown members, clamped values) and validate()'s
        // findings, in that order: the load problems the Inspector and get_vfx show
        const std::vector<vfx::Issue>& issues() const { return loadIssues; }
        // the last reload's error (the file stopped parsing or is gone); empty when it holds doc()
        const std::string& loadError() const { return error; }
        // false for a file of a newer version: every commit is refused
        bool editable() const { return readOnlyMessage.empty(); }
        const std::string& readOnlyReason() const { return readOnlyMessage; }
        // the file is an older version (the next commit writes the current one)
        bool migrated() const { return !value.migrationsApplied.empty(); }

        // Validates `next`, writes its canonical text (this document's GUID kept) and `options.files`
        // as one undo step. Refused, with nothing written, when read-only, at another rev than
        // expectRev, invalid, or when the file changed on disk since it was read.
        VfxCommitResult commit(const vfx::VfxDocument& next, const VfxCommitOptions& options);
        VfxCommitResult commit(const vfx::VfxDocument& next, const std::string& stepName, const std::string& mergeKey = {},
                               VfxChangeOrigin origin = VfxChangeOrigin::Person);
        // reads the file again (listeners notified with `origin` when it changed; this document's
        // own commit keeps its origin)
        void reload(VfxChangeOrigin origin = VfxChangeOrigin::Disk);

        int addListener(std::function<void(VfxChangeOrigin)> listener);
        void removeListener(int id);

    private:
        friend class VisualEffectDocuments;

        Project* project = nullptr;
        std::filesystem::path filePath;
        std::string relativePath;
        std::string assetRelative;
        std::string fileText;
        std::string error;
        std::string readOnlyMessage;
        uint64_t documentRevision = 0;
        std::vector<vfx::Issue> loadIssues;
        vfx::VfxDocument value;
        std::map<int, std::function<void(VfxChangeOrigin)>> listeners;
        int nextListener = 1;
        uint64_t mergeEpoch = 0;
        std::string writing;            // the text a commit of this document is writing
        VfxChangeOrigin writingOrigin = VfxChangeOrigin::Person;

        bool load(const std::string& newText, std::string* loadError);
        // reload(); true when the document took a new text or error, `used` the origin it notified
        bool reloadFromDisk(VfxChangeOrigin origin, VfxChangeOrigin* used);
        void notify(VfxChangeOrigin origin);
    };

    // R105: the runtime's shared copies (VfxEffectAsset, cached by assets-relative path) of the
    // .vfx among `paths` (absolute) read their files again, so the playing instances (a scene's
    // Visual Effects, spawns) rebind on the new revision; one that does not read keeps playing as
    // it was. A commit, its undo and redo call it; so does the hot reload of an outside edit.
    void reloadVfxRuntimeAssets(Project& project, const std::vector<std::filesystem::path>& paths);

    // The registry of open documents and the hooks around them
    class VisualEffectDocuments {
    public:
        // the document of a path (absolute, project-relative or assets-relative); null + `error`
        // when it is not a .vfx, is outside the project, or does not load (missing, not JSON, not
        // a Visual Effect). A newer version opens read-only.
        static std::shared_ptr<VisualEffectDocument> open(Project* project, const std::string& path, std::string* error = nullptr);
        // a new file (refused when it exists) holding `doc` (makeNewVisualEffect()'s when null; its
        // GUID kept when it has one, else a fresh one) and `files`, as one project undo step named
        // `stepName` (empty: "Create Visual Effect <file>")
        static std::shared_ptr<VisualEffectDocument> create(Project* project, const std::string& path, const vfx::VfxDocument* doc,
                                                            const std::string& stepName, std::string* error,
                                                            const std::vector<VfxFileWrite>& files = {});
        // the open document of an absolute path, null when none
        static std::shared_ptr<VisualEffectDocument> find(const std::filesystem::path& absolute);
        // These files changed (an undo or redo, a hot reload, a tool's write): the open documents
        // among them reload, and observers hear about every .vfx among them
        static void filesChanged(const std::vector<std::filesystem::path>& paths, VfxChangeOrigin origin = VfxChangeOrigin::History);
        // a file or directory moved in the editor: the open documents at or under it follow
        static void filesMoved(const std::filesystem::path& oldPath, const std::filesystem::path& newPath);
        static void closeAll();
        // called with the files a commit, its undo or its redo wrote (the MCP file sync)
        static void setFilesWrittenHook(std::function<void(const std::vector<std::filesystem::path>&)> hook);
        // called with each changed .vfx (absolute) and who changed it; returns an id for removeObserver
        static int addObserver(std::function<void(const std::filesystem::path&, VfxChangeOrigin)> observer);
        static void removeObserver(int id);
    };

}
