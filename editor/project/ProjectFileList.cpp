// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "project/ProjectFileList.h"

#include "asset/ExcludedFolders.h"
#include "io/watch/FileWatchService.h"
#include "io/watch/LinkedFolders.h"
#include "jobs/JobSystem.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <chrono>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // The journal barrier's limit. A drain (inotify, ReadDirectoryChangesW) takes well under a
    // millisecond; FSEvents' barrier waits for its marker file, at the stream's 50 ms latency and
    // longer on a loaded machine. Past it the list walks, as a walk takes about as long
    constexpr std::chrono::milliseconds PROJECT_FILE_LIST_FLUSH{1000};

    // A file whose presence decides which folders the project walk enters (a nested project, a
    // Tests folder): a change of one walks again
    bool projectFileListDecidesFolders(const std::string& relative) {
        const size_t slash = relative.rfind('/');
        const std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
        if (name == "tests.yaml") return true;
        return name == "project.yaml" && slash != std::string::npos;
    }

    // the open project's list (main thread)
    ProjectFileList* projectFileListOpen = nullptr;

    std::string projectFileListLowerExtension(const std::string& path) {
        const size_t slash = path.rfind('/');
        const size_t dot = path.rfind('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
        std::string ext = path.substr(dot);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return ext;
    }

    // `relative` is a link, or reached through one
    bool projectFileListThroughLink(const fs::path& root, const std::string& relative) {
        fs::path path = root;
        for (const fs::path& part : FileUtils::pathFromUtf8(relative)) {
            path /= part;
            std::error_code ec;
            if (fs::is_symlink(fs::symlink_status(path, ec))) return true;
        }
        return false;
    }

    // A link among the entries of `folder`. The watcher's index follows a link where a folder was
    // (a folder renamed and a link to it put in its place, within the coalescing window): it sees
    // the same names, so nothing is journaled for them, and only the new folder is. The walk does
    // not enter a link to a folder of the project: such a folder arriving is checked for one beside it
    bool projectFileListLinkBeside(const fs::path& folder) {
        std::error_code ec;
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            if (watch::isLink(*it)) return true;
        }
        return false;
    }

    bool projectFileListUnder(const std::string& path, const std::string& folder) {
        return folder.empty() || (path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/');
    }

}

struct ProjectFileList::PrimeResult {
    jobs::Task<void> task;
    Walked walked;
    uint64_t cursor = 0;
    uint64_t rules = 0;
    fs::path root;
};

ProjectFileList::ProjectFileList() = default;

ProjectFileList::~ProjectFileList() {
    if (pending) pending->task.wait();
    if (projectFileListOpen == this) projectFileListOpen = nullptr;
}

ProjectFileList* ProjectFileList::forRoot(const fs::path& rootIn) {
    if (!projectFileListOpen || projectFileListOpen->root.empty()) return nullptr;
    std::error_code ec;
    const fs::path normal = rootIn.lexically_normal();
    if (normal == projectFileListOpen->root.lexically_normal() || fs::equivalent(normal, projectFileListOpen->root, ec)) return projectFileListOpen;
    return nullptr;
}

bool ProjectFileList::checksFiles(const fs::path& base, const std::vector<std::string>& extensions, std::vector<fs::path>& out,
                                  const std::function<std::vector<fs::path>(const fs::path&)>& walkFolder) {
    const std::vector<std::string>& all = files();
    if (!journalVouched) return false;
    out.clear();
    for (const std::string& file : all) {
        const std::string ext = projectFileListLowerExtension(file);
        if (std::find(extensions.begin(), extensions.end(), ext) != extensions.end()) out.push_back(base / FileUtils::pathFromUtf8(file));
    }
    for (const std::string& folder : checksOnly) {
        for (fs::path& file : walkFolder(base / FileUtils::pathFromUtf8(folder))) out.push_back(std::move(file));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

void ProjectFileList::setProject(const fs::path& rootIn, const Walk& walkIn, const Keeps& keepsIn) {
    if (pending) pending->task.wait();
    pending.reset();
    root = rootIn;
    walk = walkIn;
    keeps = keepsIn;
    clear();
    rules = ExcludedFolders::version();
    projectFileListOpen = root.empty() ? (projectFileListOpen == this ? nullptr : projectFileListOpen) : this;
}

void ProjectFileList::clear() {
    valid = false;
    barrierTaken = false;
    entries.clear();
    checksOnly.clear();
    sorted.clear();
    sortedDirty = true;
    linked = false;
}

bool ProjectFileList::journalUsable() const {
    // a native watcher (inotify, ReadDirectoryChangesW, FSEvents): each has a barrier. The polling
    // one's is a walk of the project, which is what this list saves
    const FileWatchService& watcher = FileWatchService::get();
    if (!watcher.isAttached() || watcher.stats().state != FileWatchService::State::Watching) return false;
    const fs::path watched = watcher.getRoot();
    std::error_code ec;
    return !watched.empty() && (watched == root || fs::equivalent(watched, root, ec));
}

void ProjectFileList::prime() {
    if (root.empty() || !walk || pending) return;
    auto result = std::make_shared<PrimeResult>();
    result->root = root;
    result->rules = rules;
    // changes from here on are in the journal: the first files() applies them on top of the walk
    result->cursor = FileWatchService::get().journalHead();
    jobs::SubmitOptions options;
    options.name = "project-file-list";
    // (the task is waited for before the result goes: takePrime, setProject, the destructor)
    PrimeResult* out = result.get();
    result->task = jobs::submit([out, walkFn = walk]() { out->walked = walkFn(""); }, options);
    pending = std::move(result);
}

bool ProjectFileList::priming() const {
    return pending && !pending->task.isReady();
}

bool ProjectFileList::takePrime() {
    if (!pending) return false;
    std::shared_ptr<PrimeResult> result = std::move(pending);
    pending.reset();
    result->task.wait();
    if (result->task.status() != jobs::TaskStatus::Completed || result->root != root || result->rules != rules) return false;
    counters.walks++;
    adopt(std::move(result->walked), result->cursor);
    return true;
}

void ProjectFileList::adopt(Walked walked, uint64_t journalCursor) {
    entries.clear();
    for (std::string& file : walked.files) entries.emplace(std::move(file), nextSerial++);
    checksOnly = std::move(walked.checksOnlyFolders);
    linked = walked.linked;
    cursor = journalCursor;
    valid = true;
    touched();
}

void ProjectFileList::walkNow() {
    const uint64_t journalCursor = FileWatchService::get().journalHead();
    counters.walks++;
    adopt(walk(""), journalCursor);
}

void ProjectFileList::touched() {
    listVersion++;
    sortedDirty = true;
}

uint64_t ProjectFileList::serialOf(const std::string& relative) const {
    const auto it = entries.find(relative);
    return it != entries.end() ? it->second : 0;
}

void ProjectFileList::eraseUnder(const std::string& relative) {
    bool changed = entries.erase(relative) > 0;
    for (auto it = entries.lower_bound(relative + "/"); it != entries.end() && projectFileListUnder(it->first, relative);) {
        it = entries.erase(it);
        changed = true;
    }
    if (changed) touched();
}

void ProjectFileList::addFolder(const std::string& relative) {
    // the folder's own name and rules (a nested project, an Excluded Folder): asked of a file in it.
    // One the project walk leaves out but ProjectChecks' may enter (Recordings arriving): walked again
    if (!keeps(relative)) return;
    if (!keeps(relative + "/_")) {
        valid = false;
        return;
    }
    Walked walked = walk(relative);
    if (walked.linked) {
        // a link arrived: from now on the whole walk decides
        valid = false;
        return;
    }
    for (std::string& file : walked.files) entries[std::move(file)] = nextSerial++;
    for (std::string& folder : walked.checksOnlyFolders) checksOnly.push_back(std::move(folder));
    touched();
}

bool ProjectFileList::applyJournal(bool barrier) {
    // The barrier: every change completed on disk before it is in the journal. A drain is taken on
    // every call; FSEvents' (a marker's trip through fseventsd) once per editor frame: what the editor
    // writes is journaled as it writes (reportEditorWrite), and what another program completed
    // before the frame is in by its first call
    FileWatchService& watcher = FileWatchService::get();
    const bool drain = watcher.flushIsDrain();
    const uint64_t frame = watcher.pumpCount();
    if (barrier && (drain || !barrierTaken || frame != barrierFrame)) {
        if (!watcher.flushJournal(PROJECT_FILE_LIST_FLUSH)) return false;
        barrierTaken = true;
        barrierFrame = frame;
    }
    bool fellBehind = false;
    const std::vector<FileChange> changes = watcher.journalSince(cursor, SIZE_MAX, &fellBehind);
    if (fellBehind) return false;
    const auto relativeOf = [this](const fs::path& path, std::string& out) {
        const fs::path rel = path.lexically_normal().lexically_relative(root);
        if (rel.empty()) return false;
        out = FileUtils::pathToGenericUtf8(rel);
        return out != "." && out.rfind("..", 0) != 0;
    };
    for (const FileChange& change : changes) {
        // a watcher overflow (inotify's queue, ReadDirectoryChangesW's buffer, FSEvents' MustScanSubDirs
        // or dropped events): the service rescanned that folder against its index, on its own thread,
        // and journaled what it found right after this entry
        if (change.kind == FileChangeKind::Rescan) continue;
        std::string rel;
        std::string oldRel;
        const bool inside = relativeOf(change.path, rel);
        const bool oldInside = change.kind == FileChangeKind::Moved && relativeOf(change.oldPath, oldRel);
        if ((inside && projectFileListDecidesFolders(rel)) || (oldInside && projectFileListDecidesFolders(oldRel))) return false;
        // a link arriving (a folder moved and a link to it put in its place, a file link): the walk
        // lists what a link leads to once, by its real path (LinkedDirectoryIterator,
        // normalizeToProjectRelative), which the journal's names cannot tell: from now on it walks
        // (the watcher of a linked folder names its files through the link: any part of the path)
        const bool folderArrived = inside && change.directory && (change.kind == FileChangeKind::Added || change.kind == FileChangeKind::Moved);
        if (inside && change.kind != FileChangeKind::Removed &&
            (projectFileListThroughLink(root, rel) || (folderArrived && projectFileListLinkBeside((root / FileUtils::pathFromUtf8(rel)).parent_path())))) {
            linked = true;
            valid = false;
            return false;
        }
        counters.changesApplied++;
        switch (change.kind) {
            case FileChangeKind::Added:
            case FileChangeKind::Modified:
                if (!inside) break;
                if (change.directory) {
                    if (change.kind == FileChangeKind::Added) addFolder(rel);
                } else if (keeps(rel)) {
                    entries[rel] = nextSerial++;
                    touched();
                }
                break;
            case FileChangeKind::Removed:
                if (inside) eraseUnder(rel);
                break;
            case FileChangeKind::Moved:
                if (oldInside) eraseUnder(oldRel);
                if (!inside) break;
                if (change.directory) {
                    addFolder(rel);
                } else if (keeps(rel)) {
                    entries[rel] = nextSerial++;
                    touched();
                }
                break;
            case FileChangeKind::Rescan:
                break;
        }
        if (!valid) return false;
    }
    counters.journalReads++;
    return true;
}

const std::vector<std::string>& ProjectFileList::files(bool barrier) {
    if (root.empty() || !walk) {
        sorted.clear();
        return sorted;
    }
    // the Excluded Folders decide what the walk keeps: a change (the setting, its undo, the MCP
    // tool, project.yaml reloaded) is read here, by every caller, not left to the next listing
    const uint64_t excludedVersion = ExcludedFolders::version();
    if (excludedVersion != rules) {
        rules = excludedVersion;
        valid = false;
    }
    const bool usable = journalUsable();
    if (!usable || linked) {
        // nothing vouches for what changed: walked as before, every call (once the walk meets no
        // link any more, the journal follows on from it)
        if (pending) {
            pending->task.wait();
            pending.reset();
        }
        walkNow();
        if (!usable || linked) {
            valid = false;
            journalVouched = false;
        }
    } else if (!valid) {
        // the walk prime() started (or one now), then what the journal holds since it began
        if (!takePrime()) walkNow();
        if (!applyJournal(true)) walkNow();
    } else if (!applyJournal(barrier)) {
        walkNow();
    }
    if (valid) journalVouched = !linked;
    if (sortedDirty) {
        // (a map: sorted and unique already)
        sorted.clear();
        sorted.reserve(entries.size());
        for (const auto& [path, serial] : entries) sorted.push_back(path);
        sortedDirty = false;
    }
    return sorted;
}
