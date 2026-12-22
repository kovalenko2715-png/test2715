// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PlayerRuntimes.h"
#include "PlayerRuntimeHashes.gen.h"

#include "App.h"
#include "ShippingTypes.h"
#include "EditorVersion.h"
#include "RepositoryUrl.h"
#include "htmlui/HttpClient.h"
#include "io/AtomicFile.h"
#include "serialization/CookedScene.h"
#include "util/FileUtils.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include "json.hpp"

#include <algorithm>
#include <chrono>

#include <thread>

#include <cstdlib>
#include <fstream>
#include <regex>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

    bool renameRetry(const fs::path& from, const fs::path& to) {
        std::error_code error;
        return io::renameWithRetry(from, to, error);
    }

    std::string majorOf(const std::string& version) {
        return version.substr(0, version.find('.'));
    }

    uint64_t directorySize(const fs::path& dir) {
        uint64_t total = 0;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) total += it->file_size(ec);
        return total;
    }

}

bool PlayerInfo::fromJson(const std::string& text, PlayerInfo& out, std::string& error) {
    const json in = json::parse(text, nullptr, false);
    if (in.is_discarded() || !in.is_object()) {
        error = "player-info.json is not valid JSON";
        return false;
    }
    try {
        const int schema = in.value("schemaVersion", 0);
        if (schema < 1 || schema > SCHEMA_VERSION) {
            error = "player-info.json is schema " + std::to_string(schema) + ", this editor reads " + std::to_string(SCHEMA_VERSION) +
                    " (use the editor of the player's version)";
            return false;
        }
        PlayerInfo info;
        info.id = in.at("id").get<std::string>();
        info.platform = in.value("platform", "");
        info.arch = in.value("arch", "");
        info.backend = in.value("backend", "");
        info.flavour = in.value("flavour", "");
        info.engineVersion = in.value("engineVersion", "");
        info.gitSha = in.value("gitSha", "");
        info.contentFormatVersion = in.value("contentFormatVersion", "");
        info.modelCookFormats = in.value("modelCookFormats", std::vector<int>{});
        info.capacities = in.value("capacities", std::map<std::string, unsigned int>{});
        info.features = in.value("features", std::vector<std::string>{});
        info.variant = in.value("variant", std::string("full"));
        info.notices = in.value("notices", std::vector<std::string>{});
        info.executables = in.value("executables", std::map<std::string, std::string>{});
        info.executable = in.value("executable", "");
        out = std::move(info);
        return true;
    } catch (const json::exception& e) {
        error = std::string("player-info.json: ") + e.what();
        return false;
    }
}

std::string PlayerInfo::toJson() const {
    json out;
    out["schemaVersion"] = SCHEMA_VERSION;
    out["id"] = id;
    out["platform"] = platform;
    out["arch"] = arch;
    out["backend"] = backend;
    out["flavour"] = flavour;
    out["engineVersion"] = engineVersion;
    out["gitSha"] = gitSha;
    out["contentFormatVersion"] = contentFormatVersion;
    out["modelCookFormats"] = modelCookFormats;
    if (!capacities.empty()) out["capacities"] = capacities;
    out["features"] = features;
    out["variant"] = variant;
    out["notices"] = notices;
    out["executables"] = executables;
    out["executable"] = executable;
    return out.dump(2) + "\n";
}

bool PlayerInfo::load(const fs::path& dir, PlayerInfo& out, std::string& error) {
    std::ifstream in(dir / "player-info.json", std::ios::binary);
    if (!in) {
        error = "no player-info.json in " + dir.string();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!fromJson(text, out, error)) return false;
    out.dir = dir;
    out.sizeBytes = directorySize(dir);
    for (const auto& [binary, sha] : out.executables) {
        std::error_code ec;
        const uint64_t size = fs::file_size(dir / binary, ec);
        if (!ec) out.shippedBytes += size;
    }
    return true;
}

bool PlayerInfo::hasModules(const std::vector<std::string>& modules) const {
    for (const std::string& module : modules)
        if (std::find(features.begin(), features.end(), module) == features.end()) return false;
    return true;
}

std::string PlayerRuntimes::runtimeId(const std::string& platform, const std::string& arch, const std::string& backend, bool development,
                                      const std::string& variantSuffix) {
    return platform + "-" + arch + "-" + backend + "-" + (development ? "development" : "release") +
           (variantSuffix.empty() ? std::string() : "-" + variantSuffix);
}

const std::vector<PlayerVariant>& PlayerRuntimes::variants() {
    static const std::vector<PlayerVariant> list = []() {
        std::vector<PlayerVariant> out;
        std::ifstream in(FileUtils::getEngineDir() / "player" / "variants.json", std::ios::binary);
        const json parsed = json::parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), nullptr, false);
        if (parsed.is_object() && parsed.contains("variants") && parsed["variants"].is_array()) {
            for (const json& variant : parsed["variants"]) {
                if (!variant.is_object()) continue;
                out.push_back({variant.value("name", std::string()), variant.value("suffix", std::string()),
                               variant.value("modules", std::vector<std::string>{})});
            }
        }
        std::stable_partition(out.begin(), out.end(), [](const PlayerVariant& v) { return v.suffix.empty(); });
        if (out.empty() || !out.front().suffix.empty())
            out.insert(out.begin(), PlayerVariant{"full", "", {"htmlui", "video", "runtimeshaders", "physics3d", "physics2d", "navigation", "soundlayer", "noise", "voxel", "terrainworld", "terrainedit", "titleart", "dialogue", "inputscripts", "vfx", "bundles"}});
        return out;
    }();
    return list;
}

const PlayerVariant& PlayerRuntimes::variantFor(const std::vector<std::string>& modules) {
    const PlayerVariant* best = &variants().front();
    for (const PlayerVariant& variant : variants()) {
        const bool holds = std::all_of(modules.begin(), modules.end(), [&](const std::string& m) {
            return std::find(variant.modules.begin(), variant.modules.end(), m) != variant.modules.end();
        });
        // (a tie goes to the later one: variants.json lists them from the largest to the smallest)
        if (holds && variant.modules.size() <= best->modules.size()) best = &variant;
    }
    return *best;
}

std::vector<PlayerInfo> PlayerRuntimes::findVariants(const std::string& baseId, const fs::path& override, bool allowMismatch,
                                                     const std::string& content, bool buildProfile) {
    std::vector<PlayerInfo> out;
    for (const PlayerVariant& variant : variants()) {
        std::string error;
        std::optional<PlayerInfo> found = find(variant.suffix.empty() ? baseId : baseId + "-" + variant.suffix, override, allowMismatch, error, content, buildProfile);
        if (found) out.push_back(std::move(*found));
    }
    return out;
}

const PlayerInfo* PlayerRuntimes::smallestWith(const std::vector<PlayerInfo>& candidates, const std::vector<std::string>& modules) {
    const PlayerInfo* best = nullptr;
    for (const PlayerInfo& candidate : candidates) {
        if (!candidate.hasModules(modules)) continue;
        if (!best || candidate.shippedBytes < best->shippedBytes ||
            (candidate.shippedBytes == best->shippedBytes && candidate.features.size() < best->features.size()))
            best = &candidate;
    }
    return best;
}

std::string PlayerRuntimes::editorVersion() {
    return JASPERENGINE_EDITOR_VERSION;
}

bool PlayerRuntimes::isReleaseEditor() {
    return isReleaseVersion(editorVersion());
}

bool PlayerRuntimes::isReleaseVersion(const std::string& version) {
    // a stable v<major>.<minor>.<patch>, or a nightly (nightly-YYYYMMDD, .github/workflows/nightly.yml):
    // each a GitHub release of that tag, with its players and their hashes
    static const std::regex release(R"(^(v[0-9]+\.[0-9]+\.[0-9]+|nightly-[0-9]{8})$)");
    return std::regex_match(version, release);
}

std::vector<fs::path> PlayerRuntimes::searchDirs(const fs::path& override) {
    std::vector<fs::path> dirs;
    if (!override.empty()) dirs.push_back(override);
    if (const char* env = std::getenv("JASPER_PLAYERS_DIR"); env && *env) dirs.push_back(env);
    // the editor install's own (bin/../players, or players/ next to a portable editor)
    const fs::path exe = FileUtils::getExecutableDir();
    dirs.push_back(exe.parent_path() / "players");
    dirs.push_back(exe / "players");
    dirs.push_back(installRoot());
    return dirs;
}

fs::path PlayerRuntimes::installRoot(const fs::path& override) {
    if (!override.empty()) return override;
    return App::getUserCacheBaseDir() / "jasperengine" / "players" / editorVersion();
}

std::vector<PlayerInfo> PlayerRuntimes::list(const fs::path& override) {
    std::vector<PlayerInfo> out;
    std::set<std::string> seen;
    for (const fs::path& dir : searchDirs(override)) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_directory(ec)) continue;
            PlayerInfo info;
            std::string error;
            if (!PlayerInfo::load(entry.path(), info, error)) continue;
            if (seen.insert(info.id).second) out.push_back(std::move(info));
        }
    }
    std::sort(out.begin(), out.end(), [](const PlayerInfo& a, const PlayerInfo& b) { return a.id < b.id; });
    return out;
}

std::string PlayerRuntimes::missingFromDir(const fs::path& dir, const std::string& name, const std::string& id) {
    std::vector<std::string> direct;
    std::vector<fs::path> deeper;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_directory(ec)) continue;
        PlayerInfo info;
        std::string why;
        if (PlayerInfo::load(entry.path(), info, why)) {
            if (info.id == id) return std::string();
            direct.push_back(info.id);
            continue;
        }
        // a level deeper is what the cache holds (<version>/<id>), which a players directory is not
        if (PlayerInfo::load(entry.path() / id, info, why) && info.id == id) deeper.push_back(entry.path());
    }
    std::sort(direct.begin(), direct.end());
    std::string found;
    for (size_t i = 0; i < direct.size() && i < 8; i++) found += (i ? ", " : "") + direct[i];
    if (direct.size() > 8) found += ", +" + std::to_string(direct.size() - 8) + " more";
    std::string out = "the players directory " + dir.string() + " (" + name + ") has no player runtime " + id + " (one is " +
                      (dir / id / "player-info.json").string() + "); found there: " +
                      (fs::is_directory(dir, ec) ? (found.empty() ? "no runtime" : found) : "nothing, it is not a directory");
    for (const fs::path& sub : deeper) out += "; " + (sub / id).string() + " is one a level deeper: pass " + sub.string() + " as " + name;
    return out;
}

std::string PlayerRuntimes::outsideEnvDir(const PlayerInfo& used) {
    const char* env = std::getenv("JASPER_PLAYERS_DIR");
    if (!env || !*env) return std::string();
    const std::string missing = missingFromDir(env, "JASPER_PLAYERS_DIR", used.id);
    return missing.empty() ? missing : missing + ": the build uses " + used.dir.string();
}

std::optional<PlayerInfo> PlayerRuntimes::find(const std::string& id, const fs::path& override, bool allowMismatch, std::string& error,
                                               const std::string& content, bool buildProfile) {
    // a directory the command names is the only place looked in: a runtime of the same id from
    // elsewhere would be built with while the user believes theirs was (#1053)
    if (!override.empty()) {
        error = missingFromDir(override, "--players-dir", id);
        if (!error.empty()) {
            error += isReleaseEditor() ? " (`jasperengine-editor players download " + id + " --players-dir " + override.string() + "`)"
                                       : " (" + localRuntimeHint(id, buildPlatformName(hostBuildPlatform())) + ")";
            return std::nullopt;
        }
    }
    const std::string writes = content.empty() ? jasperengine::cook::buildContentFormatVersion(false) : content;
    // what a runtime must read to apply a Build Profile (its game.json): BUILD_PROFILE_MINOR, also
    // once the cooked layout's minor is past it (S95's 1.12/1.13), where `writes` cannot tell
    const std::string profileContent =
        std::to_string(jasperengine::cook::FORMAT_MAJOR) + "." + std::to_string(jasperengine::cook::BUILD_PROFILE_MINOR);
    const std::string prefabGuidContent =
        std::to_string(jasperengine::cook::FORMAT_MAJOR) + "." + std::to_string(jasperengine::cook::PREFAB_GUID_MINOR);
    // content past the cooked files' layout is game.json's (a Build Profile): a runtime that does
    // not read it would run the build as another one, so not even --allow-player-mismatch takes it
    const bool needsGameConfig = !jasperengine::cook::readsContentFormat(jasperengine::cook::buildContentFormatVersion(false), writes);
    std::vector<std::string> rejected;
    for (const PlayerInfo& info : list(override)) {
        if (info.id != id) continue;
        if (!allowMismatch && info.engineVersion != editorVersion()) {
            rejected.push_back(info.dir.string() + " is for editor " + info.engineVersion);
            continue;
        }
        // another major never reads; an older minor would skip what this build's content adds
        if (majorOf(info.contentFormatVersion) != majorOf(writes)) {
            rejected.push_back(info.dir.string() + " reads content format " + info.contentFormatVersion);
            continue;
        }
        if (!jasperengine::cook::readsContentFormat(info.contentFormatVersion, writes)) {
            if (needsGameConfig || (buildProfile && !jasperengine::cook::readsContentFormat(info.contentFormatVersion, profileContent))) {
                rejected.push_back(info.dir.string() + " reads content format " + info.contentFormatVersion + ", older than the " + writes +
                                   " a Build Profile's build needs (its game.json's profile and defines): update the player runtime");
                continue;
            }
            // nor does one from before prefabs by GUID: it reads no build of this editor at all
            if (!jasperengine::cook::readsContentFormat(info.contentFormatVersion, prefabGuidContent)) {
                rejected.push_back(info.dir.string() + " reads content format " + info.contentFormatVersion + ", older than the " +
                                   prefabGuidContent + " every build needs (prefabs by GUID): update the player runtime");
                continue;
            }
            if (!allowMismatch) {
                rejected.push_back(info.dir.string() + " reads content format " + info.contentFormatVersion + ", older than the " + writes +
                                   " this editor writes: update the player runtime");
                continue;
            }
        }
        return info;
    }
    error = "no player runtime " + id + " for editor " + editorVersion();
    for (const std::string& why : rejected) error += "; " + why;
    error += isReleaseEditor() ? " (Build Settings > Download, or `jasperengine-editor players download " + id + "`)"
                               : " (" + localRuntimeHint(id, buildPlatformName(hostBuildPlatform())) + ")";
    return std::nullopt;
}

namespace {

    // "<platform>-<arch>-<backend>-<flavour>[-<suffix>]" split at its dashes
    std::vector<std::string> runtimeIdParts(const std::string& id) {
        std::vector<std::string> parts;
        size_t start = 0;
        while (start <= id.size()) {
            const size_t dash = std::min(id.find('-', start), id.size());
            parts.push_back(id.substr(start, dash - start));
            start = dash + 1;
        }
        return parts;
    }

}

bool PlayerRuntimes::hostBuildsRuntime(const std::string& id, const std::string& host) {
    const std::string platform = runtimeIdParts(id).front();
    if (platform == "ios" || platform == "macos") return host == "macos";
    if (platform == "windows") return host == "windows";
    return true;
}

std::string PlayerRuntimes::localRuntimeHint(const std::string& id, const std::string& host) {
    const std::vector<std::string> parts = runtimeIdParts(id);
    const std::string& platform = parts[0];
    const std::string backend = parts.size() > 2 ? parts[2] : std::string();
    const std::string flavour = parts.size() > 3 && parts[3] == "development" ? "development" : "release";
    // the scripts of the release workflow (tools/ci/players-apple.sh, players-windows.sh); their
    // runtimes are locked to the commit they are built from, as this editor is
    std::string script, where, label, sourcePlatform, sourceBuild;
    if (platform == "ios") {
        script = "tools/ci/players-apple.sh ios " + flavour;
        where = "a Mac with Xcode";
        label = "iOS";
        sourcePlatform = "ios";
        sourceBuild = "./jasperengine.py --platform ios-xcode builds on a Mac";
    } else if (platform == "macos") {
        script = "tools/ci/players-apple.sh macos-" + (backend.empty() ? std::string("metal") : backend) + " " + flavour;
        where = "a Mac with Xcode and Ninja";
        label = "macOS";
        sourcePlatform = "macos";
        sourceBuild = "./jasperengine.py --platform macos builds on a Mac";
    } else if (platform == "windows") {
        script = "tools/ci/players-windows.sh " + (backend.empty() ? std::string("d3d11") : backend) + " " + flavour;
        where = "Windows with Visual Studio (Git Bash in an x64 developer prompt)";
        label = "Windows";
        sourcePlatform = "windows";
        sourceBuild = "./jasperengine.py --platform windows builds on Windows";
    } else {
        return "a development editor uses local players: tools/build.sh players, then --players-dir or JASPER_PLAYERS_DIR";
    }
    if (hostBuildsRuntime(id, host))
        return "a development editor uses local players: " + script + " builds this one, then --players-dir or JASPER_PLAYERS_DIR";
    return "a development editor uses local players, and " + label + " player runtimes are built on " + where + ": " + script +
           " there, from this editor's commit, then --players-dir or JASPER_PLAYERS_DIR at its build/players (a released editor "
           "downloads them). On this computer, Export source (`jasperengine-editor export --platform " + sourcePlatform +
           "`) writes the project that " + sourceBuild;
}

const std::vector<PlayerArchiveHash>& PlayerRuntimes::releaseHashes() {
    static const std::vector<PlayerArchiveHash> hashes = {JASPERENGINE_PLAYER_RUNTIME_HASHES};
    return hashes;
}

bool PlayerRuntimes::checkArchiveHash(const fs::path& archive, const std::string& tableId, const std::string& what,
                                      const std::vector<PlayerArchiveHash>& known, std::vector<std::string>& warnings, std::string& error) {
    if (known.empty()) {
        warnings.push_back("this development editor has no release hashes: " + archive.filename().string() +
                           " is checked against its own " + what + " hashes only");
        return true;
    }
    std::string archiveHash;
    if (!sha256File(archive, archiveHash, &error)) return false;
    const PlayerArchiveHash* expected = nullptr;
    for (const PlayerArchiveHash& hash : known)
        if (tableId == hash.id) expected = &hash;
    if (!expected) {
        error = what + " " + tableId + " is not one of editor " + editorVersion() + "'s archives";
        return false;
    }
    if (archiveHash != expected->sha256) {
        error = archive.filename().string() + " is not the release's archive of " + tableId + " (SHA-256 " + archiveHash +
                ", expected " + expected->sha256 + "): download it again";
        return false;
    }
    return true;
}

bool PlayerRuntimes::installExtracted(ZipReader& zip, const fs::path& root, const std::string& id,
                                      const std::map<std::string, std::string>& sha256s, bool executables, std::string& error) {
    const fs::path target = root / id;
    std::error_code ec;
    fs::create_directories(root, ec);
    const fs::path temp = root / (".installing-" + id + "-" + std::to_string(io::currentProcessId()));
    fs::remove_all(temp, ec);
    auto cleanup = [&]() { fs::remove_all(temp, ec); };
    if (!zip.extractAll(temp, error)) {
        cleanup();
        return false;
    }
    for (const auto& [relative, sha] : sha256s) {
        std::string hex;
        std::string why;
        if (!sha256File(temp / editor::FileUtils::pathFromUtf8(relative), hex, &why)) {
            cleanup();
            error = id + ": " + why;
            return false;
        }
        if (hex != sha) {
            cleanup();
            error = id + ": " + relative + " does not match its recorded SHA-256 (a damaged archive)";
            return false;
        }
        if (executables)
            fs::permissions(temp / editor::FileUtils::pathFromUtf8(relative), fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                            fs::perm_options::add, ec);
    }
    // the old one aside first, so the swap never leaves none
    const fs::path previous = root / (".previous-" + id + "-" + std::to_string(io::currentProcessId()));
    if (fs::exists(target, ec) && !renameRetry(target, previous)) {
        cleanup();
        error = "cannot replace " + target.string();
        return false;
    }
    if (!renameRetry(temp, target)) {
        if (fs::exists(previous, ec)) renameRetry(previous, target);
        cleanup();
        error = "cannot install into " + target.string();
        return false;
    }
    fs::remove_all(previous, ec);
    return true;
}

bool PlayerRuntimes::install(const fs::path& archive, const fs::path& override, std::string& installedId, std::vector<std::string>& warnings,
                             std::string& error, const std::vector<PlayerArchiveHash>* hashes) {
    const std::vector<PlayerArchiveHash>& known = hashes ? *hashes : releaseHashes();
    ZipReader zip;
    if (!zip.open(archive, error)) return false;
    std::vector<uint8_t> infoBytes;
    if (!zip.read("player-info.json", infoBytes, error)) {
        error = archive.filename().string() + " is not a player runtime archive: " + error;
        return false;
    }
    PlayerInfo info;
    if (!PlayerInfo::fromJson(std::string(infoBytes.begin(), infoBytes.end()), info, error)) return false;
    if (!checkArchiveHash(archive, info.id, "player", known, warnings, error)) return false;
    if (!installExtracted(zip, installRoot(override), info.id, info.executables, true, error)) {
        error = "player " + error;
        return false;
    }
    installedId = info.id;
    return true;
}

bool PlayerRuntimes::remove(const std::string& id, const fs::path& override, std::string& error) {
    const fs::path target = installRoot(override) / id;
    std::error_code ec;
    if (!fs::is_directory(target, ec)) {
        error = "no installed player " + id + " in " + installRoot(override).string() +
                " (players next to the editor are part of its install and stay)";
        return false;
    }
    fs::remove_all(target, ec);
    if (ec) {
        error = "cannot remove " + target.string() + ": " + ec.message();
        return false;
    }
    return true;
}

std::string PlayerRuntimes::downloadUrl(const std::string& id) {
    const std::string version = editorVersion();
    if (const char* mirror = std::getenv("JASPER_PLAYERS_URL"); mirror && *mirror)
        return std::string(mirror) + "/jasperengine-player-" + id + "-" + version + ".zip";
    return releaseUrl(id, version);
}

std::string PlayerRuntimes::releaseUrl(const std::string& id, const std::string& version) {
    return std::string(REPOSITORY_URL) + "/releases/download/" + version + "/jasperengine-player-" + id + "-" + version + ".zip";
}

uint64_t PlayerRuntimes::archiveSize(const std::string& id) {
    for (const PlayerArchiveHash& hash : releaseHashes())
        if (id == hash.id) return hash.size;
    return 0;
}

bool PlayerRuntimes::fetch(const std::string& url, const std::atomic<bool>* cancel, std::atomic<uint64_t>* received,
                           const std::function<bool(const fs::path& file, std::string& error)>& use, std::string& error) {
    if (cancel && cancel->load()) {
        error = "cancelled";
        return false;
    }
    htmlui::HttpClient client;
    client.setTimeoutSeconds(1800);
    client.setMaxFileSize(4ll * 1024 * 1024 * 1024);
    // the transfer is watched from a thread of its own: its progress, and a cancel that stops curl
    std::atomic<bool> done{false};
    std::thread watcher([&]() {
        while (!done.load()) {
            if (received) received->store(client.receivedBytes());
            if (cancel && cancel->load()) {
                client.cancel();
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    const htmlui::HttpResponse response = client.get(url);
    done.store(true);
    watcher.join();
    if (cancel && cancel->load()) {
        error = "cancelled";
        return false;
    }
    if (!response.ok()) {
        error = "download of " + url + " failed: " + response.error;
        return false;
    }
    // (the body file goes with the client)
    return use(response.bodyFile, error);
}

bool PlayerRuntimes::download(const std::string& id, const fs::path& override, const std::atomic<bool>* cancel, std::string& installedId,
                              std::vector<std::string>& warnings, std::string& error, std::atomic<uint64_t>* received) {
    if (!isReleaseEditor() && !std::getenv("JASPER_PLAYERS_URL")) {
        error = "a development editor (" + editorVersion() + ") downloads no players: it trusts only local ones (tools/build.sh players, "
                "--players-dir or JASPER_PLAYERS_DIR, or players install <zip>)";
        return false;
    }
    const bool fetched = fetch(downloadUrl(id), cancel, received, [&](const fs::path& file, std::string& why) {
        if (cancel && cancel->load()) {
            why = "cancelled";
            return false;
        }
        return install(file, override, installedId, warnings, why);
    }, error);
    if (!fetched) return false;
    if (installedId != id) {
        error = "the archive of " + id + " holds player " + installedId;
        return false;
    }
    return true;
}
