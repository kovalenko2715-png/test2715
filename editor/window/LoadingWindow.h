// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "thread/ResourceProgress.h"
#include "texture/Texture.h"
#include <string>

namespace jasperengine::editor {

    class LoadingWindow {
    private:
        bool logoLoaded = false;
        Texture logo;

    public:
        void show();
        // The background builds' progress on the status bar, for this frame's state of the builds:
        // count, bar and their list in its tooltip. Nothing when none runs
        static void showBuilds(bool hasBuilds);

    private:
        void drawProjectOverlay(const std::string& status);
    };

}
