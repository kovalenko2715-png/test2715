// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/NearestName.h"

#include <gtest/gtest.h>

#include <vector>

namespace NearestNameTest_cpp {

using namespace jasperengine;

TEST(NearestName, SuggestsWithinTwoEdits){
    const std::vector<std::string> lights = {"directional", "point", "spot"};
    EXPECT_EQ(NearestName("spto", lights), "spot");
    EXPECT_EQ(NearestName("area", lights), "");
    EXPECT_EQ(NearestName("pointt", lights), "point");
    EXPECT_EQ(NearestNameSuffix("Ligth", std::vector<std::string>{"Light", "Sprite"}), " (did you mean 'Light'?)");
    EXPECT_EQ(LevenshteinCapped("kitten", "sitting", 5), 3u);
    EXPECT_EQ(LevenshteinCapped("kitten", "sitting", 1), 2u);
}

TEST(NearestName, IdentifierFoldsCaseAndUnderscores){
    const std::vector<std::string> keys = {"max_results", "max_doc_results", "include_docs", "with_components"};
    // camelCase for snake_case: four edits, past NearestName's two
    EXPECT_EQ(NearestName("maxDocResults", keys), "");
    EXPECT_EQ(NearestIdentifier("maxDocResults", keys), "max_doc_results");
    // a missing or an extra '_'
    EXPECT_EQ(NearestIdentifier("withcomponents", keys), "with_components");
    EXPECT_EQ(NearestIdentifier("include__docs", keys), "include_docs");
    // a plain typo, and a typo on top of a case confusion
    EXPECT_EQ(NearestIdentifier("max_resluts", keys), "max_results");
    EXPECT_EQ(NearestIdentifier("maxDocResluts", keys), "max_doc_results");
    EXPECT_EQ(NearestIdentifier("position", keys), "");
    EXPECT_EQ(NearestIdentifierSuffix("includeDocs", keys), " (did you mean 'include_docs'?)");
    EXPECT_EQ(NearestIdentifierSuffix("zzz", keys), "");
}

TEST(NearestName, IdentifierNeverSuggestsTheRejectedName){
    // a listed name the caller rejected (#991: "Unknown property \"scripts\" (did you mean 'scripts'?)")
    const std::vector<std::string> names = {"scripts", "enabled"};
    EXPECT_EQ(NearestIdentifier("scripts", names), "");
    EXPECT_EQ(NearestIdentifierSuffix("scripts", names), "");
    // another spelling of it is still suggested, and so is a near neighbour
    EXPECT_EQ(NearestIdentifier("Scripts", names), "scripts");
    const std::vector<std::string> both = {"script", "scripts"};
    EXPECT_EQ(NearestIdentifier("scripts", both), "script");
}

}  // namespace NearestNameTest_cpp
