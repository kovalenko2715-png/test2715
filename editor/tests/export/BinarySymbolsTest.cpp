// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Release binaries have no symbols (docs/specs/content-bundles.md R60, R62): the check reads ELF, PE
// and Mach-O binaries made by real linkers (fixtures/binary-symbols, make.sh) as expected.txt says,
// the rows tools/ci/check_stripped.py --self-test reads too; the list it embeds is the file's;
// truncated and corrupted binaries are a finding, never a crash; a build's binaries are found by
// their magic, split symbols left out; and a release build fails on a binary with symbols, naming
// it, where a Development Build is not checked.

#include "Project.h"
#include "support/ExporterTestAccess.h"
#include "support/TestTempDir.h"

#include "export/BinarySymbols.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace BinarySymbolsTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;

const fs::path kFixtures = fs::path(JASPER_TEST_FIXTURES_DIR) / "binary-symbols";

std::vector<uint8_t> readBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct Row {
    std::string file, checkedAs, format, platform, kind;
    std::vector<std::string> findings;
};

// expected.txt: <file> <checked as> <format> <platform> <executable|library> <finding>...
std::vector<Row> expectedRows() {
    std::vector<Row> rows;
    std::ifstream in(kFixtures / "expected.txt");
    std::string line;
    while (std::getline(in, line)) {
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        Row row;
        if (!(words >> row.file >> row.checkedAs >> row.format >> row.platform >> row.kind)) continue;
        for (std::string finding; words >> finding;) row.findings.push_back(finding);
        rows.push_back(row);
    }
    return rows;
}

// the report as expected.txt's words: clean, malformed, or symtab, debug and exports:<symbol>...
std::vector<std::string> findingsOf(const BinarySymbolReport& report) {
    for (const std::string& problem : report.problems)
        if (problem.rfind("cannot read", 0) == 0 || problem.rfind("not an ELF", 0) == 0) return {"malformed"};
    std::vector<std::string> words;
    if (report.hasSymbolTable) words.push_back("symtab");
    if (!report.debugSections.empty()) words.push_back("debug");
    for (const std::string& symbol : report.unexpectedExports) words.push_back("exports:" + symbol);
    if (words.empty()) words.push_back("clean");
    return words;
}

// as check_stripped.py's matches(): clean and malformed alone; symtab and debug exactly; each expected
// export among the unexpected ones, which are there exactly when one is expected
bool findingsMatch(const std::vector<std::string>& got, const std::vector<std::string>& want) {
    auto exports = [](const std::vector<std::string>& words) {
        std::set<std::string> out;
        for (const std::string& word : words)
            if (word.rfind("exports:", 0) == 0) out.insert(word);
        return out;
    };
    auto flags = [](const std::vector<std::string>& words) {
        std::set<std::string> out;
        for (const std::string& word : words)
            if (word.rfind("exports:", 0) != 0) out.insert(word);
        return out;
    };
    const std::set<std::string> gotExports = exports(got), wantExports = exports(want);
    return flags(got) == flags(want) && std::includes(gotExports.begin(), gotExports.end(), wantExports.begin(), wantExports.end()) &&
           gotExports.empty() == wantExports.empty();
}

std::string joined(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) text += (text.empty() ? "" : " ") + word;
    return text;
}

TEST(BinarySymbols, FixturesReadAsExpected) {
    const std::vector<Row> rows = expectedRows();
    ASSERT_GE(rows.size(), 16u) << "expected.txt under " << kFixtures;
    std::set<std::string> formats;
    for (const Row& row : rows) {
        SCOPED_TRACE(row.file + " as " + row.checkedAs);
        const std::vector<uint8_t> bytes = readBytes(kFixtures / row.file);
        ASSERT_FALSE(bytes.empty());
        const BinarySymbolReport report = checkReleaseBinary(bytes, row.checkedAs, releaseExports());
        EXPECT_TRUE(findingsMatch(findingsOf(report), row.findings))
            << "found " << joined(findingsOf(report)) << ", expected " << joined(row.findings) << " (" << joined(report.problems) << ")";
        // a clean binary has no problem, and a finding is one
        EXPECT_EQ(report.problems.empty(), row.findings == std::vector<std::string>{"clean"}) << joined(report.problems);
        if (row.format == "-") continue;
        EXPECT_EQ(report.format, row.format);
        EXPECT_EQ(report.platform, row.platform);
        EXPECT_EQ(report.executable ? "executable" : "library", row.kind);
        formats.insert(report.format);
    }
    EXPECT_EQ(formats, (std::set<std::string>{"ELF", "Mach-O", "PE"}));
}

// what a finding says: the symbol table, the debug sections by name, the exports by name
TEST(BinarySymbols, ProblemsNameWhatWasFound) {
    const BinarySymbolReport symbols = checkReleaseBinary(readBytes(kFixtures / "elf-exe-symbols"), "game", releaseExports());
    ASSERT_EQ(symbols.problems.size(), 2u) << joined(symbols.problems);
    EXPECT_EQ(symbols.problems[0], "has a symbol table (.symtab)");
    EXPECT_NE(symbols.problems[1].find(".debug_info"), std::string::npos) << symbols.problems[1];
    EXPECT_NE(std::find(symbols.debugSections.begin(), symbols.debugSections.end(), ".debug_info"), symbols.debugSections.end());

    // the release split leaves .gnu_debuglink, which only names the symbols file
    const BinarySymbolReport clean = checkReleaseBinary(readBytes(kFixtures / "elf-exe-clean"), "game", releaseExports());
    EXPECT_TRUE(clean.problems.empty()) << joined(clean.problems);
    EXPECT_TRUE(clean.debugSections.empty()) << joined(clean.debugSections);
    EXPECT_TRUE(clean.unexpectedExports.empty()) << joined(clean.unexpectedExports);

    const BinarySymbolReport android = checkReleaseBinary(readBytes(kFixtures / "elf-android-arm64-exports.so"), "libjasperengine-android.so",
                                                          releaseExports());
    ASSERT_FALSE(android.problems.empty());
    EXPECT_NE(android.problems.back().find("engine_internal"), std::string::npos) << android.problems.back();
    // the JNI entry points are what the list allows
    for (const std::string allowed : {"JNI_OnLoad", "GameActivity_onCreate", "Java_com_jaspergameengine_jasperengine_MainActivity_onBackPressedNative"}) {
        EXPECT_NE(std::find(android.exportedSymbols.begin(), android.exportedSymbols.end(), allowed), android.exportedSymbols.end()) << allowed;
        EXPECT_EQ(std::find(android.unexpectedExports.begin(), android.unexpectedExports.end(), allowed), android.unexpectedExports.end()) << allowed;
    }
}

TEST(BinarySymbols, EmbeddedListIsTheEngineFile) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine" / "platform" / "release-exports.txt", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<ReleaseExport> parsed;
    std::string error;
    ASSERT_TRUE(parseReleaseExports(text, parsed, error)) << error;
    ASSERT_FALSE(parsed.empty());
    ASSERT_EQ(parsed.size(), releaseExports().size());
    for (size_t i = 0; i < parsed.size(); i++) {
        EXPECT_EQ(parsed[i].platform, releaseExports()[i].platform);
        EXPECT_EQ(parsed[i].binary, releaseExports()[i].binary);
        EXPECT_EQ(parsed[i].symbol, releaseExports()[i].symbol);
    }
    for (const char* bad : {"linux executable", "mars executable x", "linux executable a b"}) {
        EXPECT_FALSE(parseReleaseExports(bad, parsed, error)) << bad;
        EXPECT_NE(error.find("line 1"), std::string::npos) << error;
    }
    EXPECT_TRUE(parseReleaseExports("# a comment\n\nlinux executable _start  # why\n", parsed, error)) << error;
    ASSERT_EQ(parsed.size(), 1u);
    EXPECT_EQ(parsed[0].symbol, "_start");
}

// a binary cut short or with a corrupted byte is read without reading past its end (the ASan lane
// sees any such read), and a cut one that had findings still has one
TEST(BinarySymbols, MalformedBinariesAreFindingsNotCrashes) {
    for (const Row& row : expectedRows()) {
        SCOPED_TRACE(row.file);
        const std::vector<uint8_t> bytes = readBytes(kFixtures / row.file);
        const bool dirty = row.findings != std::vector<std::string>{"clean"};
        for (size_t cut : {size_t(0), size_t(1), size_t(3), size_t(4), size_t(16), size_t(52), size_t(63), size_t(64), size_t(100),
                           bytes.size() / 3, bytes.size() / 2, bytes.size() - 1}) {
            if (cut >= bytes.size()) continue;
            const std::vector<uint8_t> shorter(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
            const BinarySymbolReport report = checkReleaseBinary(shorter, row.checkedAs, releaseExports());
            if (dirty) {
                EXPECT_FALSE(report.problems.empty()) << "cut at " << cut;
            }
        }
        for (size_t at = 0; at < std::min<size_t>(bytes.size(), 512); at += 7) {
            std::vector<uint8_t> corrupted = bytes;
            corrupted[at] ^= 0xFF;
            checkReleaseBinary(corrupted, row.checkedAs, releaseExports());
        }
    }
    const BinarySymbolReport text = checkReleaseBinary(std::vector<uint8_t>{'h', 'i'}, "notes.txt", releaseExports());
    ASSERT_EQ(text.problems.size(), 1u);
    EXPECT_EQ(text.problems[0], "not an ELF, PE or Mach-O binary");
    const BinarySymbolReport missing = checkReleaseBinary(kFixtures / "no-such-binary");
    EXPECT_EQ(missing.problems, std::vector<std::string>{"cannot be read"});
}

TEST(BinarySymbols, BinariesUnderABuildLeaveSplitSymbolsOut) {
    TestTempDir dir("binary-symbols-tree");
    fs::create_directories(dir / "game.app" / "Contents" / "MacOS");
    fs::create_directories(dir / "symbols" / "game.dSYM" / "Contents");
    fs::copy_file(kFixtures / "elf-exe-clean", dir / "game");
    fs::copy_file(kFixtures / "pe-sdk.dll", dir / "sdk.dll");
    fs::copy_file(kFixtures / "macho-universal-clean", dir / "game.app" / "Contents" / "MacOS" / "game");
    fs::copy_file(kFixtures / "elf-exe-symbols", dir / "symbols" / "game.debug");
    fs::copy_file(kFixtures / "macho-symbols", dir / "symbols" / "game.dSYM" / "Contents" / "game");
    TestTempDir::write(dir / "content-manifest.json", "{}");
    // MZ without a PE header is not a binary
    TestTempDir::write(dir / "notes.txt", std::string("MZ") + std::string(200, 'x'));
    EXPECT_EQ(releaseBinariesUnder(dir.path()),
              (std::vector<fs::path>{dir / "game", dir / "game.app" / "Contents" / "MacOS" / "game", dir / "sdk.dll"}));
    // the path form reads the file and checks it by its own name
    EXPECT_TRUE(checkReleaseBinary(dir / "game").problems.empty());
}

// R60's "a check fails the build": a desktop build with a binary that has symbols fails naming the
// file and what it has; its libraries are SDKs' and left out; a Development Build is not checked (R62)
TEST(BinarySymbols, AReleaseBuildFailsOnABinaryWithSymbols) {
    TestTempDir dir("binary-symbols-build");
    fs::copy_file(kFixtures / "elf-exe-clean", dir / "game");
    fs::copy_file(kFixtures / "elf-exe-symbols", dir / "game-with-symbols");
    fs::copy_file(kFixtures / "elf-android-armv7-symbols.so", dir / "libsdk.so");
    std::string error, found;
    {
        Exporter exporter;
        EXPECT_TRUE(ExporterTestAccess::checkReleaseSymbols(exporter, {dir / "game", dir / "libsdk.so"}, false, error, found)) << error;
        EXPECT_EQ(found, "1 binary without symbols");
    }
    {
        Exporter exporter;
        EXPECT_FALSE(ExporterTestAccess::checkReleaseSymbols(exporter, {dir / "game", dir / "game-with-symbols"}, false, error, found));
        EXPECT_NE(error.find("game-with-symbols has a symbol table (.symtab); has debug information (.debug"), std::string::npos) << error;
        EXPECT_NE(error.find("make a Development Build"), std::string::npos) << error;
    }
    {
        Exporter exporter;
        EXPECT_TRUE(ExporterTestAccess::checkReleaseSymbols(exporter, {dir / "game-with-symbols"}, true, error, found)) << error;
        EXPECT_EQ(found, "not checked: Development Build");
    }
}

// S30 R23: a Compile build keeps its split symbols under .jasperengine/symbols, where the content manifest names
// them for publish prepare. An Android Compile build's native build copies each ABI's unstripped library into
// <target>/build/symbols/<abi>, also when it links the prebuilt engine library, whose desktop tree is build-prebuilt/
// (red before the fix: nothing kept on the prebuilt engine library, publish prepare then said W-BUILD-SYMBOLS)
TEST(BuildSymbols, AnAndroidBuildKeepsItsSymbolsWhicheverEngineLibraryItLinked) {
    TestTempDir dir("build-symbols-android");
    TestTempDir::write(dir / "game/project.yaml", "name: KeptSymbols\nassetsDir: assets\nluaDir: scripts\n");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "game", false));
    for (const bool prebuiltEngine : {false, true}) {
        SCOPED_TRACE(prebuiltEngine ? "the prebuilt engine library" : "the shared compile tree");
        const fs::path target = dir / (prebuiltEngine ? "export-prebuilt" : "export-shared");
        const std::string tag = prebuiltEngine ? "prebuilt" : "shared";
        std::map<std::string, std::vector<fs::path>> libraries;
        for (const std::string abi : {"arm64-v8a", "x86_64"}) {
            const fs::path packaged = target / ("build-android-" + abi) / "package" / "libjasperengine-android.so";
            TestTempDir::write(packaged, "stripped " + abi + " " + tag);
            TestTempDir::write(target / "build" / "symbols" / abi / "libjasperengine-android.so", "unstripped " + abi + " " + tag);
            libraries[abi].push_back(packaged);
        }
        Exporter exporter;
        fs::path kept;
        std::string error;
        ASSERT_TRUE(ExporterTestAccess::keepBuildSymbols(exporter, &project, target, prebuiltEngine, libraries, libraries.begin()->second.front(),
                                                         kept, error))
            << error;
        ASSERT_FALSE(kept.empty()) << "no symbols kept";
        EXPECT_EQ(kept.parent_path().lexically_normal(), fs::absolute(project.getProjectInternalPath() / "symbols").lexically_normal());
        for (const std::string abi : {"arm64-v8a", "x86_64"}) {
            ASSERT_TRUE(fs::is_regular_file(kept / abi / "libjasperengine-android.so")) << (kept / abi).string();
            EXPECT_EQ(TestTempDir::read(kept / abi / "libjasperengine-android.so"), "unstripped " + abi + " " + tag);
        }
    }

    // a desktop build on the prebuilt engine library: its link split them into that tree
    const fs::path target = dir / "export-desktop";
    TestTempDir::write(target / "build-prebuilt" / "symbols" / "game.debug", "desktop debug");
    TestTempDir::write(target / "game", "desktop executable");
    Exporter exporter;
    fs::path kept;
    std::string error;
    ASSERT_TRUE(ExporterTestAccess::keepBuildSymbols(exporter, &project, target, true, {}, target / "game", kept, error)) << error;
    ASSERT_FALSE(kept.empty()) << "no symbols kept";
    EXPECT_EQ(TestTempDir::read(kept / "game.debug"), "desktop debug");
}

}  // namespace BinarySymbolsTest_cpp
