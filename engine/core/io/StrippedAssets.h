// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A Development Build's list of the assets its build left out (content-manifest.json "stripped",
// docs/specs/S98-editor-tooling-gaps.md REQ-10): a file that does not open and is on it logs why,
// once, naming the setting that left it out. A release build carries no list, so this costs
// nothing there.
//
// The editor's Check Build Content in Play (docs/specs/scene-check-presets-build-content.md R12-R14,
// D7) sets a Checker instead: every file the game opens (File::open), asks the I/O service for, or
// takes from the texture, sound and model pools is noted, on a thread inside a GameScope, and the
// first note of a path the checker says a build leaves out reaches it. Without a checker a note is
// one relaxed atomic load; players never set one.

#include "Export.h"

#include <map>
#include <memory>
#include <string>

namespace jasperengine {

    class JASPERENGINE_API StrippedAssets {
    public:
        // asset-relative path -> "unreferenced" or "excluded: <glob>" (the player sets it at start)
        static void set(std::map<std::string, std::string> paths);
        static bool empty();
        // the warning for a file that did not open (File::open); true when it was left out
        static bool explainMissing(const std::string& path);
        // "<path> was stripped from the build (Asset Stripping: Referenced Only): add it to Always Include"
        static std::string message(const std::string& path, const std::string& reason);

        // ---- Check Build Content in Play

        class JASPERENGINE_API Checker {
        public:
            virtual ~Checker() = default;
            // "" when a build ships the asset-relative path, else why it does not (any thread)
            virtual std::string reason(const std::string& assetPath) const = 0;
            // the first load of a left-out path since setCheck (the thread that loaded it)
            virtual void leftOut(const std::string& assetPath, const std::string& reason) = 0;
        };
        // null turns the check off; a new checker starts with no path seen
        static void setCheck(std::shared_ptr<Checker> checker);
        static bool checking();
        // a file the game reads or asks for: "asset://x", an absolute path under the asset root,
        // "./x" or "x" (assets-relative); other roots (lua://, user data, the editor's files) are
        // never left out of a build by stripping
        static void noteLoad(const std::string& path);
        // the asset-relative key of a path as noteLoad and explainMissing read it; "" for none
        static std::string assetKey(const std::string& path);

        // The game's code runs on this thread while one lives (nested ones count): the editor's
        // Play frame and Play's startup. Loads outside every scope are the editor's own
        class JASPERENGINE_API GameScope {
        public:
            GameScope();
            ~GameScope();
            GameScope(const GameScope&) = delete;
            GameScope& operator=(const GameScope&) = delete;
        };
        static bool inGameScope();
    };

}
