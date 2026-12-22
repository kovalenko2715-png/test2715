// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "UpdateCheck.h"

#include "AppSettings.h"
#include "EditorVersion.h"
#include "htmlui/HttpClient.h"
#include "io/AtomicFile.h"
#include "jobs/JobSystem.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

namespace jasperengine::editor::updates {

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

    // the state file's read-modify-writes of this process (a check and a Dismiss)
    std::mutex stateMutex;

    std::string lower(std::string_view text) {
        std::string out(text);
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }

    bool contains(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

    bool endsWith(const std::string& text, std::string_view suffix) {
        return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    // An editor download (website/src/lib/releases.ts classifyAsset): JasperEngine-<tag>-<os>-<arch>
    // .zip/.dmg/.AppImage, not the export runtimes, symbols or delta files riding along
    bool isEditorAsset(const Json& asset) {
        if (!asset.is_object() || !asset.value("name", Json()).is_string() || !asset.value("browser_download_url", Json()).is_string()) return false;
        // an asset still uploading ("open") would 404
        if (asset.contains("state") && asset["state"] != "uploaded") return false;
        const std::string name = lower(asset["name"].get<std::string>());
        if (name.rfind("jasperengine-", 0) != 0 && name.rfind("jasperengine_", 0) != 0) return false;
        for (const char* decoy : {"enginelib", "player", "symbols", ".zsync", ".sha256", ".sig", ".asc"}) {
            if (contains(name, decoy)) return false;
        }
        if (!endsWith(name, ".zip") && !endsWith(name, ".dmg") && !endsWith(name, ".appimage")) return false;
        for (const char* os : {"windows", "win64", "win", "macos", "mac", "osx", "darwin", "linux"}) {
            for (char before : {'-', '_', '.'}) {
                for (char after : {'-', '_', '.'}) {
                    if (contains(name, std::string(1, before) + os + after)) return true;
                }
            }
        }
        return false;
    }

    bool readFile(const fs::path& file, std::string& out) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return false;
        std::ostringstream text;
        text << in.rdbuf();
        out = text.str();
        return !in.bad();
    }

    bool envFlag(const char* name) {
        const char* value = std::getenv(name);
        if (!value || !*value) return false;
        const std::string text = lower(value);
        return text != "0" && text != "false";
    }

    int64_t unixNow() {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    int64_t steadyNow() {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // how often the editor runs a check job: the job reads the state file and asks the network
    // only when the last request is 24 h old, so an editor left open for days still learns
    constexpr int64_t JOB_INTERVAL_SECONDS = 60 * 60;

}

int nightlyDate(std::string_view version) {
    static constexpr std::string_view prefix = "nightly-";
    if (version.size() != prefix.size() + 8 || version.substr(0, prefix.size()) != prefix) return 0;
    int date = 0;
    for (char c : version.substr(prefix.size())) {
        if (c < '0' || c > '9') return 0;
        date = date * 10 + (c - '0');
    }
    return date;
}

std::optional<Nightly> selectNightly(std::string_view releasesJson) {
    const Json releases = Json::parse(releasesJson.begin(), releasesJson.end(), nullptr, false);
    if (!releases.is_array()) return std::nullopt;
    std::optional<Nightly> best;
    int bestDate = 0;
    std::string bestPublished;
    for (const Json& release : releases) {
        if (!release.is_object() || release.value("draft", Json()) == true || release.value("prerelease", Json()) != true) continue;
        const Json tag = release.value("tag_name", Json());
        const int date = tag.is_string() ? nightlyDate(tag.get<std::string>()) : 0;
        if (date == 0) continue;
        const Json assets = release.value("assets", Json());
        if (!assets.is_array() || std::none_of(assets.begin(), assets.end(), isEditorAsset)) continue;
        const Json published = release.value("published_at", Json());
        const std::string publishedAt = published.is_string() ? published.get<std::string>() : std::string();
        // by the tag's date, then the later publication (a nightly published again)
        if (best && (date < bestDate || (date == bestDate && publishedAt <= bestPublished))) continue;
        const Json page = release.value("html_url", Json());
        best = Nightly{tag.get<std::string>(), page.is_string() ? page.get<std::string>()
                                                                : std::string("https://github.com/Arakuma-Studio/JasperEngine/releases/tag/") + tag.get<std::string>()};
        bestDate = date;
        bestPublished = publishedAt;
    }
    return best;
}

fs::path stateFile() {
    return AppSettings::getUserConfigDirectory() / "update_check.json";
}

State readState(const fs::path& file) {
    State state;
    std::string text;
    if (!readFile(file, text)) return state;
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object()) return state;
    if (json.value("checked_at", Json()).is_number_integer()) state.checkedAt = json["checked_at"].get<int64_t>();
    auto textOf = [&json](const char* key) {
        const Json value = json.value(key, Json());
        return value.is_string() ? value.get<std::string>() : std::string();
    };
    state.latest = textOf("latest");
    state.pageUrl = textOf("release_url");
    state.dismissed = textOf("dismissed");
    return state;
}

bool writeState(const fs::path& file, const State& state) {
    const Json json = {{"checked_at", state.checkedAt}, {"latest", state.latest}, {"release_url", state.pageUrl}, {"dismissed", state.dismissed}};
    io::AtomicWriteOptions options;
    options.durability = io::Durability::Cache;
    return io::writeFileAtomic(file, json.dump(2) + "\n", options).ok();
}

State refresh(const fs::path& file, int64_t now, const Fetch& fetch) {
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        State state = readState(file);
        const bool due = now - state.checkedAt >= CHECK_INTERVAL_SECONDS || state.checkedAt > now;
        if (!due) return state;
        state.checkedAt = now;
        // unwritable: no request either, or every start would make one
        if (!writeState(file, state)) return state;
    }
    const std::optional<std::string> answer = fetch();
    const std::optional<Nightly> nightly = answer ? selectNightly(*answer) : std::nullopt;
    std::lock_guard<std::mutex> lock(stateMutex);
    // what a Dismiss wrote meanwhile stays
    State state = readState(file);
    if (nightly) {
        state.latest = nightly->tag;
        state.pageUrl = nightly->pageUrl;
        writeState(file, state);
    }
    return state;
}

std::optional<Notice> noticeFor(const std::string& current, const State& state) {
    const int have = nightlyDate(current);
    if (have == 0 || nightlyDate(state.latest) <= have || state.latest == state.dismissed) return std::nullopt;
    return Notice{current, state.latest, state.pageUrl};
}

Gate currentGate() {
    Gate gate;
    const char* version = std::getenv("JASPER_UPDATE_CHECK_VERSION");
    gate.version = version && *version ? version : JASPERENGINE_EDITOR_VERSION;
    gate.optedOut = envFlag("JASPER_NO_UPDATE_CHECK");
    gate.ci = envFlag("CI");
    const char* response = std::getenv("JASPER_UPDATE_CHECK_RESPONSE");
    gate.responseFile = response ? response : "";
    gate.preference = AppSettings::getCheckForUpdates();
    gate.offline = AppSettings::isNetworkOffline();
    return gate;
}

std::string_view disabledReason(const Gate& gate) {
    if (gate.optedOut) return "JASPER_NO_UPDATE_CHECK is set";
    if (nightlyDate(gate.version) == 0) return "not a published nightly";
    if (!gate.preference) return "Check for Updates is off";
    if (gate.offline) return "the editor is offline";
    // a recorded answer makes no request
    if (gate.ci && gate.responseFile.empty()) return "CI is set";
    return {};
}

// ------------------------------------------------------------------ Checker

struct Checker::Inbox {
    jobs::Task<State> task;
};

Checker& Checker::get() {
    // never destroyed: its task handle must not outlive the job system at exit
    static Checker& checker = *new Checker();
    return checker;
}

void Checker::update() {
    // the environment is the process's: read once; the preferences may change any frame
    if (!inbox) {
        inbox = std::make_shared<Inbox>();
        gate = currentGate();
    }
    gate.preference = AppSettings::getCheckForUpdates();
    gate.offline = AppSettings::isNetworkOffline();
    enabled = disabledReason(gate).empty();
    if (!enabled) return;
    if (running) {
        if (!inbox->task.isReady()) return;
        running = false;
        if (inbox->task.status() != jobs::TaskStatus::Completed) return;
        const std::string dismissed = state.dismissed;
        state = inbox->task.get();
        // a Dismiss made while the job ran
        if (nightlyDate(dismissed) > nightlyDate(state.dismissed)) state.dismissed = dismissed;
        return;
    }
    const int64_t now = steadyNow();
    if (nextRun != 0 && now < nextRun) return;
    nextRun = now + JOB_INTERVAL_SECONDS;
    const std::string responseFile = gate.responseFile;
    inbox->task = jobs::system().netChannel().submit([responseFile]() {
        Fetch fetch = [responseFile]() -> std::optional<std::string> {
            std::string body;
            if (!responseFile.empty()) {
                if (!readFile(fs::path(responseFile), body)) return std::nullopt;
                return body;
            }
            if (htmlui::HttpClient::mirrorDirectory().empty() && !htmlui::HttpClient::available()) return std::nullopt;
            htmlui::HttpClient client;
            client.setTimeoutSeconds(REQUEST_TIMEOUT_SECONDS);
            const htmlui::HttpResponse response = client.get(RELEASES_API);
            if (!response.ok() || !htmlui::HttpClient::readBody(response, body)) return std::nullopt;
            return body;
        };
        return refresh(stateFile(), unixNow(), fetch);
    }, {jobs::Lane::Normal, jobs::GateClass::Default, "update-check"});
    running = true;
}

std::optional<Notice> Checker::notice() const {
    if (!enabled) return std::nullopt;
    return noticeFor(gate.version, state);
}

void Checker::dismiss() {
    const std::optional<Notice> shown = notice();
    if (!shown) return;
    state.dismissed = shown->latest;
    jobs::system().ioWriteChannel().submit([dismissed = shown->latest]() {
        std::lock_guard<std::mutex> lock(stateMutex);
        const fs::path file = stateFile();
        State onDisk = readState(file);
        onDisk.dismissed = dismissed;
        writeState(file, onDisk);
    }, {jobs::Lane::Normal, jobs::GateClass::Default, "update-dismiss"});
}

}
