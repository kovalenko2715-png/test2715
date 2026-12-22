// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleEdits.h"

#include "Project.h"
#include "asset/Guid.h"
#include "command/CommandHistory.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <fstream>
#include <optional>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    std::optional<std::string> bundleFileText(const fs::path& file) {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) return std::nullopt;
        std::ifstream stream(file, std::ios::binary);
        std::ostringstream text;
        text << stream.rdbuf();
        return text.str();
    }

    const char* const kBaseIsImplicit =
        "base is the implicit bundle: it holds the start scene, the loading scene and every Scenes In Build scene no bundle names, "
        "and has no file to edit";

    // the readable bundle an edit starts from, or null with why
    const BundleEntry* editedEntry(const std::vector<BundleEntry>& entries, const fs::path& projectPath, const std::string& name, std::string& error) {
        if (name == BundleDefinition::BASE) {
            error = kBaseIsImplicit;
            return nullptr;
        }
        const BundleEntry* entry = bundles::find(entries, name);
        if (!entry || !entry->readable) {
            BundleDefinition probe;
            bundles::load(projectPath, name, probe, error);
            return nullptr;
        }
        return entry;
    }

    // a new name for add, duplicate and rename: valid and free (`self` may hold it: a rename's
    // change of letter case)
    bool freeBundleName(const std::vector<BundleEntry>& entries, const std::string& name, const BundleEntry* self, std::string& error) {
        if (!BundleFile::isValidName(name, &error)) return false;
        const BundleEntry* taken = bundles::find(entries, name);
        if (taken && taken != self) {
            error = "bundle '" + taken->name + "' exists already: pick another name";
            return false;
        }
        return true;
    }

    void refreshSceneHints(const Project& project, BundleDefinition& bundle) {
        for (BundleScene& scene : bundle.scenes) {
            const fs::path path = project.getAssetDatabase().getPath(Guid::parse(scene.guid));
            if (!path.empty()) scene.path = FileUtils::pathToGenericUtf8(path);
        }
    }

    std::unique_ptr<EditBundleCmd> bundleStep(const std::string& name, std::vector<EditBundleCmd::FileChange> changes) {
        return std::make_unique<EditBundleCmd>(name, std::move(changes));
    }

}

std::unique_ptr<EditBundleCmd> bundleedits::add(Project& project, const std::string& name, std::string& error) {
    BundleDefinition bundle;
    bundle.name = name;
    return create(project, bundle, error);
}

std::unique_ptr<EditBundleCmd> bundleedits::create(Project& project, const BundleDefinition& bundle, std::string& error) {
    const fs::path projectPath = project.getProjectPath();
    std::vector<BundleEntry> entries = bundles::list(projectPath);
    if (!freeBundleName(entries, bundle.name, nullptr, error)) return nullptr;
    BundleEntry created;
    created.name = bundle.name;
    created.file = BundleFile::pathOf(projectPath, bundle.name);
    created.readable = true;
    created.definition = bundle;
    refreshSceneHints(project, created.definition);
    entries.push_back(created);
    std::string refused;
    for (const BundleFinding& finding : BundleRegistry(project, entries).validate(bundle.name))
        if (finding.kind != BundleFinding::Kind::NoScenes) refused += (refused.empty() ? "" : "; ") + finding.message;
    if (!refused.empty()) {
        error = refused;
        return nullptr;
    }
    return bundleStep("Add Bundle '" + bundle.name + "'", {{created.file, std::nullopt, BundleFile::encode(created.definition)}});
}

std::unique_ptr<EditBundleCmd> bundleedits::duplicate(Project& project, const std::string& name, const std::string& newName, std::string& error) {
    const fs::path projectPath = project.getProjectPath();
    const std::vector<BundleEntry> entries = bundles::list(projectPath);
    const BundleEntry* entry = editedEntry(entries, projectPath, name, error);
    if (!entry || !freeBundleName(entries, newName, nullptr, error)) return nullptr;
    BundleDefinition copy = entry->definition;
    copy.name = newName;
    copy.scenes.clear();
    return bundleStep("Duplicate Bundle '" + entry->name + "'", {{BundleFile::pathOf(projectPath, newName), std::nullopt, BundleFile::encode(copy)}});
}

std::unique_ptr<EditBundleCmd> bundleedits::rename(Project& project, const std::string& name, const std::string& newName, std::string& error) {
    const fs::path projectPath = project.getProjectPath();
    const std::vector<BundleEntry> entries = bundles::list(projectPath);
    const BundleEntry* entry = editedEntry(entries, projectPath, name, error);
    if (!entry || !freeBundleName(entries, newName, entry, error)) return nullptr;
    const std::optional<std::string> text = bundleFileText(entry->file);
    // the old file removed first: on a case-insensitive disk a change of letter case is one file
    return bundleStep("Rename Bundle '" + entry->name + "'",
                      {{entry->file, text, std::nullopt}, {BundleFile::pathOf(projectPath, newName), std::nullopt, text}});
}

std::unique_ptr<EditBundleCmd> bundleedits::remove(Project& project, const std::string& name, std::string& error) {
    const fs::path projectPath = project.getProjectPath();
    const std::vector<BundleEntry> entries = bundles::list(projectPath);
    if (name == BundleDefinition::BASE) {
        error = kBaseIsImplicit;
        return nullptr;
    }
    // an unreadable file can still be deleted
    const BundleEntry* entry = bundles::find(entries, name);
    if (!entry) {
        BundleDefinition probe;
        bundles::load(projectPath, name, probe, error);
        return nullptr;
    }
    return bundleStep("Delete Bundle '" + entry->name + "'", {{entry->file, bundleFileText(entry->file), std::nullopt}});
}

std::unique_ptr<EditBundleCmd> bundleedits::set(Project& project, const BundleDefinition& edited, const std::string& stepName, std::string& error) {
    const fs::path projectPath = project.getProjectPath();
    std::vector<BundleEntry> entries = bundles::list(projectPath);
    const BundleEntry* entry = editedEntry(entries, projectPath, edited.name, error);
    if (!entry) return nullptr;
    BundleDefinition next = edited;
    next.name = entry->name;
    refreshSceneHints(project, next);

    // the findings this edit would add to its bundle; one it already had is not the edit's
    const std::vector<BundleFinding> before = BundleRegistry(project, entries).validate(entry->name);
    std::vector<BundleEntry> after = entries;
    for (BundleEntry& candidate : after)
        if (candidate.name == entry->name) candidate.definition = next;
    std::string refused;
    for (const BundleFinding& finding : BundleRegistry(project, after).validate(entry->name)) {
        if (finding.kind == BundleFinding::Kind::NoScenes) continue;
        const bool old = std::any_of(before.begin(), before.end(), [&finding](const BundleFinding& had) { return had.message == finding.message; });
        if (!old) refused += (refused.empty() ? "" : "; ") + finding.message;
    }
    if (!refused.empty()) {
        error = refused;
        return nullptr;
    }
    return bundleStep(stepName, {{entry->file, bundleFileText(entry->file), BundleFile::encode(next)}});
}

std::unique_ptr<EditBundleCmd> bundleedits::setScenes(Project& project, const std::string& name, const std::vector<std::string>& scenes, std::string& error) {
    BundleDefinition bundle;
    if (name == BundleDefinition::BASE) {
        error = std::string(kBaseIsImplicit) + ": add a scene to Scenes In Build to put it in base";
        return nullptr;
    }
    if (!bundles::load(project.getProjectPath(), name, bundle, error)) return nullptr;
    bundle.scenes.clear();
    for (const std::string& text : scenes) {
        const Guid guid = Guid::parse(text);
        const fs::path path = guid.isNull() ? fs::path() : project.getAssetDatabase().getPath(guid);
        if (path.empty() || path.extension() != ".scene") {
            error = text + " is not a scene of the project (a scene GUID)";
            return nullptr;
        }
        bundle.scenes.push_back({guid.str(), FileUtils::pathToGenericUtf8(path)});
    }
    return set(project, bundle, "Set Bundle Scenes", error);
}

std::unique_ptr<EditBundleCmd> bundleedits::setExtraPaths(Project& project, const std::string& name, const std::vector<std::string>& globs,
                                                         std::string& error) {
    BundleDefinition bundle;
    if (name != BundleDefinition::BASE && !bundles::load(project.getProjectPath(), name, bundle, error)) return nullptr;
    bundle.name = name;
    bundle.extraPaths = globs;
    return set(project, bundle, "Set Bundle Extra Paths", error);
}

std::unique_ptr<EditBundleCmd> bundleedits::setIncludeInBuild(Project& project, const std::string& name, bool include, std::string& error) {
    BundleDefinition bundle;
    if (name != BundleDefinition::BASE && !bundles::load(project.getProjectPath(), name, bundle, error)) return nullptr;
    bundle.name = name;
    bundle.includeInBuild = include;
    return set(project, bundle, "Set Include In Build", error);
}

std::unique_ptr<EditBundleCmd> bundleedits::setData(Project& project, const std::string& name, const std::vector<std::pair<std::string, std::string>>& data,
                                                   std::string& error) {
    BundleDefinition bundle;
    if (name != BundleDefinition::BASE && !bundles::load(project.getProjectPath(), name, bundle, error)) return nullptr;
    bundle.name = name;
    bundle.data = data;
    return set(project, bundle, "Set Bundle Data", error);
}

std::unique_ptr<EditBundleCmd> bundleedits::setKey(Project& project, const std::string& name, BundleKey key, std::string& error) {
    if (name == BundleDefinition::BASE) {
        error = key == BundleKey::Own ? "Key Own cannot apply to base: the first start of a game has no key from its server, and base holds the start scene"
                                      : std::string(kBaseIsImplicit);
        return nullptr;
    }
    BundleDefinition bundle;
    if (!bundles::load(project.getProjectPath(), name, bundle, error)) return nullptr;
    bundle.key = key;
    return set(project, bundle, "Set Bundle Key", error);
}

std::unique_ptr<EditBundleCmd> bundleedits::editKeys(Project& project, const std::string& stepName,
                                                    const std::function<bool(BundleSigningFile& file, std::string& error)>& edit, std::string& error) {
    const fs::path file = bundlekeys::publicKeysFile(project.getProjectPath());
    BundleSigningFile keys;
    if (!bundlekeys::read(project.getProjectPath(), keys, error)) return nullptr;
    const std::optional<std::string> before = bundleFileText(file);
    if (!edit(keys, error)) return nullptr;
    std::vector<EditBundleCmd::FileChange> changes;
    changes.push_back({file, before, bundlekeys::encode(keys)});
    return std::make_unique<EditBundleCmd>(stepName, std::move(changes));
}

bool bundleedits::commit(Project& project, std::unique_ptr<EditBundleCmd> step, std::string& error) {
    auto failure = std::make_shared<std::string>();
    step->reportFailureTo(failure);
    if (!project.getProjectCommandHistory()->addCommand(step.release())) {
        error = failure->empty() ? "the bundle could not be written (see the console)" : *failure;
        return false;
    }
    return true;
}
