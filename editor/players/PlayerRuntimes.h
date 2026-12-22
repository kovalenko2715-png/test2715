// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The prebuilt player runtimes a build uses (docs/specs/S30-shipping.md R8-R10, D4, D5): one per
// <platform>-<arch>-<backend>-<flavour>, and per release variant (-<suffix>, a module set of
// engine/player/variants.json: docs/specs/S34-player-size.md R4), each a directory with its binaries, licenses/, its
// platform template and player-info.json. Found in --players-dir / JASPER_PLAYERS_DIR, next to
// the editor (its install ships the host's desktop players and the web's), and in
// <user cache>/jasperengine/players/<editor version>/ where downloads and installs go.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class ZipReader;

    struct PlayerInfo {
        static constexpr int SCHEMA_VERSION = 1;

        std::string id;
        std::string platform;          // windows linux macos android ios web
        std::string arch;
        std::string backend;
        std::string flavour;           // release development
        std::string engineVersion;
        std::string gitSha;
        std::string contentFormatVersion;
        // the cooked model formats it decodes (CookedModels::kFormatVersion, S53 R30); empty in a
        // runtime built before model cooks
        std::vector<int> modelCookFormats;
        // the fixed array capacities of a player packaged before components grew their arrays
        // (MAX_SUBMESHES, ...): such a player is never chosen (Exporter::chooseBuildMethod)
        std::map<std::string, unsigned int> capacities;
        std::vector<std::string> features;                // the modules (htmlui video runtimeshaders physics3d ...), tracy
        std::string variant = "full";                     // the release variant it was built for
        std::vector<std::string> notices;                 // licenses/<lib>-LICENSE of each
        // binaries (runtime-relative) and their sha256, re-checked by install
        std::map<std::string, std::string> executables;
        // the main binary or bundle the build stages (jasperengine-player, JasperEnginePlayer.app...)
        std::string executable;

        std::filesystem::path dir;     // where it is installed
        uint64_t sizeBytes = 0;
        uint64_t shippedBytes = 0;     // its binaries (what a build stages of it)

        bool hasModules(const std::vector<std::string>& modules) const;

        static bool load(const std::filesystem::path& dir, PlayerInfo& out, std::string& error);
        static bool fromJson(const std::string& text, PlayerInfo& out, std::string& error);
        std::string toJson() const;
    };

    // one release's archive hashes (PlayerRuntimeHashes.gen.h): empty in a development editor
    struct PlayerArchiveHash {
        const char* id;
        const char* sha256;
        uint64_t size;
    };

    // a release variant of engine/player/variants.json
    struct PlayerVariant {
        std::string name;
        std::string suffix;                // of the id; empty for the full player
        std::vector<std::string> modules;
    };

    class PlayerRuntimes {
    public:
        // "<platform>-<arch>-<backend>-<flavour>[-<suffix>]"
        static std::string runtimeId(const std::string& platform, const std::string& arch, const std::string& backend, bool development,
                                     const std::string& variantSuffix = "");
        // the release variants (the editor's engine/player/variants.json; the full player alone
        // when it cannot be read), the full one first
        static const std::vector<PlayerVariant>& variants();
        // The release variant a project needing these modules ships with: the one of fewest
        // modules holding all of them (the full player always does), of those the last listed
        static const PlayerVariant& variantFor(const std::vector<std::string>& modules);
        // the editor's version, and whether it is a release (an exact v<major>.<minor>.<patch>, or a
        // nightly-YYYYMMDD)
        static std::string editorVersion();
        static bool isReleaseEditor();
        // Where a development editor gets the runtime `id` when it is missing, for an editor
        // running on `host` (buildPlatformName: linux, windows, macos): tools/build.sh players for
        // Linux, web and Android runtimes; the Mac or Windows script for the others, and when this
        // host cannot run it, that requirement and the source export that works here instead
        static std::string localRuntimeHint(const std::string& id, const std::string& host);
        // whether `host` can build the runtime `id` (an Apple runtime needs a Mac, a Windows one Windows)
        static bool hostBuildsRuntime(const std::string& id, const std::string& host);
        static bool isReleaseVersion(const std::string& version);

        // where runtimes are looked for, in order; `override` (--players-dir) first (find looks
        // only there when it is given)
        static std::vector<std::filesystem::path> searchDirs(const std::filesystem::path& override = {});
        // where installs and downloads go
        static std::filesystem::path installRoot(const std::filesystem::path& override = {});

        static std::vector<PlayerInfo> list(const std::filesystem::path& override = {});
        // "" when `dir` holds the runtime `id` (<dir>/<id>/player-info.json, any version), else why
        // not, naming `dir` as `name` (--players-dir, JASPER_PLAYERS_DIR), the runtimes found there
        // and each <dir>/<sub>/<id> a level deeper with the directory to pass instead
        static std::string missingFromDir(const std::filesystem::path& dir, const std::string& name, const std::string& id);
        // A build's W-PLAYERS-DIR: "" unless JASPER_PLAYERS_DIR is set and does not hold `used`,
        // which came from another search dir. Only a warning: downloads and installs go to the
        // cache, never to that directory
        static std::string outsideEnvDir(const PlayerInfo& used);
        // the runtime of that id this editor may use (R10: its engineVersion, and a content format
        // of the same major that reads the build's `content`), else nullopt with why. allowMismatch
        // takes any engine version and an older minor, unless the build needs what that minor
        // lacks: content above the cooked files' layout (a Build Profile's game.json) is never run
        // by a runtime that would ignore it, nor is a Build Profile's build (`buildProfile`) by a
        // runtime older than BUILD_PROFILE_MINOR, which ignores game.json's profile and defines
        // whatever the cooked layout's minor, nor is any build by a runtime older than
        // PREFAB_GUID_MINOR, which reads no build of this editor. `content` "": a build without a Build Profile
        // (cook::buildContentFormatVersion)
        static std::optional<PlayerInfo> find(const std::string& id, const std::filesystem::path& override, bool allowMismatch,
                                              std::string& error, const std::string& content = std::string(), bool buildProfile = false);
        // every installed runtime this editor may use of a <platform>-<arch>-<backend>-<flavour>
        // (`baseId`): the full player and each release variant
        static std::vector<PlayerInfo> findVariants(const std::string& baseId, const std::filesystem::path& override, bool allowMismatch,
                                                    const std::string& content = std::string(), bool buildProfile = false);
        // of `candidates`, the one that stages the fewest bytes and holds every module (nullptr: none)
        static const PlayerInfo* smallestWith(const std::vector<PlayerInfo>& candidates, const std::vector<std::string>& modules);

        // A runtime archive (jasperengine-player-<id>-<version>.zip): checked against this
        // release's hash (a development editor has none: the archive's own player-info hashes
        // only, with a warning), extracted to a temporary sibling, its binaries re-hashed, then
        // renamed into place atomically. Refuses entries outside the archive.
        static bool install(const std::filesystem::path& archive, const std::filesystem::path& override, std::string& installedId,
                            std::vector<std::string>& warnings, std::string& error,
                            const std::vector<PlayerArchiveHash>* hashes = nullptr);
        static bool remove(const std::string& id, const std::filesystem::path& override, std::string& error);

        // the release's archive of that id from the editor's GitHub release (R9); a development
        // editor cannot download (it trusts only local players)
        static std::string downloadUrl(const std::string& id);
        // that version's archive of that id on the repository's GitHub release (no mirror)
        static std::string releaseUrl(const std::string& id, const std::string& version);
        // cancel stops the transfer itself; received (when given) follows the bytes that arrived
        static bool download(const std::string& id, const std::filesystem::path& override, const std::atomic<bool>* cancel,
                             std::string& installedId, std::vector<std::string>& warnings, std::string& error,
                             std::atomic<uint64_t>* received = nullptr);
        // the release archive's size of that id (0 when this editor has no table entry)
        static uint64_t archiveSize(const std::string& id);

        // this release's archive hashes (players, and engine libraries under "enginelib-<id>")
        static const std::vector<PlayerArchiveHash>& releaseHashes();

        // What the engine library archives share with the players' (docs/specs/S102-prebuilt-engine-library.md R3, R4).
        // `archive` against the table's entry `tableId` (`what` names it in messages); a table
        // without entries (a development editor) takes it with a warning
        static bool checkArchiveHash(const std::filesystem::path& archive, const std::string& tableId, const std::string& what,
                                     const std::vector<PlayerArchiveHash>& known, std::vector<std::string>& warnings, std::string& error);
        // `zip` extracted into a temporary sibling of root/id, each of `sha256s` (archive-relative
        // path -> hex) re-hashed (`executables`: and made executable), then renamed into place,
        // the previous one kept until the swap succeeds; nothing is left behind on a refusal
        static bool installExtracted(ZipReader& zip, const std::filesystem::path& root, const std::string& id,
                                     const std::map<std::string, std::string>& sha256s, bool executables, std::string& error);
        // a release asset's bytes in a temporary file, handed to `use` (it goes after): `cancel`
        // stops the transfer, `received` follows the bytes that arrived
        static bool fetch(const std::string& url, const std::atomic<bool>* cancel, std::atomic<uint64_t>* received,
                          const std::function<bool(const std::filesystem::path& file, std::string& error)>& use, std::string& error);
    };

}
