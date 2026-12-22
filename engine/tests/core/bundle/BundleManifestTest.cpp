// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// bundle.json (docs/specs/content-bundles.md R9, R20, R21, R46, R48, R54): what the export writes
// the player reads back whole, a newer schema major is refused as needs_app_update, a newer minor
// and keys this player does not know are read past.

#include <gtest/gtest.h>

#include "bundle/BundleManifest.h"

#include <string>

namespace BundleManifestTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;
using nlohmann::json;

    BundleManifest fullManifest() {
        BundleManifest m;
        m.name = "minigame-n";
        m.buildStamp = 1765400000;
        m.version = "1.4.2";
        m.platform = "android";
        m.shaderLanguage = "glsl300es";
        m.textureFamilies = {"mobile", "android_etc2"};
        m.contentMajor = 1;
        m.contentMinor = 14;
        m.modules = {"physics3d", "video"};
        m.scriptClasses = {"BossController"};
        m.scenes = {{4021, "MinigameN", "scenes/4021.jscn", {4021, 77}, {4021}}};
        m.prefabs = {{"8f0c2b7e-guid", "Prefabs/Coin", "prefabs/8f0c2b7e-guid.jpfb"}};
        m.data = {{"title", "MINIGAME N"}, {"order", "3"}};
        m.settings = {{"tags", {"Player", "Coin"}}, {"physics", {{"gravity", -9.8}}}};
        m.startScene = 0;
        m.key = BundleKey::Own;
        m.files["assets/Textures/coin.ktx2"] = {1000, 1000, "store", std::string(64, 'a')};
        m.files["lua/shared/Economy.lua"] = {300, 900, "zstd", std::string(64, 'b')};
        m.files["lua/minigame/Main.lua"] = {200, 500, "zstd", std::string(64, 'c')};
        m.stringTables = {{"minigame", {"l10n/minigame/en.json", "l10n/minigame/es.json"}}};
        LuaFile economy;
        economy.exportsOpen = false;
        economy.exports = {"earn", "spend"};
        economy.compat = 2;
        economy.singleCopy = true;
        economy.sha256 = std::string(64, 'e');
        m.lua["lua/shared/Economy.lua"] = economy;
        LuaFile main;
        main.uses = {{"lua/shared/Economy.lua", {"earn"}}, {"lua/shared/Util.lua", {}}};
        main.properties = {{"speed", "number"}, {"target", "entity"}};
        m.lua["lua/minigame/Main.lua"] = main;
        m.scriptProperties = {{"lua/minigame/Main.lua", {{"speed", "number"}}}};
        return m;
    }

    TEST(BundleManifest, RoundTripKeepsEveryField) {
        const BundleManifest m = fullManifest();
        const json written = m.toJson();
        BundleManifest read;
        std::string error;
        ASSERT_EQ(BundleManifest::fromJson(written, read, error), ManifestRead::Ok) << error;
        EXPECT_EQ(read.name, m.name);
        EXPECT_EQ(read.buildStamp, m.buildStamp);
        EXPECT_EQ(read.version, m.version);
        EXPECT_EQ(read.platform, m.platform);
        EXPECT_EQ(read.shaderLanguage, m.shaderLanguage);
        EXPECT_EQ(read.textureFamilies, m.textureFamilies);
        EXPECT_EQ(read.contentMajor, 1);
        EXPECT_EQ(read.contentMinor, 14);
        EXPECT_EQ(read.modules, m.modules);
        EXPECT_EQ(read.scriptClasses, m.scriptClasses);
        EXPECT_EQ(read.scenes, m.scenes);
        EXPECT_EQ(read.prefabs, m.prefabs);
        EXPECT_EQ(read.data, m.data);
        EXPECT_EQ(read.settings, m.settings);
        EXPECT_EQ(read.startScene, 0u);
        EXPECT_EQ(read.key, BundleKey::Own);
        EXPECT_EQ(read.files, m.files);
        EXPECT_EQ(read.stringTables, m.stringTables);
        EXPECT_EQ(read.lua, m.lua);
        EXPECT_EQ(read.scriptProperties, m.scriptProperties);
        EXPECT_EQ(read.toJson(), written);

        EXPECT_EQ(written["schemaVersion"], BundleManifest::SCHEMA_MAJOR);
        EXPECT_EQ(written["contentFormat"], "1.14");
        EXPECT_EQ(written["lua"]["lua/minigame/Main.lua"]["exports"], "open");
        EXPECT_EQ(written["files"]["lua/shared/Economy.lua"]["stored"], 300);
    }

    TEST(BundleManifest, ParseReadsTheTextItWrites) {
        BundleManifest m = fullManifest();
        m.name = "base";
        m.startScene = 12;
        m.key = BundleKey::Project;
        BundleManifest read;
        std::string error;
        ASSERT_EQ(BundleManifest::parse(m.toJson().dump(), read, error), ManifestRead::Ok) << error;
        EXPECT_EQ(read.startScene, 12u);
        EXPECT_EQ(read.key, BundleKey::Project);
        EXPECT_EQ(read.toJson(), m.toJson());
    }

    TEST(BundleManifest, RefusesANewerSchemaMajor) {
        json j = fullManifest().toJson();
        j["schemaVersion"] = BundleManifest::SCHEMA_MAJOR + 1;
        BundleManifest read;
        read.name = "untouched";
        std::string error;
        EXPECT_EQ(BundleManifest::fromJson(j, read, error), ManifestRead::NewerSchema);
        EXPECT_NE(error.find("update the app"), std::string::npos) << error;
        EXPECT_EQ(read.name, "untouched");
    }

    TEST(BundleManifest, ReadsANewerMinorAndIgnoresUnknownKeys) {
        json j = fullManifest().toJson();
        j["schemaMinor"] = BundleManifest::SCHEMA_MINOR + 5;
        j["deltaChunks"] = json::array({1, 2, 3});
        j["files"]["lua/shared/Economy.lua"]["chunkHashes"] = json::array({"x"});
        j["lua"]["lua/shared/Economy.lua"]["sideEffects"] = true;
        j["scenes"][0]["thumbnail"] = "x.png";
        BundleManifest read;
        std::string error;
        ASSERT_EQ(BundleManifest::fromJson(j, read, error), ManifestRead::Ok) << error;
        EXPECT_EQ(read.toJson(), fullManifest().toJson());
    }

    TEST(BundleManifest, RefusesWhatIsNotAManifest) {
        const json good = fullManifest().toJson();
        const auto refused = [](const json& j) {
            BundleManifest read;
            std::string error;
            const ManifestRead result = BundleManifest::fromJson(j, read, error);
            EXPECT_FALSE(error.empty());
            return result;
        };
        json noSchema = good;
        noSchema.erase("schemaVersion");
        EXPECT_EQ(refused(noSchema), ManifestRead::Malformed);
        json zeroSchema = good;
        zeroSchema["schemaVersion"] = 0;
        EXPECT_EQ(refused(zeroSchema), ManifestRead::Malformed);
        json badName = good;
        badName["name"] = "Minigame N";
        EXPECT_EQ(refused(badName), ManifestRead::Malformed);
        json noStamp = good;
        noStamp.erase("buildStamp");
        EXPECT_EQ(refused(noStamp), ManifestRead::Malformed);
        json textStamp = good;
        textStamp["buildStamp"] = "yesterday";
        EXPECT_EQ(refused(textStamp), ManifestRead::Malformed);
        json noFormat = good;
        noFormat.erase("contentFormat");
        EXPECT_EQ(refused(noFormat), ManifestRead::Malformed);
        json badFormat = good;
        badFormat["contentFormat"] = "1.14beta";
        EXPECT_EQ(refused(badFormat), ManifestRead::Malformed);
        json badKey = good;
        badKey["key"] = "server";
        EXPECT_EQ(refused(badKey), ManifestRead::Malformed);
        json badScene = good;
        badScene["scenes"][0].erase("id");
        EXPECT_EQ(refused(badScene), ManifestRead::Malformed);
        EXPECT_EQ(refused(json::array()), ManifestRead::Malformed);

        BundleManifest read;
        std::string error;
        EXPECT_EQ(BundleManifest::parse("{\"schemaVersion\": 1,", read, error), ManifestRead::Malformed);
        EXPECT_NE(error.find("not valid JSON"), std::string::npos) << error;
    }

    TEST(BundleManifest, OptionalKeysTakeTheirDefaults) {
        const json j = {{"schemaVersion", 1}, {"name", "tiny"}, {"buildStamp", 5}, {"contentFormat", "1.3"},
                        {"scenes", json::array({json{{"id", 9}}})},
                        {"lua", {{"lua/a.lua", json::object()}, {"lua/b.lua", {{"exports", "open"}}}, {"lua/c.lua", {{"exports", json::array()}}}}}};
        BundleManifest read;
        std::string error;
        ASSERT_EQ(BundleManifest::fromJson(j, read, error), ManifestRead::Ok) << error;
        EXPECT_EQ(read.key, BundleKey::Project);
        EXPECT_TRUE(read.settings.is_null());
        EXPECT_EQ(read.startScene, 0u);
        ASSERT_EQ(read.scenes.size(), 1u);
        EXPECT_EQ(read.scenes[0].involved, std::vector<uint32_t>{9});
        EXPECT_EQ(read.scenes[0].active, std::vector<uint32_t>{9});
        // what the analyser could not follow is open (R20); an empty list is a list
        EXPECT_TRUE(read.lua.at("lua/a.lua").exportsOpen);
        EXPECT_TRUE(read.lua.at("lua/b.lua").exportsOpen);
        EXPECT_FALSE(read.lua.at("lua/c.lua").exportsOpen);
        EXPECT_EQ(read.lua.at("lua/a.lua").compat, 0);
        EXPECT_FALSE(read.lua.at("lua/a.lua").singleCopy);
        EXPECT_TRUE(read.files.empty());
    }

    TEST(BundleManifest, NamesAndModulePaths) {
        EXPECT_TRUE(isValidBundleName("base"));
        EXPECT_TRUE(isValidBundleName("aqua-motor_2"));
        EXPECT_FALSE(isValidBundleName(""));
        EXPECT_FALSE(isValidBundleName("Aqua"));
        EXPECT_FALSE(isValidBundleName("a b"));
        EXPECT_FALSE(isValidBundleName("a/b"));
        EXPECT_EQ(luaModulePackKey("shared.Economy"), "lua/shared/Economy.lua");
        EXPECT_EQ(luaModulePackKey("main"), "lua/main.lua");
    }

}  // namespace BundleManifestTest_cpp
