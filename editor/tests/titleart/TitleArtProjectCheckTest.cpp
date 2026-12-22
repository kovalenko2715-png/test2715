// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// `jasperengine-editor check --titles` (and the bare `check`) runs without the engine, so with no
// System: the editor's resolver must load a project font without the engine's File (which aborts
// without a System). The System of the test binary is detached only in a forked child: fork()
// copies the calling thread alone, so no other thread can call System::instance() while it is null.

#include <gtest/gtest.h>

#include "System.h"
#include "titleart/fonts/FontTestSupport.h"
#include "support/SystemTestAccess.h"
#include "titleart/TitleArtIO.h"
#include "titleart/TitleArtProjectCheck.h"
#include "titleart/TitleArtRenderHost.h"
#include "util/FontFace.h"

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace TitleArtProjectCheckTest_cpp {

namespace {

namespace fs = std::filesystem;
namespace tf = jasperengine::editor::titlefonts::test;
using namespace jasperengine;
using namespace jasperengine::editor;

#ifndef _WIN32
// The engine-free run, in the child (fork(): POSIX only): "" when every check holds, else what failed
std::string titleCheckEngineFreeRun(const fs::path& root) {
    SystemTestAccess::swap(nullptr);
    if (System::hasInstance()) return "the System is still set";
    EditorTitleAssetResolver resolver(nullptr, root, root / "assets");
    titleart::TitleAssetRef ref;
    ref.path = "fonts/Oswald.ttf";
    const titleart::ResolvedTitleAsset asset = resolver.resolve(ref, titleart::TitleAssetKind::Font);
    if (!asset.found) return "the font did not resolve";
    std::string error;
    const std::shared_ptr<FontFace> face = resolver.loadFont(asset, 0, &error);
    if (!face) return "the font did not load: " + error;
    if (face->getFamilyName() != "Oswald") return "the font loaded as '" + face->getFamilyName() + "'";
    if (!face->hasCodepoint('T')) return "the font has no 'T'";
    titleart::ResolvedTitleAsset missing = asset;
    missing.path = (root / "assets" / "fonts" / "gone.ttf").string();
    missing.revision++;
    if (resolver.loadFont(missing, 0, &error) || error.find("gone.ttf") == std::string::npos) return "a vanished font should fail naming its file";

    const TitleArtProjectCheck check = checkTitleArtFiles(root, "assets", {});
    if (check.documents != 1) return "the check saw " + std::to_string(check.documents) + " documents";
    for (const ProjectChecks::Finding& f : check.findings) {
        if (f.code == "title-asset-missing" || f.code == "title-glyph-missing" || f.code == "title-parse-failed") return f.code + ": " + f.message;
    }
    return std::string();
}
#endif

}

#ifndef _WIN32
TEST(TitleArtProjectCheck, LoadsAProjectFontWithNoSystem) {
    tf::ScratchDir scratch("projectcheck");
    const fs::path root = scratch.path();
    std::ofstream(root / "project.yaml") << "name: TitleCheck\nassetsDir: assets\n";
    tf::writeBytes(root / "assets" / "fonts" / "Oswald.ttf", tf::readBytes(tf::oswaldPath()));
    titleart::TitleArtDoc doc = titleart::makeNewTitleArt();
    doc.root["layers"][0]["text"] = "TITLE";
    doc.root["layers"][0]["font"] = titleart::Json{{"path", "fonts/Oswald.ttf"}, {"guid", ""}};
    titleart::normalizeTitleArt(doc, nullptr);
    std::ofstream(root / "assets" / "logo.titleart", std::ios::binary) << titleart::writeTitleArt(doc);
    std::fflush(nullptr);
    const pid_t child = fork();
    ASSERT_GE(child, 0) << "fork failed";
    if (child == 0) {
        const std::string failure = titleCheckEngineFreeRun(root);
        if (!failure.empty()) std::fprintf(stderr, "engine-free title check: %s\n", failure.c_str());
        std::fflush(stderr);
        _exit(failure.empty() ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status)) << "the engine-free title check crashed (signal " << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0) << "see the child's message above";
}
#endif

}  // namespace TitleArtProjectCheckTest_cpp
