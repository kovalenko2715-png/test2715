// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PostProcessingProfileAssetCmd.h"

#include "DocumentFile.h"
#include "PostProcessingProfileAssets.h"
#include "Out.h"
#include "Project.h"
#include "asset/AssetTypes.h"
#include "command/CommandNames.h"
#include "render/PostProcessingProfile.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"

#include <system_error>

using namespace jasperengine;

namespace fs = std::filesystem;

editor::PostProcessingProfileAssetCmd::PostProcessingProfileAssetCmd(Project* project, std::string path, std::string before, std::string after, Guid guid)
    : project(project), path(PostProcessingProfileLibrary::normalizeKey(path)), before(std::move(before)), after(std::move(after)), guid(guid) {
}

editor::PostProcessingProfileAssetCmd* editor::PostProcessingProfileAssetCmd::edit(Project* project, const std::string& path, const PostProcessingProfileData& before,
                                                             const PostProcessingProfileData& after) {
    std::string beforeText = PostProcessingProfileIO::write(before);
    std::string afterText = PostProcessingProfileIO::write(after);
    if (beforeText == afterText) return nullptr;
    return new PostProcessingProfileAssetCmd(project, path, std::move(beforeText), std::move(afterText));
}

editor::PostProcessingProfileAssetCmd* editor::PostProcessingProfileAssetCmd::create(Project* project, const std::string& path, const PostProcessingProfileData& data) {
    return new PostProcessingProfileAssetCmd(project, path, std::string(), PostProcessingProfileIO::write(data), Guid::parse(AssetDatabase::generateGuid()));
}

std::string editor::PostProcessingProfileAssetCmd::freePath(const Project& project, const std::string& folder, const std::string& name) {
    std::string base = folder;
    while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
    if (!base.empty()) base += "/";
    const std::string stem = name.empty() ? std::string("New Post-processing Profile") : name;
    std::error_code ec;
    std::string candidate = base + stem + PostProcessingProfileIO::EXTENSION;
    for (int i = 1; fs::exists(project.getAssetsPath() / FileUtils::pathFromUtf8(candidate), ec); i++)
        candidate = base + stem + " " + std::to_string(i) + PostProcessingProfileIO::EXTENSION;
    return candidate;
}

fs::path editor::PostProcessingProfileAssetCmd::file() const {
    return project->getAssetsPath() / FileUtils::pathFromUtf8(path);
}

bool editor::PostProcessingProfileAssetCmd::apply(const std::string& text, bool undoing) {
    const fs::path target = file();
    std::error_code ec;
    if (text.empty()) {
        // undoing the creation: the file and its meta go, the asset leaves the database, and
        // every volume using it reads it as missing again
        const fs::path relative = project->getAssetDatabase().toRelative(target);
        fs::remove(target, ec);
        fs::remove(project->getProjectPath() / AssetTypes::metaPathFor(relative.generic_string()), ec);
        project->getAssetDatabase().removeAssets(target);
        if (createdFolder && fs::is_empty(target.parent_path(), ec)) fs::remove(target.parent_path(), ec);
        postprofiles::profileChanged(*project, path);
        return true;
    }

    const bool created = !fs::exists(target, ec);
    if (created && !undoing && before.empty()) createdFolder = !fs::exists(target.parent_path(), ec);
    const io::WriteResult written = DocumentFiles::write(target, text);
    if (!written.ok()) {
        Out::error("%s", DocumentFiles::saveFailureMessage(target, written).c_str());
        return false;
    }
    if (created && !guid.isNull()) {
        project->getAssetDatabase().registerAsset(target, guid.str());
    }

    PostProcessingProfileData data;
    if (PostProcessingProfileIO::parse(text, data)) {
        postprofiles::profileWritten(*project, path, data);
    } else {
        postprofiles::profileChanged(*project, path);
    }
    return true;
}

bool editor::PostProcessingProfileAssetCmd::execute() {
    return apply(after, false);
}

void editor::PostProcessingProfileAssetCmd::undo() {
    if (!apply(before, true)) undoProblem = "Could not write " + path + " back";
}

bool editor::PostProcessingProfileAssetCmd::mergeWith(Command* olderCommand) {
    // the history merges a newer command into the step before it: this one takes over its state
    PostProcessingProfileAssetCmd* older = dynamic_cast<PostProcessingProfileAssetCmd*>(olderCommand);
    if (!older || older->project != project || older->path != path || older->before.empty() || before.empty()) {
        return false;
    }
    before = older->before;
    return true;
}

std::vector<editor::Command::Touched> editor::PostProcessingProfileAssetCmd::touchedPaths(bool undo) const {
    std::vector<Touched> out;
    // an undone creation removes the file (the entry) and its meta, anything else writes bytes
    const bool removes = undo && before.empty();
    out.push_back({file(), removes});
    if (removes) {
        const fs::path relative = project->getAssetDatabase().toRelative(file());
        out.push_back({project->getProjectPath() / AssetTypes::metaPathFor(relative.generic_string()), true});
    }
    return out;
}

std::string editor::PostProcessingProfileAssetCmd::describe() const {
    return (before.empty() ? "Create Post-processing Profile " : "Edit Post-processing Profile ") + CommandNames::file(path);
}
