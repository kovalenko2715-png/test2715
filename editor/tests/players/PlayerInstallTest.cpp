// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Player runtime archives (docs/specs/S30-shipping.md R8-R10, D5): an archive is installed only
// when it is the release's (its SHA-256 in the editor's table) and its binaries match its own
// player-info.json; nothing is left behind when it is refused; the editor finds only runtimes of
// its own version.

#include "support/TestTempDir.h"

#include "players/PlayerRuntimes.h"
#include "serialization/CookedScene.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <optional>
#include <string>

namespace player_install_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;


    const char* ID = "linux-x64-glcore-release";
    const std::string BINARY = "\x7f" "ELF player bytes";

    PlayerInfo info(const std::string& binarySha) {
        PlayerInfo p;
        p.id = ID;
        p.platform = "linux";
        p.arch = "x64";
        p.backend = "glcore";
        p.flavour = "release";
        p.engineVersion = PlayerRuntimes::editorVersion();
        p.contentFormatVersion = jasperengine::cook::contentFormatVersion();
        p.notices = {"lua"};
        p.executables["files/jasperengine-player"] = binarySha;
        p.executable = "jasperengine-player";
        return p;
    }

    // an archive as tools/players/package_player.py --zip writes it
    fs::path writeArchive(const fs::path& path, const std::string& binary, const PlayerInfo& p,
                          const std::string& extraName = "", const std::string& extra = "") {
        ZipWriter zip;
        std::string error;
        EXPECT_TRUE(zip.open(path, error)) << error;
        const std::string json = p.toJson();
        EXPECT_TRUE(zip.add("player-info.json", json.data(), json.size(), false, error)) << error;
        EXPECT_TRUE(zip.add("files/jasperengine-player", binary.data(), binary.size(), false, error)) << error;
        EXPECT_TRUE(zip.add("licenses/lua-LICENSE", "MIT", 3, false, error)) << error;
        if (!extraName.empty()) {
            EXPECT_TRUE(zip.add(extraName, extra.data(), extra.size(), false, error)) << error;
        }
        EXPECT_TRUE(zip.finish(error)) << error;
        return path;
    }

    std::string fileSha(const fs::path& path) {
        std::string hex;
        sha256File(path, hex);
        return hex;
    }

    // JASPER_PLAYERS_DIR set (nullptr: removed) for the test's scope
    class PlayersDirEnv {
    public:
        explicit PlayersDirEnv(const char* value) {
            if (const char* old = std::getenv(NAME)) previous = old;
            set(value);
        }
        ~PlayersDirEnv() { set(previous ? previous->c_str() : nullptr); }

    private:
        static constexpr const char* NAME = "JASPER_PLAYERS_DIR";
        static void set(const char* value) {
#ifdef _WIN32
            _putenv_s(NAME, value ? value : "");
#else
            if (value) {
                setenv(NAME, value, 1);
            } else {
                unsetenv(NAME);
            }
#endif
        }
        std::optional<std::string> previous;
    };

}

namespace player_install_test {

using namespace player_install_test;

TEST(PlayerInstall, TheReleasesArchiveInstallsAndIsFound) {
    TestTempDir dir("players");
    const fs::path archive = writeArchive(dir / "a.zip", BINARY, info(sha256Hex(BINARY)));
    const std::string sha = fileSha(archive);
    const std::vector<PlayerArchiveHash> table = {{ID, sha.c_str(), fs::file_size(archive)}};
    std::string installed, error;
    std::vector<std::string> warnings;
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "root", installed, warnings, error, &table)) << error;
    EXPECT_EQ(installed, ID);
    EXPECT_TRUE(warnings.empty());
    const fs::path binary = PlayerRuntimes::installRoot(dir / "root") / ID / "files/jasperengine-player";
    ASSERT_TRUE(fs::is_regular_file(binary));
    EXPECT_NE(fs::status(binary).permissions() & fs::perms::owner_exec, fs::perms::none);

    const std::optional<PlayerInfo> found = PlayerRuntimes::find(ID, dir / "root", false, error);
    ASSERT_TRUE(found.has_value()) << error;
    EXPECT_EQ(found->notices, std::vector<std::string>{"lua"});
    EXPECT_TRUE(PlayerRuntimes::remove(ID, dir / "root", error)) << error;
    EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "root", false, error).has_value());
}

TEST(PlayerInstall, RefusesAnotherArchiveADamagedOneAndEscapingEntries) {
    TestTempDir dir("players");
    const fs::path good = writeArchive(dir / "good.zip", BINARY, info(sha256Hex(BINARY)));
    const std::string sha = fileSha(good);
    const std::vector<PlayerArchiveHash> table = {{ID, sha.c_str(), fs::file_size(good)}};
    std::string installed, error;
    std::vector<std::string> warnings;

    // not the release's bytes
    const fs::path other = writeArchive(dir / "other.zip", BINARY, info(sha256Hex(BINARY)), "extra.txt", "x");
    EXPECT_FALSE(PlayerRuntimes::install(other, dir / "root", installed, warnings, error, &table));
    EXPECT_NE(error.find("not the release's archive"), std::string::npos) << error;

    // a development editor (no table) takes it with a warning, but checks its binaries
    const std::vector<PlayerArchiveHash> none;
    const fs::path damaged = writeArchive(dir / "damaged.zip", "other bytes", info(sha256Hex(BINARY)));
    EXPECT_FALSE(PlayerRuntimes::install(damaged, dir / "root", installed, warnings, error, &none));
    EXPECT_NE(error.find("does not match"), std::string::npos) << error;
    EXPECT_FALSE(warnings.empty());

    const fs::path escaping = writeArchive(dir / "escape.zip", BINARY, info(sha256Hex(BINARY)), "../outside.txt", "x");
    EXPECT_FALSE(PlayerRuntimes::install(escaping, dir / "root", installed, warnings, error, &none));
    EXPECT_FALSE(fs::exists(dir / "outside.txt"));
    EXPECT_FALSE(fs::exists(dir / "root" / "outside.txt"));

    // nothing half-installed
    std::error_code ec;
    const fs::path root = PlayerRuntimes::installRoot(dir / "root");
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        ADD_FAILURE() << "left behind: " << entry.path();
    }
}

TEST(PlayerInstall, AnotherEditorVersionIsNotUsed) {
    TestTempDir dir("players");
    PlayerInfo p = info(sha256Hex(BINARY));
    p.engineVersion = "v0.0.1-other";
    const fs::path archive = writeArchive(dir / "old.zip", BINARY, p);
    const std::vector<PlayerArchiveHash> none;
    std::string installed, error;
    std::vector<std::string> warnings;
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "root", installed, warnings, error, &none)) << error;
    EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "root", false, error).has_value());
    EXPECT_NE(error.find("v0.0.1-other"), std::string::npos) << error;
    EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "root", true, error).has_value()) << error;
}

// #1053: a --players-dir without the runtime is an error that says what it holds, never the same id
// from another search dir; a <dir>/<version>/<id> (the cache's layout) is named with the directory to pass
TEST(PlayerInstall, APlayersDirWithoutTheRuntimeIsAnErrorNotAnotherCopy) {
    TestTempDir dir("players");
    const std::vector<PlayerArchiveHash> none;
    std::string installed, error;
    std::vector<std::string> warnings;
    const fs::path archive = writeArchive(dir / "a.zip", BINARY, info(sha256Hex(BINARY)));
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "env", installed, warnings, error, &none)) << error;
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "mine" / "nightly-20261211", installed, warnings, error, &none)) << error;
    PlayerInfo other = info(sha256Hex(BINARY));
    other.id = "linux-x64-vulkan-release";
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "b.zip", BINARY, other), dir / "flat", installed, warnings, error, &none)) << error;
    const PlayersDirEnv env((dir / "env").string().c_str());

    EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "mine", false, error).has_value()) << error;
    EXPECT_NE(error.find("the players directory " + (dir / "mine").string() + " (--players-dir) has no player runtime " + ID),
              std::string::npos) << error;
    EXPECT_NE(error.find((dir / "mine" / "nightly-20261211" / ID).string() + " is one a level deeper: pass " +
                         (dir / "mine" / "nightly-20261211").string() + " as --players-dir"),
              std::string::npos) << error;
    EXPECT_EQ(error.find((dir / "env").string()), std::string::npos) << error;
    // nor a release variant of it from elsewhere
    EXPECT_TRUE(PlayerRuntimes::findVariants(ID, dir / "mine", false).empty());

    EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "flat", false, error).has_value()) << error;
    EXPECT_NE(error.find("found there: linux-x64-vulkan-release"), std::string::npos) << error;

    // the directory that holds it serves it
    const std::optional<PlayerInfo> found = PlayerRuntimes::find(ID, dir / "mine" / "nightly-20261211", false, error);
    ASSERT_TRUE(found.has_value()) << error;
    EXPECT_EQ(found->dir, dir / "mine" / "nightly-20261211" / ID);
}

// #1053: JASPER_PLAYERS_DIR stays one search dir among others (downloads go to the cache), but a
// build whose runtime came from elsewhere says so (W-PLAYERS-DIR); none when it holds the runtime
TEST(PlayerInstall, ARuntimeFromOutsideJasperPlayersDirIsNamed) {
    TestTempDir dir("players");
    const std::vector<PlayerArchiveHash> none;
    std::string installed, error;
    std::vector<std::string> warnings;
    const fs::path archive = writeArchive(dir / "a.zip", BINARY, info(sha256Hex(BINARY)));
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "cache", installed, warnings, error, &none)) << error;
    ASSERT_TRUE(PlayerRuntimes::install(archive, dir / "env" / "nightly-20261211", installed, warnings, error, &none)) << error;
    const std::optional<PlayerInfo> used = PlayerRuntimes::find(ID, dir / "cache", false, error);
    ASSERT_TRUE(used.has_value()) << error;

    {
        const PlayersDirEnv env(nullptr);
        EXPECT_EQ(PlayerRuntimes::outsideEnvDir(*used), "");
    }
    {
        const PlayersDirEnv env((dir / "cache").string().c_str());
        EXPECT_EQ(PlayerRuntimes::outsideEnvDir(*used), "");
    }
    const PlayersDirEnv env((dir / "env").string().c_str());
    const std::string warning = PlayerRuntimes::outsideEnvDir(*used);
    EXPECT_NE(warning.find("the players directory " + (dir / "env").string() + " (JASPER_PLAYERS_DIR) has no player runtime " + ID),
              std::string::npos) << warning;
    EXPECT_NE(warning.find("pass " + (dir / "env" / "nightly-20261211").string() + " as JASPER_PLAYERS_DIR"), std::string::npos) << warning;
    EXPECT_NE(warning.find("the build uses " + used->dir.string()), std::string::npos) << warning;
}

// The editor cooks its own format: a runtime that reads an older minor would skip what is newer,
// so it is not used unless --allow-player-mismatch asks for it (the error names the fix); a
// runtime of a newer minor is. One from before prefabs by GUID (PREFAB_GUID_MINOR, content-bundles
// R12, R47) reads no build of this editor, so not even --allow-player-mismatch takes it. (While the
// cooked minor is PREFAB_GUID_MINOR, every older runtime is one of those.)
TEST(PlayerInstall, APlayerOfAnOlderContentMinorIsNotUsed) {
    static_assert(jasperengine::cook::FORMAT_MINOR > 0, "an older minor exists");
    // what a build without a Build Profile writes: the cooked files' format
    const std::string writes = jasperengine::cook::buildContentFormatVersion(false);
    TestTempDir dir("players");
    const std::vector<PlayerArchiveHash> none;
    std::string installed, error;
    std::vector<std::string> warnings;
    const std::string major = std::to_string(jasperengine::cook::FORMAT_MAJOR) + ".";

    PlayerInfo old = info(sha256Hex(BINARY));
    old.contentFormatVersion = major + std::to_string(jasperengine::cook::FORMAT_MINOR - 1);
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "old.zip", BINARY, old), dir / "old", installed, warnings, error, &none)) << error;
    if (jasperengine::cook::FORMAT_MINOR - 1 >= jasperengine::cook::PREFAB_GUID_MINOR) {
        EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "old", false, error).has_value());
        EXPECT_NE(error.find("reads content format " + old.contentFormatVersion + ", older than the " + writes +
                             " this editor writes: update the player runtime"), std::string::npos) << error;
        EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "old", true, error).has_value()) << error;
    }

    // a runtime before prefabs by GUID: refused, with or without --allow-player-mismatch
    PlayerInfo beforeGuids = info(sha256Hex(BINARY));
    beforeGuids.contentFormatVersion = major + std::to_string(jasperengine::cook::PREFAB_GUID_MINOR - 1);
    const std::string guids = major + std::to_string(jasperengine::cook::PREFAB_GUID_MINOR);
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "guids.zip", BINARY, beforeGuids), dir / "guids", installed, warnings, error, &none)) << error;
    for (bool allowMismatch : {false, true}) {
        EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "guids", allowMismatch, error).has_value());
        EXPECT_NE(error.find("reads content format " + beforeGuids.contentFormatVersion + ", older than the " + guids +
                             " every build needs (prefabs by GUID): update the player runtime"), std::string::npos) << error;
        EXPECT_TRUE(PlayerRuntimes::findVariants(ID, dir / "guids", allowMismatch).empty());
    }

    PlayerInfo newer = info(sha256Hex(BINARY));
    newer.contentFormatVersion = major + std::to_string(jasperengine::cook::FORMAT_MINOR + 1);
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "new.zip", BINARY, newer), dir / "new", installed, warnings, error, &none)) << error;
    EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "new", false, error).has_value()) << error;

    PlayerInfo otherMajor = info(sha256Hex(BINARY));
    otherMajor.contentFormatVersion = std::to_string(jasperengine::cook::FORMAT_MAJOR + 1) + ".0";
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "major.zip", BINARY, otherMajor), dir / "major", installed, warnings, error, &none)) << error;
    EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "major", true, error).has_value());
}

// Content of a build without a Build Profile is laid out as the cooked files' minor (FORMAT_MINOR):
// game.json's buildProfile and defines are the only thing BUILD_PROFILE_MINOR adds. A player runtime
// of that layout still serves such a build; a runtime older than BUILD_PROFILE_MINOR (every one
// released before Build Profiles) refuses a Build Profile's build. (Once a later cooked minor passed
// BUILD_PROFILE_MINOR, S95's 1.12 and 1.13, a runtime of the layout reads the profile too.)
TEST(PlayerInstall, APlayerOfTheContentBeforeBuildProfilesServesABuildWithoutOne) {
    TestTempDir dir("players");
    const std::vector<PlayerArchiveHash> none;
    std::string installed, error;
    std::vector<std::string> warnings;
    const std::string major = std::to_string(jasperengine::cook::FORMAT_MAJOR) + ".";
    PlayerInfo layoutInfo = info(sha256Hex(BINARY));
    layoutInfo.contentFormatVersion = jasperengine::cook::buildContentFormatVersion(false);
    const std::string layout = major + std::to_string(jasperengine::cook::FORMAT_MINOR);
    ASSERT_EQ(layoutInfo.contentFormatVersion, layout);
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "layout.zip", BINARY, layoutInfo), dir / "layout", installed, warnings, error, &none)) << error;
    EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "layout", false, error).has_value()) << error;
    EXPECT_EQ(PlayerRuntimes::findVariants(ID, dir / "layout", false).size(), 1u);

    // a build of a Build Profile needs game.json's profile and defines read: a runtime before
    // BUILD_PROFILE_MINOR is refused, --allow-player-mismatch too (it would run a demo as the full
    // game), naming the fix
    const std::string profile = jasperengine::cook::buildContentFormatVersion(true);
    PlayerInfo before = info(sha256Hex(BINARY));
    before.contentFormatVersion = major + std::to_string(jasperengine::cook::BUILD_PROFILE_MINOR - 1);
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "before.zip", BINARY, before), dir / "before", installed, warnings, error, &none)) << error;
    for (bool allowMismatch : {false, true}) {
        EXPECT_FALSE(PlayerRuntimes::find(ID, dir / "before", allowMismatch, error, profile, true).has_value());
        EXPECT_NE(error.find("reads content format " + before.contentFormatVersion + ", older than the " + profile +
                             " a Build Profile's build needs (its game.json's profile and defines): update the player runtime"),
                  std::string::npos)
            << error;
        EXPECT_TRUE(PlayerRuntimes::findVariants(ID, dir / "before", allowMismatch, profile, true).empty());
    }
    // the layout's runtime serves a profile's build when the layout is no older than BUILD_PROFILE_MINOR
    EXPECT_EQ(PlayerRuntimes::find(ID, dir / "layout", false, error, profile, true).has_value(),
              jasperengine::cook::FORMAT_MINOR >= jasperengine::cook::BUILD_PROFILE_MINOR) << error;
    // and a runtime of this editor serves both
    PlayerInfo current = info(sha256Hex(BINARY));
    ASSERT_TRUE(PlayerRuntimes::install(writeArchive(dir / "current.zip", BINARY, current), dir / "current", installed, warnings, error, &none)) << error;
    EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "current", false, error, profile, true).has_value()) << error;
    EXPECT_TRUE(PlayerRuntimes::find(ID, dir / "current", false, error).has_value()) << error;
}

// A nightly (nightly-YYYYMMDD, .github/workflows/build-release.yml) is a release like a stable
// v<major>.<minor>.<patch>: its editor downloads the players of its own tag, hash-checked; a
// git describe stamp or a two-part tag is a development editor
TEST(PlayerInstall, StableAndNightlyEditorsDownloadFromTheirOwnRelease) {
    EXPECT_TRUE(PlayerRuntimes::isReleaseVersion("v1.2.3"));
    EXPECT_TRUE(PlayerRuntimes::isReleaseVersion("nightly-20261112"));
    for (const char* development : {"v1.2", "v1.2.3-4-gabc1234", "v1.2.3-dirty", "nightly-2026111", "nightly-20261112-dirty",
                                    "nightly-2026-11-12", "abc1234", "unknown", ""})
        EXPECT_FALSE(PlayerRuntimes::isReleaseVersion(development)) << development;

    EXPECT_EQ(PlayerRuntimes::releaseUrl(ID, "nightly-20261112"),
              "https://github.com/Arakuma-Studio/JasperEngine/releases/download/nightly-20261112/"
              "jasperengine-player-linux-x64-glcore-release-nightly-20261112.zip");
    EXPECT_EQ(PlayerRuntimes::releaseUrl(ID, "v1.2.3"),
              "https://github.com/Arakuma-Studio/JasperEngine/releases/download/v1.2.3/jasperengine-player-linux-x64-glcore-release-v1.2.3.zip");
}

// #469: a development editor missing a runtime this computer cannot build is told where it is built
// and what works here instead, not to run tools/build.sh players (which builds none of them)
TEST(PlayerInstall, AMissingRuntimeSaysWhereItIsBuilt) {
    TestTempDir dir("players");
    std::string error;
    EXPECT_FALSE(PlayerRuntimes::find("ios-arm64-metal-development", dir / "root", false, error).has_value());
#if defined(__APPLE__)
    EXPECT_NE(error.find("tools/ci/players-apple.sh ios development builds this one"), std::string::npos) << error;
#else
    EXPECT_NE(error.find("iOS player runtimes are built on a Mac with Xcode: tools/ci/players-apple.sh ios development there"),
              std::string::npos) << error;
    EXPECT_NE(error.find("`jasperengine-editor export --platform ios`"), std::string::npos) << error;
#endif
    EXPECT_EQ(error.find("tools/build.sh players"), std::string::npos) << error;
    EXPECT_FALSE(PlayerRuntimes::find("android-universal-gles3-development", dir / "root", false, error).has_value());
    EXPECT_NE(error.find("tools/build.sh players"), std::string::npos) << error;
}

TEST(PlayerInstall, TheLocalRuntimeHintPerHostAndPlatform) {
    const std::string buildSh = "a development editor uses local players: tools/build.sh players, then --players-dir or JASPER_PLAYERS_DIR";
    for (const char* host : {"linux", "macos", "windows"}) {
        for (const char* id : {"linux-x64-glcore-release", "web-wasm32-gles3-development", "android-universal-gles3-development-ui"}) {
            EXPECT_EQ(PlayerRuntimes::localRuntimeHint(id, host), buildSh) << host << " " << id;
            EXPECT_TRUE(PlayerRuntimes::hostBuildsRuntime(id, host)) << host << " " << id;
        }
    }
    struct Case { const char* id; const char* builder; const char* script; const char* source; };
    const Case cases[] = {
        {"ios-arm64-metal-development", "macos", "tools/ci/players-apple.sh ios development", "--platform ios`) writes the project that ./jasperengine.py --platform ios-xcode builds on a Mac"},
        {"macos-universal-glcore-release-lite3d", "macos", "tools/ci/players-apple.sh macos-glcore release", "--platform macos`) writes the project that ./jasperengine.py --platform macos builds on a Mac"},
        {"windows-x64-vulkan-development", "windows", "tools/ci/players-windows.sh vulkan development", "--platform windows`) writes the project that ./jasperengine.py --platform windows builds on Windows"},
    };
    for (const Case& c : cases) {
        for (const char* host : {"linux", "macos", "windows"}) {
            const std::string hint = PlayerRuntimes::localRuntimeHint(c.id, host);
            const bool builds = std::string(host) == c.builder;
            EXPECT_EQ(PlayerRuntimes::hostBuildsRuntime(c.id, host), builds) << host << " " << c.id;
            EXPECT_NE(hint.find(c.script), std::string::npos) << hint;
            EXPECT_EQ(hint.find("tools/build.sh players"), std::string::npos) << hint;
            if (builds) {
                EXPECT_NE(hint.find("builds this one"), std::string::npos) << hint;
                EXPECT_EQ(hint.find("export --platform"), std::string::npos) << hint;
            } else {
                EXPECT_NE(hint.find(std::string(c.script) + " there, from this editor's commit"), std::string::npos) << hint;
                EXPECT_NE(hint.find(c.source), std::string::npos) << hint;
            }
        }
    }
}

}  // namespace player_install_test
