// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPERENGINE_EDITOR_PROJECTFILELIST_H
#define JASPERENGINE_EDITOR_PROJECTFILELIST_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // The files Project::findProjectFiles lists (every regular file of the project its walk keeps),
    // kept current from the file watcher's journal instead of walking the tree on every call
    // (issue #515: the shader-key collection walked the project hundreds of times a session).
    //
    // A call first takes the watcher's barrier (FileWatchService::flushJournal: every change that
    // completed on disk before it is journaled; FSEvents' once per editor frame), then applies what
    // the journal holds since the last call. Without a native watcher that can vouch for that (none,
    // off, polling, a barrier that timed out) the list is walked again, as before. The first list is
    // walked on a worker (prime(), when the project opens). A watcher overflow costs no walk here
    // (the service rescans that folder and journals what it found); falling behind the journal, a
    // changed project.yaml or tests.yaml below the root (they decide which folders are walked) and a
    // change of the Excluded Folders (ExcludedFolders::version, read on every call, whoever calls:
    // findProjectFiles, the model usage's background refresh, ProjectChecks) walk again.
    //
    // The project walk leaves out the folders the watcher does (watch::isExcludedName). When the
    // walk met a link, the whole project is walked on every call (a link's events come under another
    // path).
    //
    // Main thread only, except the walk prime() runs.
    class ProjectFileList {
    public:
        struct Walked {
            std::vector<std::string> files;          // project-relative, generic UTF-8
            // the folders the project walk leaves out that ProjectChecks' walk enters (a nested
            // project, Recordings, EditorSettings, a Tests root): walked by checksFiles
            std::vector<std::string> checksOnlyFolders;
            bool linked = false;                     // met a link: no journal
        };
        // The project walk of `relativeFolder` ("" = the project): what findProjectFiles keeps
        using Walk = std::function<Walked(const std::string& relativeFolder)>;
        // Whether the walk keeps this project-relative path (its folders' names and rules)
        using Keeps = std::function<bool(const std::string& relative)>;

        ProjectFileList();
        ~ProjectFileList();
        ProjectFileList(const ProjectFileList&) = delete;
        ProjectFileList& operator=(const ProjectFileList&) = delete;

        // The project
        void setProject(const std::filesystem::path& root, const Walk& walk, const Keeps& keeps);
        // Walks the project on a worker now, so the first files() takes no walk
        void prime();
        // prime()'s walk is still running: files() now would wait for it (a reader that can come back
        // next frame asks this first)
        bool priming() const;
        void clear();

        // Every file, sorted. Applies the journal, or walks (on this thread) when it cannot.
        // `barrier` false: what the journal holds now, without waiting for the watcher's barrier (a
        // reader that runs again later, like a background refresh: a change still on its way to the
        // journal comes with its next call)
        const std::vector<std::string>& files(bool barrier = true);
        // Bumped whenever a file is added, removed, renamed or written (by the journal), and on every walk
        uint64_t version() const { return listVersion; }
        // The serial of a file's last change: equal serials, equal content (0: not listed). Only
        // while vouched(): a list walked because nothing vouched gives every file a new one
        uint64_t serialOf(const std::string& relative) const;
        // The last files() came from the journal (or a walk it can follow from)
        bool vouched() const { return journalVouched; }

        // ProjectChecks::findProjectFiles of the project (its rules: only watch::isExcludedName's and
        // Excluded folders left out), absolute and sorted: this list, the folders only it enters walked.
        // False when this list cannot answer (no journal, a link): the caller walks
        // (`base`: the root as the caller names it, which the paths start with)
        bool checksFiles(const std::filesystem::path& base, const std::vector<std::string>& extensions, std::vector<std::filesystem::path>& out,
                         const std::function<std::vector<std::filesystem::path>(const std::filesystem::path&)>& walkFolder);
        // The list of the project at `root` (the open one's), or null (main thread)
        static ProjectFileList* forRoot(const std::filesystem::path& root);

        struct Stats {
            size_t walks = 0;         // whole-project walks (prime's included)
            size_t journalReads = 0;  // calls answered from the journal
            size_t changesApplied = 0;
        };
        const Stats& stats() const { return counters; }

    private:
        struct PrimeResult;

        std::filesystem::path root;
        Walk walk;
        Keeps keeps;
        uint64_t rules = 0;
        bool valid = false;
        bool linked = false;
        bool journalVouched = false;
        bool barrierTaken = false;
        uint64_t barrierFrame = 0;
        uint64_t cursor = 0;
        uint64_t nextSerial = 1;
        uint64_t listVersion = 0;
        std::map<std::string, uint64_t> entries;   // relative -> serial of its last change
        std::vector<std::string> checksOnly;
        std::vector<std::string> sorted;
        bool sortedDirty = true;
        Stats counters;
        std::shared_ptr<PrimeResult> pending;

        bool journalUsable() const;
        void adopt(Walked walked, uint64_t journalCursor);
        void walkNow();
        bool takePrime();
        // false: walk again
        bool applyJournal(bool barrier);
        void addFolder(const std::string& relative);
        void eraseUnder(const std::string& relative);
        void touched();
    };

}

#endif // JASPERENGINE_EDITOR_PROJECTFILELIST_H
