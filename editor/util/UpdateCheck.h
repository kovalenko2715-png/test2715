// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// "A newer nightly is available": a published nightly editor asks GitHub's releases API, at most
// once every 24 h, for the newest nightly (the website's download button's rule,
// website/src/lib/releases.ts) and says so under the menu bar and in MCP editor_status.
//
// A published nightly is an editor stamped nightly-YYYYMMDD: build-release.yml alone stamps that
// (JASPERENGINE_VERSION=<tag>, tools/build.sh -DJASPERENGINE_EDITOR_VERSION). A developer's build
// and CI's test builds carry git describe's version and never check. The request is a plain GET
// with curl's generic User-Agent (htmlui::HttpClient), nothing else is sent; any failure is
// silent and waits for the next 24 h. Exported games never check (the editor's code only).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace jasperengine::editor::updates {

    inline constexpr char RELEASES_API[] = "https://api.github.com/repos/Arakuma-Studio/JasperEngine/releases?per_page=10";
    inline constexpr char DOWNLOAD_PAGE[] = "https://jaspergameengine.com/download/";
    inline constexpr int64_t CHECK_INTERVAL_SECONDS = 24 * 60 * 60;
    inline constexpr int REQUEST_TIMEOUT_SECONDS = 10;

    // YYYYMMDD of a nightly-YYYYMMDD tag, 0 for any other version (v1.2.3, git describe's)
    int nightlyDate(std::string_view version);

    struct Nightly {
        std::string tag;
        std::string pageUrl;   // the release's page: its notes and files
    };

    // The newest non-draft pre-release tagged nightly-YYYYMMDD that carries an editor build, of a
    // GET /releases answer; none for anything else
    std::optional<Nightly> selectNightly(std::string_view releasesJson);

    // update_check.json in the user's editor config directory
    struct State {
        int64_t checkedAt = 0;     // Unix seconds of the last request, answered or not
        std::string latest;        // the newest nightly the last answer named
        std::string pageUrl;
        std::string dismissed;     // the nightly Dismiss hid
    };
    std::filesystem::path stateFile();
    // A missing or unreadable file is the empty state
    State readState(const std::filesystem::path& file);
    bool writeState(const std::filesystem::path& file, const State& state);

    // The answer of GET RELEASES_API, none on any failure
    using Fetch = std::function<std::optional<std::string>()>;
    // The state, with a new answer when the last request is 24 h old (or in the future: a clock set
    // back): the request time is written before `fetch` runs, so a failure, or an editor that
    // exits while it waits, is not retried for 24 h by any editor of the user
    State refresh(const std::filesystem::path& file, int64_t now, const Fetch& fetch);

    struct Notice {
        std::string current;
        std::string latest;
        std::string pageUrl;
    };
    // `current` is a nightly older than the state's newest, which was not dismissed
    std::optional<Notice> noticeFor(const std::string& current, const State& state);

    // What decides whether this editor checks
    struct Gate {
        std::string version;          // this editor's (JASPER_UPDATE_CHECK_VERSION in tests)
        bool optedOut = false;        // JASPER_NO_UPDATE_CHECK set (the MCP harness sets it)
        bool ci = false;              // CI set: no CI job reaches the network
        std::string responseFile;     // JASPER_UPDATE_CHECK_RESPONSE: the answer read from it, no request
        bool preference = true;       // Preferences > General > Network > Check for Updates
        bool offline = false;         // Preferences > General > Network > Offline
    };
    // This process's environment and the preferences now
    Gate currentGate();
    // Why this editor does not check, empty when it does
    std::string_view disabledReason(const Gate& gate);

    // The editor's checker: App calls update() every frame and draws notice(); MCP editor_status
    // reports it. The work (the state file and the request) runs on the jobs' network channel.
    class Checker {
    public:
        static Checker& get();

        // Main thread, every frame: starts a check job when enabled and none ran in the last hour
        // (the job asks the network only when the state is 24 h old), takes a finished job's state
        void update();
        std::optional<Notice> notice() const;
        // Hides the notice of this nightly for good (written to the state file off the main thread)
        void dismiss();

    private:
        struct Inbox;
        std::shared_ptr<Inbox> inbox;
        Gate gate;
        bool enabled = false;
        bool running = false;
        int64_t nextRun = 0;   // steady seconds
        State state;
    };

}
