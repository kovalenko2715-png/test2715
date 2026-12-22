// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Window > General > Scene Check (docs/specs/scene-check-presets-build-content.md R23, R24): the
// checks of tilemap/LevelCheck.h on the selected scene, or on the GameObject the Inspector's Check
// Level opened it for; the scope (Scene, Visible Only, Selection Only), a rules filter with the
// opt-in Empty Objects, the verdict, and the findings grouped by rule with Fix per row, Fix All of
// Kind per group and Fix All. Each fix is one undo step (levelcheck::applyFixes); the window checks
// again after it, and lists the findings the fix removed as Fixed until the next Check. A
// double-click selects the finding's GameObject and frames it in the Scene view.

#include "ecs/Entity.h"
#include "tilemap/LevelCheck.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class CommandCatalog;
    class Project;

    class SceneCheckWindow {
    public:
        static constexpr const char* WINDOW_NAME = "Scene Check";

        explicit SceneCheckWindow(Project* project);

        void show();
        void open();
        bool isOpen() const { return windowOpen; }
        bool isFocused() const { return windowOpen && focused; }
        void bindCommands(CommandCatalog& catalog);
        void resetForProjectSwitch();

        // the Inspector's Check Level: the window on `scope` (a Level World, Level or Grid) of a scene
        void openFor(uint32_t sceneId, Entity scope);
        // the whole selected scene again
        void clearScope();

        // checks now (main thread: the rules read the ECS)
        void run();
        // one finding's fix, every fixable finding of a rule, every fixable finding; one undo step
        // each, then checks again. False (notice set) when nothing was fixed
        bool fixFinding(const std::string& id);
        bool fixKind(const std::string& rule);
        bool fixAll();

        void setOnly(levelcheck::Only value);
        levelcheck::Only getOnly() const { return only; }
        // the rules run; empty: the default ones. "empty_objects" and "reachable" only run when listed
        void setRules(std::set<std::string> rules);
        const levelcheck::Result* result() const { return hasResult ? &current : nullptr; }
        uint32_t getSceneId() const { return sceneId; }
        Entity getScope() const { return scope; }
        // the findings the last fix removed (shown as Fixed until the next Check)
        const std::vector<levelcheck::Finding>& getFixed() const { return fixed; }
        const std::string& getNotice() const { return notice; }

    private:
        Project* project;
        bool windowOpen = false;
        bool focused = false;
        bool focusRequested = false;
        uint32_t sceneId = 0;            // 0: the selected scene
        Entity scope = NULL_ENTITY;
        levelcheck::Only only = levelcheck::Only::Scene;
        std::set<std::string> rules;
        bool hasResult = false;
        uint32_t resultSceneId = 0;
        levelcheck::Result current;
        std::vector<levelcheck::Finding> fixed;
        std::string selectedId;
        std::string notice;

        uint32_t targetSceneId() const;
        bool applySelectors(const std::vector<std::string>& selectors);
        void selectTarget(const levelcheck::Finding& finding, bool frame);
        void drawToolbar();
        void drawFindings();
    };

}
