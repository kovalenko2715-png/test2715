// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "render/SSAOFrameStats.h"

#include <cstdint>

namespace jasperengine::editor {

    class App;
    class Project;
    struct SceneProject;

    // The Inspector, Frame Debugger and render statistics must agree which camera drew the
    // engine frame. With the Scene tab hidden the Game preview can be that frame even in Edit.
    struct SSAOViews {
        bool sceneVisible = false;
        bool gameVisible = false;
        bool primaryGame = false;

        static SSAOViews forScene(const App& app, const SceneProject& host);
        static const SceneProject& source(Project& project, const SceneProject& host);
        uint32_t tag(bool game) const;
        SSAOFrameStats snapshot(const Project& project, const SceneProject& rendered, bool game) const;
    };

}
