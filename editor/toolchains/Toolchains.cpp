// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Toolchains.h"
#include "ToolchainArchive.h"
#include "ToolchainHashes.gen.h"

#include "AppSettings.h"
#include "io/AtomicFile.h"
#include "htmlui/HttpClient.h"
#include "io/ScopedFileLock.h"
#include "platform/ExternalTools.h"
#include "platform/PinnedDownload.h"
#include "players/PlayerRuntimes.h"
#include "util/CommandRunner.h"
#include "util/FileUtils.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <thread>

using namespace jasperengine;
using namespace jasperengine::editor;
using nlohmann::json;

namespace jasperengine::editor::toolchains {

namespace fs = std::filesystem;
using pins::PinnedArchive;
using pins::PinnedLicence;
using pins::PinnedSdkPackage;

// ---------------------------------------------------------------- the pin tables

namespace pins {

    namespace {
        const PinTables* replacementTables = nullptr;
    }

    const PinTables& compiledTables() {
        static const PinTables compiled{std::vector<PinnedArchive>(std::begin(ARCHIVES), std::end(ARCHIVES)),
                                        std::vector<PinnedSdkPackage>(std::begin(SDK_PACKAGES), std::end(SDK_PACKAGES)),
                                        std::vector<PinnedLicence>(std::begin(LICENCES), std::end(LICENCES))};
        return compiled;
    }

    const PinTables& tables() {
        return replacementTables ? *replacementTables : compiledTables();
    }

    void overrideTables(const PinTables* replacement) {
        replacementTables = replacement;
    }

}

namespace {

    constexpr const char* MARKER = ".jasper-toolchain.json";
    constexpr const char* CLI = "jasperengine-editor toolchains install ";

    // the order install() works in: what a later tool needs comes first
    const std::vector<std::string>& installOrder() {
        static const std::vector<std::string> order = {JDK, ANDROID_CMDLINE_TOOLS, ANDROID_LICENCES, ANDROID_BUILD_TOOLS,
                                                       ANDROID_PLATFORM, ANDROID_NDK, ANDROID_CMAKE, GRADLE, EMSDK,
                                                       LINUX_CLANG, VISUAL_STUDIO, XCODE, XCODE_CLT};
        return order;
    }

    std::string hostKey() {
#if defined(_WIN32)
        return "windows-x64";
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
        return "macos-arm64";
#else
        return "macos-x64";
#endif
#else
#if defined(__aarch64__)
        return "linux-arm64";
#else
        return "linux-x64";
#endif
#endif
    }

    const PinnedArchive* findPin(const std::string& tool, const std::string& version, const std::string& part = "") {
        const PinnedArchive* any = nullptr;
        for (const PinnedArchive& pin : pins::tables().archives) {
            if (tool != pin.tool || part != pin.part || (!version.empty() && version != pin.version)) continue;
            if (hostKey() == pin.host) return &pin;
            if (std::string(pin.host) == "any") any = &pin;
        }
        return any;
    }

    std::string exe(const std::string& name) {
#ifdef _WIN32
        return name + ".exe";
#else
        return name;
#endif
    }

    std::string readText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::string trim(std::string text) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
        size_t start = 0;
        while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) start++;
        return text.substr(start);
    }

    // emscripten-version.txt: "6.0.10", quoted in some releases
    std::string unquote(std::string text) {
        if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
        return text;
    }

    std::string megabytes(uint64_t bytes) {
        return std::to_string((bytes + 512 * 1024) / (1024 * 1024)) + " MB";
    }

    bool present(const fs::path& path) {
        std::error_code ec;
        return fs::exists(path, ec);
    }

    // the install marker's version ("" when there is none)
    std::string markerVersion(const fs::path& dir) {
        const json marker = json::parse(readText(dir / MARKER), nullptr, false);
        if (marker.is_discarded() || !marker.is_object()) return "";
        return marker.value("version", std::string());
    }

    std::string sha256sOf(const std::vector<const PinnedArchive*>& archives) {
        json list = json::array();
        for (const PinnedArchive* pin : archives) list.push_back(pin->sha256);
        return list.dump();
    }

    bool writeMarker(const fs::path& dir, const std::string& tool, const std::string& version,
                     const std::vector<const PinnedArchive*>& archives, std::string& error) {
        json marker = {{"tool", tool}, {"version", version}, {"sha256", json::parse(sha256sOf(archives))}};
        const io::WriteResult written = io::writeFileAtomic(dir / MARKER, marker.dump(2) + "\n");
        if (!written.ok()) {
            error = "cannot write " + (dir / MARKER).string() + ": " + written.message;
            return false;
        }
        return true;
    }

    std::string operandOf(const std::string& tool) {
        if (tool == JDK || tool == ANDROID_CMDLINE_TOOLS || tool == ANDROID_LICENCES || tool == ANDROID_BUILD_TOOLS ||
            tool == ANDROID_PLATFORM || tool == ANDROID_NDK || tool == ANDROID_CMAKE)
            return "android";
        return tool;
    }

    Probe base(const std::string& tool, const std::string& displayName, const std::string& required) {
        Probe p;
        p.tool = tool;
        p.displayName = displayName;
        p.requiredVersion = required;
        return p;
    }

    void needsInstall(Probe& p, Status status, const std::string& message, uint64_t bytes) {
        p.status = status;
        p.message = message;
        p.action = Action::Install;
        p.next = CLI + operandOf(p.tool);
        p.downloadBytes = bytes;
    }

    fs::path rootOf(const ProbeContext& context) {
        return context.root.empty() ? toolchainsRoot() : context.root;
    }

    // ---- Android

    std::string ndkName() {
        return "Android NDK r28c";
    }

    fs::path managedSdk(const ProbeContext& context) {
        return rootOf(context) / "android" / "sdk";
    }

    // the SDK every Android tool goes in: the user's own (Preferences), else the managed one
    fs::path sdkRoot(const ProbeContext& context, bool& own) {
        const std::string preference = AppSettings::getExternalToolPath("androidSdk");
        own = !preference.empty();
        return own ? FileUtils::pathFromUtf8(preference) : managedSdk(context);
    }

    fs::path managedJdk(const ProbeContext& context) {
        return rootOf(context) / "android" / ("jdk-" + std::string(pins::JDK_VERSION));
    }

    fs::path jdkHomeIn(const fs::path& dir) {
#ifdef __APPLE__
        if (present(dir / "Contents" / "Home" / "bin")) return dir / "Contents" / "Home";
#endif
        return dir;
    }

    fs::path gradleUserHome(const ProbeContext& context) {
        return rootOf(context) / "android" / "gradle-home";
    }

    const PinnedSdkPackage* sdkPackage(const std::string& tool, unsigned int targetSdk) {
        for (const PinnedSdkPackage& package : pins::tables().sdkPackages)
            if (tool == package.tool && (tool != ANDROID_PLATFORM || package.api == targetSdk)) return &package;
        return nullptr;
    }

    std::string platformList() {
        std::string out;
        for (const PinnedSdkPackage& package : pins::tables().sdkPackages)
            if (std::string(package.tool) == ANDROID_PLATFORM) out += (out.empty() ? "" : ", ") + std::to_string(package.api);
        return out;
    }

    // what proves an SDK package is whole
    fs::path keyFile(const std::string& tool, const fs::path& dir) {
        if (tool == ANDROID_CMDLINE_TOOLS) {
#ifdef _WIN32
            return dir / "bin" / "sdkmanager.bat";
#else
            return dir / "bin" / "sdkmanager";
#endif
        }
        if (tool == ANDROID_BUILD_TOOLS) return dir / exe("aapt2");
        if (tool == ANDROID_PLATFORM) return dir / "android.jar";
        if (tool == ANDROID_CMAKE) return dir / "bin" / exe("cmake");
        return dir / "source.properties";
    }

    std::string packageDisplayName(const PinnedSdkPackage& package) {
        const std::string tool = package.tool;
        const std::string path = package.path;
        const std::string version = path.substr(path.find(';') + 1);
        if (tool == ANDROID_NDK) return ndkName() + " (" + version + ")";
        if (tool == ANDROID_CMAKE) return "CMake " + version + " (Android SDK)";
        if (tool == ANDROID_BUILD_TOOLS) return "Android SDK Build-Tools " + version;
        if (tool == ANDROID_PLATFORM) return "Android SDK Platform " + std::to_string(package.api);
        return "Android SDK Command-line Tools " + version;
    }

    // the package path a package.xml declares ("" when none)
    std::string packageXmlPath(const fs::path& dir) {
        const std::string text = readText(dir / "package.xml");
        const size_t at = text.find("<localPackage path=\"");
        if (at == std::string::npos) return "";
        const size_t start = at + 20;
        const size_t end = text.find('"', start);
        return end == std::string::npos ? "" : text.substr(start, end - start);
    }

    Probe probeSdkPackage(const std::string& tool, const ProbeContext& context) {
        const PinnedSdkPackage* package = sdkPackage(tool, context.androidTargetSdk);
        if (!package) {
            Probe p = base(tool, "Android SDK Platform " + std::to_string(context.androidTargetSdk),
                           "android-" + std::to_string(context.androidTargetSdk));
            p.status = Status::Unavailable;
            p.message = "Target SDK " + std::to_string(context.androidTargetSdk) + " is not one this editor installs (" + platformList() +
                        "): set Project Settings > Android > Target SDK to one of them";
            return p;
        }
        Probe p = base(tool, packageDisplayName(*package), package->path);
        const PinnedArchive* pin = findPin(tool, package->path);
        bool own = false;
        const fs::path sdk = sdkRoot(context, own);
        const fs::path dir = sdk / FileUtils::pathFromUtf8(package->dir);
        p.path = dir;
        p.pinned = !own;
        const uint64_t bytes = pin ? pin->size : 0;
        if (!pin || !*pin->sha256) {
            if (present(keyFile(tool, dir)) && packageXmlPath(dir) == package->path) {
                p.status = Status::Ready;
                p.foundVersion = package->path;
                return p;
            }
            p.status = Status::Unavailable;
            p.message = p.displayName + " has no download for this computer (" + hostKey() + ")";
            return p;
        }
        const bool whole = present(keyFile(tool, dir));
        if (whole && (markerVersion(dir) == package->path || packageXmlPath(dir) == package->path)) {
            p.status = Status::Ready;
            p.foundVersion = package->path;
            if (own) p.message = "from your own Android SDK (Preferences > External Tools > Android SDK): " + sdk.string();
            return p;
        }
        if (present(dir)) {
            p.foundVersion = packageXmlPath(dir);
            needsInstall(p, Status::Damaged, p.displayName + " in " + dir.string() + " is incomplete or not the pinned " + package->path +
                         ": install it again", bytes);
            return p;
        }
        needsInstall(p, Status::Missing, p.displayName + " is not installed" + (own ? " in your Android SDK " + sdk.string() : std::string()),
                     bytes);
        return p;
    }

    const PinnedLicence* licence(const std::string& id) {
        for (const PinnedLicence& entry : pins::tables().licences)
            if (id == entry.id) return &entry;
        return nullptr;
    }

    bool licenceAccepted(const fs::path& sdk, const PinnedLicence& entry) {
        std::istringstream lines(readText(sdk / "licenses" / entry.id));
        std::string line;
        while (std::getline(lines, line))
            if (trim(line) == entry.acceptedHash) return true;
        return false;
    }

    Probe probeLicences(const ProbeContext& context) {
        Probe p = base(ANDROID_LICENCES, "Android SDK licences", "");
        bool own = false;
        const fs::path sdk = sdkRoot(context, own);
        p.path = sdk / "licenses";
        p.pinned = !own;
        std::vector<std::string> pending;
        for (const PinnedLicence& entry : pins::tables().licences)
            if (*entry.id && !licenceAccepted(sdk, entry)) pending.push_back(entry.id);
        if (pending.empty()) {
            p.status = Status::Ready;
            return p;
        }
        p.status = Status::LicenceNeeded;
        std::string ids;
        for (const std::string& id : pending) ids += (ids.empty() ? "" : ", ") + id;
        p.message = "the Android SDK licence (" + ids + ") is not accepted yet: it is shown before the SDK installs, and only you can accept it";
        p.action = Action::AcceptLicences;
        p.next = std::string(CLI) + "android";
        return p;
    }

    std::string javaVersion(const fs::path& home) {
        const std::string text = readText(home / "release");
        const size_t at = text.find("JAVA_VERSION=\"");
        if (at == std::string::npos) return "";
        const size_t end = text.find('"', at + 14);
        return end == std::string::npos ? "" : text.substr(at + 14, end - at - 14);
    }

    Probe probeJdk(const ProbeContext& context) {
        Probe p = base(JDK, std::string("Temurin JDK ") + pins::JDK_VERSION, pins::JDK_VERSION);
        const std::string preference = AppSettings::getExternalToolPath("jdk");
        if (!preference.empty()) {
            const fs::path home = FileUtils::pathFromUtf8(preference);
            p.path = home;
            p.pinned = false;
            p.foundVersion = javaVersion(home);
            if (present(home / "bin" / exe("java"))) {
                p.status = Status::Ready;
                p.message = "your own JDK " + p.foundVersion + " (Preferences > External Tools > JDK), not the pinned Temurin " +
                            pins::JDK_VERSION;
            } else {
                p.status = Status::Missing;
                p.message = "Preferences > External Tools > JDK names " + home.string() + ", which has no bin/" + exe("java") +
                            ": correct it, or clear it to use the pinned Temurin " + pins::JDK_VERSION;
            }
            return p;
        }
        const PinnedArchive* pin = findPin(JDK, pins::JDK_VERSION);
        const fs::path dir = managedJdk(context);
        p.path = jdkHomeIn(dir);
        if (!pin) {
            p.status = Status::Unavailable;
            p.message = p.displayName + " has no download for this computer (" + hostKey() + ")";
            return p;
        }
        if (markerVersion(dir) == pins::JDK_VERSION && present(jdkHomeIn(dir) / "bin" / exe("java"))) {
            p.status = Status::Ready;
            p.foundVersion = pins::JDK_VERSION;
            return p;
        }
        if (present(dir)) needsInstall(p, Status::Damaged, p.displayName + " in " + dir.string() + " is incomplete: install it again", pin->size);
        else needsInstall(p, Status::Missing, p.displayName + " is not installed", pin->size);
        return p;
    }

    fs::path gradleZip(const ProbeContext& context, const PinnedArchive& pin) {
        const std::string url = pin.url;
        return gradleUserHome(context) / "wrapper" / "dists" / FileUtils::pathFromUtf8(pin.file) / url.substr(url.rfind('/') + 1);
    }

    Probe probeGradle(const ProbeContext& context) {
        Probe p = base(GRADLE, std::string("Gradle ") + pins::GRADLE_VERSION, pins::GRADLE_VERSION);
        const std::string preference = AppSettings::getExternalToolPath("gradle");
        if (!preference.empty()) {
            const fs::path home = FileUtils::pathFromUtf8(preference);
            p.path = home;
            p.pinned = false;
#ifdef _WIN32
            const bool found = present(home / "bin" / "gradle.bat");
#else
            const bool found = present(home / "bin" / "gradle");
#endif
            p.status = found ? Status::Ready : Status::Missing;
            p.message = found ? "your own Gradle (Preferences > External Tools > Gradle), not the pinned " + std::string(pins::GRADLE_VERSION)
                              : "Preferences > External Tools > Gradle names " + home.string() +
                                    ", which has no bin/gradle: correct it, or clear it to use the pinned Gradle " + pins::GRADLE_VERSION;
            return p;
        }
        const PinnedArchive* pin = findPin(GRADLE, pins::GRADLE_VERSION);
        if (!pin) {
            p.status = Status::Unavailable;
            p.message = "this editor has no Gradle pin";
            return p;
        }
        const fs::path zip = gradleZip(context, *pin);
        p.path = gradleUserHome(context);
        std::error_code ec;
        const bool unpacked = present(fs::path(zip.string() + ".ok"));
        if (unpacked || (fs::is_regular_file(zip, ec) && fs::file_size(zip, ec) == pin->size)) {
            p.status = Status::Ready;
            p.foundVersion = pins::GRADLE_VERSION;
            return p;
        }
        needsInstall(p, Status::Missing, p.displayName + " is not installed (it is needed only to build an Android template)", pin->size);
        return p;
    }

    // ---- emsdk

    fs::path emsdkDir(const ProbeContext& context) {
        return rootOf(context) / ("emsdk-" + std::string(pins::EMSDK_VERSION));
    }

    std::vector<const PinnedArchive*> emsdkArchives() {
        std::vector<const PinnedArchive*> out;
        for (const char* part : {"emsdk", "wasm-binaries", "node", "python"})
            if (const PinnedArchive* pin = findPin(EMSDK, pins::EMSDK_VERSION, part)) out.push_back(pin);
        return out;
    }

    Probe probeEmsdk(const ProbeContext& context) {
        Probe p = base(EMSDK, std::string("emsdk ") + pins::EMSDK_VERSION, pins::EMSDK_VERSION);
        const fs::path dir = emsdkDir(context);
        p.path = dir;
        const std::vector<const PinnedArchive*> archives = emsdkArchives();
        uint64_t bytes = 0;
        bool binaries = false;
        for (const PinnedArchive* pin : archives) {
            bytes += pin->size;
            if (std::string(pin->part) == "wasm-binaries") binaries = true;
        }
        if (!binaries) {
            p.status = Status::Unavailable;
            p.message = p.displayName + " has no download for this computer (" + hostKey() + ")";
            return p;
        }
        const std::string version = trim(readText(dir / "upstream" / "emscripten" / "emscripten-version.txt"));
        if (markerVersion(dir) == pins::EMSDK_VERSION && unquote(version) == pins::EMSDK_VERSION) {
            p.status = Status::Ready;
            p.foundVersion = pins::EMSDK_VERSION;
            return p;
        }
#if !defined(_WIN32) && !defined(__APPLE__)
        // emsdk and emcc are Python programs: Linux brings no Python of emsdk's own
        if (platform::ExternalTools::findOnPath("python3").empty()) {
            p.status = Status::Unavailable;
            p.message = p.displayName + " needs python3, which is not on PATH: install it with your package manager";
            return p;
        }
#endif
        if (present(dir)) needsInstall(p, Status::Damaged, p.displayName + " in " + dir.string() + " is incomplete: install it again", bytes);
        else needsInstall(p, Status::Missing, p.displayName + " is not installed", bytes);
        return p;
    }

    // ---- the Linux toolchain

    struct LinuxStamp {
        std::string name, llvmVersion, revision;
    };

    LinuxStamp readStamp(const fs::path& file) {
        const json stamp = json::parse(readText(file), nullptr, false);
        if (stamp.is_discarded() || !stamp.is_object()) return {};
        return {stamp.value("name", std::string()), stamp.value("llvm_version", std::string()), stamp.value("revision", std::string())};
    }

    Probe probeLinux(const ProbeContext& context) {
        const std::string name = pins::LINUX_TOOLCHAIN_NAME;
        Probe p = base(LINUX_CLANG, "Linux Clang toolchain " + name, name);
        if (AppSettings::getExternalToolPath("linuxCompiler") == "system") {
            p.status = Status::Ready;
            p.pinned = false;
            p.message = "the system compiler (Preferences > External Tools > Linux Compiler): the build is not the players' toolchain, "
                        "so its parity with them does not hold";
            return p;
        }
        if (hostKey() != "linux-x64") {
            p.status = Status::Unavailable;
            p.message = "the Linux toolchain runs on Linux x86_64 hosts only: build a Linux game on Linux";
            return p;
        }
        const PinnedArchive* toolchain = findPin(LINUX_CLANG, name, "toolchain");
        const PinnedArchive* sysroot = findPin(LINUX_CLANG, name, "sysroot");
        // one unpacked where the editor did not install it (JASPER_LINUX_TOOLCHAIN_DIR, which
        // engine/cmake/JasperLinuxClang.cmake reads too: the build images' /opt/jasper-toolchains/<name>):
        // no install marker, so its stamps alone say it is the pinned one
        const char* given = context.root.empty() ? std::getenv("JASPER_LINUX_TOOLCHAIN_DIR") : nullptr;
        const bool external = given && *given;
        const fs::path dir = external ? FileUtils::pathFromUtf8(given) : rootOf(context) / name;
        p.path = dir;
        const LinuxStamp tool = readStamp(dir / "jasper-toolchain.json");
        const LinuxStamp sys = readStamp(dir / "sysroot" / "jasper-sysroot.json");
        const bool stampsMatch = tool.name == name && tool.llvmVersion == pins::LINUX_LLVM_VERSION &&
                                 tool.revision == pins::LINUX_TOOLCHAIN_REVISION && sys.llvmVersion == tool.llvmVersion &&
                                 sys.revision == tool.revision;
        if (external) {
            if (stampsMatch && present(dir / "bin" / "clang++")) {
                p.status = Status::Ready;
                p.foundVersion = name;
            } else {
                p.status = present(dir) ? Status::WrongVersion : Status::Missing;
                p.foundVersion = tool.name;
                p.message = "JASPER_LINUX_TOOLCHAIN_DIR (" + dir.string() + ") is not the Linux toolchain " + name +
                            ": point it at that toolchain, or unset it to use the editor's own install";
            }
            return p;
        }
        if (markerVersion(dir) == name && stampsMatch && present(dir / "bin" / "clang++")) {
            p.status = Status::Ready;
            p.foundVersion = name;
            return p;
        }
        if (!toolchain || !sysroot || !*toolchain->sha256 || !*sysroot->sha256) {
            p.status = Status::Unavailable;
            p.message = "the Linux toolchain " + name + " is not published for this editor yet: choose the system compiler in "
                        "Preferences > External Tools > Linux Compiler, or compile locally";
            return p;
        }
        const uint64_t bytes = toolchain->size + sysroot->size;
        if (present(dir)) {
            needsInstall(p, Status::Damaged, "the Linux toolchain in " + dir.string() + " is incomplete or altered: install it again", bytes);
            return p;
        }
        // another revision (or none) installed
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(rootOf(context), ec)) {
            const std::string other = entry.path().filename().string();
            if (other != name && other.rfind("linux-x64-clang-", 0) == 0 && entry.is_directory(ec)) {
                p.foundVersion = other;
                needsInstall(p, Status::WrongVersion, "the installed Linux toolchain is " + other + ", this editor needs " + name, bytes);
                return p;
            }
        }
        needsInstall(p, Status::Missing, "the Linux toolchain " + name + " is not installed", bytes);
        return p;
    }

    // ---- install steps

    bool isCancelled(const InstallOptions& options) {
        return options.cancel && options.cancel->load();
    }

    void report(const InstallOptions& options, const std::string& tool, const std::string& step, uint64_t done, uint64_t total) {
        if (options.progress) options.progress(InstallProgress{tool, step, done, total});
    }

    void say(const InstallOptions& options, const std::string& line) {
        if (options.output) options.output(line);
    }

    std::string fileNameOf(const std::string& url) {
        std::string name = url.substr(url.rfind('/') + 1);
        const size_t query = name.find('?');
        if (query != std::string::npos) name.resize(query);
        return name;
    }

    // the verified download of a pin, in <root>/.downloads (resumed after a failure; removed once installed)
    bool download(const PinnedArchive& pin, const std::string& tool, const fs::path& root, const InstallOptions& options, fs::path& file,
                  std::string& error) {
        platform::PinnedDownload request;
        request.what = std::string(pin.tool) + " " + pin.version + (*pin.part ? std::string(" (") + pin.part + ")" : std::string());
        request.url = pin.url;
        request.sha256 = pin.sha256;
        request.target = root / ".downloads" / (std::string(pin.sha256).substr(0, 12) + "-" + fileNameOf(pin.url));
        request.maxBytes = static_cast<long long>(pin.size) + (1 << 20);
        request.attemptSeconds = 3600;
        request.progress = [&](uint64_t bytes) { report(options, tool, "download", bytes, pin.size); };
        say(options, "download " + request.url + " (" + megabytes(pin.size) + ")");
        if (!platform::fetchPinned(request, [&]() { return isCancelled(options); }, error)) return false;
        file = request.target;
        return true;
    }

    void discardDownload(const fs::path& file) {
        std::error_code ec;
        fs::remove(file, ec);
    }

    // `fill` makes a temporary sibling of `target` whole; then it replaces `target` in one rename
    bool installDirectory(const fs::path& target, const std::function<bool(const fs::path&, std::string&)>& fill, std::string& error) {
        const fs::path parent = target.parent_path();
        std::error_code ec;
        fs::create_directories(parent, ec);
        if (ec) {
            error = "cannot create " + parent.string() + ": " + ec.message();
            return false;
        }
        const std::string pid = std::to_string(io::currentProcessId());
        const fs::path temp = parent / (".installing-" + target.filename().string() + "-" + pid);
        fs::remove_all(temp, ec);
        if (!fill(temp, error)) {
            fs::remove_all(temp, ec);
            return false;
        }
        const fs::path previous = parent / (".previous-" + target.filename().string() + "-" + pid);
        fs::remove_all(previous, ec);
        if (present(target) && !io::renameWithRetry(target, previous, ec)) {
            fs::remove_all(temp, ec);
            error = "cannot replace " + target.string() + ": " + ec.message();
            return false;
        }
        if (!io::renameWithRetry(temp, target, ec)) {
            std::error_code ignored;
            if (present(previous)) io::renameWithRetry(previous, target, ignored);
            fs::remove_all(temp, ignored);
            error = "cannot install into " + target.string() + ": " + ec.message();
            return false;
        }
        fs::remove_all(previous, ec);
        return true;
    }

    // what an install that died left: .installing-* / .previous-* of processes that are gone
    void sweepLeftovers(const fs::path& dir) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind(".installing-", 0) != 0 && name.rfind(".previous-", 0) != 0) continue;
            const size_t dash = name.rfind('-');
            const long long pid = std::atoll(name.c_str() + dash + 1);
            if (pid > 0 && pid != io::currentProcessId() && io::isProcessRunning(pid)) continue;
            fs::remove_all(entry.path(), ec);
        }
    }

    bool unpack(const PinnedArchive& pin, const fs::path& file, const fs::path& into, const std::string& tool, const InstallOptions& options,
                std::string& error) {
        UnpackOptions unpackOptions;
        unpackOptions.strip = pin.strip;
        unpackOptions.cancel = options.cancel;
        unpackOptions.progress = [&](uint64_t done, uint64_t total) { report(options, tool, "extract", done, total); };
        return unpackArchive(file, archiveKind(fileNameOf(pin.url)), into, unpackOptions, error);
    }

    std::string xmlEscape(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        for (char c : text) {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else out += c;
        }
        return out;
    }

    constexpr const char* PACKAGE_XML_HEAD =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<ns2:repository xmlns:ns2=\"http://schemas.android.com/repository/android/common/02\" "
        "xmlns:ns3=\"http://schemas.android.com/repository/android/common/01\" "
        "xmlns:ns4=\"http://schemas.android.com/repository/android/generic/01\" "
        "xmlns:ns5=\"http://schemas.android.com/repository/android/generic/02\" "
        "xmlns:ns6=\"http://schemas.android.com/sdk/android/repo/repository2/04\" "
        "xmlns:ns7=\"http://schemas.android.com/sdk/android/repo/repository2/01\" "
        "xmlns:ns8=\"http://schemas.android.com/sdk/android/repo/repository2/02\" "
        "xmlns:ns9=\"http://schemas.android.com/sdk/android/repo/repository2/03\" "
        "xmlns:ns10=\"http://schemas.android.com/sdk/android/repo/addon2/01\" "
        "xmlns:ns11=\"http://schemas.android.com/sdk/android/repo/addon2/02\" "
        "xmlns:ns12=\"http://schemas.android.com/sdk/android/repo/addon2/03\" "
        "xmlns:ns13=\"http://schemas.android.com/sdk/android/repo/addon2/04\" "
        "xmlns:ns14=\"http://schemas.android.com/sdk/android/repo/sys-img2/05\" "
        "xmlns:ns15=\"http://schemas.android.com/sdk/android/repo/sys-img2/04\" "
        "xmlns:ns16=\"http://schemas.android.com/sdk/android/repo/sys-img2/03\" "
        "xmlns:ns17=\"http://schemas.android.com/sdk/android/repo/sys-img2/02\" "
        "xmlns:ns18=\"http://schemas.android.com/sdk/android/repo/sys-img2/01\">\n";

    // The SDK licences, shown to the user one by one: an accepted one is recorded where sdkmanager records it
    bool acceptLicences(const fs::path& sdk, const InstallOptions& options, std::string& error, bool& declined) {
        declined = false;
        for (const PinnedLicence& entry : pins::tables().licences) {
            if (!*entry.id || licenceAccepted(sdk, entry)) continue;
            if (!options.licences) {
                error = std::string("the Android SDK licence ") + entry.id + " must be accepted first, and only you can accept it: "
                        "run `jasperengine-editor toolchains install android` in a terminal, or Install in Preferences > External Tools";
                declined = true;
                return false;
            }
            report(options, ANDROID_LICENCES, "licences", 0, 0);
            if (!options.licences(LicenceText{entry.id, entry.text})) {
                error = std::string("the Android SDK licence ") + entry.id + " was declined: nothing of the Android SDK was installed";
                declined = true;
                return false;
            }
            const fs::path file = sdk / "licenses" / entry.id;
            std::string text = readText(file);
            if (!text.empty() && text.back() != '\n') text += '\n';
            text += std::string(entry.acceptedHash) + "\n";
            const io::WriteResult written = io::writeFileAtomic(file, text);
            if (!written.ok()) {
                error = "cannot record the accepted licence in " + file.string() + ": " + written.message;
                return false;
            }
            say(options, std::string("licence ") + entry.id + " accepted");
        }
        return true;
    }

    bool installSdkPackage(const std::string& tool, const ProbeContext& context, const fs::path& root, const InstallOptions& options,
                           std::string& error) {
        const PinnedSdkPackage* package = sdkPackage(tool, context.androidTargetSdk);
        const PinnedArchive* pin = package ? findPin(tool, package->path) : nullptr;
        if (!pin || !*pin->sha256) {
            error = probeSdkPackage(tool, context).message;
            return false;
        }
        bool own = false;
        const fs::path sdk = sdkRoot(context, own);
        fs::path file;
        if (!download(*pin, tool, root, options, file, error)) return false;
        const PinnedLicence* used = licence(package->licence);
        const bool ok = installDirectory(sdk / FileUtils::pathFromUtf8(package->dir), [&](const fs::path& temp, std::string& why) {
            if (!unpack(*pin, file, temp, tool, options, why)) return false;
            if (!present(keyFile(tool, temp))) {
                why = std::string(package->path) + ": the archive has no " + keyFile(tool, fs::path()).generic_string();
                return false;
            }
            std::string xml = PACKAGE_XML_HEAD;
            if (used) xml += std::string("  <license id=\"") + used->id + "\" type=\"text\">" + xmlEscape(used->text) + "</license>\n";
            xml += package->packageXml;
            const io::WriteResult written = io::writeFileAtomic(temp / "package.xml", xml);
            if (!written.ok()) {
                why = "cannot write package.xml: " + written.message;
                return false;
            }
            return writeMarker(temp, tool, package->path, {pin}, why);
        }, error);
        if (ok) discardDownload(file);
        return ok;
    }

    bool installJdk(const ProbeContext& context, const fs::path& root, const InstallOptions& options, std::string& error) {
        const PinnedArchive* pin = findPin(JDK, pins::JDK_VERSION);
        if (!pin) {
            error = probeJdk(context).message;
            return false;
        }
        fs::path file;
        if (!download(*pin, JDK, root, options, file, error)) return false;
        const bool ok = installDirectory(managedJdk(context), [&](const fs::path& temp, std::string& why) {
            if (!unpack(*pin, file, temp, JDK, options, why)) return false;
            if (!present(jdkHomeIn(temp) / "bin" / exe("java"))) {
                why = std::string("the Temurin archive has no bin/") + exe("java");
                return false;
            }
            return writeMarker(temp, JDK, pins::JDK_VERSION, {pin}, why);
        }, error);
        if (ok) discardDownload(file);
        return ok;
    }

    bool installGradle(const ProbeContext& context, const InstallOptions& options, std::string& error) {
        const PinnedArchive* pin = findPin(GRADLE, pins::GRADLE_VERSION);
        if (!pin) {
            error = "this editor has no Gradle pin";
            return false;
        }
        // the wrapper finds it where it would have downloaded it, checks distributionSha256Sum and unpacks it itself
        platform::PinnedDownload request;
        request.what = std::string("Gradle ") + pins::GRADLE_VERSION;
        request.url = pin->url;
        request.sha256 = pin->sha256;
        request.target = gradleZip(context, *pin);
        request.maxBytes = static_cast<long long>(pin->size) + (1 << 20);
        request.attemptSeconds = 3600;
        request.progress = [&](uint64_t bytes) { report(options, GRADLE, "download", bytes, pin->size); };
        say(options, "download " + request.url + " (" + megabytes(pin->size) + ")");
        return platform::fetchPinned(request, [&]() { return isCancelled(options); }, error);
    }

    // runs a tool of an install, its lines to options.output; cancel stops it
    bool runStep(const std::vector<std::string>& argv, const fs::path& directory, const CommandRunner::Environment& environment,
                 const InstallOptions& options, std::string& error) {
        CommandRunner runner;
        std::atomic<bool> done{false};
        std::thread watcher([&]() {
            while (!done.load()) {
                if (isCancelled(options)) {
                    runner.cancel();
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
        const bool ok = runner.run(argv, directory, [&](const std::string& line) { say(options, line); }, &environment);
        done.store(true);
        watcher.join();
        if (isCancelled(options)) {
            error = "cancelled";
            return false;
        }
        if (!ok) error = "`" + argv[0] + " " + (argv.size() > 1 ? argv[1] : "") + " ...` failed: its output is above";
        return ok;
    }

    bool installEmsdk(const ProbeContext& context, const fs::path& root, const InstallOptions& options, std::string& error) {
        const std::vector<const PinnedArchive*> archives = emsdkArchives();
        const PinnedArchive* tag = nullptr;
        const PinnedArchive* python = nullptr;
        for (const PinnedArchive* pin : archives) {
            if (std::string(pin->part) == "emsdk") tag = pin;
            if (std::string(pin->part) == "python") python = pin;
        }
        if (!tag) {
            error = probeEmsdk(context).message;
            return false;
        }
        std::vector<fs::path> files(archives.size());
        for (size_t i = 0; i < archives.size(); i++)
            if (!download(*archives[i], EMSDK, root, options, files[i], error)) return false;

        const bool ok = installDirectory(emsdkDir(context), [&](const fs::path& temp, std::string& why) {
            const fs::path tagFile = files[static_cast<size_t>(std::find(archives.begin(), archives.end(), tag) - archives.begin())];
            if (!unpack(*tag, tagFile, temp, EMSDK, options, why)) return false;
            // emsdk takes what its downloads/ folder already has (EMSDK_KEEP_DOWNLOADS): the verified archives
            std::error_code ec;
            fs::create_directories(temp / "downloads", ec);
            for (size_t i = 0; i < archives.size(); i++) {
                if (archives[i] == tag) continue;
                fs::copy_file(files[i], temp / "downloads" / FileUtils::pathFromUtf8(archives[i]->file), fs::copy_options::overwrite_existing, ec);
                if (ec) {
                    why = "cannot stage " + files[i].string() + ": " + ec.message();
                    return false;
                }
            }
            fs::path interpreter;
            if (python) {
                // mac and Windows: emsdk's own Python runs emsdk.py, before emsdk installs its copy of it
                const fs::path pythonDir = temp / ".jasper-python";
                const fs::path pythonFile = files[static_cast<size_t>(std::find(archives.begin(), archives.end(), python) - archives.begin())];
                if (!unpack(*python, pythonFile, pythonDir, EMSDK, options, why)) return false;
#ifdef _WIN32
                interpreter = pythonDir / "python.exe";
#else
                interpreter = pythonDir / "bin" / "python3";
#endif
            } else {
                interpreter = platform::ExternalTools::findOnPath("python3");
                if (interpreter.empty()) {
                    why = "emsdk needs python3, which is not on PATH: install it with your package manager";
                    return false;
                }
            }
            CommandRunner::Environment environment = CommandRunner::currentEnvironment();
            CommandRunner::setVariable(environment, "EMSDK_KEEP_DOWNLOADS", "1");
            CommandRunner::setVariable(environment, "EMSDK_NOTTY", "1");
            // the emsdk of the environment must not redirect this one
            for (const char* name : {"EMSDK", "EM_CONFIG", "EM_CACHE", "EMSDK_PYTHON", "EMSDK_NODE"}) CommandRunner::setVariable(environment, name, "");
            report(options, EMSDK, "configure", 0, 0);
            const std::string script = (temp / "emsdk.py").string();
            if (!runStep({interpreter.string(), script, "install", pins::EMSDK_VERSION}, temp, environment, options, why)) return false;
            if (!runStep({interpreter.string(), script, "activate", pins::EMSDK_VERSION}, temp, environment, options, why)) return false;
            fs::remove_all(temp / "downloads", ec);
            fs::remove_all(temp / ".jasper-python", ec);
            std::string version = trim(readText(temp / "upstream" / "emscripten" / "emscripten-version.txt"));
            if (unquote(version) != pins::EMSDK_VERSION) {
                why = "emsdk install did not leave emscripten " + std::string(pins::EMSDK_VERSION) + " (found \"" + version + "\")";
                return false;
            }
            return writeMarker(temp, EMSDK, pins::EMSDK_VERSION, archives, why);
        }, error);
        if (ok)
            for (const fs::path& file : files) discardDownload(file);
        return ok;
    }

    bool installLinux(const ProbeContext& context, const fs::path& root, const InstallOptions& options, std::string& error) {
        const std::string name = pins::LINUX_TOOLCHAIN_NAME;
        const PinnedArchive* toolchain = findPin(LINUX_CLANG, name, "toolchain");
        const PinnedArchive* sysroot = findPin(LINUX_CLANG, name, "sysroot");
        if (hostKey() != "linux-x64" || !toolchain || !sysroot || !*toolchain->sha256 || !*sysroot->sha256) {
            error = probeLinux(context).message;
            return false;
        }
        fs::path toolchainFile, sysrootFile;
        if (!download(*toolchain, LINUX_CLANG, root, options, toolchainFile, error)) return false;
        if (!download(*sysroot, LINUX_CLANG, root, options, sysrootFile, error)) return false;
        const bool ok = installDirectory(rootOf(context) / name, [&](const fs::path& temp, std::string& why) {
            if (!unpack(*toolchain, toolchainFile, temp, LINUX_CLANG, options, why)) return false;
            if (!unpack(*sysroot, sysrootFile, temp, LINUX_CLANG, options, why)) return false;
            const LinuxStamp tool = readStamp(temp / "jasper-toolchain.json");
            const LinuxStamp sys = readStamp(temp / "sysroot" / "jasper-sysroot.json");
            if (tool.name != name || tool.revision != pins::LINUX_TOOLCHAIN_REVISION || sys.revision != tool.revision ||
                sys.llvmVersion != tool.llvmVersion) {
                why = "the toolchain archives are not " + name + " (their stamps say " + tool.name + " " + tool.revision + " and sysroot " +
                      sys.revision + ")";
                return false;
            }
            return writeMarker(temp, LINUX_CLANG, name, {toolchain, sysroot}, why);
        }, error);
        if (ok) {
            discardDownload(toolchainFile);
            discardDownload(sysrootFile);
        }
        return ok;
    }

    bool installVendor(const std::string& tool, const InstallOptions& options, std::string& error) {
        if (tool == XCODE) {
            error = "Xcode comes from the App Store (or developer.apple.com): install Xcode " + options.context.xcodeFloor + " or newer";
            return false;
        }
        if (tool == XCODE_CLT) {
#ifdef __APPLE__
            const std::vector<std::string> argv = xcode::installCommandLineToolsCommand();
            std::string output;
            const int code = CommandRunner::captureResult(argv, output, 60000);
            say(options, output);
            if (code != 0 && output.find("already installed") == std::string::npos) {
                error = "xcode-select --install failed (exit " + std::to_string(code) + "): " + trim(output);
                return false;
            }
            say(options, "Apple's installer is open: finish it, then build again");
            return true;
#else
            error = "the Command Line Tools for Xcode install on macOS only";
            return false;
#endif
        }
        // Visual Studio: Update when one is found, else Install
        const Probe found = vs::check(vs::findInstances(), options.context.vsToolsetFloor);
        if (found.ok()) return true;
        const fs::path work = fs::temp_directory_path() / ("jasperengine-vs-" + std::to_string(io::currentProcessId()));
        std::error_code ec;
        fs::create_directories(work, ec);
        vs::Command command;
        if (found.action == Action::UpdateVisualStudio) {
            command = vs::updateCommand(vs::installerPath(), found.path, work);
        } else {
            const fs::path bootstrapper = work / "vs_community.exe";
            // the bootstrapper changes with every Visual Studio release, so it has no pinned hash: Windows checks its
            // Microsoft signature when it asks for elevation
            htmlui::HttpClient client;
            client.setTimeoutSeconds(600);
            const htmlui::HttpResponse response = client.get(vs::bootstrapperUrl());
            if (!response.ok()) {
                error = std::string("cannot download the Visual Studio installer from ") + vs::bootstrapperUrl() + ": " + response.error;
                return false;
            }
            fs::copy_file(response.bodyFile, bootstrapper, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                error = "cannot keep the Visual Studio installer in " + bootstrapper.string() + ": " + ec.message();
                return false;
            }
            command = vs::installCommand(bootstrapper, work);
        }
        say(options, "running " + command.argv[0] + (command.argv.size() > 1 ? " " + command.argv[1] : std::string()));
        const int code = vs::run(command, error);
        fs::remove_all(work, ec);
        if (code < 0) return false;
        say(options, vs::exitCodeMessage(code));
        if (!vs::exitCodeSucceeded(code)) {
            error = vs::exitCodeMessage(code);
            return false;
        }
        return true;
    }

}

// ---------------------------------------------------------------- names

const std::vector<std::string>& toolIds() {
    return installOrder();
}

const std::vector<std::string>& groupNames() {
    static const std::vector<std::string> groups = {"android", "android-template", "web", "linux"};
    return groups;
}

std::vector<std::string> expandGroup(const std::string& toolOrGroup) {
    if (toolOrGroup == "android")
        return {JDK, ANDROID_CMDLINE_TOOLS, ANDROID_LICENCES, ANDROID_BUILD_TOOLS, ANDROID_PLATFORM, ANDROID_NDK, ANDROID_CMAKE};
    if (toolOrGroup == "android-template") {
        std::vector<std::string> tools = expandGroup("android");
        tools.push_back(GRADLE);
        return tools;
    }
    if (toolOrGroup == "web") return {EMSDK};
    if (toolOrGroup == "linux") return {LINUX_CLANG};
    for (const std::string& tool : installOrder())
        if (tool == toolOrGroup) return {tool};
    return {};
}

const char* statusCode(Status status) {
    switch (status) {
        case Status::Ready: return "ready";
        case Status::Missing: return "missing";
        case Status::WrongVersion: return "wrong_version";
        case Status::TooOld: return "too_old";
        case Status::Damaged: return "damaged";
        case Status::LicenceNeeded: return "licence_needed";
        case Status::Unavailable: return "unavailable";
    }
    return "unavailable";
}

const char* actionCode(Action action) {
    switch (action) {
        case Action::None: return "none";
        case Action::Install: return "install";
        case Action::AcceptLicences: return "accept_licences";
        case Action::UpdateVisualStudio: return "update_visual_studio";
        case Action::InstallVisualStudio: return "install_visual_studio";
        case Action::InstallCommandLineTools: return "install_command_line_tools";
        case Action::InstallXcode: return "install_xcode";
    }
    return "none";
}

bool versionLess(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        unsigned long long x = 0, y = 0;
        while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i]))) x = x * 10 + static_cast<unsigned>(a[i++] - '0');
        while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j]))) y = y * 10 + static_cast<unsigned>(b[j++] - '0');
        if (x != y) return x < y;
        while (i < a.size() && !std::isdigit(static_cast<unsigned char>(a[i]))) i++;
        while (j < b.size() && !std::isdigit(static_cast<unsigned char>(b[j]))) j++;
    }
    return false;
}

fs::path toolchainsRoot() {
    if (const char* env = std::getenv("JASPER_TOOLCHAINS_DIR"); env && *env) return FileUtils::pathFromUtf8(env);
    // beside the players: <user cache>/jasperengine/players/<editor version>
    return PlayerRuntimes::installRoot().parent_path().parent_path() / "toolchains";
}

// ---------------------------------------------------------------- probes

Probe probe(const std::string& tool, const ProbeContext& context) {
    if (tool == JDK) return probeJdk(context);
    if (tool == ANDROID_LICENCES) return probeLicences(context);
    if (tool == ANDROID_CMDLINE_TOOLS || tool == ANDROID_BUILD_TOOLS || tool == ANDROID_PLATFORM || tool == ANDROID_NDK ||
        tool == ANDROID_CMAKE)
        return probeSdkPackage(tool, context);
    if (tool == GRADLE) return probeGradle(context);
    if (tool == EMSDK) return probeEmsdk(context);
    if (tool == LINUX_CLANG) return probeLinux(context);
    if (tool == VISUAL_STUDIO) {
#ifdef _WIN32
        return vs::check(vs::findInstances(), context.vsToolsetFloor);
#else
        Probe p = base(VISUAL_STUDIO, "Visual Studio", context.vsToolsetFloor);
        p.status = Status::Unavailable;
        p.message = "Visual Studio runs on Windows only";
        return p;
#endif
    }
    if (tool == XCODE || tool == XCODE_CLT) {
#ifdef __APPLE__
        Probe p = xcode::check(tool == XCODE ? "ios" : "macos", xcode::findXcodeVersion(),
                               tool == XCODE ? std::string() : xcode::findCommandLineToolsVersion(), context.xcodeFloor);
        p.tool = tool;
        return p;
#else
        Probe p = base(tool, tool == XCODE ? "Xcode" : "Command Line Tools for Xcode", context.xcodeFloor);
        p.status = Status::Unavailable;
        p.message = "Xcode runs on macOS only";
        return p;
#endif
    }
    Probe p = base(tool, tool, "");
    p.status = Status::Unavailable;
    p.message = "no tool " + tool;
    return p;
}

std::vector<Probe> probeAll(const std::vector<std::string>& toolsOrGroups, const ProbeContext& context) {
    std::set<std::string> wanted;
    for (const std::string& item : toolsOrGroups)
        for (const std::string& tool : expandGroup(item)) wanted.insert(tool);
    std::vector<Probe> out;
    for (const std::string& tool : installOrder())
        if (wanted.count(tool)) out.push_back(probe(tool, context));
    return out;
}

std::optional<Block> blockFor(const std::vector<Probe>& probes) {
    Block block;
    std::vector<std::string> names;
    std::vector<std::string> operands;
    uint64_t bytes = 0;
    bool allInstalls = true;
    for (const Probe& p : probes) {
        if (p.ok()) continue;
        block.tools.push_back(p.tool);
        block.message += (block.message.empty() ? "" : "\n") + (p.message.empty() ? p.displayName + " is not usable" : p.message);
        if (block.fix == Action::None) block.fix = p.action;
        if (p.action != Action::Install && p.action != Action::AcceptLicences) allInstalls = false;
        if (p.action == Action::Install) {
            names.push_back(p.displayName);
            bytes += p.downloadBytes;
        }
        const std::string operand = operandOf(p.tool);
        if (p.action != Action::None && p.action != Action::InstallXcode &&
            std::find(operands.begin(), operands.end(), operand) == operands.end())
            operands.push_back(operand);
    }
    if (block.tools.empty()) return std::nullopt;
    if (block.fix == Action::Install || block.fix == Action::AcceptLicences) {
        if (allInstalls) {
            std::string list;
            for (size_t i = 0; i < names.size() && i < 3; i++) list += (i ? ", " : "") + names[i];
            if (names.size() > 3) list += " and " + std::to_string(names.size() - 3) + " more";
            block.fixLabel = names.empty() ? "Accept the Android SDK Licence" : "Install " + list + " (" + megabytes(bytes) + ")";
        } else {
            block.fixLabel = "Install";
        }
    } else if (block.fix == Action::UpdateVisualStudio) {
        block.fixLabel = "Update Visual Studio";
    } else if (block.fix == Action::InstallVisualStudio) {
        block.fixLabel = "Install Visual Studio";
    } else if (block.fix == Action::InstallCommandLineTools) {
        block.fixLabel = "Install Command Line Tools";
    } else if (block.fix == Action::InstallXcode) {
        block.fixLabel = "Get Xcode";
    }
    if (!operands.empty()) {
        block.next = CLI;
        for (size_t i = 0; i < operands.size(); i++) block.next += (i ? " " : "") + operands[i];
    }
    return block;
}

// ---------------------------------------------------------------- install

InstallResult install(const std::vector<std::string>& toolsOrGroups, const InstallOptions& options) {
    InstallResult result;
    std::set<std::string> wanted;
    for (const std::string& item : toolsOrGroups) {
        const std::vector<std::string> tools = expandGroup(item);
        if (tools.empty()) {
            std::string known;
            for (const std::string& name : groupNames()) known += " " + name;
            for (const std::string& name : toolIds()) known += " " + name;
            result.error = "no tool or group \"" + item + "\": one of" + known;
            return result;
        }
        wanted.insert(tools.begin(), tools.end());
    }
    // an SDK package needs the licence first
    for (const char* tool : {ANDROID_CMDLINE_TOOLS, ANDROID_BUILD_TOOLS, ANDROID_PLATFORM, ANDROID_NDK, ANDROID_CMAKE})
        if (wanted.count(tool)) wanted.insert(ANDROID_LICENCES);

    const ProbeContext& context = options.context;
    const fs::path root = rootOf(context);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        result.error = "cannot create " + root.string() + ": " + ec.message();
        return result;
    }
    io::ScopedFileLock lock(root / ".install.lock", io::ScopedFileLock::Mode::Exclusive, false);
    if (lock.getStatus() == io::ScopedFileLock::Status::Busy) {
        result.error = "another editor is installing toolchains into " + root.string() + ": try again when it has finished";
        return result;
    }
    sweepLeftovers(root);
    sweepLeftovers(root / "android");
    bool own = false;
    const fs::path sdk = sdkRoot(context, own);
    for (const char* dir : {"cmdline-tools", "build-tools", "platforms", "ndk", "cmake"}) sweepLeftovers(sdk / dir);

    for (const std::string& tool : installOrder()) {
        if (!wanted.count(tool)) continue;
        if (isCancelled(options)) {
            result.cancelled = true;
            result.error = "cancelled";
            break;
        }
        const Probe before = probe(tool, context);
        if (before.ok() && !(options.reinstall && before.pinned && tool != ANDROID_LICENCES)) continue;
        if (before.status == Status::Unavailable) {
            result.error = before.message;
            break;
        }
        if (!before.pinned && before.status != Status::Ready && tool != ANDROID_LICENCES &&
            (tool == JDK || tool == GRADLE)) {
            result.error = before.message;
            break;
        }
        std::string error;
        bool ok = false;
        if (tool == ANDROID_LICENCES) {
            bool declined = false;
            ok = acceptLicences(sdk, options, error, declined);
        } else if (tool == JDK) {
            ok = installJdk(context, root, options, error);
        } else if (tool == GRADLE) {
            ok = installGradle(context, options, error);
        } else if (tool == EMSDK) {
            ok = installEmsdk(context, root, options, error);
        } else if (tool == LINUX_CLANG) {
            ok = installLinux(context, root, options, error);
        } else if (tool == VISUAL_STUDIO || tool == XCODE || tool == XCODE_CLT) {
            ok = installVendor(tool, options, error);
        } else {
            ok = installSdkPackage(tool, context, root, options, error);
        }
        if (!ok) {
            result.cancelled = error == "cancelled" || isCancelled(options);
            result.error = result.cancelled ? "cancelled" : before.displayName + ": " + error;
            break;
        }
        if (tool != ANDROID_LICENCES) result.installed.push_back(tool);
    }
    std::vector<std::string> all(wanted.begin(), wanted.end());
    result.after = probeAll(all, context);
    result.ok = result.error.empty();
    return result;
}

bool remove(const std::string& tool, const ProbeContext& context, std::string& error) {
    const Probe p = probe(tool, context);
    if (!p.pinned) {
        error = p.displayName + " is your own (Preferences > External Tools): the editor removes only what it installed";
        return false;
    }
    fs::path target;
    if (tool == JDK) target = managedJdk(context);
    else if (tool == GRADLE) target = gradleUserHome(context);
    else if (tool == EMSDK) target = emsdkDir(context);
    else if (tool == LINUX_CLANG) target = rootOf(context) / pins::LINUX_TOOLCHAIN_NAME;
    else if (tool == ANDROID_CMDLINE_TOOLS || tool == ANDROID_BUILD_TOOLS || tool == ANDROID_PLATFORM || tool == ANDROID_NDK ||
             tool == ANDROID_CMAKE)
        target = p.path;
    if (target.empty()) {
        error = "the editor does not remove " + tool;
        return false;
    }
    if (!present(target)) {
        error = p.displayName + " is not installed in " + target.string();
        return false;
    }
    std::error_code ec;
    fs::remove_all(target, ec);
    if (ec) {
        error = "cannot remove " + target.string() + ": " + ec.message();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- where the tools are

AndroidToolset android(const ProbeContext& context, bool withGradle) {
    AndroidToolset set;
    bool own = false;
    set.sdk = sdkRoot(context, own);
    set.pinned = !own;
    for (const Probe& p : probeAll({withGradle ? "android-template" : "android"}, context)) {
        if (!p.ok()) set.problems.push_back(p);
        if (!p.pinned) set.pinned = false;
        if (p.tool == JDK) set.jdk = p.path;
        if (p.tool == ANDROID_NDK) set.ndk = p.path;
        if (p.tool == ANDROID_CMAKE) set.cmake = p.path;
        if (p.tool == ANDROID_BUILD_TOOLS) set.buildTools = p.path;
        if (p.tool == ANDROID_PLATFORM && !p.path.empty()) set.androidJar = p.path / "android.jar";
        if (p.tool == GRADLE) set.gradleUserHome = p.path;
    }
    return set;
}

EmsdkToolset emsdk(const ProbeContext& context) {
    EmsdkToolset set;
    const Probe p = probeEmsdk(context);
    set.root = p.path;
    if (!p.ok()) set.problem = p;
    return set;
}

LinuxToolchain linuxToolchain(const ProbeContext& context) {
    LinuxToolchain toolchain;
    const Probe p = probeLinux(context);
    toolchain.system = p.ok() && !p.pinned;
    toolchain.name = pins::LINUX_TOOLCHAIN_NAME;
    toolchain.llvmVersion = pins::LINUX_LLVM_VERSION;
    toolchain.revision = pins::LINUX_TOOLCHAIN_REVISION;
    if (!toolchain.system) {
        toolchain.root = p.path.empty() ? rootOf(context) / toolchain.name : p.path;
        toolchain.sysroot = toolchain.root / "sysroot";
    }
    if (!p.ok()) toolchain.problem = p;
    return toolchain;
}

}  // namespace jasperengine::editor::toolchains
