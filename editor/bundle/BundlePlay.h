// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Content bundles in the editor's Play (docs/specs/content-bundles.md R40, R41, D26): the parts
// that need no running editor. In Play every bundle's content is the project's; the session glue
// (BundlePlaySession.h) puts these to work.
//
// - Simulate Not Installed: a per-user toggle of each bundle but base, kept in
//   .jasperengine/user/bundles.yaml (never in the project). In Play a toggled bundle is not
//   installed: Bundles.list() leaves it out, its scenes are unknown to SceneManager and the files
//   only it holds do not open, until the game mounts a .jbundle file of its name.
// - PlayBundleState: which bundles a Play counts as installed, and what the game mounted.
// - PlayTrace: what the Play trace found that a bundle's scenes opened and the bundle does not
//   hold, kept in .jasperengine/bundle-play-trace.json across Play sessions and editor restarts.

#include "bundle/BundleCatalog.h"
#include "bundle/Bundles.h"
#include "io/AtomicFile.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // One bundle of the project as Play knows it
    struct PlayBundle {
        std::string name;
        std::vector<std::string> scenes;            // scene names, as Bundles.list() gives them
        std::vector<uint32_t> sceneIds;             // the project scenes it holds (its stacks included)
        std::map<std::string, std::string> data;
        bool ownKey = false;                        // Key: Own (R54)
    };

    // R40: the bundles one Play counts as installed (every bundle but those Simulate Not Installed
    // marks), and the ones the game mounted since. Stop ends it: the next Play starts over.
    class PlayBundleState {
    public:
        PlayBundleState() = default;
        // `stamp`: what an installed bundle's build stamp reads (the Play's start, UTC seconds);
        // `version`: the project's display version
        PlayBundleState(std::vector<PlayBundle> bundles, const std::set<std::string>& notInstalled, int64_t stamp, std::string version);

        const PlayBundle* find(const std::string& name) const;
        bool installed(const std::string& name) const;
        std::set<std::string> notInstalled() const;
        // the installed bundles, by name: source "embedded" (the project's content) or "file" (mounted)
        std::vector<BundleInfo> list() const;
        // A verified file of bundle `name` built at `stamp`, at `dataPath` (data://bundles/<file>):
        // a bundle not installed becomes installed (result.activated, its scenes); an installed
        // one stays as it is (its content is the project's). An unknown name is refused.
        BundleMountResult mount(const std::string& name, int64_t stamp, const std::string& dataPath);
        // what Bundles.compare compares a catalog with: an installed bundle is in use at its stamp
        std::vector<bundle::InstalledBundle> device() const;

    private:
        struct Entry {
            PlayBundle bundle;
            bool installed = true;
            bool mounted = false;
            int64_t stamp = 0;
            std::string path;
        };
        std::vector<Entry> entries;
        std::string version;
    };

    namespace bundleplay {

        // Bumped by every change of a toggle or of the kept trace this editor makes (what the
        // Bundles pane shows is computed again)
        uint64_t revision();

        // <project>/.jasperengine/user/bundles.yaml
        std::filesystem::path togglesFile(const std::filesystem::path& projectPath);
        // the bundles Simulate Not Installed marks for this user (an absent or unreadable file: none)
        std::set<std::string> simulatedNotInstalled(const std::filesystem::path& projectPath);
        io::WriteResult setSimulatedNotInstalled(const std::filesystem::path& projectPath, const std::string& name, bool on);
        std::string encodeToggles(const std::set<std::string>& names);
        std::set<std::string> parseToggles(const std::string& text);

        // R40: the files no installed bundle holds, each with the not installed bundle the message
        // names (the first by name). `holdings`: each bundle's files, project-relative
        std::map<std::string, std::string> notInstalledFiles(const std::map<std::string, std::vector<std::string>>& holdings,
                                                             const std::set<std::string>& notInstalled);
        // "<path> is in bundle 'x', which is not installed: ..."
        std::string notInstalledMessage(const std::string& path, const std::string& bundle);
        // Add To Extra Paths: the file, or its folder's glob ("dir/*") when another of `missing`
        // is in that folder too
        std::string extraPathFor(const std::string& path, const std::vector<std::string>& missing);

    }

    struct PlayTraceEntry {
        std::string path;       // project-relative
        std::string scene;      // the scene whose stack was loaded when it opened

        bool operator==(const PlayTraceEntry&) const = default;
    };

    // R41: per bundle, the files its scenes opened in Play that it did not hold, merged across Play
    // sessions. An entry goes once the bundle holds the file (prune), and with its bundle.
    class PlayTrace {
    public:
        static constexpr int VERSION = 1;
        static constexpr size_t MAX_PER_BUNDLE = 100;

        std::map<std::string, std::vector<PlayTraceEntry>> bundles;

        // a session's findings: a path once per bundle, the first seen kept, up to MAX_PER_BUNDLE;
        // true when anything was added
        bool merge(const std::string& bundle, const std::vector<PlayTraceEntry>& missing);
        // keeps what `stillMissing` says is (false: the bundle holds it now, the bundle or the file
        // is gone); true when anything went
        bool prune(const std::function<bool(const std::string& bundle, const std::string& path)>& stillMissing);
        const std::vector<PlayTraceEntry>* find(const std::string& bundle) const;

        std::string encode() const;
        // false (and `out` empty) for text that is not a trace this editor reads
        static bool parse(const std::string& text, PlayTrace& out);

        // <project>/.jasperengine/bundle-play-trace.json
        static std::filesystem::path fileOf(const std::filesystem::path& projectPath);
        static PlayTrace load(const std::filesystem::path& projectPath);
        io::WriteResult save(const std::filesystem::path& projectPath) const;
    };

}
