// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The runtime UserSettings.xml is replaced atomically (docs/specs/S03-data-safety.md B4, AC21)

#include "UserSettings.h"
#include "Engine.h"
#include "System.h"
#include "io/AtomicFile.h"
#include "io/FileUtils.h"
#include "io/UserSettingsStore.h"
#include "support/TestTempDir.h"
#include "TestSystem.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <optional>
#include <string>

namespace io_UserSettingsTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using jasperengine::test::TestTempDir;

namespace {

    // The test binary's System (TestMain started the engine with it), its user data directory
    // pointed at the test's own directory
    class UserSettingsTest: public ::testing::Test {
    protected:
        void SetUp() override {
            system = &test::TestSystem::get();
            // the store reads its file (data://UserSettings.xml) again, in this directory
            UserSettingsStore::instance().unload();
            system->setUserDataPath(dir.path().string());
            system->fileSystemSyncs = 0;
        }
        void TearDown() override {
            io::setAtomicFileFaultInjector(nullptr);
            UserSettingsStore::instance().unload();
            system->setUserDataPath("");
        }

        TestTempDir dir{"usersettings"};
        test::TestSystem* system = nullptr;
    };

}

// upstream's write-behind store (script data): a change is in memory at once and on the disk at
// the next save (UserSettings::save, a second later at the latest, app pause, shutdown); each
// save is S03's atomic write
TEST_F(UserSettingsTest, AtomicOnCrash){
    UserSettings::setStringForKey("player", "Ada");
    UserSettings::setIntegerForKey("level", 3);
    UserSettings::save();
    const fs::path file = dir / "UserSettings.xml";
    ASSERT_TRUE(fs::exists(file));
    const std::string saved = TestTempDir::read(file);
    EXPECT_GE(system->fileSystemSyncs, 1);

    // the process "dies" in the middle of the next save: the rename never happens
    io::setAtomicFileFaultInjector([](std::string_view step, const fs::path&) -> std::error_code {
        return step == "rename" ? std::make_error_code(std::errc::io_error) : std::error_code();
    });
    UserSettings::setIntegerForKey("level", 4);
    UserSettings::save();
    io::setAtomicFileFaultInjector(nullptr);

    // the file is the one of before, whole; the change waits for the next save
    EXPECT_EQ(TestTempDir::read(file), saved);
    EXPECT_EQ(UserSettings::getIntegerForKey("level"), 4);
    EXPECT_EQ(UserSettings::getStringForKey("player"), "Ada");
    for (const auto& entry : fs::directory_iterator(dir.path())){
        EXPECT_FALSE(io::isTemporarySiblingName(entry.path().filename().string())) << entry.path();
    }
    UserSettings::save();
    EXPECT_NE(TestTempDir::read(file).find("4"), std::string::npos);

    UserSettings::setIntegerForKey("level", 5);
    EXPECT_EQ(UserSettings::getIntegerForKey("level"), 5);
    UserSettings::removeKey("player");
    EXPECT_EQ(UserSettings::getStringForKey("player", "none"), "none");
}

#if defined(__linux__) && !defined(__ANDROID__)
// The per-user folder of a Linux export (SystemLinux::getUserDataPath), which run_build also places a
// compiled game's bundles in: $XDG_DATA_HOME/<identifier> when it is absolute, else
// ~/.local/share/<identifier>
TEST(UserDataFolder, LinuxExportsKeepItInTheXdgDataHome) {
    auto saved = [](const char* name) -> std::optional<std::string> {
        const char* value = std::getenv(name);
        return value ? std::optional<std::string>(value) : std::nullopt;
    };
    const std::optional<std::string> xdg = saved("XDG_DATA_HOME");
    const std::optional<std::string> home = saved("HOME");
    auto restore = [](const char* name, const std::optional<std::string>& value) {
        if (value) setenv(name, value->c_str(), 1);
        else unsetenv(name);
    };

    setenv("HOME", "/home/player", 1);
    setenv("XDG_DATA_HOME", "/data/xdg", 1);
    EXPECT_EQ(FileUtils::xdgDataFolder("Arcade"), "/data/xdg/Arcade");
    setenv("XDG_DATA_HOME", "relative/xdg", 1);
    EXPECT_EQ(FileUtils::xdgDataFolder("Arcade"), "/home/player/.local/share/Arcade") << "a relative XDG_DATA_HOME is ignored";
    unsetenv("XDG_DATA_HOME");
    EXPECT_EQ(FileUtils::xdgDataFolder("Arcade"), "/home/player/.local/share/Arcade");
    EXPECT_EQ(FileUtils::xdgDataFolder(""), "");

    restore("XDG_DATA_HOME", xdg);
    restore("HOME", home);
}
#endif

}  // namespace io_UserSettingsTest_cpp
