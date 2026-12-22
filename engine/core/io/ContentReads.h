// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The content files a running game opens, for the editor's Play trace (docs/specs/content-bundles.md
// R41). Data::open and File::open (read) report each path here in an editor build only
// (JASPERENGINE_EDITOR): a player has no such call, so this costs nothing in a game and is never
// shipped. In the editor one atomic load per open while no observer is set (outside Play).

#include "Export.h"

namespace jasperengine {

    class JASPERENGINE_API ContentReads {
    public:
        // `path` as the reader named it (asset://, lua://, asset-relative, absolute); any thread
        using Observer = void (*)(const char* path);

        // null: none (the default)
        static void setObserver(Observer observer);
        static void opened(const char* path);
    };

}
