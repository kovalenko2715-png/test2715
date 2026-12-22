// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Build Settings > Windows > Code Signing (docs/shipping.md "Signing Windows builds"): the settings in
// project.yaml (absent, so old projects load unsigned), their rows, the commands signtool and
// osslsigncode get (the password never in what the log shows), the files a build signs, and the
// refusals that name their fix. The signing itself runs against stand-in tools here (POSIX shell
// scripts); the real osslsigncode and signtool runs are tools/mcp/tests/test_windows_signing.py and
// WindowsSigningSigntool.DISABLED_SignsAndVerifiesWithASelfSignedCertificate below.

#include "LogCapture.h"
#include "support/PosixCompat.h"
#include "support/TestTempDir.h"

#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "platform/WindowsSigning.h"
#include "settings/SettingsRegistry.h"
#include "util/FileUtils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace WindowsSigningTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;

// a variable set for one test, restored after
struct ScopedVariable {
    std::string name;
    std::optional<std::string> old;
    ScopedVariable(const char* variable, const std::optional<std::string>& value): name(variable) {
        if (const char* current = std::getenv(variable)) old = current;
        if (value) setenv(variable, value->c_str(), 1);
        else unsetenv(variable);
    }
    ~ScopedVariable() {
        if (old) setenv(name.c_str(), old->c_str(), 1);
        else unsetenv(name.c_str());
    }
};

// the smallest x64 PE a signing tool takes: headers, one .text section that returns 0
std::string minimalPe(bool dll) {
    std::string pe(0x400, '\0');
    auto put16 = [&pe](size_t at, uint32_t v) { pe[at] = char(v & 0xFF); pe[at + 1] = char((v >> 8) & 0xFF); };
    auto put32 = [&](size_t at, uint32_t v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    pe[0] = 'M';
    pe[1] = 'Z';
    put32(0x3C, 0x40);
    std::memcpy(&pe[0x40], "PE\0\0", 4);
    put16(0x44, 0x8664);                       // x64
    put16(0x46, 1);                            // one section
    put16(0x54, 240);                          // the PE32+ optional header
    put16(0x56, 0x0022 | (dll ? 0x2000 : 0));
    const size_t optional = 0x58;
    put16(optional, 0x20B);
    put32(optional + 4, 0x200);                // SizeOfCode
    put32(optional + 16, 0x1000);              // AddressOfEntryPoint
    put32(optional + 20, 0x1000);              // BaseOfCode
    put32(optional + 28, 0x40);                // ImageBase 0x140000000 (high half)
    put32(optional + 32, 0x1000);              // SectionAlignment
    put32(optional + 36, 0x200);               // FileAlignment
    put16(optional + 40, 6);                   // OS 6.0
    put16(optional + 48, 6);                   // subsystem 6.0
    put32(optional + 56, 0x2000);              // SizeOfImage
    put32(optional + 60, 0x200);               // SizeOfHeaders
    put16(optional + 68, 3);                   // console
    put16(optional + 70, 0x8160);
    put32(optional + 72, 0x100000);
    put32(optional + 80, 0x1000);
    put32(optional + 88, 0x100000);
    put32(optional + 96, 0x1000);
    put32(optional + 108, 16);                 // NumberOfRvaAndSizes
    const size_t section = optional + 240;
    std::memcpy(&pe[section], ".text", 5);
    put32(section + 8, 0x10);
    put32(section + 12, 0x1000);
    put32(section + 16, 0x200);
    put32(section + 20, 0x200);
    put32(section + 36, 0x60000020);
    pe[0x200] = char(0x31);
    pe[0x201] = char(0xC0);
    pe[0x202] = char(0xC3);
    return pe;
}

WindowsCodeSigning pfxSettings(const fs::path& certificate) {
    WindowsCodeSigning signing;
    signing.enabled = true;
    signing.certificate = certificate;
    signing.description = "Tiny Game";
    signing.descriptionUrl = "https://example.com/tiny";
    return signing;
}

// red before Code Signing: project.yaml had no windows.signing, and no row set it
TEST(WindowsSigning, SettingsRoundTripAndOldProjectsLoadUnsigned) {
    Project project;
    EXPECT_FALSE(Stream::encodeProject(&project)["windows"]) << "the defaults write nothing: an old project's file stays as it was";

    WindowsCodeSigning& signing = project.getWindowsProjectSettings().signing;
    signing.enabled = true;
    signing.method = "artifact_signing";
    signing.certificate = "/keys/studio.pfx";
    signing.passwordEnv = "STUDIO_PFX_PASSWORD";
    signing.endpoint = "https://eus.codesigning.azure.net";
    signing.accountName = "studio";
    signing.certificateProfile = "public";
    signing.timestampUrl = "none";
    signing.description = "Tiny Game";
    signing.descriptionUrl = "https://example.com";
    const std::string yaml = YAML::Dump(Stream::encodeProject(&project));
    EXPECT_EQ(yaml.find("password:"), std::string::npos) << "no password key at all:\n" << yaml;
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.getWindowsProjectSettings().signing, signing) << yaml;

    // a project from before Code Signing (no windows.signing, or no windows at all) builds unsigned
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\nwindows:\n  productName: Old Game\n"), Workspace());
    EXPECT_EQ(old.getWindowsProjectSettings().signing, WindowsCodeSigning());
    EXPECT_FALSE(old.getWindowsProjectSettings().signing.enabled);
    EXPECT_EQ(old.getWindowsProjectSettings().signing.passwordEnv, "JASPER_SIGN_PFX_PASSWORD");
}

TEST(WindowsSigning, RowsValidateAndNeverTakeTheProjectFolder) {
    TestTempDir dir("windows-signing-rows");
    Project project;
    SettingsContext ctx;
    ctx.projectPtr = &project;
    auto set = [&](const char* key, const mcp::Json& value) {
        const SettingRow* row = SettingsRegistry::get().find(key);
        EXPECT_NE(row, nullptr) << key;
        std::string error;
        return row && row->set(ctx, value, true, error) ? std::string() : error.empty() ? std::string("refused") : error;
    };
    const WindowsCodeSigning& signing = project.getWindowsProjectSettings().signing;
    EXPECT_EQ(set("windows.signing.enabled", true), "");
    EXPECT_TRUE(signing.enabled);
    EXPECT_EQ(set("windows.signing.method", "artifact_signing"), "");
    EXPECT_NE(set("windows.signing.method", "ev_token"), "");
    EXPECT_EQ(signing.method, "artifact_signing");
    EXPECT_EQ(set("windows.signing.password_env", "MY_PFX_PASS"), "");
    EXPECT_NE(set("windows.signing.password_env", "hunter2 !"), "") << "a variable's name, never a password with spaces or marks";
    EXPECT_NE(set("windows.signing.password_env", "9LIVES"), "");
    EXPECT_EQ(signing.passwordEnv, "MY_PFX_PASS");
    EXPECT_NE(set("windows.signing.endpoint", "http://eus.codesigning.azure.net"), "");
    EXPECT_EQ(set("windows.signing.endpoint", "https://eus.codesigning.azure.net"), "");
    EXPECT_EQ(set("windows.signing.timestamp_url", "none"), "");
    EXPECT_NE(set("windows.signing.timestamp_url", "ftp://stamp"), "");
    EXPECT_EQ(set("windows.signing.timestamp_url", ""), "");
    // a certificate inside the project would be committed with it, or shipped (the row refuses what
    // this refuses, against the project's folder)
    const std::string inside = platform::certificateRefusal(dir / "project" / "keys" / "studio.pfx", dir / "project");
    EXPECT_NE(inside.find("inside the project: move it out of the project folder"), std::string::npos) << inside;
    EXPECT_NE(platform::certificateRefusal(dir / "project" / "a" / ".." / "studio.pfx", dir / "project"), "");
    EXPECT_EQ(platform::certificateRefusal(dir / "keys" / "studio.pfx", dir / "project"), "");
    EXPECT_EQ(platform::certificateRefusal(dir / "project-keys" / "studio.pfx", dir / "project"), "") << "a sibling named alike is outside";
    EXPECT_EQ(set("windows.signing.certificate", FileUtils::pathToUtf8(dir / "keys" / "studio.pfx")), "");
    EXPECT_EQ(signing.certificate, dir / "keys" / "studio.pfx");
    EXPECT_EQ(set("windows.signing.certificate", ""), "");
    EXPECT_TRUE(signing.certificate.empty());
}

TEST(WindowsSigning, SigntoolCommandKeepsThePasswordOutOfTheLoggedLine) {
    const WindowsCodeSigning signing = pfxSettings("C:/keys/studio.pfx");
    const platform::SigningCommand command =
        platform::signtoolPfxCommand("signtool.exe", signing, "C:/keys/studio.pfx", "pa55-word", "<$JASPER_SIGN_PFX_PASSWORD>", "C:/out/Game.exe");
    const std::vector<std::string> expected = {"signtool.exe", "sign", "/fd", "SHA256", "/f", "C:/keys/studio.pfx", "/p", "pa55-word",
                                               "/tr", "http://timestamp.digicert.com", "/td", "SHA256", "/d", "Tiny Game",
                                               "/du", "https://example.com/tiny", "C:/out/Game.exe"};
    EXPECT_EQ(command.args, expected);
    EXPECT_EQ(command.logged.find("pa55-word"), std::string::npos) << command.logged;
    EXPECT_NE(command.logged.find("/p <$JASPER_SIGN_PFX_PASSWORD>"), std::string::npos) << command.logged;
    EXPECT_NE(command.logged.find("\"Tiny Game\""), std::string::npos) << command.logged;

    // no password (a .pfx without one): no /p; "none": no timestamp
    WindowsCodeSigning bare = pfxSettings("k.pfx");
    bare.timestampUrl = "none";
    bare.description.clear();
    bare.descriptionUrl.clear();
    EXPECT_EQ(platform::signtoolPfxCommand("signtool", bare, "k.pfx", "", "<$X>", "Game.exe").args,
              (std::vector<std::string>{"signtool", "sign", "/fd", "SHA256", "/f", "k.pfx", "Game.exe"}));
    EXPECT_EQ(platform::signtoolVerifyCommand("signtool", "Game.exe"), (std::vector<std::string>{"signtool", "verify", "/pa", "Game.exe"}));
}

TEST(WindowsSigning, OsslsigncodeReadsThePasswordFromAFile) {
    WindowsCodeSigning signing = pfxSettings("/keys/studio.pfx");
    signing.timestampUrl = "http://stamp.example";
    const platform::SigningCommand command =
        platform::osslsigncodeCommand("osslsigncode", signing, "/keys/studio.pfx", "/work/.pfx-pass", "/out/Game.exe", "/out/Game.exe.signing");
    const std::vector<std::string> expected = {"osslsigncode", "sign", "-pkcs12", "/keys/studio.pfx", "-readpass", "/work/.pfx-pass", "-h", "sha256",
                                               "-n", "Tiny Game", "-i", "https://example.com/tiny", "-ts", "http://stamp.example",
                                               "-in", "/out/Game.exe", "-out", "/out/Game.exe.signing"};
    EXPECT_EQ(command.args, expected);
    EXPECT_EQ(platform::osslsigncodeVerifyCommand("osslsigncode", "/out/Game.exe"),
              (std::vector<std::string>{"osslsigncode", "verify", "-in", "/out/Game.exe"}));
    EXPECT_EQ(platform::osslsigncodeVerifyCommand("osslsigncode", "/out/Game.exe", "/keys/company-root.pem", "/etc/ssl/cert.pem"),
              (std::vector<std::string>{"osslsigncode", "verify", "-in", "/out/Game.exe", "-CAfile", "/keys/company-root.pem",
                                        "-TSA-CAfile", "/etc/ssl/cert.pem"}));
}

// Azure Artifact Signing cannot run without an account: what it would run is checked here
TEST(WindowsSigning, ArtifactSigningRunsSigntoolWithMicrosoftsDlib) {
    WindowsCodeSigning signing;
    signing.enabled = true;
    signing.method = "artifact_signing";
    signing.endpoint = "https://eus.codesigning.azure.net";
    signing.accountName = "studio";
    signing.certificateProfile = "public-trust";
    const platform::SigningCommand command =
        platform::signtoolArtifactCommand("signtool.exe", signing, "C:/dlib/x64/Azure.CodeSigning.Dlib.dll", "C:/work/metadata.json", "C:/out/Game.exe");
    const std::vector<std::string> expected = {"signtool.exe", "sign", "/fd", "SHA256", "/tr", "http://timestamp.acs.microsoft.com", "/td", "SHA256",
                                               "/dlib", "C:/dlib/x64/Azure.CodeSigning.Dlib.dll", "/dmdf", "C:/work/metadata.json", "C:/out/Game.exe"};
    EXPECT_EQ(command.args, expected);
    const mcp::Json metadata = mcp::Json::parse(platform::artifactSigningMetadata(signing));
    EXPECT_EQ(metadata, (mcp::Json{{"Endpoint", "https://eus.codesigning.azure.net"}, {"CodeSigningAccountName", "studio"},
                                   {"CertificateProfileName", "public-trust"}}));

    // Microsoft documents its dlib on Windows only: another host refuses, naming the way out
    platform::SigningRequest request;
    request.settings = signing;
    request.windowsHost = false;
    const std::string refusal = platform::signingBlocker(request);
    EXPECT_NE(refusal.find("Windows host"), std::string::npos) << refusal;
    request.settings.endpoint.clear();
    EXPECT_NE(platform::signingBlocker(request).find("windows.signing.endpoint"), std::string::npos);
}

// what a prebuilt build stages and what a Compile build collects: every .exe and .dll, nothing else
TEST(WindowsSigning, SignsEveryExecutableAndLibraryOfABuild) {
    TestTempDir prebuilt("windows-signing-prebuilt");
    for (const char* file : {"Tiny Game.exe", "vulkan-1.DLL", "SDL3.dll", "plugins/native/windows/steam_api64.dll", "content.jpak",
                             "content-manifest.json", "game.json", "icon.png", "licenses/lua-LICENSE", "build-report.json"})
        TestTempDir::write(prebuilt / file, "x");
    EXPECT_EQ(platform::signTargets(prebuilt.path()),
              (std::vector<fs::path>{"SDL3.dll", "Tiny Game.exe", fs::path("plugins") / "native" / "windows" / "steam_api64.dll", "vulkan-1.DLL"}));

    TestTempDir compiled("windows-signing-compile");
    for (const char* file : {"TinyGame.exe", "resources.pak", "assets/a.png", "lua/main.lua", "content-manifest.json"})
        TestTempDir::write(compiled / file, "x");
    EXPECT_EQ(platform::signTargets(compiled.path()), (std::vector<fs::path>{"TinyGame.exe"}));
}

TEST(WindowsSigning, ReadsWhetherAPeIsSignedAlready) {
    TestTempDir dir("windows-signing-pe");
    std::string pe = minimalPe(false);
    TestTempDir::write(dir / "a.exe", pe);
    EXPECT_EQ(platform::peCertificateTableSize(dir / "a.exe"), 0);
    // the certificate table's directory entry (the fifth) holds a size once signed
    const size_t entry = 0x58 + 112 + 4 * 8 + 4;
    pe[entry] = char(0x80);
    TestTempDir::write(dir / "b.exe", pe);
    EXPECT_EQ(platform::peCertificateTableSize(dir / "b.exe"), 0x80);
    TestTempDir::write(dir / "c.dll", "not a PE");
    EXPECT_EQ(platform::peCertificateTableSize(dir / "c.dll"), -1);
}

TEST(WindowsSigning, RefusesWhatCannotSignNamingTheFix) {
    TestTempDir dir("windows-signing-refusals");
    TestTempDir::write(dir / "keys" / "studio.pfx", "pfx");
    platform::SigningRequest request;
    request.settings = pfxSettings(dir / "keys" / "studio.pfx");
    request.projectDir = dir / "project";
    request.windowsHost = false;

    {
        // no osslsigncode on PATH or in Preferences > External Tools
        ScopedVariable path("PATH", FileUtils::pathToUtf8(dir / "empty"));
        const std::string missing = platform::signingBlocker(request);
        EXPECT_NE(missing.find("osslsigncode"), std::string::npos) << missing;
        EXPECT_NE(missing.find("install"), std::string::npos) << missing;
    }
    request.osslsigncode = "/usr/bin/true";
    {
        ScopedVariable password("JASPER_SIGN_PFX_PASSWORD", std::nullopt);
        const std::string noPassword = platform::signingBlocker(request);
        EXPECT_NE(noPassword.find("set the environment variable JASPER_SIGN_PFX_PASSWORD"), std::string::npos) << noPassword;
    }
    {
        ScopedVariable password("JASPER_SIGN_PFX_PASSWORD", std::string("x"));
        EXPECT_EQ(platform::signingBlocker(request), "");
    }
    request.settings.certificate = dir / "keys" / "missing.pfx";
    EXPECT_NE(platform::signingBlocker(request).find("does not exist"), std::string::npos);
    request.settings.certificate.clear();
    EXPECT_NE(platform::signingBlocker(request).find("windows.signing.certificate"), std::string::npos);
    TestTempDir::write(dir / "project" / "studio.pfx", "pfx");
    request.settings.certificate = "studio.pfx";
    EXPECT_NE(platform::signingBlocker(request).find("inside the project"), std::string::npos);
}

#ifndef _WIN32

// a stand-in osslsigncode: logs its arguments and the password file's content, copies -in to -out
// (appending a marker); verify fails when `failVerify`
fs::path fakeOsslsigncode(const TestTempDir& dir, bool failVerify) {
    const fs::path tool = dir / (failVerify ? "osslsigncode-bad" : "osslsigncode");
    const std::string log = FileUtils::pathToUtf8(dir / "tool.log");
    TestTempDir::write(tool, "#!/bin/sh\n"
                             "echo \"ARGS $*\" >> '" + log + "'\n"
                             "if [ \"$1\" = verify ]; then\n" +
                             (failVerify ? std::string("  echo 'Signature verification: failed'; exit 1\n")
                                         : std::string("  echo 'Signature verification: ok'; exit 0\n")) +
                             "fi\n"
                             "in=; out=; pass=\n"
                             "while [ $# -gt 0 ]; do case \"$1\" in -in) in=$2; shift;; -out) out=$2; shift;; -readpass) pass=$2; shift;; esac; shift; done\n"
                             "echo \"PASSWORD $(cat \"$pass\")\" >> '" + log + "'\n"
                             "cat \"$in\" > \"$out\" && printf SIGNED >> \"$out\"\n");
    fs::permissions(tool, fs::perms::owner_all, fs::perm_options::replace);
    return tool;
}

TEST(WindowsSigning, SignsVerifiesAndKeepsAVendorsSignature) {
    TestTempDir dir("windows-signing-run");
    TestTempDir::write(dir / "keys" / "studio.pfx", "pfx");
    const fs::path build = dir / "build";
    TestTempDir::write(build / "Game.exe", minimalPe(false));
    TestTempDir::write(build / "engine.dll", minimalPe(true));
    std::string vendor = minimalPe(true);
    vendor[0x58 + 112 + 4 * 8 + 4] = char(0x40);
    TestTempDir::write(build / "vendor.dll", vendor);

    platform::SigningRequest request;
    request.settings = pfxSettings(dir / "keys" / "studio.pfx");
    request.projectDir = dir / "project";
    request.workDir = dir / "work";
    request.windowsHost = false;
    request.osslsigncode = fakeOsslsigncode(dir, false);
    ScopedVariable password("JASPER_SIGN_PFX_PASSWORD", std::string("pa55-word"));
    ::jasperengine::test::LogCapture log;
    platform::SigningOutcome outcome;
    std::string error;
    ASSERT_TRUE(platform::signWindowsFiles(request, build, platform::signTargets(build), outcome, error)) << error;
    EXPECT_EQ(outcome.tool, "osslsigncode");
    EXPECT_EQ(outcome.files, (std::vector<std::string>{"Game.exe", "engine.dll"}));
    EXPECT_EQ(outcome.kept, (std::vector<std::string>{"vendor.dll"}));
    EXPECT_EQ(TestTempDir::read(build / "Game.exe"), minimalPe(false) + "SIGNED") << "the signed file replaced the original";
    EXPECT_EQ(TestTempDir::read(build / "vendor.dll"), vendor);
    EXPECT_FALSE(fs::exists(build / "Game.exe.signing"));

    const std::string tool = TestTempDir::read(dir / "tool.log");
    EXPECT_NE(tool.find("PASSWORD pa55-word"), std::string::npos) << "the password reaches the tool through its file:\n" << tool;
    EXPECT_EQ(tool.find("ARGS sign -pkcs12 " + FileUtils::pathToUtf8(dir / "keys" / "studio.pfx") + " -readpass"), 0u) << tool;
    EXPECT_EQ(std::count(tool.begin(), tool.end(), '\n'), 6) << "sign, its password and verify, per signed file:\n" << tool;
    EXPECT_FALSE(fs::exists(dir / "work" / ".pfx-pass")) << "the password file is gone after the signing";
    // the build log shows each command, never the password
    EXPECT_TRUE(log.contains("osslsigncode sign -pkcs12"));
    EXPECT_FALSE(log.contains("pa55-word"));
    for (size_t at = tool.find("ARGS"); at != std::string::npos; at = tool.find("ARGS", at + 1))
        EXPECT_EQ(tool.substr(at, tool.find('\n', at) - at).find("pa55-word"), std::string::npos) << "on no command line:\n" << tool;
}

TEST(WindowsSigning, FailsWhenASignatureDoesNotVerify) {
    TestTempDir dir("windows-signing-verify");
    TestTempDir::write(dir / "keys" / "studio.pfx", "pfx");
    const fs::path build = dir / "build";
    TestTempDir::write(build / "Game.exe", minimalPe(false));
    platform::SigningRequest request;
    request.settings = pfxSettings(dir / "keys" / "studio.pfx");
    request.projectDir = dir / "project";
    request.workDir = dir / "work";
    request.windowsHost = false;
    request.passwordGiven = true;
    request.password = "typed-in";
    request.osslsigncode = fakeOsslsigncode(dir, true);
    ::jasperengine::test::LogCapture log;
    platform::SigningOutcome outcome;
    std::string error;
    EXPECT_FALSE(platform::signWindowsFiles(request, build, platform::signTargets(build), outcome, error));
    EXPECT_NE(error.find("the signature of Game.exe does not verify"), std::string::npos) << error;
    EXPECT_NE(error.find("Signature verification: failed"), std::string::npos) << "the tool's own words:\n" << error;
    EXPECT_TRUE(outcome.files.empty());
    EXPECT_FALSE(log.contains("typed-in"));

    // a tool that fails to sign: the build stops at that file, with the tool's output
    TestTempDir::write(dir / "broken", "#!/bin/sh\necho 'Failed to read PKCS#12 file'\nexit 1\n");
    fs::permissions(dir / "broken", fs::perms::owner_all, fs::perm_options::replace);
    request.osslsigncode = dir / "broken";
    EXPECT_FALSE(platform::signWindowsFiles(request, build, platform::signTargets(build), outcome, error));
    EXPECT_NE(error.find("osslsigncode could not sign Game.exe"), std::string::npos) << error;
    EXPECT_NE(error.find("Failed to read PKCS#12 file"), std::string::npos) << error;
    EXPECT_FALSE(fs::exists(build / "Game.exe.signing"));
}

#endif

#ifdef _WIN32

// Opt-in (it changes the machine's certificate stores): a self-signed code-signing certificate made
// with PowerShell's New-SelfSignedCertificate, trusted for this run, signs and verifies a PE with the
// Windows SDK's signtool. JASPER_TEST_SIGNING_PFX names the .pfx, JASPER_SIGN_PFX_PASSWORD its password,
// and the certificate is in the machine's Root and TrustedPublisher stores (signtool verify /pa checks the
// chain): --gtest_also_run_disabled_tests runs it
TEST(WindowsSigningSigntool, DISABLED_SignsAndVerifiesWithASelfSignedCertificate) {
    const char* pfx = std::getenv("JASPER_TEST_SIGNING_PFX");
    ASSERT_TRUE(pfx && *pfx) << "set JASPER_TEST_SIGNING_PFX";
    TestTempDir dir("windows-signing-signtool");
    const fs::path build = dir / "build";
    TestTempDir::write(build / "Game.exe", minimalPe(false));
    TestTempDir::write(build / "engine.dll", minimalPe(true));
    platform::SigningRequest request;
    request.settings = pfxSettings(FileUtils::pathFromUtf8(pfx));
    request.settings.timestampUrl = "none";
    request.projectDir = dir / "project";
    request.workDir = dir / "work";
    ASSERT_EQ(platform::signingBlocker(request), "");
    ::jasperengine::test::LogCapture log;
    platform::SigningOutcome outcome;
    std::string error;
    ASSERT_TRUE(platform::signWindowsFiles(request, build, platform::signTargets(build), outcome, error)) << error;
    EXPECT_EQ(outcome.tool, "signtool");
    EXPECT_EQ(outcome.files, (std::vector<std::string>{"Game.exe", "engine.dll"}));
    EXPECT_GT(platform::peCertificateTableSize(build / "Game.exe"), 0);
    EXPECT_GT(platform::peCertificateTableSize(build / "engine.dll"), 0);
    EXPECT_FALSE(log.contains(std::getenv("JASPER_SIGN_PFX_PASSWORD")));
    EXPECT_TRUE(log.contains("/p <$JASPER_SIGN_PFX_PASSWORD>"));
}

#endif

}  // namespace WindowsSigningTest_cpp
