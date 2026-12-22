// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's version control UI (docs/specs/S29-version-control.md R12, R27-R32): the Commit,
// History, Scene Diff and Conflicts windows, the text diff viewer, the menus' actions with the
// reasons disabled items give, the status bar's branch segment, the Inspector's lock banner, the
// confirmations (a revert of unsaved documents, a save of a read-only file) and lock-on-edit.
// App owns one; everything here runs on the main thread, every VCS process off it.
//
// Lock-on-edit asks after the edit (the edit is in the history already): its prompts are advisory
// modals (EditorModal::Role::Advisory) that refuse no agent edit, and what was answered holds for
// the session, which ends when the project closes or editor.vcs.lock_on_edit is written.

#include "vcs/VcsTypes.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
    enum class LockOnEdit : int;    // AppSettings.h
}

namespace jasperengine::editor::vcs {

    class VcsCommitWindow;
    class VcsHistoryWindow;
    class SceneDiffWindow;
    class VcsConflictsWindow;

    // Assets > Version Control and the Project window's and Hierarchy's context menus (R29)
    enum class VcsAction : uint8_t { Commit, Revert, Lock, Unlock, ShowHistory, DiffAgainstBaseline, Refresh };

    class VcsUi {
    public:
        static constexpr const char* COMMIT_WINDOW = "Commit";
        static constexpr const char* HISTORY_WINDOW = "History";
        static constexpr const char* SCENE_DIFF_WINDOW = "Scene Diff";
        static constexpr const char* CONFLICTS_WINDOW = "Conflicts";

        explicit VcsUi(Project* project);
        ~VcsUi();

        // Every frame, before the windows draw: the service's snapshot, the diffs the consumers
        // watch, lock-on-edit
        void update();
        // Every frame: the windows and dialogs
        void show();

        // ---- menus (R29)
        // Whether an action applies to these files; false with *why (the disabled item's tooltip)
        bool canRun(VcsAction action, const std::vector<std::filesystem::path>& files, std::string* why) const;
        void run(VcsAction action, const std::vector<std::filesystem::path>& files, uint32_t sceneId = 0);
        // The Version Control submenu of a context menu (Project window, Hierarchy)
        void drawContextMenu(const std::vector<std::filesystem::path>& files, uint32_t sceneId = 0);

        void openCommit(const std::vector<std::filesystem::path>& preselect = {});
        void openHistory(const std::filesystem::path& file = {});
        // a scene or prefab against a revision (HEAD: the baseline)
        void openSceneDiff(uint32_t sceneId, const std::string& rev = "HEAD");
        void openConflicts();
        // a text diff of a file against a revision
        void openTextDiff(const std::filesystem::path& file, const std::string& rev = "HEAD");
        void toggleWindow(const char* name);
        bool isWindowOpen(const char* name) const;

        // ---- the status bar (R29): branch, ahead/behind, provider, last error; a click opens Commit
        void drawStatusBarSegment();

        // ---- the Inspector (R28): true while the files are locked by someone else (read only)
        bool drawLockBanner(const std::vector<std::filesystem::path>& files);

        // ---- Conflicts: a conflicted scene refuses to open until it is resolved (R19)
        bool isConflicted(const std::filesystem::path& file) const;

        // ---- R12: a save refused because the file is read only (an unlocked lockable file)
        void offerReadOnlySave(const std::filesystem::path& file, std::function<void()> retrySave);

        Project* getProject() const { return project; }

        // A modal question with its choices, after the ones already asked (a null action: Cancel)
        void ask(std::string title, std::string message, std::vector<std::pair<std::string, std::function<void()>>> choices);

        // ---- R12 lock-on-edit for MCP: looks at the edits made so far, then says once what it did
        // about them and about locks that failed since (a prompt it opened, files edited without a
        // lock or being locked); "" when nothing
        std::string takeLockNotices();
        // The session's lock-on-edit answers are forgotten (a write of editor.vcs.lock_on_edit)
        static void forgetLockAnswers();
        // A dialog waits for its first frames (a headless editor gets no other reason to draw)
        bool wantsFrame() const;

    private:
        struct Dialog;
        // an edit lock-on-edit undoes with Undo the Edit: a step of a scene's history, or of the
        // project's (sceneId 0)
        struct LockStep {
            uint32_t sceneId = 0;
            uint64_t id = 0;
        };
        struct LockEdit {
            std::filesystem::path file;
            LockStep step;
        };
        enum class LockPrompt : uint8_t { None, Lock, LockedByOther, LockFailed };

        void drawDialogs();
        void drawTextDiff();
        void startRevert(const std::vector<std::filesystem::path>& files);
        void lockOnEdit();
        std::vector<LockEdit> collectEdits();
        void lockFile(const std::filesystem::path& file, std::function<void(bool)> done);
        void lockFiles(const std::vector<std::filesystem::path>& files, const std::vector<LockStep>& steps);
        void askAboutLock(LockPrompt kind, const std::vector<std::filesystem::path>& files, const std::vector<LockStep>& steps,
                          const std::string& detail);
        void composeLockPrompt(Dialog& dialog);
        std::string undoRefusal(const std::vector<LockStep>& steps) const;
        void undoSteps(const std::vector<LockStep>& steps);
        void forgetSession(bool projectChanged);

        Project* project;
        std::unique_ptr<VcsCommitWindow> commitWindow;
        std::unique_ptr<VcsHistoryWindow> historyWindow;
        std::unique_ptr<SceneDiffWindow> sceneDiffWindow;
        std::unique_ptr<VcsConflictsWindow> conflictsWindow;
        std::vector<std::unique_ptr<Dialog>> dialogs;

        // the text diff viewer
        bool textDiffOpen = false;
        std::filesystem::path textDiffFile;
        std::string textDiffRev;
        std::string textDiff;
        bool textDiffPending = false;

        bool dialogWaiting = false;             // the front dialog's popup opened this frame
        bool dialogBlocked = false;             // ... or waits for another popup to close
        bool appFocused = true;

        // lock-on-edit: each document's dirty state last look, and what the session answered
        std::map<uint32_t, bool> wasModified;
        std::set<std::filesystem::path> editAnyway;        // locked by someone else: edit anyway
        std::set<std::filesystem::path> editWithoutLock;   // Edit Without Lock
        std::set<std::filesystem::path> toldWithoutLock;   // Off: said once that it was edited without a lock
        std::set<std::filesystem::path> asking;            // in a prompt not answered yet
        std::optional<LockOnEdit> sessionMode;              // the All Files buttons: Auto or Off until the project closes
        // the newest project-history command looked at (Command::serial): undo and redo bring back
        // older ones, which are no new edit
        unsigned long long metaMark = 0;
        std::vector<std::string> lockNotices;              // for takeLockNotices
        std::filesystem::path sessionProject;
        uint64_t answersGeneration = 0;
    };

}
