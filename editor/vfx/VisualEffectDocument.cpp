// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffectDocument.h"

#include "Project.h"
#include "VfxBuiltinResources.h"
#include "command/CommandHistory.h"
#include "command/CommandNames.h"
#include "command/type/WriteFilesCmd.h"
#include "titleart/TitleArtDocument.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"
#include "util/ProjectChecks.h"
#include "util/Util.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxPaths.h"

#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct VfxDocRegistry {
        Project* project = nullptr;
        fs::path projectPath;
        std::map<std::string, std::weak_ptr<vfxedit::VisualEffectDocument>> documents;
        std::function<void(const std::vector<fs::path>&)> filesWrittenHook;
        std::map<int, std::function<void(const fs::path&, vfxedit::VfxChangeOrigin)>> observers;
        int nextObserver = 1;
    };

    VfxDocRegistry& vfxDocRegistry() {
        static VfxDocRegistry* r = new VfxDocRegistry();
        return *r;
    }

    void vfxDocUseProject(Project* project) {
        VfxDocRegistry& reg = vfxDocRegistry();
        if (reg.project != project || reg.projectPath != project->getProjectPath()) {
            reg.documents.clear();
            reg.project = project;
            reg.projectPath = project->getProjectPath();
        }
    }

    bool vfxDocFail(std::string* error, const std::string& message) {
        if (error) *error = message;
        return false;
    }

    bool vfxDocIsInside(const fs::path& root, const fs::path& path, fs::path* relative) {
        const fs::path rel = path.lexically_normal().lexically_relative(root.lexically_normal());
        if (rel.empty() || *rel.begin() == "..") return false;
        if (relative) *relative = rel;
        return true;
    }

    std::string vfxDocKey(const fs::path& absolute) {
        return absolute.lexically_normal().generic_string();
    }

    // the absolute path of a project-relative, assets-relative or absolute path
    fs::path vfxDocAbsoluteOf(Project* project, const std::string& path, bool mustExist) {
        const fs::path root = project->getProjectPath().lexically_normal();
        const fs::path given = FileUtils::pathFromUtf8(path);
        fs::path absolute = given.is_absolute() ? given.lexically_normal() : (root / given).lexically_normal();
        std::error_code ec;
        if (mustExist && !given.is_absolute() && !fs::exists(absolute, ec)) {
            const fs::path asset = project->resolveAssetPath(given);
            if (!asset.empty() && fs::exists(asset, ec)) absolute = asset.lexically_normal();
        }
        return absolute;
    }

    // the form the asset database reads back from the file (anim::readClipGuid): 32 lowercase hex digits
    bool vfxDocIsGuid(const std::string& text) {
        if (text.size() != 32) return false;
        for (char c : text) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        return true;
    }

    std::string vfxDocIssueText(const vfx::Issue& issue) {
        return issue.path.empty() ? issue.message : issue.path + ": " + issue.message;
    }

    // the errors among `issues`, joined
    std::string vfxDocErrors(const std::vector<vfx::Issue>& issues) {
        std::string text;
        for (const vfx::Issue& issue : issues) {
            if (!issue.error) continue;
            text += (text.empty() ? "" : "; ") + vfxDocIssueText(issue);
        }
        return text;
    }

    // the extra files of a step as WriteFilesCmd items; false + `error` for one outside the project
    bool vfxDocFileItems(Project* project, const std::vector<vfxedit::VfxFileWrite>& files, std::vector<WriteFilesCmd::Item>& items,
                         std::string* error) {
        const fs::path root = project->getProjectPath();
        for (const vfxedit::VfxFileWrite& file : files) {
            const fs::path absolute = file.path.is_absolute() ? file.path.lexically_normal() : (root / file.path).lexically_normal();
            if (!vfxDocIsInside(root, absolute, nullptr)) {
                return vfxDocFail(error, "'" + FileUtils::pathToGenericUtf8(file.path) + "' is outside the project: write it inside it");
            }
            items.push_back({absolute, file.content});
        }
        return true;
    }

    void vfxDocAfterWrite(const std::vector<fs::path>& changed) {
        // files written beside the document (a .titleart a Lettering layer made) are resolved
        // through the asset database by the next preview or check: it learns them now
        VfxDocRegistry& reg = vfxDocRegistry();
        bool assets = false;
        std::vector<fs::path> titles;
        for (const fs::path& path : changed) {
            assets = assets || !Util::isVfxFile(FileUtils::pathToUtf8(path));
            if (Util::isTitleArtFile(FileUtils::pathToUtf8(path))) titles.push_back(path);
        }
        if (assets && reg.project) reg.project->refreshAssetDatabase(true);
        // an undo or redo of such a step puts the .titleart back: its open document reloads
        // (TitleSfx.h's sfxTitleFilesWritten, minus the asset refresh done above)
        if (!titles.empty()) {
            TitleArtDocument::filesChanged(titles);
            TitleArtDocument::notifyChanged(titles);
        }
        vfxedit::VisualEffectDocuments::filesChanged(changed);
        if (reg.project) vfxedit::reloadVfxRuntimeAssets(*reg.project, changed);
        if (vfxDocRegistry().filesWrittenHook) vfxDocRegistry().filesWrittenHook(changed);
    }

    vfxedit::VfxCommitResult vfxDocRefused(vfxedit::VfxCommitResult result, const std::string& code, const std::string& message) {
        result.ok = false;
        result.code = code;
        result.message = message;
        return result;
    }

}

vfx::VfxDocument vfxedit::makeNewVisualEffect() {
    vfx::VfxDocument doc;
    doc.duration = 2.0f;
    doc.paths.set("arc", vfx::makeTemplatePath("arc"));
    return doc;
}

// ---------------------------------------------------------------- registry

std::shared_ptr<vfxedit::VisualEffectDocument> vfxedit::VisualEffectDocuments::open(Project* project, const std::string& path, std::string* error) {
    if (!project || project->getProjectPath().empty()) {
        vfxDocFail(error, "no project is open");
        return nullptr;
    }
    if (!Util::isVfxFile(path)) {
        vfxDocFail(error, "'" + path + "' is not a .vfx file");
        return nullptr;
    }
    vfxDocUseProject(project);
    const fs::path absolute = vfxDocAbsoluteOf(project, path, true);
    fs::path relative;
    if (!vfxDocIsInside(project->getProjectPath(), absolute, &relative)) {
        vfxDocFail(error, "'" + path + "' is outside the project");
        return nullptr;
    }
    VfxDocRegistry& reg = vfxDocRegistry();
    auto it = reg.documents.find(vfxDocKey(absolute));
    if (it != reg.documents.end()) {
        if (std::shared_ptr<VisualEffectDocument> existing = it->second.lock()) return existing;
    }
    std::string text;
    if (!ProjectChecks::readFile(absolute, text)) {
        vfxDocFail(error, "cannot read '" + relative.generic_string() + "'");
        return nullptr;
    }
    auto document = std::make_shared<VisualEffectDocument>();
    document->project = project;
    document->filePath = absolute;
    document->relativePath = relative.generic_string();
    document->assetRelative = project->normalizeToAssetsRelative(absolute).generic_string();
    if (!document->load(text, error)) return nullptr;
    reg.documents[vfxDocKey(absolute)] = document;
    return document;
}

std::shared_ptr<vfxedit::VisualEffectDocument> vfxedit::VisualEffectDocuments::create(Project* project, const std::string& path, const vfx::VfxDocument* doc,
                                                                                      const std::string& stepName, std::string* error,
                                                                                      const std::vector<VfxFileWrite>& files) {
    if (!project || project->getProjectPath().empty()) {
        vfxDocFail(error, "no project is open");
        return nullptr;
    }
    if (!Util::isVfxFile(path)) {
        vfxDocFail(error, "'" + path + "' does not end in .vfx: name the new effect <name>.vfx");
        return nullptr;
    }
    vfxDocUseProject(project);
    const fs::path absolute = vfxDocAbsoluteOf(project, path, false);
    if (!vfxDocIsInside(project->getProjectPath(), absolute, nullptr)) {
        vfxDocFail(error, "'" + path + "' is outside the project");
        return nullptr;
    }
    std::error_code ec;
    if (fs::exists(absolute, ec)) {
        vfxDocFail(error, "'" + path + "' exists already: open it, or choose another name");
        return nullptr;
    }
    vfx::VfxDocument initial = doc ? *doc : makeNewVisualEffect();
    if (!vfxDocIsGuid(initial.guid)) initial.guid = AssetDatabase::generateGuid();
    std::string reason;
    if (!vfx::VfxCodec::canSave(initial, &reason)) {
        vfxDocFail(error, reason);
        return nullptr;
    }
    std::vector<vfx::Issue> issues;
    if (!vfx::validate(initial, issues)) {
        vfxDocFail(error, "the Visual Effect has errors: " + vfxDocErrors(issues));
        return nullptr;
    }
    // the built-in images it names come along in the same step (VfxBuiltinResources.h)
    std::vector<VfxFileWrite> withImages = files;
    missingBuiltinWriteItems(*project, initial, withImages);
    std::vector<WriteFilesCmd::Item> items;
    if (!vfxDocFileItems(project, withImages, items, error)) return nullptr;
    items.push_back({absolute, vfx::VfxCodec::write(initial)});
    auto* command = new WriteFilesCmd(std::move(items), &vfxDocAfterWrite);
    command->setName(stepName.empty() ? "Create Visual Effect " + CommandNames::file(absolute) : stepName);
    command->setNoMerge();
    auto failure = std::make_shared<std::string>();
    command->reportFailureTo(failure);
    if (!project->getProjectCommandHistory()->addCommand(command)) {
        vfxDocFail(error, "writing '" + path + "' failed" + (failure->empty() ? std::string() : " (" + *failure + ")"));
        return nullptr;
    }
    return open(project, FileUtils::pathToUtf8(absolute), error);
}

std::shared_ptr<vfxedit::VisualEffectDocument> vfxedit::VisualEffectDocuments::find(const fs::path& absolute) {
    auto it = vfxDocRegistry().documents.find(vfxDocKey(absolute));
    return it != vfxDocRegistry().documents.end() ? it->second.lock() : nullptr;
}

void vfxedit::reloadVfxRuntimeAssets(Project& project, const std::vector<fs::path>& paths) {
    for (const fs::path& path : paths) {
        if (!Util::isVfxFile(FileUtils::pathToUtf8(path))) continue;
        vfx::VfxEffectAsset::reload(FileUtils::pathToGenericUtf8(project.normalizeToAssetsRelative(path)));
    }
}

void vfxedit::VisualEffectDocuments::filesChanged(const std::vector<fs::path>& paths, VfxChangeOrigin origin) {
    VfxDocRegistry& reg = vfxDocRegistry();
    for (const fs::path& path : paths) {
        if (!Util::isVfxFile(FileUtils::pathToUtf8(path))) continue;
        VfxChangeOrigin used = origin;
        bool changed = true;
        auto it = reg.documents.find(vfxDocKey(path));
        if (it != reg.documents.end()) {
            if (std::shared_ptr<VisualEffectDocument> document = it->second.lock()) {
                changed = document->reloadFromDisk(origin, &used);
            } else {
                reg.documents.erase(it);
            }
        }
        if (!changed) continue;
        // an observer may add or remove observers
        std::vector<std::function<void(const fs::path&, VfxChangeOrigin)>> calls;
        for (const auto& entry : vfxDocRegistry().observers) calls.push_back(entry.second);
        for (const auto& call : calls) call(path.lexically_normal(), used);
    }
}

void vfxedit::VisualEffectDocuments::filesMoved(const fs::path& oldPath, const fs::path& newPath) {
    VfxDocRegistry& reg = vfxDocRegistry();
    const std::string oldKey = vfxDocKey(oldPath);
    std::vector<std::shared_ptr<VisualEffectDocument>> moved;
    for (auto it = reg.documents.begin(); it != reg.documents.end();) {
        std::shared_ptr<VisualEffectDocument> document = it->second.lock();
        if (!document) {
            it = reg.documents.erase(it);
            continue;
        }
        if (it->first == oldKey || it->first.compare(0, oldKey.size() + 1, oldKey + "/") == 0) {
            moved.push_back(document);
            it = reg.documents.erase(it);
        } else {
            ++it;
        }
    }
    for (const std::shared_ptr<VisualEffectDocument>& document : moved) {
        const fs::path rest = document->filePath.lexically_relative(oldPath.lexically_normal());
        const fs::path absolute = (rest == "." ? newPath : newPath / rest).lexically_normal();
        document->filePath = absolute;
        fs::path relative;
        if (document->project && vfxDocIsInside(document->project->getProjectPath(), absolute, &relative)) document->relativePath = relative.generic_string();
        if (document->project) document->assetRelative = document->project->normalizeToAssetsRelative(absolute).generic_string();
        reg.documents[vfxDocKey(absolute)] = document;
        document->notify(VfxChangeOrigin::History);
    }
}

void vfxedit::VisualEffectDocuments::closeAll() {
    vfxDocRegistry().documents.clear();
}

void vfxedit::VisualEffectDocuments::setFilesWrittenHook(std::function<void(const std::vector<fs::path>&)> hook) {
    vfxDocRegistry().filesWrittenHook = std::move(hook);
}

int vfxedit::VisualEffectDocuments::addObserver(std::function<void(const fs::path&, VfxChangeOrigin)> observer) {
    VfxDocRegistry& reg = vfxDocRegistry();
    const int id = reg.nextObserver++;
    reg.observers[id] = std::move(observer);
    return id;
}

void vfxedit::VisualEffectDocuments::removeObserver(int id) {
    vfxDocRegistry().observers.erase(id);
}

// ---------------------------------------------------------------- document

bool vfxedit::VisualEffectDocument::load(const std::string& newText, std::string* loadError) {
    vfx::VfxDocument parsed;
    std::vector<vfx::Issue> found;
    if (!vfx::VfxCodec::read(newText, parsed, found)) {
        const std::string errors = vfxDocErrors(found);
        error = relativePath + ": not a valid Visual Effect" + (errors.empty() ? std::string() : " (" + errors + ")");
        return vfxDocFail(loadError, error);
    }
    error.clear();
    std::string reason;
    readOnlyMessage = vfx::VfxCodec::canSave(parsed, &reason) ? std::string() : reason;
    vfx::validate(parsed, found);
    fileText = newText;
    value = std::move(parsed);
    loadIssues = std::move(found);
    documentRevision++;
    return true;
}

bool vfxedit::VisualEffectDocument::reloadFromDisk(VfxChangeOrigin origin, VfxChangeOrigin* used) {
    if (used) *used = origin;
    std::string newText;
    if (!ProjectChecks::readFile(filePath, newText)) {
        error = "'" + relativePath + "' does not exist any more";
        writing.clear();
        notify(origin);
        return true;
    }
    if (newText == fileText && error.empty()) return false;
    // this document's own commit keeps the merge epoch (a drag's commits merge) and its origin;
    // anything else is an undo, a redo or an outside edit
    const bool own = !writing.empty() && newText == writing;
    if (own) origin = writingOrigin;
    if (used) *used = origin;
    writing.clear();
    std::string loadError;
    load(newText, &loadError);
    if (!own) mergeEpoch++;
    notify(origin);
    return true;
}

void vfxedit::VisualEffectDocument::reload(VfxChangeOrigin origin) {
    reloadFromDisk(origin, nullptr);
}

vfxedit::VfxCommitResult vfxedit::VisualEffectDocument::commit(const vfx::VfxDocument& next, const std::string& stepName, const std::string& mergeKey,
                                                                VfxChangeOrigin origin) {
    VfxCommitOptions options;
    options.stepName = stepName;
    options.mergeKey = mergeKey;
    options.origin = origin;
    return commit(next, options);
}

vfxedit::VfxCommitResult vfxedit::VisualEffectDocument::commit(const vfx::VfxDocument& next, const VfxCommitOptions& options) {
    VfxCommitResult result;
    result.rev = documentRevision;
    if (!editable()) return vfxDocRefused(result, "read_only", "'" + relativePath + "' is read-only: " + readOnlyMessage + ". Nothing was applied.");
    if (options.expectRev >= 0 && (uint64_t)options.expectRev != documentRevision) {
        return vfxDocRefused(result, "rev_mismatch", "'" + relativePath + "' is at rev " + std::to_string(documentRevision) + ", not " +
                                                         std::to_string(options.expectRev) + ": read it again with get_vfx. Nothing was applied.");
    }
    vfx::VfxDocument copy = next;
    // the file's GUID; one the file does not hold yet is the asset database's, else a new one
    if (vfxDocIsGuid(value.guid)) {
        copy.guid = value.guid;
    } else {
        const std::string known = project ? project->getAssetDatabase().getGuid(fs::path(relativePath)) : std::string();
        copy.guid = vfxDocIsGuid(known) ? known : AssetDatabase::generateGuid();
    }
    std::string reason;
    if (!vfx::VfxCodec::canSave(copy, &reason)) return vfxDocRefused(result, "read_only", reason + ". Nothing was applied.");
    const bool valid = vfx::validate(copy, result.issues);
    result.text = vfx::VfxCodec::write(copy);
    result.changed = result.text != fileText;
    if (!valid) {
        return vfxDocRefused(result, "invalid", "the Visual Effect has errors: " + vfxDocErrors(result.issues) + ". Nothing was applied.");
    }
    // an edit that names a built-in image the project lacks writes it in the same step
    // (VfxBuiltinResources.h: New From Starter, a preset's layer, a chosen Pattern)
    std::vector<VfxFileWrite> files = options.files;
    if (result.changed && project) missingBuiltinWriteItems(*project, copy, files);
    std::vector<WriteFilesCmd::Item> items;
    std::string itemError;
    if (!vfxDocFileItems(project, files, items, &itemError)) return vfxDocRefused(result, "bad_path", itemError + ". Nothing was applied.");
    if (options.dryRun || (!result.changed && items.empty())) {
        result.ok = true;
        return result;
    }

    std::string onDisk;
    if (ProjectChecks::readFile(filePath, onDisk) && onDisk != fileText) {
        reload(VfxChangeOrigin::Disk);
        result.rev = documentRevision;
        return vfxDocRefused(result, "changed_on_disk", "'" + relativePath +
                                                            "' changed on disk since it was read: it was reloaded, make the edit again. Nothing was applied.");
    }
    items.push_back({filePath, result.text});
    auto* command = new WriteFilesCmd(std::move(items), &vfxDocAfterWrite);
    writing = result.text;
    writingOrigin = options.origin;
    command->setName(options.stepName.empty() ? "Edit Visual Effect " + CommandNames::file(filePath) : options.stepName);
    if (options.mergeKey.empty()) command->setNoMerge();
    else command->setMergeKey(relativePath + "\n" + std::to_string(mergeEpoch) + "\n" + options.mergeKey);
    auto failure = std::make_shared<std::string>();
    command->reportFailureTo(failure);
    const bool added = project->getProjectCommandHistory()->addCommand(command);
    writing.clear();
    result.rev = documentRevision;
    if (!added) {
        return vfxDocRefused(result, "write_failed", "writing '" + relativePath + "' failed" + (failure->empty() ? std::string() : " (" + *failure + ")") +
                                                         ". Nothing was applied.");
    }
    result.ok = true;
    return result;
}

int vfxedit::VisualEffectDocument::addListener(std::function<void(VfxChangeOrigin)> listener) {
    const int id = nextListener++;
    listeners[id] = std::move(listener);
    return id;
}

void vfxedit::VisualEffectDocument::removeListener(int id) {
    listeners.erase(id);
}

void vfxedit::VisualEffectDocument::notify(VfxChangeOrigin origin) {
    // a listener may remove itself
    std::vector<std::function<void(VfxChangeOrigin)>> calls;
    for (const auto& entry : listeners) calls.push_back(entry.second);
    for (const auto& call : calls) call(origin);
}
