// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The console text of wait, step and read_console (#611): cut to its character budget, it still
// lists the errors of the lines it cut, and says where the rest is read.

#include "mcp/tools/PlayViewCommon.h"

#include <gtest/gtest.h>

#include <string>

namespace ConsoleTextTest_cpp {

using jasperengine::editor::mcp::Json;
using jasperengine::editor::mcp::w3::formatConsoleText;

namespace {

    Json entry(uint64_t id, const std::string& type, const std::string& message) {
        return Json{{"id", id}, {"type", type}, {"message", message}};
    }

    // 200 distinct info lines of about 60 characters, an error at #151 and #190
    Json manyLines() {
        Json entries = Json::array();
        for (uint64_t id = 1; id <= 200; id++) {
            const bool error = id == 151 || id == 190;
            entries.push_back(entry(id, error ? "error" : "info",
                                    (error ? "boom at step " : "progress line number ") + std::to_string(id) +
                                        " of the long test run, padded"));
        }
        return entries;
    }

}

TEST(ConsoleText, ShortOutputIsUnchanged) {
    Json entries = Json::array({entry(1, "info", "a"), entry(2, "error", "b"), entry(3, "error", "b")});
    EXPECT_EQ(formatConsoleText(entries, 5000), "[info #1] a\n[error #2] b (x2)");
}

TEST(ConsoleText, CutKeepsTheErrorsOfTheRest) {
    const std::string text = formatConsoleText(manyLines(), 5000);
    EXPECT_NE(text.find("[info #1] "), std::string::npos);
    // the cut is still there: the info lines past the budget are not
    EXPECT_EQ(text.find("[info #200] "), std::string::npos);
    EXPECT_NE(text.find("[error #151] boom at step 151"), std::string::npos) << text;
    EXPECT_NE(text.find("[error #190] boom at step 190"), std::string::npos) << text;
    EXPECT_NE(text.find("2 of them error(s)"), std::string::npos) << text;
    EXPECT_NE(text.find("read_console {since: "), std::string::npos) << text;
}

TEST(ConsoleText, TheErrorListHasItsOwnBudget) {
    Json entries = Json::array();
    for (uint64_t id = 1; id <= 400; id++) entries.push_back(entry(id, "error", "error number " + std::to_string(id) + " padded to some length"));
    const std::string text = formatConsoleText(entries, 1000);
    EXPECT_LT(text.size(), 2400u);
    EXPECT_NE(text.find("more error(s)"), std::string::npos) << text;
}

TEST(ConsoleText, NoBudgetListsEverything) {
    const std::string text = formatConsoleText(manyLines(), 0);
    EXPECT_NE(text.find("[info #200] "), std::string::npos);
    EXPECT_EQ(text.find("more"), std::string::npos);
}

}  // namespace ConsoleTextTest_cpp
