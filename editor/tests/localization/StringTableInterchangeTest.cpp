// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// importStrings: a CSV or XLIFF file's translations into a table

#include "localization/StringTableDocument.h"
#include "localization/StringTableInterchange.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include <string>

#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace StringTableInterchangeTest_cpp {

using namespace jasperengine::editor;
namespace st = jasperengine::editor::l10n;

TEST(StringTableInterchange, ImportingANewLanguageHashesTheEntrysText) {
    // the 2026-12-09 nightly (run 48219691706): adding the language replaces the set, and the
    // import then read the entry it had looked up before (a use after free; an editor crash with
    // glibc's malloc perturb)
    jasperengine::test::TempDir dir;
    st::StringTableSet set;
    std::string error;
    ASSERT_TRUE(st::createTable(dir.path(), dir.path() / "assets" / "l10n" / "ui.stringtable", "", "en", set, error)) << error;
    ASSERT_TRUE(st::applyOps(set, st::Json::parse(R"([{"op": "set", "key": "menu.play", "text": "Play"},
        {"op": "set", "key": "menu.quit", "text": "Quit the game"}])"), error)) << error;
    // entries past glibc's tcache size (1032 bytes): a tcache free skips the perturb fill below
    st::Json filler = st::Json::array();
    for (int i = 0; i < 16; ++i) {
        filler.push_back(st::Json{{"op", "set"}, {"key", "menu.item" + std::to_string(i)}, {"text", "Item"}});
    }
    ASSERT_TRUE(st::applyOps(set, filler, error)) << error;

    StringsFile file;
    StringRow row;
    row.key = set.table.ns + ".menu.quit";
    row.source = "Quit the game";
    row.targets["fr"] = "Quitter le jeu";
    row.targets["de"] = "Spiel beenden";
    file.rows.push_back(row);

    int changed = 0;
#ifdef __GLIBC__
    // freed memory overwritten, as the nightly's glibc.malloc.perturb does: a read of the replaced
    // entry sees the fill, not the text it held
    mallopt(M_PERTURB, 0xA5);
#endif
    const std::vector<StringsNote> notes = st::importStrings(set, file, true, changed);
#ifdef __GLIBC__
    mallopt(M_PERTURB, 0);
#endif
    EXPECT_TRUE(notes.empty()) << notes.front().message;
    EXPECT_EQ(changed, 2);
    for (const char* code : {"fr", "de"}) {
        ASSERT_TRUE(set.translations.count(code)) << code << " was added";
        const st::TranslationEntry& translation = set.translations.at(code).entries.at("menu.quit");
        EXPECT_EQ(translation.text, row.targets.at(code));
        EXPECT_EQ(translation.status, "translated");
        EXPECT_EQ(translation.sourceHash, st::sourceHash("Quit the game")) << code << ": the hash of the entry's text";
    }
}

}  // namespace StringTableInterchangeTest_cpp
