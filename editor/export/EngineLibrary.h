// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The prebuilt engine library a C++-script game links instead of compiling the engine
// (docs/specs/S102-prebuilt-engine-library.md). One archive per <platform>-<arch>-<backend>-<flavour>[-<variant>],
// the player's id: jasperengine-enginelib-<id>-<version>.zip with lib/ and enginelib-info.json (R1, D3). Its
// sha256 is in PlayerRuntimeHashes.gen.h under "enginelib-<id>" (R3); it installs to
// <user cache>/jasperengine/enginelibs/<editor version>/<id>/, or is found in --engine-libs-dir /
// JASPER_ENGINE_LIBS_DIR (R4). select() applies R5's rules (a)-(e); (f), the fingerprint, is CMake's
// (R7): a configure in prebuilt mode that refuses the archive (refusalMarkers) falls back to the shared tree.

#include "ShippingTypes.h"
#include "players/PlayerRuntimes.h"
#include "toolchains/Toolchains.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // enginelib-info.json (D3)
    struct EngineLibraryInfo {
        static constexpr int SCHEMA_VERSION = 1;

        struct Toolchain {
            std::string kind;              // ndk emsdk msvc xcode linux-clang
            std::string version;
            std::string linkerMin;         // Windows: the oldest link.exe that reads it
            std::string ndk;
            std::string emsdk;
            std::string xcode;
            std::string deploymentTarget;
            std::string glibcFloor;
        };
        struct File {
            std::string sha256;
            uint64_t size = 0;
        };

        std::string id;                    // the runtime id (the player's), without "enginelib-"
        std::string engineVersion;
        std::string gitSha;
        std::string flavour;
        std::string variant = "full";
        std::vector<std::string> modules;
        std::string backend;
        std::string buildType;
        int cxxStandard = 0;
        Toolchain toolchain;
        std::string ltoKind;
        bool ltoFat = false;
        std::string fingerprint;
        std::vector<std::string> perGameUnits;
        std::map<std::string, File> files;

        std::filesystem::path dir;         // where it is installed
        uint64_t sizeBytes = 0;

        static bool fromJson(const std::string& text, EngineLibraryInfo& out, std::string& error);
        static bool load(const std::filesystem::path& dir, EngineLibraryInfo& out, std::string& error);
        std::string toJson() const;
    };

    // R5(e), R21: the toolchain cannot link the archive. The build stops and offers the toolchain's fix
    // (toolchains::blockFor) beside Compile Locally, the explicit opt-in
    struct EngineToolchainBlock {
        std::string message;
        std::string fixLabel;              // "Install Android NDK r28c (722 MB)", "Update Visual Studio"
        std::string fixCommand;            // the CLI's: "jasperengine-editor toolchains install android"
        toolchains::Action fix = toolchains::Action::None;
        std::vector<std::string> tools;    // the tools that are not Ready
        std::filesystem::path fixPath;     // the first one's (Update Visual Studio: its installationPath)
        bool blocked() const { return !message.empty(); }
    };

    struct EngineLibraryRequest {
        BuildPlatform platform = BuildPlatform::Linux;
        std::string arch;                  // the archive's (Android: one ABI)
        std::string backend;
        bool development = false;
        std::string buildType = "Release";
        int cxxStandard = 20;
        std::string extraCMakeArgs;        // beyond the variant's own (the threaded web build's)
        bool projectBuildCmake = false;
        std::vector<std::string> modules;  // what the build compiles (Exporter::compiledModules)
        EngineLibraryMode mode = EngineLibraryMode::Auto;
    };

    // What select() reads of this editor and this computer
    struct EngineLibraryEnvironment {
        std::string editorVersion;
        bool releaseEditor = false;
        std::vector<PlayerArchiveHash> hashes;      // this release's table (every kind of archive)
        // R17: CI lifts the version lock for a libs dir; never read by a release editor
        bool anyVersion = false;
        std::vector<PlayerVariant> variants;
        std::filesystem::path libsDir;              // --engine-libs-dir, else JASPER_ENGINE_LIBS_DIR ("" none)
        std::filesystem::path installRoot;
        // the tools a prebuilt link of that platform needs, probed (R8); `context` carries a found
        // archive's recorded Xcode
        std::function<std::vector<toolchains::Probe>(BuildPlatform, const toolchains::ProbeContext& context)> probe;

        // this editor's: `libsDir` (--engine-libs-dir) first, then JASPER_ENGINE_LIBS_DIR
        static EngineLibraryEnvironment current(const std::filesystem::path& libsDir = {});
    };

    enum class EngineLibraryUse { Prebuilt, Local, Blocked };

    struct EngineLibrarySelection {
        EngineLibraryUse use = EngineLibraryUse::Local;
        std::string id;                    // the chosen archive's runtime id
        std::filesystem::path dir;         // installed there ("" until installed)
        std::filesystem::path archive;     // a libs dir's zip, installed before the build
        uint64_t downloadBytes = 0;        // to download first (R4)
        std::string variant;
        std::vector<std::string> modules;  // the variant's: the build compiles with these switches
        std::vector<std::string> reasons;  // why not prebuilt, one per R5 condition
        EngineToolchainBlock block;        // use Blocked: the toolchain's fix
        bool installed() const { return !dir.empty(); }
        // R12: "prebuilt <id>" or "local (<reason>)"
        std::string summary() const;
        // R11: "Prebuilt (downloaded)", "Prebuilt (download NN MB)", "Compiled locally: <reason>"
        std::string rowText() const;
        // what an agent runs next ("" nothing): the install, the download or the opt-in
        std::string next() const;
    };

    class EngineLibrary {
    public:
        // how configure's refusals of an archive start (R7, engine/cmake/JasperEngineLibrary.cmake): the
        // fingerprint, a missing fingerprint.txt, a library or prefab package the archive lacks
        static const std::vector<std::string>& refusalMarkers();
        static bool isRefusal(const std::string& configureLine);
        // the R17 flag (CI only): a libs dir's archives of another version are taken
        static constexpr const char* ANY_VERSION_VARIABLE = "JASPER_ENGINE_LIBS_ANY_VERSION";
        // whether that flag is read: set, and never by a release editor (AC10)
        static bool anyVersionAllowed(bool releaseEditor);

        // "enginelib-<id>": the hash table's key and `players download`'s operand
        static std::string qualifiedId(const std::string& id);
        // the id of a qualified one ("" when it is not "enginelib-...")
        static std::string unqualifiedId(const std::string& qualified);
        static std::string archiveName(const std::string& id, const std::string& version);

        static EngineLibrarySelection select(const EngineLibraryRequest& request, const EngineLibraryEnvironment& environment);
        // R8's rule over the probes of the platform's tools: a block with the fix, or a reason the shared
        // tree builds (`fallback`: a user's own tool chosen in Preferences, which never links an archive)
        static EngineToolchainBlock checkToolchain(BuildPlatform platform, const std::vector<toolchains::Probe>& probes, std::string& fallback);
        // the tool ids a prebuilt link of that platform needs
        static std::vector<std::string> toolsFor(BuildPlatform platform);
        // R7: why configure refused the archive, from its output (the first differing input of a
        // fingerprint mismatch; "" when it did not refuse)
        static std::string fingerprintMismatch(const std::vector<std::string>& configureLines);
        // What a release build that linked the prebuilt engine library `id` should know (a build result's note):
        // the archive's modules this game does not use, by name (archiveModules minus gameModules), that it is
        // linked without optimisation across the engine, and Compile Locally with its cost
        static std::string prebuiltCostNote(const std::string& id, const std::vector<std::string>& archiveModules,
                                            const std::vector<std::string>& gameModules);
        // the archive id's arch of an Android ABI (arm64-v8a -> arm64; tools/players/package_enginelib.py)
        static std::string androidArch(const std::string& abi);

        static std::filesystem::path installRoot(const std::filesystem::path& override = {});
        // installed and libs-dir libraries of this editor's version, by id
        static std::vector<EngineLibraryInfo> list(const std::filesystem::path& libsDir = {});
        // the installed one of that id this editor may use (its version; anyVersion: any)
        static std::optional<EngineLibraryInfo> find(const std::string& id, const EngineLibraryEnvironment& environment);

        // S30 R9's install: the release's sha256 (a development editor: the archive's own file
        // hashes, with a warning), every file re-hashed, renamed into place; nothing left on a refusal
        static bool install(const std::filesystem::path& archive, const std::filesystem::path& override, std::string& installedId,
                            std::vector<std::string>& warnings, std::string& error, const std::vector<PlayerArchiveHash>* hashes = nullptr);
        static bool remove(const std::string& id, const std::filesystem::path& override, std::string& error);
        static std::string downloadUrl(const std::string& id);
        // `received` follows the bytes; `cancel` stops the transfer
        static bool download(const std::string& id, const std::filesystem::path& override, const std::atomic<bool>* cancel,
                             std::string& installedId, std::vector<std::string>& warnings, std::string& error,
                             std::atomic<uint64_t>* received = nullptr);
        // the release archive's size of that id (0: not in this editor's table)
        static uint64_t archiveSize(const std::string& id, const std::vector<PlayerArchiveHash>& hashes);

        // this computer's probes of toolsFor(platform)
        static std::vector<toolchains::Probe> probeToolchain(BuildPlatform platform, const toolchains::ProbeContext& context);
    };

}
