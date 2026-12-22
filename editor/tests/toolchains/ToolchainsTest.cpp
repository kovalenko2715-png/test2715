// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The editor's managed toolchains (docs/specs/S102-prebuilt-engine-library.md R8, R18, R20, R21, AC1, AC4, AC11;
// docs/specs/S103-android-compile-in-editor.md R1, AC5): probing and its reasons, the unpacking of every archive kind
// with what it refuses, the pinned install against a local server (its SHA-256, the atomic swap, cancel, the licence
// the user answers), the Visual Studio checks, commands and exit codes, and the Xcode floors. No network: synthetic
// archives on 127.0.0.1 stand for the pinned ones.

#ifndef _WIN32

#include "support/TestTempDir.h"
#include "util/TestHttpServer.h"

#include "AppSettings.h"
#include "Generator.h"
#include "toolchains/ToolchainArchive.h"
#include "toolchains/ToolchainHashes.gen.h"
#include "toolchains/ToolchainPins.h"
#include "toolchains/Toolchains.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include "zstd.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <list>
#include <thread>

namespace toolchains_test {

namespace fs = std::filesystem;
namespace tc = jasperengine::editor::toolchains;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;
using jaspertest::TestHttpServer;

    // ---- archives written here

    struct Entry {
        Entry(std::string name, std::string bytes, char type = '0', std::string link = "", unsigned mode = 0644)
            : name(std::move(name)), bytes(std::move(bytes)), type(type), link(std::move(link)), mode(mode) {}
        std::string name;
        std::string bytes;
        char type;          // '0' file, '5' folder, '2' symlink, '1' hard link
        std::string link;
        unsigned mode;
    };

    // a zero-padded octal field of length - 1 digits and a NUL
    void octal(char* field, size_t length, uint64_t value) {
        for (size_t i = length - 1; i-- > 0;) {
            field[i] = char('0' + (value & 7));
            value >>= 3;
        }
        field[length - 1] = '\0';
    }

    std::string header(const std::string& name, uint64_t size, char type, const std::string& link, unsigned mode) {
        std::string block(512, '\0');
        std::memcpy(&block[0], name.data(), std::min<size_t>(name.size(), 100));
        octal(&block[100], 8, mode);
        octal(&block[108], 8, 0);
        octal(&block[116], 8, 0);
        octal(&block[124], 12, size);
        octal(&block[136], 12, 0);
        block[156] = type;
        std::memcpy(&block[157], link.data(), std::min<size_t>(link.size(), 100));
        std::memcpy(&block[257], "ustar\0" "00", 8);
        std::memset(&block[148], ' ', 8);
        unsigned sum = 0;
        for (unsigned char c : block) sum += c;
        octal(&block[148], 7, sum);   // six digits and a NUL, then the blank already there
        return block;
    }

    std::string padded(const std::string& bytes) {
        return bytes + std::string((512 - bytes.size() % 512) % 512, '\0');
    }

    // a tar; names over 100 bytes get a GNU long-name entry, and `pax` puts the name in a pax header instead
    std::string tar(const std::vector<Entry>& entries, bool pax = false) {
        std::string out;
        for (const Entry& e : entries) {
            std::string name = e.name;
            if (name.size() > 99) {
                if (pax) {
                    std::string record = " path=" + name + "\n";
                    std::string length = std::to_string(record.size() + 3);
                    record = length + record;
                    if (record.size() != std::stoul(length)) record = std::to_string(record.size()) + record.substr(length.size());
                    out += header("PaxHeader", record.size(), 'x', "", 0644) + padded(record);
                } else {
                    out += header("././@LongLink", name.size() + 1, 'L', "", 0644) + padded(name + '\0');
                }
                name = name.substr(0, 99);
            }
            const uint64_t size = e.type == '0' ? e.bytes.size() : 0;
            out += header(name, size, e.type, e.link, e.mode);
            if (size) out += padded(e.bytes);
        }
        return out + std::string(1024, '\0');
    }

    uint32_t crc32Of(const std::string& data) {
        uint32_t crc = 0xffffffffu;
        for (unsigned char c : data) {
            crc ^= c;
            for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
        return ~crc;
    }

    // gzip with stored deflate blocks (RFC 1951 BTYPE 00): what the reader inflates, with no compressor here
    std::string gzip(const std::string& data) {
        std::string out = std::string("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03", 10);
        size_t pos = 0;
        do {
            const size_t n = std::min<size_t>(data.size() - pos, 65535);
            const bool last = pos + n == data.size();
            out += char(last ? 1 : 0);
            out += char(n & 0xff);
            out += char(n >> 8);
            out += char(~n & 0xff);
            out += char((~n >> 8) & 0xff);
            out.append(data, pos, n);
            pos += n;
        } while (pos < data.size());
        const uint32_t crc = crc32Of(data);
        for (int i = 0; i < 4; i++) out += char((crc >> (8 * i)) & 0xff);
        for (int i = 0; i < 4; i++) out += char((data.size() >> (8 * i)) & 0xff);
        return out;
    }

    std::string zstd(const std::string& data) {
        std::string out(ZSTD_compressBound(data.size()), '\0');
        out.resize(ZSTD_compress(out.data(), out.size(), data.data(), data.size(), 3));
        return out;
    }

    void writeZip(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& entries) {
        ZipWriter zip;
        std::string error;
        ASSERT_TRUE(zip.open(path, error)) << error;
        for (const auto& [name, bytes] : entries) ASSERT_TRUE(zip.add(name, bytes.data(), bytes.size(), false, error)) << error;
        ASSERT_TRUE(zip.finish(error)) << error;
    }

    std::string read(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    bool unpack(const fs::path& archive, const std::string& kind, const fs::path& into, const std::string& strip, std::string& error) {
        tc::UnpackOptions options;
        options.strip = strip;
        return tc::unpackArchive(archive, kind, into, options, error);
    }

    // nothing of an install left beside its target
    bool noLeftovers(const fs::path& dir) {
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind(".installing-", 0) == 0 || name.rfind(".previous-", 0) == 0) return false;
        }
        return true;
    }

    // Pins pointing at the local server, each its real tool and version with a synthetic archive
    class Pins {
    public:
        explicit Pins(TestHttpServer& server) : server(server) {}
        ~Pins() { tc::pins::overrideTables(nullptr); }

        void archive(const std::string& tool, const std::string& version, const std::string& part, const std::string& fileName,
                     const std::string& bytes, const std::string& strip = "", const std::string& file = "") {
            server.addFile(fileName, bytes, "");
            tables.archives.push_back({keep(tool), keep(version), keep(part), host(), keep(server.url("/file/" + fileName)),
                                       keep(sha256Hex(bytes)), bytes.size(), keep(strip), keep(file)});
        }
        const char* keep(const std::string& text) {
            strings.push_back(text);
            return strings.back().c_str();
        }
        void package(const tc::pins::PinnedSdkPackage& package) { tables.sdkPackages.push_back(package); }
        void licence(const char* id, const char* hash, const char* text) { tables.licences.push_back({id, hash, text}); }
        void apply() { tc::pins::overrideTables(&tables); }

        static const char* host() {
#ifdef __APPLE__
#if defined(__aarch64__) || defined(__arm64__)
            return "macos-arm64";
#else
            return "macos-x64";
#endif
#elif defined(__aarch64__)
            return "linux-arm64";
#else
            return "linux-x64";
#endif
        }

    private:
        TestHttpServer& server;
        std::list<std::string> strings;   // stable addresses for the tables' const char*
        tc::pins::PinTables tables;
    };

    // Preferences > External Tools values for one test, restored after
    class ToolPreference {
    public:
        ToolPreference(const std::string& tool, const std::string& value) : tool(tool), saved(AppSettings::getExternalToolPath(tool)) {
            AppSettings::setExternalToolPath(tool, value);
        }
        ~ToolPreference() { AppSettings::setExternalToolPath(tool, saved); }

    private:
        std::string tool, saved;
    };

    tc::ProbeContext contextAt(const fs::path& root) {
        tc::ProbeContext context;
        context.root = root;
        return context;
    }

    const char* JAVA = "#!/bin/sh\necho java\n";

    std::string jdkTarGz() {
        const std::string top = std::string("jdk-") + tc::pins::JDK_VERSION;
#ifdef __APPLE__
        const std::string home = top + "/Contents/Home";
#else
        const std::string home = top;
#endif
        return gzip(tar({{top + "/", "", '5'},
                         {home + "/bin/java", JAVA, '0', "", 0755},
                         {home + "/release", "JAVA_VERSION=\"21.0.13\"\n"},
                         {home + "/lib/libjli.so", "jli"},
                         {home + "/lib/jli-link.so", "", '2', "libjli.so"}}));
    }

}

namespace toolchains_test {

// ---------------------------------------------------------------- unpacking

TEST(ToolchainArchive, UnpacksEveryKindLeavingOutItsTopFolder) {
    TestTempDir dir("toolchain-archive");
    const std::string longName = "top/" + std::string(120, 'n') + "/file.txt";
    const std::vector<Entry> entries = {{"top/", "", '5'},
                                        {"top/bin/tool", "#!/bin/sh\n", '0', "", 0755},
                                        {"top/lib/libx.so.1", "lib"},
                                        {"top/lib/libx.so", "", '2', "libx.so.1"},
                                        {"top/lib/copy.so", "", '1', "top/lib/libx.so.1"},
                                        {longName, "long"}};
    for (const auto& [kind, bytes] : std::vector<std::pair<std::string, std::string>>{
             {"tar", tar(entries)}, {"tar.gz", gzip(tar(entries, true))}, {"tar.zst", zstd(tar(entries))}}) {
        SCOPED_TRACE(kind);
        const fs::path archive = dir / ("a." + kind);
        TestTempDir::write(archive, bytes);
        const fs::path into = dir / ("out-" + kind);
        std::string error;
        ASSERT_TRUE(unpack(archive, kind, into, "top", error)) << error;
        EXPECT_EQ(read(into / "bin" / "tool"), "#!/bin/sh\n");
        EXPECT_NE(fs::status(into / "bin" / "tool").permissions() & fs::perms::owner_exec, fs::perms::none);
        EXPECT_TRUE(fs::is_symlink(into / "lib" / "libx.so"));
        EXPECT_EQ(read(into / "lib" / "libx.so"), "lib");
        EXPECT_EQ(read(into / "lib" / "copy.so"), "lib");
        EXPECT_EQ(read(into / (std::string(120, 'n') + "/file.txt")), "long");
        EXPECT_FALSE(fs::exists(into / "top"));
    }
    writeZip(dir / "a.zip", {{"top/bin/tool", "zip"}, {"top/README", "r"}});
    std::string error;
    ASSERT_TRUE(unpack(dir / "a.zip", "zip", dir / "out-zip", "top", error)) << error;
    EXPECT_EQ(read(dir / "out-zip" / "bin" / "tool"), "zip");
    EXPECT_EQ(tc::archiveKind("OpenJDK21U-jdk_x64_linux_hotspot_21.0.13.1_2.tar.gz"), "tar.gz");
    EXPECT_EQ(tc::archiveKind("linux-x64-clang-23.1.6-r1.tar.zst"), "tar.zst");
    EXPECT_EQ(tc::archiveKind("android-ndk-r28c-linux.zip"), "zip");
    EXPECT_EQ(tc::archiveKind("wasm-binaries.tar.xz"), "");
}

TEST(ToolchainArchive, RefusesWhatWouldLandOutsideItsFolder) {
    TestTempDir dir("toolchain-archive-refuse");
    struct Bad {
        const char* why;
        std::vector<Entry> entries;
    };
    const std::vector<Bad> cases = {
        {"..", {{"top/../../escaped.txt", "x"}}},
        {"absolute", {{"/tmp/absolute.txt", "x"}}},
        {"a link leaving it", {{"top/link", "", '2', "../../outside"}}},
        {"an absolute link", {{"top/link", "", '2', "/etc/passwd"}}},
        {"outside the pinned folder", {{"other/file.txt", "x"}}},
    };
    for (const Bad& bad : cases) {
        SCOPED_TRACE(bad.why);
        const fs::path archive = dir / "bad.tar";
        TestTempDir::write(archive, tar(bad.entries));
        std::string error;
        EXPECT_FALSE(unpack(archive, "tar", dir / "out", "top", error));
        EXPECT_NE(error.find("refused"), std::string::npos) << error;
        EXPECT_FALSE(fs::exists(dir / "escaped.txt"));
        EXPECT_FALSE(fs::exists(dir / "outside"));
    }
    writeZip(dir / "bad.zip", {{"top/ok", "x"}, {"top/../../zip-escaped", "x"}});
    std::string error;
    EXPECT_FALSE(unpack(dir / "bad.zip", "zip", dir / "zip-out", "top", error));
    EXPECT_FALSE(fs::exists(dir / "zip-out" / "ok")) << "a zip is checked whole before anything is written";

    // a damaged stream: one byte of the gzip changed
    std::string damaged = gzip(tar({{"top/a", std::string(4096, 'a')}}));
    damaged[damaged.size() / 2] ^= 0x5a;
    TestTempDir::write(dir / "damaged.tar.gz", damaged);
    EXPECT_FALSE(unpack(dir / "damaged.tar.gz", "tar.gz", dir / "damaged", "top", error));
}

// ---------------------------------------------------------------- the pinned install

TEST(ToolchainInstall, InstallsThePinnedJdkVerifiedAndAtomically) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-jdk");
    ToolPreference noJdk("jdk", "");
    Pins pins(server);
    const std::string top = std::string("jdk-") + tc::pins::JDK_VERSION;
    pins.archive(tc::JDK, tc::pins::JDK_VERSION, "", "jdk.tar.gz", jdkTarGz(), top.c_str());
    pins.apply();
    const tc::ProbeContext context = contextAt(dir / "root");

    tc::Probe before = tc::probe(tc::JDK, context);
    EXPECT_EQ(before.status, tc::Status::Missing);
    EXPECT_EQ(before.action, tc::Action::Install);
    EXPECT_EQ(before.next, "jasperengine-editor toolchains install android");
    EXPECT_GT(before.downloadBytes, 0u);

    tc::InstallOptions options;
    options.context = context;
    std::vector<std::string> steps;
    options.progress = [&](const tc::InstallProgress& p) {
        if (steps.empty() || steps.back() != p.step) steps.push_back(p.step);
    };
    const tc::InstallResult result = tc::install({tc::JDK}, options);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.installed, std::vector<std::string>{tc::JDK});
    const tc::Probe after = tc::probe(tc::JDK, context);
    EXPECT_EQ(after.status, tc::Status::Ready) << after.message;
    EXPECT_TRUE(after.pinned);
    EXPECT_TRUE(fs::is_regular_file(after.path / "bin" / "java"));
    EXPECT_NE(std::find(steps.begin(), steps.end(), "download"), steps.end());
    EXPECT_NE(std::find(steps.begin(), steps.end(), "extract"), steps.end());
    EXPECT_TRUE(noLeftovers(dir / "root"));
    EXPECT_FALSE(fs::exists(dir / "root" / ".downloads" / "jdk.tar.gz")) << "the download is not kept once installed";

    // the AndroidToolset a build reads
    EXPECT_EQ(tc::android(context, false).jdk, after.path);

    // damaged: its java gone
    fs::remove(after.path / "bin" / "java");
    EXPECT_EQ(tc::probe(tc::JDK, context).status, tc::Status::Damaged);
    ASSERT_TRUE(tc::install({tc::JDK}, options).ok);
    EXPECT_EQ(tc::probe(tc::JDK, context).status, tc::Status::Ready);
}

TEST(ToolchainInstall, ATamperedArchiveIsRefusedAndLeavesNothing) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-tamper");
    ToolPreference noJdk("jdk", "");
    Pins pins(server);
    const std::string top = std::string("jdk-") + tc::pins::JDK_VERSION;
    pins.archive(tc::JDK, tc::pins::JDK_VERSION, "", "jdk.tar.gz", jdkTarGz(), top.c_str());
    pins.apply();
    // the server now sends other bytes than the pinned ones: one byte changed
    std::string tampered = jdkTarGz();
    tampered[tampered.size() - 9] ^= 1;
    server.addFile("jdk.tar.gz", tampered, "");
    tc::InstallOptions options;
    options.context = contextAt(dir / "root");
    const tc::InstallResult result = tc::install({tc::JDK}, options);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("SHA-256"), std::string::npos) << result.error;
    EXPECT_FALSE(fs::exists(dir / "root" / "android" / top));
    EXPECT_TRUE(noLeftovers(dir / "root"));
    EXPECT_EQ(tc::probe(tc::JDK, options.context).status, tc::Status::Missing);
}

TEST(ToolchainInstall, CancelStopsTheDownloadAndKeepsNoInstall) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-cancel");
    ToolPreference noJdk("jdk", "");
    Pins pins(server);
    const std::string top = std::string("jdk-") + tc::pins::JDK_VERSION;
    // a large archive sent slowly: ?trickle on the pinned URL
    std::string noise(1 << 20, '\0');
    uint32_t state = 2463534242u;
    for (char& c : noise) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        c = char(state & 0xff);
    }
    std::string big = gzip(tar({{top + "/bin/java", JAVA, '0', "", 0755}, {top + "/blob", noise}}));
    pins.archive(tc::JDK, tc::pins::JDK_VERSION, "", "slow.tar.gz", big, top.c_str());
    pins.apply();
    tc::pins::PinTables slow = tc::pins::tables();
    std::string url = slow.archives[0].url;
    url += "?trickle=50";
    slow.archives[0].url = url.c_str();
    tc::pins::overrideTables(&slow);

    std::atomic<bool> cancel{false};
    tc::InstallOptions options;
    options.context = contextAt(dir / "root");
    options.cancel = &cancel;
    options.progress = [&](const tc::InstallProgress& p) {
        if (p.step == "download" && p.done > 0) cancel.store(true);
    };
    const tc::InstallResult result = tc::install({tc::JDK}, options);
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.cancelled) << result.error;
    EXPECT_FALSE(fs::exists(dir / "root" / "android" / top));
    EXPECT_TRUE(noLeftovers(dir / "root"));
}

TEST(ToolchainInstall, TheSdkLicenceIsTheUsersToAcceptAndADeclineInstallsNothing) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-sdk");
    ToolPreference noSdk("androidSdk", "");
    Pins pins(server);
    std::string zip;
    {
        const fs::path file = dir / "cmake.zip";
        writeZip(file, {{"bin/cmake", "cmake"}, {"bin/ninja", "ninja"}, {"source.properties", "Pkg.Revision = 3.22.1\n"}});
        zip = read(file);
    }
    pins.archive(tc::ANDROID_CMAKE, "cmake;3.22.1", "", "cmake.zip", zip);
    pins.package({tc::ANDROID_CMAKE, "cmake;3.22.1", "cmake/3.22.1", 0, "test-license",
                  "  <localPackage path=\"cmake;3.22.1\" obsolete=\"false\">\n  </localPackage>\n</ns2:repository>"});
    pins.licence("test-license", "0123456789abcdef", "Licence text: terms & <conditions>.");
    pins.apply();
    const tc::ProbeContext context = contextAt(dir / "root");
    EXPECT_EQ(tc::probe(tc::ANDROID_LICENCES, context).status, tc::Status::LicenceNeeded);
    EXPECT_EQ(tc::probe(tc::ANDROID_LICENCES, context).action, tc::Action::AcceptLicences);

    // no prompt: the editor never answers for the user
    tc::InstallOptions options;
    options.context = context;
    tc::InstallResult result = tc::install({tc::ANDROID_CMAKE}, options);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("only you can accept"), std::string::npos) << result.error;
    EXPECT_FALSE(fs::exists(dir / "root" / "android" / "sdk" / "cmake"));

    // declined
    std::vector<tc::LicenceText> shown;
    options.licences = [&](const tc::LicenceText& text) {
        shown.push_back(text);
        return false;
    };
    result = tc::install({tc::ANDROID_CMAKE}, options);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("declined"), std::string::npos) << result.error;
    ASSERT_EQ(shown.size(), 1u);
    EXPECT_EQ(shown[0].id, "test-license");
    EXPECT_EQ(shown[0].text, "Licence text: terms & <conditions>.");
    EXPECT_FALSE(fs::exists(dir / "root" / "android" / "sdk" / "cmake"));
    EXPECT_FALSE(fs::exists(dir / "root" / "android" / "sdk" / "licenses" / "test-license"));
    EXPECT_EQ(server.requests("/file/cmake.zip"), 0) << "nothing is downloaded before the licence is accepted";
    {
        // a decline leaves no SDK file at all, and no licence file
        std::error_code ec;
        size_t files = 0;
        for (auto it = fs::recursive_directory_iterator(dir / "root" / "android", ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec))
            if (!it->is_directory()) files++;
        EXPECT_EQ(files, 0u);
    }

    // accepted: recorded where sdkmanager records it, then the package installs as sdkmanager lays it out
    options.licences = [](const tc::LicenceText&) { return true; };
    result = tc::install({tc::ANDROID_CMAKE}, options);
    ASSERT_TRUE(result.ok) << result.error;
    const fs::path sdk = dir / "root" / "android" / "sdk";
    EXPECT_NE(read(sdk / "licenses" / "test-license").find("0123456789abcdef"), std::string::npos);
    EXPECT_EQ(read(sdk / "cmake" / "3.22.1" / "bin" / "cmake"), "cmake");
    const std::string xml = read(sdk / "cmake" / "3.22.1" / "package.xml");
    EXPECT_NE(xml.find("<license id=\"test-license\" type=\"text\">Licence text: terms &amp; &lt;conditions&gt;.</license>"), std::string::npos)
        << xml;
    EXPECT_NE(xml.find("<localPackage path=\"cmake;3.22.1\""), std::string::npos);
    const tc::Probe cmake = tc::probe(tc::ANDROID_CMAKE, context);
    EXPECT_EQ(cmake.status, tc::Status::Ready) << cmake.message;
    EXPECT_EQ(tc::probe(tc::ANDROID_LICENCES, context).status, tc::Status::Ready);
    EXPECT_TRUE(noLeftovers(dir / "root"));
}

TEST(ToolchainInstall, GradleWaitsWhereItsWrapperLooks) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-gradle");
    ToolPreference noGradle("gradle", "");
    Pins pins(server);
    pins.archive(tc::GRADLE, tc::pins::GRADLE_VERSION, "", "gradle-9.6.0-all.zip", "gradle zip bytes", "", "gradle-9.6.0-all/dixtgvkfpkd48f03qv19we908");
    pins.apply();
    tc::InstallOptions options;
    options.context = contextAt(dir / "root");
    EXPECT_EQ(tc::probe(tc::GRADLE, options.context).status, tc::Status::Missing);
    const tc::InstallResult result = tc::install({tc::GRADLE}, options);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(read(dir / "root" / "android" / "gradle-home" / "wrapper" / "dists" / "gradle-9.6.0-all" / "dixtgvkfpkd48f03qv19we908" /
                   "gradle-9.6.0-all.zip"),
              "gradle zip bytes");
    EXPECT_EQ(tc::probe(tc::GRADLE, options.context).status, tc::Status::Ready);
    EXPECT_EQ(tc::android(options.context, true).gradleUserHome, dir / "root" / "android" / "gradle-home");
}

TEST(ToolchainInstall, TheCompiledInGradlePinIsTheWrappersChecksum) {
    // tools/toolchains/gen_toolchain_hashes.py --check keeps the wrapper's distributionSha256Sum equal to it
    bool found = false;
    for (const tc::pins::PinnedArchive& pin : tc::pins::compiledTables().archives) {
        if (std::string(pin.tool) != tc::GRADLE) continue;
        found = true;
        EXPECT_EQ(std::string(pin.url), tc::pins::GRADLE_DISTRIBUTION_URL);
        EXPECT_EQ(std::strlen(pin.sha256), 64u);
    }
    EXPECT_TRUE(found);
    // and every Android package of this host has a pin
    for (const char* tool : {tc::JDK, tc::ANDROID_CMDLINE_TOOLS, tc::ANDROID_BUILD_TOOLS, tc::ANDROID_NDK, tc::ANDROID_CMAKE, tc::EMSDK}) {
        bool pinned = false;
        for (const tc::pins::PinnedArchive& pin : tc::pins::compiledTables().archives)
            if (std::string(pin.tool) == tool && std::string(pin.host) == Pins::host() && std::strlen(pin.sha256) == 64) pinned = true;
        EXPECT_TRUE(pinned) << tool << " for " << Pins::host();
    }
}

TEST(ToolchainInstall, EmsdkRunsItsOwnInstallOnTheVerifiedDownloads) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-emsdk");
    Pins pins(server);
    const std::string version = tc::pins::EMSDK_VERSION;
    // an emsdk.py that does what emsdk's does with EMSDK_KEEP_DOWNLOADS: takes downloads/, unpacks the release
    const std::string script =
        "import os, sys, tarfile\n"
        "root = os.path.dirname(os.path.abspath(__file__))\n"
        "assert os.environ.get('EMSDK_KEEP_DOWNLOADS') == '1'\n"
        "if sys.argv[1] == 'install':\n"
        "    with tarfile.open(os.path.join(root, 'downloads', 'rel-wasm-binaries.tar.gz')) as t:\n"
        "        t.extractall(os.path.join(root, 'upstream'))\n"
        "elif sys.argv[1] == 'activate':\n"
        "    open(os.path.join(root, '.emscripten'), 'w').write('# $CFGDIR\\n')\n";
    std::string tagZip;
    writeZip(dir / "tag.zip", {{"emsdk-" + version + "/emsdk.py", script}});
    tagZip = read(dir / "tag.zip");
    pins.archive(tc::EMSDK, version.c_str(), "emsdk", "tag.zip", tagZip, ("emsdk-" + version).c_str());
    pins.archive(tc::EMSDK, version.c_str(), "wasm-binaries", "wasm.tar.gz",
                 gzip(tar({{"emscripten/emscripten-version.txt", "\"" + version + "\"\n"}})), "", "rel-wasm-binaries.tar.gz");
    pins.apply();
    tc::InstallOptions options;
    options.context = contextAt(dir / "root");
    EXPECT_EQ(tc::probe(tc::EMSDK, options.context).status, tc::Status::Missing);
    const tc::InstallResult result = tc::install({"web"}, options);
    ASSERT_TRUE(result.ok) << result.error;
    const tc::EmsdkToolset emsdk = tc::emsdk(options.context);
    EXPECT_FALSE(emsdk.problem.has_value());
    EXPECT_EQ(emsdk.root, dir / "root" / ("emsdk-" + version));
    EXPECT_TRUE(fs::exists(emsdk.root / ".emscripten"));
    EXPECT_FALSE(fs::exists(emsdk.root / "downloads")) << "the staged downloads go once installed";
    EXPECT_TRUE(noLeftovers(dir / "root"));
}

TEST(ToolchainInstall, TheLinuxToolchainChecksItsStampsAndReportsEachReason) {
    TestHttpServer server;
    ASSERT_TRUE(server.started());
    TestTempDir dir("toolchain-linux");
    ToolPreference pinnedCompiler("linuxCompiler", "");
    const std::string name = tc::pins::LINUX_TOOLCHAIN_NAME;
    const tc::ProbeContext context = contextAt(dir / "root");
    // not published yet (the compiled-in placeholder): no install offered
#if !defined(__APPLE__) && !defined(__aarch64__)
    {
        tc::pins::PinTables unpublished = tc::pins::compiledTables();
        for (tc::pins::PinnedArchive& pin : unpublished.archives)
            if (std::string(pin.tool) == tc::LINUX_CLANG) pin.sha256 = "";
        tc::pins::overrideTables(&unpublished);
        const tc::Probe p = tc::probe(tc::LINUX_CLANG, context);
        EXPECT_EQ(p.status, tc::Status::Unavailable);
        EXPECT_NE(p.message.find("not published"), std::string::npos);
        tc::pins::overrideTables(nullptr);
    }
    const std::string stamp = "{\"name\": \"" + name + "\", \"llvm_version\": \"" + tc::pins::LINUX_LLVM_VERSION + "\", \"revision\": \"" +
                              tc::pins::LINUX_TOOLCHAIN_REVISION + "\"}";
    Pins pins(server);
    pins.archive(tc::LINUX_CLANG, name.c_str(), "toolchain", "toolchain.tar.zst",
                 zstd(tar({{"bin/clang++", "clang", '0', "", 0755}, {"jasper-toolchain.json", stamp}})));
    pins.archive(tc::LINUX_CLANG, name.c_str(), "sysroot", "sysroot.tar.zst", zstd(tar({{"sysroot/jasper-sysroot.json", stamp}})));
    pins.apply();

    // another revision installed: WrongVersion, with the install offered
    fs::create_directories(dir / "root" / "linux-x64-clang-23.1.6-r0");
    tc::Probe p = tc::probe(tc::LINUX_CLANG, context);
    EXPECT_EQ(p.status, tc::Status::WrongVersion);
    EXPECT_EQ(p.foundVersion, "linux-x64-clang-23.1.6-r0");
    EXPECT_EQ(p.action, tc::Action::Install);
    EXPECT_EQ(p.next, "jasperengine-editor toolchains install linux-clang");

    tc::InstallOptions options;
    options.context = context;
    const tc::InstallResult result = tc::install({"linux"}, options);
    ASSERT_TRUE(result.ok) << result.error;
    const tc::LinuxToolchain toolchain = tc::linuxToolchain(context);
    EXPECT_FALSE(toolchain.problem.has_value());
    EXPECT_FALSE(toolchain.system);
    EXPECT_EQ(toolchain.name, name);
    EXPECT_EQ(toolchain.root, dir / "root" / name);
    EXPECT_EQ(toolchain.sysroot, dir / "root" / name / "sysroot");

    // a stamp of another revision: Damaged
    TestTempDir::write(toolchain.sysroot / "jasper-sysroot.json", "{\"name\": \"x\", \"llvm_version\": \"23.1.6\", \"revision\": \"r9\"}");
    EXPECT_EQ(tc::probe(tc::LINUX_CLANG, context).status, tc::Status::Damaged);
#endif
    // the system compiler, chosen in Preferences: usable, unpinned, and said so
    ToolPreference system("linuxCompiler", "system");
    const tc::Probe own = tc::probe(tc::LINUX_CLANG, context);
    EXPECT_EQ(own.status, tc::Status::Ready);
    EXPECT_FALSE(own.pinned);
    EXPECT_NE(own.message.find("parity"), std::string::npos);
    EXPECT_TRUE(tc::linuxToolchain(context).system);
}

// A Linux game builds with the pinned toolchain alone (S102 AC4): installed, with no g++ or clang++ on
// PATH, the build's check names no missing compiler (red before: "C++ compiler (g++ or clang++): not
// found" in AC4's no-compiler container, nightly 2026-12-01)
#if !defined(__APPLE__) && !defined(_WIN32) && !defined(__aarch64__)
TEST(ToolchainInstall, ThePinnedLinuxToolchainIsTheBuildsCompiler) {
    TestTempDir dir("toolchain-linux-alone");
    ToolPreference pinnedCompiler("linuxCompiler", "");
    const std::string name = tc::pins::LINUX_TOOLCHAIN_NAME;
    const std::string stamp = "{\"name\": \"" + name + "\", \"llvm_version\": \"" + tc::pins::LINUX_LLVM_VERSION + "\", \"revision\": \"" +
                              tc::pins::LINUX_TOOLCHAIN_REVISION + "\"}";
    const fs::path root = dir / "root" / name;
    TestTempDir::write(root / ".jasper-toolchain.json", "{\"version\": \"" + name + "\"}");
    TestTempDir::write(root / "jasper-toolchain.json", stamp);
    TestTempDir::write(root / "sysroot" / "jasper-sysroot.json", stamp);
    TestTempDir::write(root / "bin" / "clang++", "#!/bin/sh\n");
    fs::create_directories(dir / "empty-path");
    const char* savedPath = std::getenv("PATH");
    const char* savedRoot = std::getenv("JASPER_TOOLCHAINS_DIR");
    const std::string pathBefore = savedPath ? savedPath : "", rootBefore = savedRoot ? savedRoot : "";
    ::setenv("PATH", (dir / "empty-path").string().c_str(), 1);
    ::setenv("JASPER_TOOLCHAINS_DIR", (dir / "root").string().c_str(), 1);
    const bool ready = !tc::linuxToolchain({}).problem.has_value();
    const std::string withIt = Generator::checkBuildTools();
    fs::remove_all(root);
    const std::string without = Generator::checkBuildTools();
    ::setenv("PATH", pathBefore.c_str(), 1);
    if (savedRoot) ::setenv("JASPER_TOOLCHAINS_DIR", rootBefore.c_str(), 1);
    else ::unsetenv("JASPER_TOOLCHAINS_DIR");
    EXPECT_TRUE(ready);
    EXPECT_EQ(withIt.find("C++ compiler"), std::string::npos) << withIt;
    EXPECT_NE(without.find("C++ compiler"), std::string::npos) << without;
}

// The build image's toolchain (/opt/jasper-toolchains/<name>, no editor install marker) is the pinned one when
// JASPER_LINUX_TOOLCHAIN_DIR names it, so a prebuilt Linux link in that image is not blocked as "not installed"
// (red before: the nightly's MCP editor saw linux-clang missing, S102 AC8); one of another revision there is not
TEST(ToolchainInstall, TheLinuxToolchainDirVariableNamesAnUnpackedToolchain) {
    TestTempDir dir("toolchain-linux-dir");
    ToolPreference pinnedCompiler("linuxCompiler", "");
    const std::string name = tc::pins::LINUX_TOOLCHAIN_NAME;
    const std::string stamp = "{\"name\": \"" + name + "\", \"llvm_version\": \"" + tc::pins::LINUX_LLVM_VERSION + "\", \"revision\": \"" +
                              tc::pins::LINUX_TOOLCHAIN_REVISION + "\"}";
    const fs::path image = dir / "opt" / name;
    TestTempDir::write(image / "jasper-toolchain.json", stamp);
    TestTempDir::write(image / "sysroot" / "jasper-sysroot.json", stamp);
    TestTempDir::write(image / "bin" / "clang++", "#!/bin/sh\n");
    fs::create_directories(dir / "root");
    const char* savedRoot = std::getenv("JASPER_TOOLCHAINS_DIR");
    const char* savedDir = std::getenv("JASPER_LINUX_TOOLCHAIN_DIR");
    const std::string rootBefore = savedRoot ? savedRoot : "", dirBefore = savedDir ? savedDir : "";
    const bool hadRoot = savedRoot != nullptr, hadDir = savedDir != nullptr;
    ::setenv("JASPER_TOOLCHAINS_DIR", (dir / "root").string().c_str(), 1);
    ::setenv("JASPER_LINUX_TOOLCHAIN_DIR", image.string().c_str(), 1);
    const tc::Probe found = tc::probe(tc::LINUX_CLANG);
    const tc::LinuxToolchain toolchain = tc::linuxToolchain({});
    TestTempDir::write(image / "sysroot" / "jasper-sysroot.json", "{\"name\": \"x\", \"llvm_version\": \"23.1.6\", \"revision\": \"r9\"}");
    const tc::Probe other = tc::probe(tc::LINUX_CLANG);
    if (hadRoot) ::setenv("JASPER_TOOLCHAINS_DIR", rootBefore.c_str(), 1);
    else ::unsetenv("JASPER_TOOLCHAINS_DIR");
    if (hadDir) ::setenv("JASPER_LINUX_TOOLCHAIN_DIR", dirBefore.c_str(), 1);
    else ::unsetenv("JASPER_LINUX_TOOLCHAIN_DIR");
    EXPECT_EQ(found.status, tc::Status::Ready) << found.message;
    EXPECT_TRUE(found.pinned);
    EXPECT_EQ(found.path, image);
    EXPECT_FALSE(toolchain.problem.has_value());
    EXPECT_FALSE(toolchain.system);
    EXPECT_EQ(toolchain.root, image);
    EXPECT_EQ(toolchain.sysroot, image / "sysroot");
    EXPECT_FALSE(other.ok());
    EXPECT_NE(other.message.find("JASPER_LINUX_TOOLCHAIN_DIR"), std::string::npos) << other.message;
}
#endif

TEST(ToolchainInstall, AToolOfTheUsersOwnIsUsedUnpinnedOnlyWhenChosen) {
    TestTempDir dir("toolchain-own");
    TestTempDir::write(dir / "myjdk" / "bin" / "java", JAVA);
    TestTempDir::write(dir / "myjdk" / "release", "JAVA_VERSION=\"17.0.9\"\n");
    const tc::ProbeContext context = contextAt(dir / "root");
    {
        ToolPreference own("jdk", (dir / "myjdk").string());
        const tc::Probe p = tc::probe(tc::JDK, context);
        EXPECT_EQ(p.status, tc::Status::Ready);
        EXPECT_FALSE(p.pinned);
        EXPECT_EQ(p.foundVersion, "17.0.9");
        EXPECT_NE(p.message.find("not the pinned"), std::string::npos);
        EXPECT_FALSE(tc::android(context, false).pinned);
    }
    // without the preference the JDK on PATH is not taken (S103 D4)
    ToolPreference none("jdk", "");
    EXPECT_NE(tc::probe(tc::JDK, context).status, tc::Status::Ready);
}

TEST(ToolchainInstall, ATargetSdkWithoutAPinIsUnavailableNamingThePinnedOnes) {
    TestTempDir dir("toolchain-platform");
    tc::ProbeContext context = contextAt(dir / "root");
    context.androidTargetSdk = 29;
    const tc::Probe p = tc::probe(tc::ANDROID_PLATFORM, context);
    EXPECT_EQ(p.status, tc::Status::Unavailable);
    EXPECT_NE(p.message.find("36"), std::string::npos) << p.message;
    context.androidTargetSdk = 36;
    EXPECT_EQ(tc::probe(tc::ANDROID_PLATFORM, context).requiredVersion, "platforms;android-36");
}

TEST(ToolchainInstall, GroupsExpandAndAnUnknownNameIsRefusedListingTheKnownOnes) {
    EXPECT_EQ(tc::expandGroup("android").size(), 7u);
    EXPECT_EQ(tc::expandGroup("android-template").back(), tc::GRADLE);
    EXPECT_EQ(tc::expandGroup("web"), std::vector<std::string>{tc::EMSDK});
    TestTempDir dir("toolchain-unknown");
    tc::InstallOptions options;
    options.context = contextAt(dir / "root");
    const tc::InstallResult result = tc::install({"ndk"}, options);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("android-ndk"), std::string::npos) << result.error;
}

}  // namespace toolchains_test

#endif
