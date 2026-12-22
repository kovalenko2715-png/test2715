// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Web build's Emscripten SDK without the emcmake wrapper (emcmake.bat would run through
// cmd.exe): Exporter::detectEmsdk reads an emsdk's layout and .emscripten config,
// emscriptenCMakeArgs adds what emcmake.py adds, emscriptenEnvironment what emsdk_env sets. A fake
// SDK layout here (no real emsdk needed). Also: HttpClient's curl only speaks http(s).

#include <gtest/gtest.h>

#include "Exporter.h"
#include "htmlui/HttpClient.h"
#include "toolchains/ToolchainHashes.gen.h"
#include "util/CommandRunner.h"

#include "support/PosixCompat.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace EmscriptenSdkTest_cpp {

using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // what the SDK's programs and lists look like on this system
#ifdef _WIN32
    const std::string exe = ".exe";
    const std::string pathSeparator = ";";
#else
    const std::string exe;
    const std::string pathSeparator = ":";
#endif

    // a path as a CMake argument holds it (forward slashes)
    std::string cmakePath(const fs::path& path) { return path.generic_string(); }

    void emscriptenSdkWriteFile(const fs::path& path, const std::string& text, bool executable = false) {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
        if (executable) fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace);
    }

    struct FakeEmsdk {
        fs::path root, emscripten, node;
        explicit FakeEmsdk(const std::string& name) {
            root = fs::temp_directory_path() / ("jasper-emsdk-" + name + "-" + std::to_string(::getpid())) / "emsdk & co";
            fs::remove_all(root.parent_path());
            emscripten = root / "upstream" / "emscripten";
            emscriptenSdkWriteFile(emscripten / "emcc", "#!/bin/sh\n", true);
            emscriptenSdkWriteFile(emscripten / "emcmake", "#!/bin/sh\n", true);
            emscriptenSdkWriteFile(emscripten / "cmake" / "Modules" / "Platform" / "Emscripten.cmake", "# toolchain\n");
            emscriptenSdkWriteFile(root / "emsdk.py", "# emsdk\n");
            node = root / "node" / "20.18.0_64bit" / "bin" / ("node" + exe);
            emscriptenSdkWriteFile(node, "#!/bin/sh\n", true);
            emscriptenSdkWriteFile(root / "node" / "18.0.0_64bit" / "bin" / ("node" + exe), "#!/bin/sh\n", true);
        }
        ~FakeEmsdk() {
            std::error_code ec;
            fs::remove_all(root.parent_path(), ec);
        }
    };

    bool emscriptenSdkContains(const std::vector<std::string>& list, const std::string& item) {
        return std::find(list.begin(), list.end(), item) != list.end();
    }

}

TEST(EmscriptenSdk, DetectsTheLayoutAndConfigWithoutEmcmake) {
    FakeEmsdk sdk("layout");
    // the config emsdk writes: NODE_JS relative to emsdk_path (the config's folder)
    emscriptenSdkWriteFile(sdk.root / ".emscripten", "import os\nemsdk_path = os.path.dirname(os.getenv('EM_CONFIG')).replace('\\\\', '/')\n"
                                       "NODE_JS = emsdk_path + '/node/20.18.0_64bit/bin/node" + exe + "'\nLLVM_ROOT = emsdk_path + '/upstream/bin'\n");
    ::unsetenv("EM_CONFIG");
    const EmsdkInfo info = Exporter::detectEmsdk(sdk.root.string());
    ASSERT_TRUE(info.found);
    EXPECT_EQ(fs::path(info.emscripten), sdk.emscripten);
    EXPECT_EQ(fs::path(info.toolchainFile), sdk.emscripten / "cmake" / "Modules" / "Platform" / "Emscripten.cmake");
    EXPECT_EQ(fs::path(info.emsdkRoot), sdk.root);
    EXPECT_EQ(fs::path(info.configFile), sdk.root / ".emscripten");
    EXPECT_EQ(fs::path(info.node), sdk.node);
    ASSERT_GE(info.pathDirs.size(), 3u);
    EXPECT_EQ(fs::path(info.pathDirs[0]), sdk.root);
    EXPECT_EQ(fs::path(info.pathDirs[1]), sdk.emscripten);
    EXPECT_EQ(fs::path(info.pathDirs[2]), sdk.node.parent_path());

    // the emscripten folder pointed at directly works too
    const EmsdkInfo direct = Exporter::detectEmsdk(sdk.emscripten.string());
    ASSERT_TRUE(direct.found);
    EXPECT_EQ(fs::path(direct.emsdkRoot), sdk.root);

    // what emcmake.py adds, as plain argv entries
    std::string error;
    const auto args = Exporter::emscriptenCMakeArgs(info, false, Exporter::emscriptenEnvironment(info), error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_TRUE(emscriptenSdkContains(args, "-DCMAKE_TOOLCHAIN_FILE=" + cmakePath(info.toolchainFile))) << ::testing::PrintToString(args);
    EXPECT_TRUE(emscriptenSdkContains(args, "-DCMAKE_CROSSCOMPILING_EMULATOR=" + cmakePath(sdk.node))) << ::testing::PrintToString(args);

    // the SDK environment: its folders first on PATH, EMSDK / EM_CONFIG / EMSDK_NODE
    const auto env = Exporter::emscriptenEnvironment(info);
    const std::string path = CommandRunner::variable(env, "PATH");
    EXPECT_EQ(path.rfind(sdk.root.string() + pathSeparator + sdk.emscripten.string() + pathSeparator, 0), 0u) << path;
    const char* ownPath = std::getenv("PATH");
    if (ownPath && *ownPath) { EXPECT_NE(path.find(ownPath), std::string::npos); }
    EXPECT_EQ(CommandRunner::variable(env, "EMSDK"), sdk.root.string());
    EXPECT_EQ(CommandRunner::variable(env, "EM_CONFIG"), (sdk.root / ".emscripten").string());
    EXPECT_EQ(fs::path(CommandRunner::variable(env, "EMSDK_NODE")), sdk.node);   // (the config's '/' joins on Windows)
    EXPECT_EQ(CommandRunner::variable(env, "HOME"), std::string(std::getenv("HOME") ? std::getenv("HOME") : ""));
}

TEST(EmscriptenSdk, NodeFromTheNewestInstallWhenTheConfigSaysNothingUsable) {
    FakeEmsdk sdk("noconfig");
    emscriptenSdkWriteFile(sdk.root / ".emscripten", "NODE_JS = os.path.expanduser(os.getenv('NODE', 'node'))\n");
    ::unsetenv("EM_CONFIG");
    const EmsdkInfo info = Exporter::detectEmsdk(sdk.root.string());
    ASSERT_TRUE(info.found);
    EXPECT_EQ(fs::path(info.node), sdk.node);   // 20.18.0 over 18.0.0

    // not an SDK: nothing found (a configured path alone decides)
    EXPECT_FALSE(Exporter::detectEmsdk((sdk.root / "node").string()).found);
}

// The emsdk the editor installs (S102 R8) when the user has none: a web C++ game builds with it alone
// (red before: "the web build of native code needs emsdk (EMSDK or emcc on PATH)" with it installed)
TEST(EmscriptenSdk, ThePinnedOneWhenTheUserHasNone) {
    const fs::path base = fs::temp_directory_path() / ("jasper-emsdk-pinned-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const std::string version = jasperengine::editor::toolchains::pins::EMSDK_VERSION;
    const fs::path root = base / "toolchains" / ("emsdk-" + version);
    emscriptenSdkWriteFile(root / "upstream" / "emscripten" / "emcc", "#!/bin/sh\n", true);
    emscriptenSdkWriteFile(root / "upstream" / "emscripten" / "cmake" / "Modules" / "Platform" / "Emscripten.cmake", "# toolchain\n");
    emscriptenSdkWriteFile(root / "upstream" / "emscripten" / "emscripten-version.txt", "\"" + version + "\"\n");
    emscriptenSdkWriteFile(root / "emsdk.py", "# emsdk\n");
    emscriptenSdkWriteFile(root / ".jasper-toolchain.json", "{\"version\": \"" + version + "\"}\n");
    fs::create_directories(base / "empty-path");
    auto saved = [](const char* name) { const char* v = std::getenv(name); return v ? std::optional<std::string>(v) : std::nullopt; };
    const std::optional<std::string> path = saved("PATH"), emsdk = saved("EMSDK"), toolchains = saved("JASPER_TOOLCHAINS_DIR");
    ::setenv("PATH", (base / "empty-path").string().c_str(), 1);
    ::unsetenv("EMSDK");
    ::setenv("JASPER_TOOLCHAINS_DIR", (base / "toolchains").string().c_str(), 1);
    const EmsdkInfo pinned = Exporter::detectEmsdk("");
    fs::remove(root / ".jasper-toolchain.json");
    const EmsdkInfo none = Exporter::detectEmsdk("");
    for (const auto& [name, value] : {std::pair<const char*, const std::optional<std::string>&>{"PATH", path}, {"EMSDK", emsdk},
                                      {"JASPER_TOOLCHAINS_DIR", toolchains}}) {
        if (value) ::setenv(name, value->c_str(), 1);
        else ::unsetenv(name);
    }
    fs::remove_all(base);
    EXPECT_TRUE(pinned.found);
    EXPECT_EQ(fs::path(pinned.emsdkRoot), root);
    EXPECT_FALSE(none.found) << "an incomplete install is not taken";
}

TEST(HttpClientProtocols, OnlyHttpAndHttpsAreFetched) {
    if (!jasperengine::editor::htmlui::HttpClient::available()) GTEST_SKIP() << "no curl";
    ::unsetenv("JASPERENGINE_IMPORT_MIRROR");
    const fs::path secret = fs::temp_directory_path() / ("jasper-curl-secret-" + std::to_string(::getpid()));
    emscriptenSdkWriteFile(secret, "TOP-SECRET-CONTENT");
    jasperengine::editor::htmlui::HttpClient client;
    const std::string urls[] = {"file://" + secret.string(), "FILE://" + secret.string(), "ftp://127.0.0.1:1/x",
                                "dict://127.0.0.1:1/x", "gopher://127.0.0.1:1/x"};
    for (const std::string& url : urls) {
        const jasperengine::editor::htmlui::HttpResponse response = client.get(url);
        EXPECT_FALSE(response.ok()) << url;
        EXPECT_FALSE(response.error.empty()) << url;
        std::string body;
        if (jasperengine::editor::htmlui::HttpClient::readBody(response, body)) {
            EXPECT_EQ(body.find("TOP-SECRET"), std::string::npos) << url;
        }
    }
    std::error_code ec;
    fs::remove(secret, ec);
}

TEST(EmscriptenSdk, WebBuildsRefuseFoldersCmdWouldExpand) {
    // the check itself (platform-independent): '%' or '"' anywhere in the project, build tree or output path
    EXPECT_EQ(Exporter::webPathRefusal({"/home/dev/My Game & Co (2)", "/home/dev/My Game & Co (2)/.jasperengine/export/web",
                                        "/srv/out/web!build^x"}), "");
    EXPECT_EQ(Exporter::webPathRefusal({fs::path(), "/plain"}), "");
    const std::string refusal = Exporter::webPathRefusal({"/home/dev/game", "/home/dev/game/.jasperengine/export/web", "/srv/100%/web"});
    EXPECT_NE(refusal.find("Web builds on Windows can't use a folder whose path contains %"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("rename the folder"), std::string::npos);
    EXPECT_NE(refusal.find("/srv/100%/web"), std::string::npos);
    EXPECT_NE(Exporter::webPathRefusal({"/home/%USERNAME%/game"}).find("/home/%USERNAME%/game"), std::string::npos);
    EXPECT_NE(Exporter::webPathRefusal({"/home/dev/\"quoted\""}), "");
    // applied on Windows only (elsewhere no shell runs the compiler driver)
#ifdef _WIN32
    EXPECT_NE(Exporter::webBuildRefusal({"C:\\100%\\web"}), "");
#else
    EXPECT_EQ(Exporter::webBuildRefusal({"/srv/100%/web"}), "");
#endif
}

TEST(EmscriptenSdk, WindowsGeneratorFollowsEmcmake) {
    const fs::path base = fs::temp_directory_path() / ("jasper-emgen-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path ninjaDir = base / "ninja dir", makeDir = base / "mingw", batDir = base / "bat";
    emscriptenSdkWriteFile(ninjaDir / "ninja.exe", "x");
    emscriptenSdkWriteFile(makeDir / "mingw32-make.exe", "x");
    emscriptenSdkWriteFile(batDir / "ninja.bat", "x");
    std::string error;
    using Env = CommandRunner::Environment;
    // a generator given, or CMAKE_GENERATOR in the environment: nothing added (CMake reads it)
    EXPECT_TRUE(Exporter::emscriptenWindowsGeneratorArgs(Env{{"PATH", ninjaDir.string()}}, true, error).empty());
    EXPECT_TRUE(Exporter::emscriptenWindowsGeneratorArgs(Env{{"CMAKE_GENERATOR", "Ninja Multi-Config"}, {"PATH", ""}}, false, error).empty());
    EXPECT_TRUE(error.empty());
    // looked up on the SDK environment's PATH: MinGW Makefiles first, then Ninja
    EXPECT_EQ(Exporter::emscriptenWindowsGeneratorArgs(Env{{"PATH", "\"" + ninjaDir.string() + "\";" + makeDir.string()}}, false, error),
              (std::vector<std::string>{"-G", "MinGW Makefiles"}));
    EXPECT_EQ(Exporter::emscriptenWindowsGeneratorArgs(Env{{"PATH", batDir.string() + ";" + ninjaDir.string()}}, false, error),
              (std::vector<std::string>{"-G", "Ninja"}));
    // a ninja.bat is no ninja; nothing found: the error says what to install
    EXPECT_TRUE(Exporter::emscriptenWindowsGeneratorArgs(Env{{"PATH", batDir.string()}}, false, error).empty());
    EXPECT_NE(error.find("Ninja"), std::string::npos);
    std::error_code ec;
    fs::remove_all(base, ec);
}

TEST(EmscriptenSdk, WebBuildsRefuseFileNamesCmdWouldExpand) {
    const fs::path base = fs::temp_directory_path() / ("jasper-emtree-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path assets = base / "assets", lua = base / "lua";
    emscriptenSdkWriteFile(assets / "ok & fine (1)" / "hero!.png", "x");
    emscriptenSdkWriteFile(lua / "main.lua", "x");
    EXPECT_EQ(Exporter::webTreePathRefusal({assets, lua, base / "missing"}), "");
    emscriptenSdkWriteFile(lua / "deep" / "er" / "50%off.lua", "x");
    const std::string refusal = Exporter::webTreePathRefusal({assets, lua});
    EXPECT_NE(refusal.find("rename"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("50%off.lua"), std::string::npos) << refusal;
    // a folder name too
    fs::remove(lua / "deep" / "er" / "50%off.lua");
    fs::create_directories(assets / "%TEMP%");
    EXPECT_NE(Exporter::webTreePathRefusal({assets, lua}).find("%TEMP%"), std::string::npos);
    fs::remove(assets / "%TEMP%");
    // bounded: more entries than allowed is refused (it can't be checked)
    EXPECT_NE(Exporter::webTreePathRefusal({assets, lua}, 2).find("too many"), std::string::npos);
    EXPECT_EQ(Exporter::webTreePathRefusal({assets, lua}, 100), "");
#ifndef _WIN32
    EXPECT_EQ(Exporter::webTreeRefusal({assets}), "");   // applied on Windows only
#endif
    std::error_code ec;
    fs::remove_all(base, ec);
}

// Emscripten 6 on Windows has emcc.exe (and emcmake.exe) launchers where earlier versions had .bat
TEST(EmscriptenSdk, AcceptsTheEmscripten6WindowsLayout) {
    const fs::path base = fs::temp_directory_path() / ("jasper-emsdk6-" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path emscripten = base / "emsdk" / "upstream" / "emscripten";
    emscriptenSdkWriteFile(emscripten / "emcc.exe", "MZ");
    emscriptenSdkWriteFile(emscripten / "emcmake.exe", "MZ");
    emscriptenSdkWriteFile(emscripten / "cmake" / "Modules" / "Platform" / "Emscripten.cmake", "# toolchain\n");
    emscriptenSdkWriteFile(base / "emsdk" / "emsdk.py", "# emsdk\n");
    const EmsdkInfo info = Exporter::detectEmsdk((base / "emsdk").string());
    EXPECT_TRUE(info.found);
    EXPECT_EQ(fs::path(info.emscripten), emscripten);
    std::error_code ec;
    fs::remove_all(base, ec);
}

}  // namespace EmscriptenSdkTest_cpp
