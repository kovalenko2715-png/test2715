// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The "newer nightly" check (editor/util/UpdateCheck): which build checks, the newest nightly of
// the website's recorded GET /releases answer (website/src/lib/__fixtures__, the download button's
// rule), the 24 h state file, the opt-outs, and a failed request staying silent. No test makes a
// request: every answer is a string handed to refresh().

#include "LogCapture.h"
#include "TempDir.h"
#include "AppSettings.h"
#include "EditorVersion.h"
#include "util/UpdateCheck.h"

#include "json.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

namespace UpdateCheckTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::updates;
using namespace jasperengine::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

    constexpr int64_t DAY = CHECK_INTERVAL_SECONDS;
    constexpr int64_t NOW = 1'765'000'000;

    std::string websiteFixture() {
        std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "website" / "src" / "lib" / "__fixtures__" / "releases-2026-12-06.json",
                         std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    // sets (or, with nullptr, removes) a variable for the test's scope
    class ScopedEnv {
    public:
        ScopedEnv(const char* name, const char* value): name(name) {
            if (const char* old = std::getenv(name)) previous = old;
            set(value);
        }
        ~ScopedEnv() { set(previous ? previous->c_str() : nullptr); }

    private:
        void set(const char* value) {
#ifdef _WIN32
            _putenv_s(name.c_str(), value ? value : "");
#else
            if (value) setenv(name.c_str(), value, 1);
            else unsetenv(name.c_str());
#endif
        }
        std::string name;
        std::optional<std::string> previous;
    };

    // a fetch that counts its requests and answers `body` (none: a failed request)
    struct FakeFetch {
        std::optional<std::string> body;
        int calls = 0;
        Fetch fn() {
            return [this]() { calls++; return body; };
        }
    };

    Gate nightlyGate() {
        Gate gate;
        gate.version = "nightly-20261201";
        return gate;
    }

}

TEST(UpdateCheck, NightlyDateReadsOnlyPublishedNightlyStamps) {
    EXPECT_EQ(nightlyDate("nightly-20261206"), 20261206);
    EXPECT_EQ(nightlyDate("nightly-20270101"), 20270101);
    // git describe's stamps (a developer's or CI's build), stable releases and what is not a stamp
    for (const char* other : {"v0.1-123-gabcdef0", "v0.1-123-gabcdef0-dirty", "4a5f247da4", "unknown", "v1.2.3", "nightly-2026120",
                              "nightly-202612061", "nightly-2026120a", "nightly-20261206-dirty", "Nightly-20261206", ""}) {
        EXPECT_EQ(nightlyDate(other), 0) << other;
    }
}

TEST(UpdateCheck, ANewerNightlyIsANoticeAndNothingElseIs) {
    State state;
    state.latest = "nightly-20261206";
    state.pageUrl = "https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261206";
    const std::optional<Notice> notice = noticeFor("nightly-20261201", state);
    ASSERT_TRUE(notice);
    EXPECT_EQ(notice->current, "nightly-20261201");
    EXPECT_EQ(notice->latest, "nightly-20261206");
    EXPECT_EQ(notice->pageUrl, state.pageUrl);
    // the same nightly, a newer one (a fresh build before the API lists it), no answer yet
    EXPECT_FALSE(noticeFor("nightly-20261206", state));
    EXPECT_FALSE(noticeFor("nightly-20261207", state));
    EXPECT_FALSE(noticeFor("nightly-20261201", State{}));
    // a build that is not a published nightly never nags, however old it is
    EXPECT_FALSE(noticeFor("v0.1-123-gabcdef0", state));
    EXPECT_FALSE(noticeFor("unknown", state));
}

TEST(UpdateCheck, DismissHidesThatNightlyUntilANewerOne) {
    State state;
    state.latest = "nightly-20261206";
    state.dismissed = "nightly-20261206";
    EXPECT_FALSE(noticeFor("nightly-20261201", state));
    state.latest = "nightly-20261208";
    ASSERT_TRUE(noticeFor("nightly-20261201", state));
    EXPECT_EQ(noticeFor("nightly-20261201", state)->latest, "nightly-20261208");
}

TEST(UpdateCheck, SelectsTheNewestNightlyOfTheWebsiteFixture) {
    const std::string fixture = websiteFixture();
    ASSERT_FALSE(fixture.empty());
    const std::optional<Nightly> nightly = selectNightly(fixture);
    ASSERT_TRUE(nightly);
    EXPECT_EQ(nightly->tag, "nightly-20261206");
    EXPECT_EQ(nightly->pageUrl, "https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261206");

    // by the tag's date, not the order of the answer
    Json releases = Json::parse(fixture);
    Json reversed = Json::array();
    for (auto it = releases.rbegin(); it != releases.rend(); ++it) reversed.push_back(*it);
    EXPECT_EQ(selectNightly(reversed.dump())->tag, "nightly-20261206");
}

TEST(UpdateCheck, SkipsDraftsReleasesAndNightliesWithoutAnEditor) {
    const Json releases = Json::parse(websiteFixture());
    {
        Json r = releases;
        r[0]["draft"] = true;
        EXPECT_EQ(selectNightly(r.dump())->tag, "nightly-20261205");
    }
    {
        // a stable release is not a nightly
        Json r = releases;
        r[0]["prerelease"] = false;
        EXPECT_EQ(selectNightly(r.dump())->tag, "nightly-20261205");
    }
    {
        // still uploading: its editor builds would 404
        Json r = releases;
        for (Json& asset : r[0]["assets"]) asset["state"] = "open";
        EXPECT_EQ(selectNightly(r.dump())->tag, "nightly-20261205");
    }
    {
        // only export runtimes, engine libraries and delta files: no editor to download
        Json r = releases;
        Json decoys = Json::array();
        for (const Json& asset : r[0]["assets"]) {
            const std::string name = asset["name"];
            if (name.find("player") != std::string::npos || name.find("enginelib") != std::string::npos ||
                name.find(".zsync") != std::string::npos)
                decoys.push_back(asset);
        }
        ASSERT_FALSE(decoys.empty());
        r[0]["assets"] = decoys;
        EXPECT_EQ(selectNightly(r.dump())->tag, "nightly-20261205");
    }
    // the other pre-releases (toolchain-*, pr-evidence) are never picked, and junk is no nightly
    Json others = Json::array({releases[2], releases[3]});
    EXPECT_FALSE(selectNightly(others.dump()));
    for (const char* junk : {"", "{}", "[]", "not json", "{\"message\":\"API rate limit exceeded\"}", "[1, null, \"x\"]"}) {
        EXPECT_FALSE(selectNightly(junk)) << junk;
    }
}

TEST(UpdateCheck, AsksAtMostOnceEvery24Hours) {
    TempDir dir;
    const fs::path file = dir.path() / "update_check.json";
    FakeFetch fetch{websiteFixture()};

    State state = refresh(file, NOW, fetch.fn());
    EXPECT_EQ(fetch.calls, 1);
    EXPECT_EQ(state.checkedAt, NOW);
    EXPECT_EQ(state.latest, "nightly-20261206");
    // the next start, and an editor open since, within the day: the file's answer, no request
    state = refresh(file, NOW + 60, fetch.fn());
    state = refresh(file, NOW + DAY - 1, fetch.fn());
    EXPECT_EQ(fetch.calls, 1);
    EXPECT_EQ(state.latest, "nightly-20261206");
    EXPECT_EQ(readState(file).latest, "nightly-20261206");
    // a day later: asked again
    refresh(file, NOW + DAY, fetch.fn());
    EXPECT_EQ(fetch.calls, 2);
    EXPECT_EQ(readState(file).checkedAt, NOW + DAY);
    // a clock set back past the last request: asked, not silenced until the clock catches up
    refresh(file, NOW, fetch.fn());
    EXPECT_EQ(fetch.calls, 3);
}

TEST(UpdateCheck, AFailedRequestIsSilentAndNotRetriedForADay) {
    TempDir dir;
    const fs::path file = dir.path() / "update_check.json";
    State known;
    known.checkedAt = NOW - DAY;
    known.latest = "nightly-20261205";
    known.pageUrl = "https://github.com/Arakuma-Studio/JasperEngine/releases/tag/nightly-20261205";
    ASSERT_TRUE(writeState(file, known));

    // no network (curl failed, a timeout, a rate limit's 403): what was known stays
    LogCapture log;
    FakeFetch failing;
    State state = refresh(file, NOW, failing.fn());
    EXPECT_EQ(failing.calls, 1);
    EXPECT_EQ(state.latest, "nightly-20261205");
    EXPECT_EQ(state.checkedAt, NOW);
    // the next starts that day make no request, whatever the last one gave
    refresh(file, NOW + 1, failing.fn());
    refresh(file, NOW + DAY / 2, failing.fn());
    EXPECT_EQ(failing.calls, 1);
    // an answer that is no release list (GitHub's rate-limit message) is one more failure
    FakeFetch limited{std::string("{\"message\":\"API rate limit exceeded for 0.0.0.0.\"}")};
    state = refresh(file, NOW + DAY, limited.fn());
    EXPECT_EQ(limited.calls, 1);
    EXPECT_EQ(state.latest, "nightly-20261205");
    EXPECT_TRUE(noticeFor("nightly-20261201", state));
    // nothing logged: the user hears of the check only when there is a newer nightly
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
    EXPECT_TRUE(log.warnings().empty());
}

TEST(UpdateCheck, KeepsADismissWrittenWhileTheRequestRan) {
    TempDir dir;
    const fs::path file = dir.path() / "update_check.json";
    State state;
    state.latest = "nightly-20261205";
    ASSERT_TRUE(writeState(file, state));
    Fetch fetch = [&file]() -> std::optional<std::string> {
        State dismissed = readState(file);
        dismissed.dismissed = "nightly-20261205";
        writeState(file, dismissed);
        return websiteFixture();
    };
    state = refresh(file, NOW, fetch);
    EXPECT_EQ(state.latest, "nightly-20261206");
    EXPECT_EQ(state.dismissed, "nightly-20261205");
    EXPECT_EQ(readState(file).dismissed, "nightly-20261205");
}

TEST(UpdateCheck, ReadsAMissingOrDamagedStateAsEmpty) {
    TempDir dir;
    EXPECT_EQ(readState(dir.path() / "none.json").checkedAt, 0);
    for (const char* damaged : {"", "{", "[]", "{\"checked_at\": \"yesterday\", \"latest\": 3}"}) {
        const State state = readState(dir.write("damaged.json", damaged));
        EXPECT_EQ(state.checkedAt, 0) << damaged;
        EXPECT_EQ(state.latest, "") << damaged;
    }
    // a damaged file is asked again at once
    FakeFetch fetch{websiteFixture()};
    refresh(dir.write("update_check.json", "{"), NOW, fetch.fn());
    EXPECT_EQ(fetch.calls, 1);
}

TEST(UpdateCheck, OnlyAPublishedNightlyWithTheCheckOnAsks) {
    EXPECT_TRUE(disabledReason(nightlyGate()).empty());
    {
        Gate gate = nightlyGate();
        gate.version = "v0.1-123-gabcdef0-dirty";
        EXPECT_EQ(disabledReason(gate), "not a published nightly");
    }
    {
        Gate gate = nightlyGate();
        gate.preference = false;
        EXPECT_EQ(disabledReason(gate), "Check for Updates is off");
    }
    {
        Gate gate = nightlyGate();
        gate.offline = true;
        EXPECT_EQ(disabledReason(gate), "the editor is offline");
    }
    {
        Gate gate = nightlyGate();
        gate.optedOut = true;
        EXPECT_EQ(disabledReason(gate), "JASPER_NO_UPDATE_CHECK is set");
        // the opt-out wins over a recorded answer too
        gate.responseFile = "releases.json";
        EXPECT_FALSE(disabledReason(gate).empty());
    }
    {
        // a CI job never reaches the network; a recorded answer is no request
        Gate gate = nightlyGate();
        gate.ci = true;
        EXPECT_EQ(disabledReason(gate), "CI is set");
        gate.responseFile = "releases.json";
        EXPECT_TRUE(disabledReason(gate).empty());
    }
}

TEST(UpdateCheck, TheGateReadsTheEnvironmentAndThePreferences) {
    const bool preference = AppSettings::getCheckForUpdates();
    const bool offline = AppSettings::isNetworkOffline();
    {
        ScopedEnv optOut("JASPER_NO_UPDATE_CHECK", "1");
        ScopedEnv ci("CI", nullptr);
        ScopedEnv version("JASPER_UPDATE_CHECK_VERSION", "nightly-20261201");
        ScopedEnv response("JASPER_UPDATE_CHECK_RESPONSE", nullptr);
        AppSettings::setCheckForUpdates(true);
        AppSettings::setNetworkOffline(false);
        Gate gate = currentGate();
        EXPECT_TRUE(gate.optedOut);
        EXPECT_FALSE(gate.ci);
        EXPECT_EQ(gate.version, "nightly-20261201");
        EXPECT_FALSE(disabledReason(gate).empty());
    }
    {
        ScopedEnv optOut("JASPER_NO_UPDATE_CHECK", "0");
        ScopedEnv ci("CI", "true");
        ScopedEnv version("JASPER_UPDATE_CHECK_VERSION", "nightly-20261201");
        ScopedEnv response("JASPER_UPDATE_CHECK_RESPONSE", "/tmp/releases.json");
        AppSettings::setCheckForUpdates(false);
        Gate gate = currentGate();
        EXPECT_FALSE(gate.optedOut);
        EXPECT_TRUE(gate.ci);
        EXPECT_EQ(gate.responseFile, "/tmp/releases.json");
        EXPECT_FALSE(gate.preference);
        EXPECT_EQ(disabledReason(gate), "Check for Updates is off");
        AppSettings::setCheckForUpdates(true);
        AppSettings::setNetworkOffline(true);
        EXPECT_EQ(disabledReason(currentGate()), "the editor is offline");
        AppSettings::setNetworkOffline(false);
        EXPECT_TRUE(disabledReason(currentGate()).empty());
    }
    {
        // without the test variable the version is this build's own
        ScopedEnv version("JASPER_UPDATE_CHECK_VERSION", nullptr);
        ScopedEnv ci("CI", "false");
        EXPECT_EQ(currentGate().version, JASPERENGINE_EDITOR_VERSION);
        EXPECT_FALSE(currentGate().ci);
    }
    AppSettings::setCheckForUpdates(preference);
    AppSettings::setNetworkOffline(offline);
}

}
