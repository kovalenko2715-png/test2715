// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "EngineLibrary.h"

#include "App.h"
#include "RepositoryUrl.h"
#include "player/PlayerModules.h"
#include "util/FileUtils.h"
#include "util/ZipArchive.h"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

    constexpr const char* INFO_FILE = "enginelib-info.json";
    // the one extra CMake argument an archive's variant has of its own (R5(c)): the threaded web build
    constexpr const char* WEB_THREADS_ARGUMENT = "-DEMSCRIPTEN_THREAD_SUPPORT=ON";

    uint64_t engineLibraryDirectorySize(const fs::path& dir) {
        uint64_t total = 0;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) total += it->file_size(ec);
        return total;
    }

    std::string joinLibraryNames(const std::vector<std::string>& names) {
        std::string text;
        for (const std::string& name : names) text += (text.empty() ? "" : ", ") + name;
        return text;
    }

    // the libraries of `dir`: its subfolders holding enginelib-info.json
    void collectInstalled(const fs::path& dir, std::vector<EngineLibraryInfo>& out) {
        std::error_code ec;
        if (dir.empty() || !fs::is_directory(dir, ec)) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_directory(ec)) continue;
            EngineLibraryInfo info;
            std::string error;
            if (EngineLibraryInfo::load(entry.path(), info, error)) out.push_back(std::move(info));
        }
    }

    // a libs dir's archive of that id (its enginelib-info.json says which: a file name cannot tell
    // a variant's id from a version with dashes)
    fs::path archiveIn(const fs::path& dir, const std::string& id, const EngineLibraryEnvironment& environment) {
        std::error_code ec;
        if (dir.empty() || !fs::is_directory(dir, ec)) return {};
        const std::string prefix = "jasperengine-enginelib-" + id + "-";
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            const std::string name = entry.path().filename().string();
            if (!entry.is_regular_file(ec) || name.compare(0, prefix.size(), prefix) != 0 || entry.path().extension() != ".zip") continue;
            if (name.size() > 12 && name.compare(name.size() - 12, 12, "-symbols.zip") == 0) continue;
            ZipReader zip;
            std::string error;
            std::vector<uint8_t> bytes;
            if (!zip.open(entry.path(), error) || !zip.read(INFO_FILE, bytes, error)) continue;
            EngineLibraryInfo info;
            if (!EngineLibraryInfo::fromJson(std::string(bytes.begin(), bytes.end()), info, error)) continue;
            if (info.id == id && (environment.anyVersion || info.engineVersion == environment.editorVersion)) return entry.path();
        }
        return {};
    }

    std::string libraryMegabytes(uint64_t bytes) {
        return std::to_string(static_cast<unsigned long long>(std::llround(static_cast<double>(bytes) / (1024.0 * 1024.0))));
    }

}

// ---------------------------------------------------------------- enginelib-info.json

bool EngineLibraryInfo::fromJson(const std::string& text, EngineLibraryInfo& out, std::string& error) {
    const json in = json::parse(text, nullptr, false);
    if (in.is_discarded() || !in.is_object()) {
        error = std::string(INFO_FILE) + " is not valid JSON";
        return false;
    }
    try {
        const int schema = in.value("schemaVersion", 0);
        if (schema < 1 || schema > SCHEMA_VERSION) {
            // S30 R34: a newer major names the editor that reads it
            error = std::string(INFO_FILE) + " is schema " + std::to_string(schema) + ", this editor reads " + std::to_string(SCHEMA_VERSION) +
                    " (use editor " + in.value("engineVersion", std::string("of the library's version")) + ")";
            return false;
        }
        EngineLibraryInfo info;
        info.id = in.at("id").get<std::string>();
        // (an id written qualified is the same library)
        if (!EngineLibrary::unqualifiedId(info.id).empty()) info.id = EngineLibrary::unqualifiedId(info.id);
        info.engineVersion = in.value("engineVersion", "");
        info.gitSha = in.value("gitSha", "");
        info.flavour = in.value("flavour", "");
        info.variant = in.value("variant", std::string("full"));
        info.modules = in.value("modules", std::vector<std::string>{});
        info.backend = in.value("backend", "");
        info.buildType = in.value("buildType", "");
        info.cxxStandard = in.value("cxxStandard", 0);
        if (in.contains("toolchain") && in["toolchain"].is_object()) {
            const json& t = in["toolchain"];
            info.toolchain.kind = t.value("kind", "");
            info.toolchain.version = t.value("version", "");
            info.toolchain.linkerMin = t.value("linkerMin", "");
            info.toolchain.ndk = t.value("ndk", "");
            info.toolchain.emsdk = t.value("emsdk", "");
            info.toolchain.xcode = t.value("xcode", "");
            info.toolchain.deploymentTarget = t.value("deploymentTarget", "");
            info.toolchain.glibcFloor = t.value("glibcFloor", "");
        }
        if (in.contains("lto") && in["lto"].is_object()) {
            info.ltoKind = in["lto"].value("kind", "");
            info.ltoFat = in["lto"].value("fat", false);
        }
        info.fingerprint = in.value("fingerprint", "");
        info.perGameUnits = in.value("perGameUnits", std::vector<std::string>{});
        if (in.contains("files") && in["files"].is_object()) {
            for (const auto& [path, file] : in["files"].items()) {
                if (!file.is_object()) continue;
                info.files[path] = {file.value("sha256", std::string()), file.value("size", uint64_t(0))};
            }
        }
        out = std::move(info);
        return true;
    } catch (const json::exception& e) {
        error = std::string(INFO_FILE) + ": " + e.what();
        return false;
    }
}

std::string EngineLibraryInfo::toJson() const {
    json out;
    out["schemaVersion"] = SCHEMA_VERSION;
    out["id"] = id;
    out["engineVersion"] = engineVersion;
    out["gitSha"] = gitSha;
    out["flavour"] = flavour;
    out["variant"] = variant;
    out["modules"] = modules;
    out["backend"] = backend;
    out["buildType"] = buildType;
    out["cxxStandard"] = cxxStandard;
    json t = {{"kind", toolchain.kind}, {"version", toolchain.version}};
    if (!toolchain.linkerMin.empty()) t["linkerMin"] = toolchain.linkerMin;
    if (!toolchain.ndk.empty()) t["ndk"] = toolchain.ndk;
    if (!toolchain.emsdk.empty()) t["emsdk"] = toolchain.emsdk;
    if (!toolchain.xcode.empty()) t["xcode"] = toolchain.xcode;
    if (!toolchain.deploymentTarget.empty()) t["deploymentTarget"] = toolchain.deploymentTarget;
    if (!toolchain.glibcFloor.empty()) t["glibcFloor"] = toolchain.glibcFloor;
    out["toolchain"] = t;
    out["lto"] = {{"kind", ltoKind}};
    if (ltoFat) out["lto"]["fat"] = true;
    out["fingerprint"] = fingerprint;
    out["perGameUnits"] = perGameUnits;
    json fileList = json::object();
    for (const auto& [path, file] : files) fileList[path] = {{"sha256", file.sha256}, {"size", file.size}};
    out["files"] = fileList;
    return out.dump(2) + "\n";
}

bool EngineLibraryInfo::load(const fs::path& dir, EngineLibraryInfo& out, std::string& error) {
    std::ifstream in(dir / INFO_FILE, std::ios::binary);
    if (!in) {
        error = std::string("no ") + INFO_FILE + " in " + dir.string();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!fromJson(text, out, error)) return false;
    out.dir = dir;
    out.sizeBytes = engineLibraryDirectorySize(dir);
    return true;
}

// ---------------------------------------------------------------- selection (R5)

std::string EngineLibrarySelection::summary() const {
    if (use == EngineLibraryUse::Prebuilt) return "prebuilt " + id;
    if (use == EngineLibraryUse::Blocked) return "blocked (" + block.message + ")";
    return "local (" + (reasons.empty() ? std::string("Compile Locally chosen") : reasons.front()) + ")";
}

std::string EngineLibrarySelection::rowText() const {
    if (use == EngineLibraryUse::Prebuilt)
        return downloadBytes > 0 && !installed() ? "Prebuilt (download " + libraryMegabytes(downloadBytes) + " MB)" : "Prebuilt (downloaded)";
    if (use == EngineLibraryUse::Blocked) return block.message;
    return "Compiled locally: " + (reasons.empty() ? std::string("Compile Locally chosen") : reasons.front());
}

std::string EngineLibrary::prebuiltCostNote(const std::string& id, const std::vector<std::string>& archiveModules,
                                            const std::vector<std::string>& gameModules) {
    std::string unused;
    for (const std::string& module : archiveModules) {
        if (std::find(gameModules.begin(), gameModules.end(), module) != gameModules.end()) continue;
        unused += (unused.empty() ? "" : ", ") + player::moduleDisplayName(module);
    }
    // the size figure is one measurement (docs/specs/S102-prebuilt-engine-library.md Deviations (m)), not a rule
    return "The prebuilt engine library " + id + " is linked without optimisation across the engine (a measured Android arm64 engine "
           "was about a tenth larger than compiled locally)" + (unused.empty() ? std::string() : " and holds modules this game does not use: " + unused) +
           ". For the smallest release build, Build Settings > Engine Library: Compile Locally (build.engineLibrary: local; "
           "set_project_settings player.engine_library; --engine-library local), which compiles the whole engine";
}

std::string EngineLibrarySelection::next() const {
    if (use == EngineLibraryUse::Blocked)
        return (block.fixCommand.empty() ? block.fixLabel : block.fixCommand) +
               "; or compile the engine instead: player.engine_library local (set_project_settings) or --engine-library local";
    if (use == EngineLibraryUse::Prebuilt && downloadBytes > 0 && !installed())
        return "jasperengine-editor players download " + EngineLibrary::qualifiedId(id) + " (the build downloads it otherwise)";
    return "";
}

std::string EngineLibrary::qualifiedId(const std::string& id) {
    return "enginelib-" + id;
}

std::string EngineLibrary::unqualifiedId(const std::string& qualified) {
    static const std::string prefix = "enginelib-";
    return qualified.compare(0, prefix.size(), prefix) == 0 ? qualified.substr(prefix.size()) : std::string();
}

std::string EngineLibrary::archiveName(const std::string& id, const std::string& version) {
    return "jasperengine-enginelib-" + id + "-" + version + ".zip";
}

bool EngineLibrary::anyVersionAllowed(bool releaseEditor) {
    if (releaseEditor) return false;
    const char* value = std::getenv(ANY_VERSION_VARIABLE);
    return value && std::string(value) == "1";
}

std::vector<std::string> EngineLibrary::toolsFor(BuildPlatform platform) {
    switch (platform) {
        case BuildPlatform::Android: return {toolchains::ANDROID_NDK};
        case BuildPlatform::Web: return {toolchains::EMSDK};
        case BuildPlatform::Windows: return {toolchains::VISUAL_STUDIO};
        // a macOS game links with Xcode or with the Command Line Tools alone (R8, R11)
        case BuildPlatform::MacOS: return {toolchains::XCODE, toolchains::XCODE_CLT};
        case BuildPlatform::IOS: return {toolchains::XCODE};
        default: return {toolchains::LINUX_CLANG};
    }
}

EngineToolchainBlock EngineLibrary::checkToolchain(BuildPlatform platform, const std::vector<toolchains::Probe>& probes, std::string& fallback) {
    fallback.clear();
    std::vector<toolchains::Probe> considered = probes;
    if (platform == BuildPlatform::MacOS) {
        if (std::any_of(probes.begin(), probes.end(), [](const toolchains::Probe& p) { return p.ok(); })) return {};
        // without either, the fix is the one that needs no Apple ID: Install Command Line Tools
        std::vector<toolchains::Probe> clt;
        for (const toolchains::Probe& p : probes)
            if (p.tool == toolchains::XCODE_CLT) clt.push_back(p);
        if (!clt.empty()) considered = clt;
    }
    for (const toolchains::Probe& p : considered) {
        // a pinned platform's own tool chosen in Preferences builds in the shared tree only (R8, R20)
        const bool exact = p.tool == toolchains::EMSDK || p.tool == toolchains::LINUX_CLANG || p.tool == toolchains::ANDROID_NDK;
        if (exact && p.ok() && !p.pinned) {
            fallback = (p.displayName.empty() ? p.tool : p.displayName) + (p.foundVersion.empty() ? "" : " " + p.foundVersion) +
                       " is your own (Preferences > External Tools), not the pinned one the prebuilt library links with";
            return {};
        }
    }
    const std::optional<toolchains::Block> found = toolchains::blockFor(considered);
    if (!found) return {};
    EngineToolchainBlock block;
    block.message = found->message;
    block.fixLabel = found->fixLabel;
    block.fixCommand = found->next;
    block.fix = found->fix;
    block.tools = found->tools;
    for (const toolchains::Probe& p : considered)
        if (!found->tools.empty() && p.tool == found->tools.front()) block.fixPath = p.path;
    return block;
}

EngineLibrarySelection EngineLibrary::select(const EngineLibraryRequest& request, const EngineLibraryEnvironment& environment) {
    EngineLibrarySelection selection;
    if (request.mode == EngineLibraryMode::Local) {
        selection.reasons.push_back("Compile Locally chosen (Build Settings > Engine Library)");
        return selection;
    }
    std::vector<std::string>& reasons = selection.reasons;
    // (a) where archives come from: this release's table, or a libs dir
    const bool releaseSource = environment.releaseEditor && !environment.hashes.empty();
    const bool haveSource = releaseSource || !environment.libsDir.empty();
    if (!haveSource)
        reasons.push_back(environment.releaseEditor
                              ? "editor " + environment.editorVersion + " lists no prebuilt engine libraries"
                              : "this development editor (" + environment.editorVersion + ") has no prebuilt engine libraries "
                                "(--engine-libs-dir or JASPER_ENGINE_LIBS_DIR names a folder of them)");
    // (b)
    if (request.projectBuildCmake) reasons.push_back("ProjectBuild.cmake (it can change how anything compiles)");
    // (c)
    if (request.buildType != "Release") reasons.push_back("build type " + request.buildType + " (prebuilt engine libraries are Release)");
    if (request.cxxStandard != 20)
        reasons.push_back("C++" + std::to_string(request.cxxStandard) + " (prebuilt engine libraries are C++20)");
    {
        std::istringstream words(request.extraCMakeArgs);
        std::string extra;
        for (std::string word; words >> word;)
            if (!(request.platform == BuildPlatform::Web && word == WEB_THREADS_ARGUMENT)) extra += (extra.empty() ? "" : " ") + word;
        if (!extra.empty()) reasons.push_back("extra CMake arguments (" + extra + ")");
    }
    // (d) the smallest variant holding every module (a development build has the full one only, R2)
    std::vector<const PlayerVariant*> covering;
    for (const PlayerVariant& variant : environment.variants) {
        if (request.development && !variant.suffix.empty()) continue;
        const bool holds = std::all_of(request.modules.begin(), request.modules.end(), [&](const std::string& m) {
            return std::find(variant.modules.begin(), variant.modules.end(), m) != variant.modules.end();
        });
        if (holds) covering.push_back(&variant);
    }
    // fewest modules first; of equals the later listed (variants.json goes from the largest), as S34 R6
    std::reverse(covering.begin(), covering.end());
    std::stable_sort(covering.begin(), covering.end(), [](const PlayerVariant* a, const PlayerVariant* b) { return a->modules.size() < b->modules.size(); });
    std::optional<EngineLibraryInfo> chosenInfo;
    if (covering.empty()) {
        std::vector<std::string> outside;
        for (const std::string& module : request.modules) {
            const bool anywhere = std::any_of(environment.variants.begin(), environment.variants.end(), [&](const PlayerVariant& v) {
                return (!request.development || v.suffix.empty()) && std::find(v.modules.begin(), v.modules.end(), module) != v.modules.end();
            });
            if (!anywhere) outside.push_back(module);
        }
        reasons.push_back("module" + std::string(outside.size() == 1 ? " " : "s ") + joinLibraryNames(outside.empty() ? request.modules : outside) +
                          ": no prebuilt engine library variant holds " + (outside.size() == 1 ? "it" : "them"));
    } else if (haveSource) {
        const std::string platformName = buildPlatformName(request.platform);
        for (const PlayerVariant* variant : covering) {
            const std::string id = PlayerRuntimes::runtimeId(platformName, request.arch, request.backend, request.development, variant->suffix);
            if (std::optional<EngineLibraryInfo> found = find(id, environment)) {
                selection.dir = found->dir;
                chosenInfo = std::move(found);
            } else if (const fs::path zip = archiveIn(environment.libsDir, id, environment); !zip.empty()) {
                selection.archive = zip;
            } else if (releaseSource && archiveSize(id, environment.hashes) > 0) {
                selection.downloadBytes = archiveSize(id, environment.hashes);
            } else {
                continue;
            }
            selection.id = id;
            selection.variant = variant->name;
            selection.modules = chosenInfo && !chosenInfo->modules.empty() ? chosenInfo->modules : variant->modules;
            break;
        }
        if (selection.id.empty()) {
            const std::string smallest =
                PlayerRuntimes::runtimeId(platformName, request.arch, request.backend, request.development, covering.front()->suffix);
            reasons.push_back("no prebuilt engine library " + smallest + " " +
                              (environment.libsDir.empty() ? "in editor " + environment.editorVersion + "'s release"
                                                           : "in " + environment.libsDir.string() + " for editor " + environment.editorVersion));
        }
    }
    // (e) the toolchain: blocks with its fix rather than compile the engine for minutes (D9)
    if (environment.probe) {
        toolchains::ProbeContext context;
        if (chosenInfo && !chosenInfo->toolchain.xcode.empty()) context.xcodeFloor = chosenInfo->toolchain.xcode;
        std::string fallback;
        const EngineToolchainBlock block = checkToolchain(request.platform, environment.probe(request.platform, context), fallback);
        if (!fallback.empty()) {
            reasons.push_back(fallback);
        } else if (block.blocked()) {
            if (request.mode == EngineLibraryMode::Prebuilt) {
                reasons.push_back(block.message);
            } else if (reasons.empty()) {
                selection.use = EngineLibraryUse::Blocked;
                selection.block = block;
                return selection;
            }
        }
    }
    selection.use = reasons.empty() ? EngineLibraryUse::Prebuilt : EngineLibraryUse::Local;
    return selection;
}

const std::vector<std::string>& EngineLibrary::refusalMarkers() {
    static const std::vector<std::string> markers = {"Engine library fingerprint (R7)", "JASPERENGINE_PREBUILT_ENGINE=",
                                                     "The engine library archive has no"};
    return markers;
}

bool EngineLibrary::isRefusal(const std::string& configureLine) {
    for (const std::string& marker : refusalMarkers())
        if (configureLine.find(marker) != std::string::npos) return true;
    return false;
}

std::string EngineLibrary::fingerprintMismatch(const std::vector<std::string>& configureLines) {
    for (size_t i = 0; i < configureLines.size(); i++) {
        size_t at = std::string::npos;
        for (const std::string& marker : refusalMarkers())
            if ((at = configureLines[i].find(marker)) != std::string::npos) break;
        if (at == std::string::npos) continue;
        // CMake wraps a message's paragraph over indented lines
        std::string text = configureLines[i].substr(at);
        for (size_t j = i + 1; j < configureLines.size(); j++) {
            const std::string& line = configureLines[j];
            const size_t first = line.find_first_not_of(" \t\r\n");
            if (first == std::string::npos || first == 0) break;
            text += " " + line.substr(first);
        }
        std::string collapsed;
        for (char c : text) {
            const bool space = c == ' ' || c == '\t' || c == '\r' || c == '\n';
            if (space && (collapsed.empty() || collapsed.back() == ' ')) continue;
            collapsed += space ? ' ' : c;
        }
        while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
        // where the inputs are written is for people reading the log
        const size_t where = collapsed.find(". This configure's");
        if (where != std::string::npos) collapsed.erase(where);
        static const std::string mismatch = "Engine library fingerprint (R7) mismatch: ";
        if (collapsed.compare(0, mismatch.size(), mismatch) == 0) return "fingerprint mismatch: " + collapsed.substr(mismatch.size());
        return "the engine library does not fit this build: " + collapsed;
    }
    return "";
}

std::string EngineLibrary::androidArch(const std::string& abi) {
    if (abi == "arm64-v8a") return "arm64";
    if (abi == "armeabi-v7a") return "armv7";
    if (abi == "x86_64") return "x64";
    return abi;
}

// ---------------------------------------------------------------- install and download (R3, R4)

EngineLibraryEnvironment EngineLibraryEnvironment::current(const fs::path& libsDir) {
    EngineLibraryEnvironment environment;
    environment.editorVersion = PlayerRuntimes::editorVersion();
    environment.releaseEditor = PlayerRuntimes::isReleaseEditor();
    environment.hashes = PlayerRuntimes::releaseHashes();
    environment.anyVersion = EngineLibrary::anyVersionAllowed(environment.releaseEditor);
    environment.variants = PlayerRuntimes::variants();
    environment.libsDir = libsDir;
    if (environment.libsDir.empty())
        if (const char* env = std::getenv("JASPER_ENGINE_LIBS_DIR"); env && *env) environment.libsDir = env;
    environment.installRoot = EngineLibrary::installRoot();
    environment.probe = &EngineLibrary::probeToolchain;
    return environment;
}

std::vector<toolchains::Probe> EngineLibrary::probeToolchain(BuildPlatform platform, const toolchains::ProbeContext& context) {
    std::vector<toolchains::Probe> probes;
    for (const std::string& tool : toolsFor(platform)) probes.push_back(toolchains::probe(tool, context));
    return probes;
}

fs::path EngineLibrary::installRoot(const fs::path& override) {
    if (!override.empty()) return override;
    return App::getUserCacheBaseDir() / "jasperengine" / "enginelibs" / PlayerRuntimes::editorVersion();
}

std::vector<EngineLibraryInfo> EngineLibrary::list(const fs::path& libsDir) {
    const EngineLibraryEnvironment environment = EngineLibraryEnvironment::current(libsDir);
    std::vector<EngineLibraryInfo> all;
    collectInstalled(environment.libsDir, all);
    collectInstalled(environment.installRoot, all);
    std::vector<EngineLibraryInfo> out;
    std::set<std::string> seen;
    for (EngineLibraryInfo& info : all)
        if (seen.insert(info.id).second) out.push_back(std::move(info));
    std::sort(out.begin(), out.end(), [](const EngineLibraryInfo& a, const EngineLibraryInfo& b) { return a.id < b.id; });
    return out;
}

std::optional<EngineLibraryInfo> EngineLibrary::find(const std::string& id, const EngineLibraryEnvironment& environment) {
    std::vector<EngineLibraryInfo> all;
    collectInstalled(environment.libsDir, all);
    collectInstalled(environment.installRoot, all);
    for (EngineLibraryInfo& info : all)
        if (info.id == id && (environment.anyVersion || info.engineVersion == environment.editorVersion)) return std::move(info);
    return std::nullopt;
}

bool EngineLibrary::install(const fs::path& archive, const fs::path& override, std::string& installedId, std::vector<std::string>& warnings,
                            std::string& error, const std::vector<PlayerArchiveHash>* hashes) {
    const std::vector<PlayerArchiveHash>& known = hashes ? *hashes : PlayerRuntimes::releaseHashes();
    ZipReader zip;
    if (!zip.open(archive, error)) return false;
    std::vector<uint8_t> infoBytes;
    if (!zip.read(INFO_FILE, infoBytes, error)) {
        error = archive.filename().string() + " is not an engine library archive: " + error;
        return false;
    }
    EngineLibraryInfo info;
    if (!EngineLibraryInfo::fromJson(std::string(infoBytes.begin(), infoBytes.end()), info, error)) return false;
    if (info.files.empty()) {
        error = archive.filename().string() + ": its " + INFO_FILE + " lists no files (a damaged archive)";
        return false;
    }
    if (!PlayerRuntimes::checkArchiveHash(archive, qualifiedId(info.id), "engine library", known, warnings, error)) return false;
    std::map<std::string, std::string> sha256s;
    for (const auto& [path, file] : info.files) sha256s[path] = file.sha256;
    if (!PlayerRuntimes::installExtracted(zip, installRoot(override), info.id, sha256s, false, error)) {
        error = "engine library " + error;
        return false;
    }
    installedId = info.id;
    return true;
}

bool EngineLibrary::remove(const std::string& id, const fs::path& override, std::string& error) {
    const fs::path target = installRoot(override) / id;
    std::error_code ec;
    if (!fs::is_directory(target, ec)) {
        error = "no installed engine library " + id + " in " + installRoot(override).string();
        return false;
    }
    fs::remove_all(target, ec);
    if (ec) {
        error = "cannot remove " + target.string() + ": " + ec.message();
        return false;
    }
    return true;
}

std::string EngineLibrary::downloadUrl(const std::string& id) {
    const std::string version = PlayerRuntimes::editorVersion();
    if (const char* mirror = std::getenv("JASPER_PLAYERS_URL"); mirror && *mirror) return std::string(mirror) + "/" + archiveName(id, version);
    return std::string(REPOSITORY_URL) + "/releases/download/" + version + "/" + archiveName(id, version);
}

uint64_t EngineLibrary::archiveSize(const std::string& id, const std::vector<PlayerArchiveHash>& hashes) {
    const std::string key = qualifiedId(id);
    for (const PlayerArchiveHash& hash : hashes)
        if (key == hash.id) return hash.size;
    return 0;
}

bool EngineLibrary::download(const std::string& id, const fs::path& override, const std::atomic<bool>* cancel, std::string& installedId,
                             std::vector<std::string>& warnings, std::string& error, std::atomic<uint64_t>* received) {
    if (!PlayerRuntimes::isReleaseEditor() && !std::getenv("JASPER_PLAYERS_URL")) {
        error = "a development editor (" + PlayerRuntimes::editorVersion() + ") downloads no engine libraries: it uses local ones "
                "(--engine-libs-dir or JASPER_ENGINE_LIBS_DIR, or players install <zip>)";
        return false;
    }
    const bool fetched = PlayerRuntimes::fetch(downloadUrl(id), cancel, received, [&](const fs::path& file, std::string& why) {
        if (cancel && cancel->load()) {
            why = "cancelled";
            return false;
        }
        return install(file, override, installedId, warnings, why);
    }, error);
    if (!fetched) return false;
    if (installedId != id) {
        error = "the archive of " + id + " holds engine library " + installedId;
        return false;
    }
    return true;
}
