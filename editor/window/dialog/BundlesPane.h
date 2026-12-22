// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Build Settings > Bundles (docs/specs/content-bundles.md R38, R39, R64): the project's bundles
// (base first, each with its scenes, estimated size and whether the build ships it), Add Bundle and
// Duplicate, Rename, Delete on a row, and the selected bundle's pane: Scenes, Extra Paths, Include In
// Build, Simulate Not Installed (per user, R40), Key, Data, the computed Contents with Show Files,
// Warnings (with the Play trace's and their Add To Extra Paths, R41), and Signing. Every edit of a
// bundle is one project undo step (bundle/BundleEdits.h); the per-user toggle is none. The contents are computed again when the bundles, the
// assets or the scenes change, never every frame: the closure reads files.

#include "ShippingTypes.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class EditBundleCmd;
    class Project;
    struct BundlePanelInfo;

    // The pane's logic without ImGui (editor/tests/bundle/BundlePanelTest.cpp)
    namespace bundlespane {
        // "3 scenes", "1 scene, 1 extra path"
        std::string sceneSummary(size_t scenes, size_t extraPaths);
        // "212 files, ~38 MB (26 MB also in other bundles)"
        std::string contentsSummary(const BundlePanelInfo& info);
        // the indices of info.files whose path, reason or other bundles hold `filter`, ignoring case
        std::vector<size_t> filterFiles(const BundlePanelInfo& info, const std::string& filter);
        // a free name for Duplicate: "<name>-copy", then "<name>-copy2"... (`taken`: every bundle's)
        std::string duplicateName(const std::string& name, const std::vector<std::string>& taken);
    }

    class BundlesPane {
    public:
        BundlesPane();
        ~BundlesPane();
        BundlesPane(const BundlesPane&) = delete;
        BundlesPane& operator=(const BundlesPane&) = delete;

        void reset();
        // The agents' way to select a bundle (field "bundle", "" none), drawn whichever tab shows:
        // true when an agent picked one this frame (the Bundles tab then opens)
        bool agentSelect(Project* project);
        // the list (under the Platform list); a click selects a bundle. `platform`: the one selected
        void drawList(Project* project, BuildPlatform platform, float height);
        // The selected bundle's pane; true when Build can export it now, else `why` says why not.
        // `platformLabel`: the platform Build exports it for, "" when none is (a source export)
        bool drawPane(Project* project, BuildPlatform platform, const char* platformLabel, std::string& why);
        bool hasSelection() const;
        const std::string& selectedName() const;
        void clearSelection();

    private:
        struct State;
        std::unique_ptr<State> state;

        void refresh(Project* project, BuildPlatform platform);
        // a section's header, open by default; the agents' bool field `field` opens or folds it
        bool section(const char* label, const char* field);
        // runs one edit in the project history; false (and the message shown) when refused
        bool commit(Project* project, std::unique_ptr<EditBundleCmd> step, const std::string& error, const std::string& mergeKey = std::string());
        void drawDefinition(Project* project);
        void drawContents(Project* project, const BundlePanelInfo* info);
        void drawWarnings(Project* project, const BundlePanelInfo* info);
        // the Play trace's warnings, each with Add To Extra Paths (R41)
        void drawPlayTrace(Project* project, const BundlePanelInfo* info);
        void drawSigning(Project* project);
        void drawCreateKeyDialog(Project* project);
    };

}
