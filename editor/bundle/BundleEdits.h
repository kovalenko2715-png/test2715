// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The edits of bundle definitions (docs/specs/content-bundles.md R38, R44): each makes the one
// undo step of the project history that writes, creates or removes the .bundle files (not yet
// run: commit runs it), or refuses with an error naming the fix. An edit that would add a finding
// to its bundle (BundleRegistry::validate: a scene in two bundles, the start scene...) is refused,
// a bundle without scenes aside (Add makes one). Scenes are named by GUID; their path hints are
// rewritten from the project on every write.

#include "bundle/BundleDefinition.h"
#include "bundle/BundleKeys.h"
#include "command/type/EditBundleCmd.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {

    class Project;

    namespace bundleedits {

        // "Add Bundle 'minigame-n'": an empty bundle
        std::unique_ptr<EditBundleCmd> add(Project& project, const std::string& name, std::string& error);
        // A new bundle with its fields set, in one step (edit_bundle create)
        std::unique_ptr<EditBundleCmd> create(Project& project, const BundleDefinition& bundle, std::string& error);
        // A copy under newName with every field but the scenes (a scene belongs to one bundle)
        std::unique_ptr<EditBundleCmd> duplicate(Project& project, const std::string& name, const std::string& newName, std::string& error);
        // Renames the file
        std::unique_ptr<EditBundleCmd> rename(Project& project, const std::string& name, const std::string& newName, std::string& error);
        std::unique_ptr<EditBundleCmd> remove(Project& project, const std::string& name, std::string& error);

        // `scenes`: scene GUIDs, in order
        std::unique_ptr<EditBundleCmd> setScenes(Project& project, const std::string& name, const std::vector<std::string>& scenes, std::string& error);
        std::unique_ptr<EditBundleCmd> setExtraPaths(Project& project, const std::string& name, const std::vector<std::string>& globs, std::string& error);
        std::unique_ptr<EditBundleCmd> setIncludeInBuild(Project& project, const std::string& name, bool include, std::string& error);
        std::unique_ptr<EditBundleCmd> setData(Project& project, const std::string& name, const std::vector<std::pair<std::string, std::string>>& data,
                                               std::string& error);
        std::unique_ptr<EditBundleCmd> setKey(Project& project, const std::string& name, BundleKey key, std::string& error);
        // Every field of `edited` at once (its name is the bundle's), one step named `stepName`
        std::unique_ptr<EditBundleCmd> set(Project& project, const BundleDefinition& edited, const std::string& stepName, std::string& error);

        // R27, R39, R64: one edit of EditorSettings/BundleSigning.yaml (the signing key chosen, the
        // current content key chosen, a key removed) as an undo step; the secret key file is never
        // touched. Refused with `edit`'s error, or when the list cannot be read
        std::unique_ptr<EditBundleCmd> editKeys(Project& project, const std::string& stepName,
                                                const std::function<bool(BundleSigningFile& file, std::string& error)>& edit, std::string& error);

        // Runs the step in the project history: false with why it could not be written
        bool commit(Project& project, std::unique_ptr<EditBundleCmd> step, std::string& error);

    }

}
