// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Exporting content bundles (docs/specs/content-bundles.md R8 to R11, R20, R21, R48, R49, R65): the
// manifest built from a cook (Lua lists, the settings copy of game.json, base's start scene), the
// signed catalog file and its update, what a cook of bundles is restricted to, the file names and
// the stamp.

#include <gtest/gtest.h>

#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleExport.h"
#include "bundle/BundleSigning.h"
#include "export/AssetStripping.h"
#include "support/PosixCompat.h"
#include "support/TestTempDir.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace BundleExportTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;
namespace jb = jasperengine::bundle;

namespace {

    BundleSigningKey testKey(uint8_t fill) {
        BundleSigningKey key;
        key.seed.fill(fill);
        key.publicKey = jb::ed25519PublicKey(key.seed);
        key.id = bundlekeys::keyIdText(key.publicKey);
        return key;
    }

    jb::BundleCatalog twoEntries() {
        jb::BundleCatalog catalog;
        catalog.platform = "linux";
        catalog.backend = "glcore";
        catalog.shaderLanguage = "glsl410";
        jb::CatalogEntry a;
        a.name = "aqua";
        a.stamp = 1000;
        a.file = "aqua-linux-glcore.jbundle";
        a.sha256 = std::string(64, 'a');
        a.contentFormat = "1.15";
        a.data = {{"title", "AQUA"}};
        jb::CatalogEntry b = a;
        b.name = "bonus";
        b.file = "bonus-linux-glcore.jbundle";
        jb::mergeEntry(catalog, a);
        jb::mergeEntry(catalog, b);
        return catalog;
    }

    std::vector<uint8_t> readBytes(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    BundleManifestSource minigame() {
        BundleManifestSource source;
        source.name = "minigame";
        source.stamp = 1234;
        source.platform = "linux";
        source.contentFormat = "1.15";
        source.game.version = "2.1";
        source.game.startScene = 7;
        source.game.scenes = {{9, "Minigame", "scenes/9.jscn", {9}, {9}}};
        source.game.prefabs = {{"0123456789abcdef0123456789abcdef", "prefabs/Coin", "prefabs/0123456789abcdef0123456789abcdef.jpfb"}};
        source.game.tags = {"Enemy", "Coin"};
        source.game.windowWidth = 1280;
        source.luaSources["lua/shared/Economy.lua"] =
            "---@compat 2\n---@single_copy\nlocal M = {}\nfunction M.add(n) return n end\nfunction M.spend(n) return n end\nreturn M\n";
        source.luaSources["lua/games/Minigame.lua"] =
            "local Economy = require('shared.Economy')\nlocal Minigame = {}\nfunction Minigame:start() Economy.add(1) Economy.spend(2) end\nreturn Minigame\n";
        source.declared["lua/games/Minigame.lua"] = {{"speed", "Float"}};
        source.sceneProperties["lua/games/Minigame.lua"] = {{"speed", "Float"}, {"count", "Int"}};
        source.files["lua/games/Minigame.lua"] = {10, 20, "zstd", std::string(64, '1')};
        return source;
    }

}

TEST(BundleExportTest, ManifestRecordsTheLuaListsOfEveryFile) {
    const jb::BundleManifest manifest = bundles::buildManifest(minigame());
    ASSERT_EQ(manifest.lua.size(), 2u);
    const jb::LuaFile& economy = manifest.lua.at("lua/shared/Economy.lua");
    EXPECT_FALSE(economy.exportsOpen);
    EXPECT_EQ(economy.exports, (std::vector<std::string>{"add", "spend"}));
    EXPECT_EQ(economy.compat, 2);
    EXPECT_TRUE(economy.singleCopy);
    // a require names its module by the pack key the bundle holds it at (R9)
    const jb::LuaFile& game = manifest.lua.at("lua/games/Minigame.lua");
    ASSERT_EQ(game.uses.size(), 1u);
    EXPECT_EQ(game.uses.at("lua/shared/Economy.lua"), (std::vector<std::string>{"add", "spend"}));
    EXPECT_EQ(game.properties, (std::vector<jb::ScriptProperty>{{"speed", "Float"}}));
    // what the scenes set, by name
    EXPECT_EQ(manifest.scriptProperties.at("lua/games/Minigame.lua"), (std::vector<jb::ScriptProperty>{{"count", "Int"}, {"speed", "Float"}}));
    EXPECT_EQ(manifest.files.at("lua/games/Minigame.lua").method, "zstd");
    EXPECT_EQ(manifest.version, "2.1");
    EXPECT_EQ(manifest.contentMajor, 1);
    EXPECT_EQ(manifest.contentMinor, 15);
    ASSERT_EQ(manifest.prefabs.size(), 1u);
    EXPECT_EQ(manifest.prefabs[0].guid, "0123456789abcdef0123456789abcdef");

    // and the player reads it back as written
    jb::BundleManifest parsed;
    std::string error;
    ASSERT_EQ(jb::BundleManifest::parse(manifest.toJson().dump(), parsed, error), jb::ManifestRead::Ok) << error;
    EXPECT_EQ(parsed.lua.at("lua/games/Minigame.lua").uses, game.uses);
}

TEST(BundleExportTest, ARequireTakesTheLoadersFallbackWhenOnlyThatIsHeld) {
    std::map<std::string, std::string> held = {{"lua/lua/shared/Economy.lua", ""}};
    EXPECT_EQ(bundles::modulePackKey("shared.Economy", held), "lua/lua/shared/Economy.lua");
    held = {{"lua/shared/Economy.lua", ""}, {"lua/lua/shared/Economy.lua", ""}};
    EXPECT_EQ(bundles::modulePackKey("shared.Economy", held), "lua/shared/Economy.lua");
}

TEST(BundleExportTest, SettingsCopyIsGameJsonWithoutTheListsAndTheStartScene) {
    const BundleManifestSource source = minigame();
    const nlohmann::json game = source.game.toJson();
    const nlohmann::json copy = bundles::settingsCopy(source.game);
    for (const char* key : {"scenes", "prefabs", "startScene"}) EXPECT_FALSE(copy.contains(key)) << key;
    // every other field game.json writes, with its value (one function makes both: R9)
    for (const auto& [key, value] : game.items()) {
        if (key == "scenes" || key == "prefabs" || key == "startScene") continue;
        ASSERT_TRUE(copy.contains(key)) << key;
        EXPECT_EQ(copy[key], value) << key;
    }
    EXPECT_EQ(copy.size() + 3, game.size());
}

TEST(BundleExportTest, OnlyBaseCarriesTheStartScene) {
    BundleManifestSource source = minigame();
    EXPECT_EQ(bundles::buildManifest(source).startScene, 0u);
    source.name = "base";
    source.base = true;
    const jb::BundleManifest base = bundles::buildManifest(source);
    EXPECT_EQ(base.startScene, 7u);
    EXPECT_FALSE(base.settings.contains("startScene"));
}

TEST(BundleExportTest, CatalogFileRoundTripsAndRefusesAnythingChanged) {
    const BundleSigningKey key = testKey(7);
    const jb::BundleCatalog catalog = twoEntries();
    const std::vector<uint8_t> file = bundles::encodeSignedCatalog(catalog, key);
    jb::CatalogReadOptions options;
    options.publicKeys = {key.publicKey};

    const jb::CatalogReadResult read = jb::readCatalogFile(file, options);
    ASSERT_TRUE(read.ok()) << read.error;
    ASSERT_EQ(read.catalog.entries.size(), 2u);
    EXPECT_EQ(read.catalog.entries[0].name, "aqua");
    EXPECT_EQ(read.catalog.entries[1].name, "bonus");
    EXPECT_EQ(read.catalog.entries[0].data.at("title"), "AQUA");
    EXPECT_TRUE(read.info.isSigned);
    EXPECT_FALSE(read.info.encrypted());

    // one flipped byte anywhere: the payload, the flags, the signer, the signature
    for (const size_t at : {file.size() - 3, size_t(8), size_t(12), size_t(40)}) {
        std::vector<uint8_t> changed = file;
        changed[at] ^= 0x20;
        const jb::CatalogReadResult refused = jb::readCatalogFile(changed, options);
        EXPECT_NE(refused.status, jb::CatalogFileStatus::Ok) << at;
        if (at != 8) {
            EXPECT_EQ(refused.status, jb::CatalogFileStatus::BadSignature) << at;
        }
    }
    // signed by another key
    jb::CatalogReadOptions other;
    other.publicKeys = {testKey(9).publicKey};
    const jb::CatalogReadResult stranger = jb::readCatalogFile(file, other);
    EXPECT_EQ(stranger.status, jb::CatalogFileStatus::BadSignature);
    EXPECT_NE(stranger.error.find("does not list"), std::string::npos) << stranger.error;
    // unsigned: refused, but by a Development Build with --allow-unsigned-bundles
    const std::string text = catalog.toJson();
    const std::vector<uint8_t> bare = jb::encodeCatalogFile(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), 0, {});
    EXPECT_EQ(jb::readCatalogFile(bare, options).status, jb::CatalogFileStatus::BadSignature);
    jb::CatalogReadOptions development = options;
    development.allowUnsigned = true;
    EXPECT_TRUE(jb::readCatalogFile(bare, development).ok());
    // truncated, not a catalog, a newer envelope
    std::vector<uint8_t> truncated(file.begin(), file.end() - 1);
    EXPECT_EQ(jb::readCatalogFile(truncated, options).status, jb::CatalogFileStatus::Malformed);
    std::vector<uint8_t> pack = file;
    pack[1] = 'P';
    EXPECT_EQ(jb::readCatalogFile(pack, options).status, jb::CatalogFileStatus::NotACatalog);
    std::vector<uint8_t> newer = file;
    newer[4] = 2;
    EXPECT_EQ(jb::readCatalogFile(newer, options).status, jb::CatalogFileStatus::NeedsAppUpdate);
    // the same catalog and key give the same bytes (R10)
    EXPECT_EQ(bundles::encodeSignedCatalog(catalog, key), file);
}

TEST(BundleExportTest, CatalogUpdateReplacesItsEntryAndKeepsTheOthers) {
    jasperengine::test::TestTempDir dir{"bundle-catalog"};
    const fs::path file = dir.path() / "bundles-linux-glcore.jcatalog";
    const BundleSigningKey key = testKey(3);
    jb::BundleCatalog target;
    target.platform = "linux";
    target.backend = "glcore";
    jb::CatalogEntry a = twoEntries().entries[0];
    jb::CatalogEntry b = twoEntries().entries[1];
    std::string warning, error;
    ASSERT_TRUE(bundles::updateCatalog(file, target, a, key, {key.publicKey}, nullptr, warning, error)) << error;
    ASSERT_TRUE(bundles::updateCatalog(file, target, b, key, {key.publicKey}, nullptr, warning, error)) << error;
    EXPECT_TRUE(warning.empty()) << warning;
    a.stamp = 2000;
    ASSERT_TRUE(bundles::updateCatalog(file, target, a, key, {key.publicKey}, nullptr, warning, error)) << error;
    jb::CatalogReadOptions options;
    options.publicKeys = {key.publicKey};
    jb::CatalogReadResult read = jb::readCatalogFile(readBytes(file), options);
    ASSERT_TRUE(read.ok()) << read.error;
    ASSERT_EQ(read.catalog.entries.size(), 2u);
    EXPECT_EQ(read.catalog.entries[0].stamp, 2000);
    EXPECT_EQ(read.catalog.entries[1].name, "bonus");

    // a catalog the project's keys do not verify is replaced, with a warning
    const BundleSigningKey stranger = testKey(4);
    ASSERT_TRUE(bundles::updateCatalog(file, target, b, stranger, {stranger.publicKey}, nullptr, warning, error)) << error;
    EXPECT_NE(warning.find("was replaced"), std::string::npos) << warning;
    options.publicKeys = {stranger.publicKey};
    read = jb::readCatalogFile(readBytes(file), options);
    ASSERT_TRUE(read.ok()) << read.error;
    ASSERT_EQ(read.catalog.entries.size(), 1u);
    EXPECT_EQ(read.catalog.entries[0].name, "bonus");
}

TEST(BundleExportTest, ACookOfBundlesShipsTheirFilesAlone) {
    BundlePlan plan;
    BundleContents base;
    base.name = "base";
    base.involvedScenes = {1};
    base.files = {{"assets/menu.png", {}, {}}, {"assets/shared.png", {}, {"bonus"}}, {"lua/main.lua", {}, {}}};
    base.prefabs = {{"aaaa", "prefabs/Coin.prefab"}};
    BundleContents bonus;
    bonus.name = "bonus";
    bonus.involvedScenes = {4, 5};
    bonus.files = {{"assets/bonus/sky.png", {}, {}}, {"assets/shared.png", {}, {"base"}}};
    bonus.stringTables = {{"bonus", "assets/l10n/bonus.stringtable", {}, {}}};
    plan.closure.bundles = {base, bonus};

    const BundleCook alone = bundles::cookOf(plan, {"bonus"}, true);
    EXPECT_EQ(alone.label(), "bundle 'bonus'");
    EXPECT_FALSE(alone.base);
    EXPECT_EQ(alone.scenes, (std::set<uint32_t>{4, 5}));
    EXPECT_EQ(alone.stringTables, (std::set<std::string>{"bonus"}));
    EXPECT_TRUE(alone.prefabGuids.empty());
    const BundleCook both = bundles::cookOf(plan, {"base", "bonus"}, false);
    EXPECT_EQ(both.label(), "bundles 'base', 'bonus'");
    EXPECT_TRUE(both.base);
    EXPECT_EQ(both.files.size(), 4u);
    EXPECT_EQ(both.prefabFiles, (std::set<std::string>{"prefabs/Coin.prefab"}));

    // every stage asks the plan, which leaves out what the bundle does not hold, whatever its type
    AssetStrippingSettings settings;
    settings.mode = AssetStrippingMode::ReferencedOnly;
    settings.exclude = {"assets/bonus/blocked.png"};
    auto files = alone.files;
    files.insert("assets/bonus/blocked.png");
    AssetStrippingPlan stripping = AssetStrippingPlan::forBundles(settings, alone.label(), files);
    EXPECT_EQ(stripping.referenced(), files);
    EXPECT_EQ(stripping.leftOutReason("assets/bonus/blocked.png"), "excluded: assets/bonus/blocked.png");
    stripping.keep("assets/menu.png");
    EXPECT_EQ(stripping.leftOutReason("assets/bonus/sky.png"), "");
    EXPECT_EQ(stripping.leftOutReason("assets/shared.png"), "");
    EXPECT_EQ(stripping.leftOutReason("assets/menu.png"), "not in bundle 'bonus'");
    EXPECT_EQ(stripping.leftOutReason("lua/main.lua"), "not in bundle 'bonus'");
    // a folder that holds one of its files is walked into
    EXPECT_EQ(stripping.leftOutReason("assets/bonus"), "");
    EXPECT_EQ(stripping.leftOutReason("assets/bon"), "not in bundle 'bonus'");
    // and a build that makes no bundle is not restricted
    EXPECT_EQ(AssetStrippingPlan().leftOutReason("assets/menu.png"), "");
}

TEST(BundleExportTest, ThePrefabsCppScriptClassesAreRead) {
    // R9, R25: a prefab the bundle holds carries a C++ script (and a Lua one, which is no class)
    std::set<std::string> classes;
    bundles::cppScriptClassesOf(fs::path(JASPER_TEST_REPO_DIR) / "tools" / "fixtures" / "android-sdk-plugins" / "prefabs" / "Bullet.prefab", classes);
    EXPECT_EQ(classes, (std::set<std::string>{"CppBullet"}));

    // a script on a GameObject below the root, a disabled one too; an unreadable file adds none
    jasperengine::test::TestTempDir dir{"bundle-prefab-classes"};
    const fs::path nested = dir.path() / "Turret.prefab";
    std::ofstream(nested) << "entities:\n"
                             "  - name: Turret\n"
                             "    children:\n"
                             "      - name: Barrel\n"
                             "        components:\n"
                             "          script:\n"
                             "            scripts:\n"
                             "              - {type: cpp, path: cpp/Aim.cpp, className: Aim, enabled: false}\n"
                             "              - {type: lua, path: Barrel.lua, className: Barrel}\n";
    bundles::cppScriptClassesOf(nested, classes);
    bundles::cppScriptClassesOf(dir.path() / "missing.prefab", classes);
    EXPECT_EQ(classes, (std::set<std::string>{"Aim", "CppBullet"}));
}

TEST(BundleExportTest, VideosAndStreamedSoundsAreReadInRanges) {
    const std::set<std::string> inMemory = {"sfx/coin.wav"};
    EXPECT_TRUE(bundles::readInRanges("assets/videos/intro.webm", inMemory));
    EXPECT_TRUE(bundles::readInRanges("assets/music/theme.ogg", inMemory));
    EXPECT_FALSE(bundles::readInRanges("assets/sfx/coin.wav", inMemory));
    EXPECT_FALSE(bundles::readInRanges("scenes/3.jscn", inMemory));
    EXPECT_FALSE(bundles::readInRanges("lua/main.lua", inMemory));
}

TEST(BundleExportTest, FileNamesStampAndEmbeddedIndex) {
    EXPECT_EQ(bundles::bundleFileName("bonus", BuildPlatform::Linux, ""), "bonus-linux-glcore.jbundle");
    EXPECT_EQ(bundles::bundleFileName("bonus", BuildPlatform::Linux, "vulkan"), "bonus-linux-vulkan.jbundle");
    EXPECT_EQ(bundles::bundleFileName("bonus", BuildPlatform::Android, "gles3"), "bonus-android.jbundle");
    EXPECT_EQ(jb::catalogFileName("android", bundles::backendSuffix(BuildPlatform::Android, "gles3")), "bundles-android.jcatalog");

    EXPECT_EQ(bundles::exportStamp(42), 42u);
    setenv("SOURCE_DATE_EPOCH", "1700000000", 1);
    EXPECT_EQ(bundles::exportStamp(0), 1700000000u);
    unsetenv("SOURCE_DATE_EPOCH");
    EXPECT_GT(bundles::exportStamp(0), 1700000000u);

    const BundleSigningKey key = testKey(1);
    const nlohmann::json index = bundles::embeddedIndex(99, {"base", "bonus"}, {key.publicKey});
    EXPECT_EQ(index["schemaVersion"], 1);
    EXPECT_EQ(index["stamp"], 99);
    EXPECT_EQ(index["bundles"], (nlohmann::json{"base", "bonus"}));
    ASSERT_EQ(index["publicKeys"].size(), 1u);
    EXPECT_EQ(index["publicKeys"][0]["id"], key.id);
    EXPECT_EQ(index["publicKeys"][0]["key"].get<std::string>().size(), 64u);
}

TEST(BundleExportTest, ARequireBuiltInCodeIsLookedForFromTheLuaRoot) {
    const LuaPaths paths = bundles::luaPathsOf("local id = pick()\nlocal game = require('games.' .. id)\nreturn game\n");
    std::vector<std::string> globs;
    for (const LuaNamedPattern& pattern : paths.patterns) globs.push_back(pattern.pattern);
    EXPECT_NE(std::find(globs.begin(), globs.end(), "lua://games/*.lua"), globs.end());
    EXPECT_NE(std::find(globs.begin(), globs.end(), "lua://lua/games/*.lua"), globs.end());
}

}
