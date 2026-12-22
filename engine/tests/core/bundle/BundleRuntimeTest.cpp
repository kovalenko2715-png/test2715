// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A game's bundles at run time (docs/specs/content-bundles.md R15 to R19, R25, R26, R28, R30,
// R34, R42, R48, R54, R66): the build is a content pack holding the embedded bundles' files and
// manifests, as a player build ships them; the bundle files are written into a folder that
// stands in for data://bundles/. Every read goes through ContentFiles, as the engine's readers do.

#include <gtest/gtest.h>

#include "Engine.h"
#include "Scene.h"
#include "asset/AssetMap.h"
#include "audio/AudioImport.h"
#include "bundle/BundleCatalog.h"
#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleRuntime.h"
#include "bundle/BundleSigning.h"
#include "bundle/BundleSources.h"
#include "bundle/BundleState.h"
#include "bundle/Bundles.h"
#include "io/ContentFiles.h"
#include "io/File.h"
#include "io/FileData.h"
#include "io/JPak.h"
#include "io/ResourcePack.h"
#include "io/watch/FileWatcher.h"
#include "jobs/JobSystem.h"
#include "localization/Localization.h"
#include "manager/SceneManager.h"
#include "script/DataAsset.h"
#include "script/LuaContentViews.h"
#include "support/AllocationCounter.h"
#include "support/JobsTestUtil.h"
#include "texture/CookedTextures.h"
#include "thread/MainThreadQueue.h"
#include "thread/ResourceProgress.h"
#include "util/Sha256.h"

#include "TempDir.h"
#include "TestSystem.h"
#include "TestBundle.h"
#include "TestPack.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace BundleRuntimeTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;
using testsupport::TestBundleFile;
using testsupport::TestBundleSpec;

namespace {

    class BundleRuntimeTest : public ::testing::Test {
    protected:
        test::TempDir dir;
        std::unique_ptr<testsupport::ScopedContentPack> build;
        Ed25519Seed seed = testsupport::testSeed(7);
        std::vector<player::GameScene> registeredScenes;
        std::vector<player::GamePrefab> registeredPrefabs;
        std::vector<uint32_t> unregisteredScenes;
        // R19 When Mounted: the settings the runtime handed over, and what the game says of them
        std::vector<nlohmann::json> appliedSettings;
        LiveSettings liveSettings;
        double applyWaitSeconds = 20.0;

        std::filesystem::path folder() const { return dir.path() / "bundles"; }

        void SetUp() override {
            std::filesystem::create_directories(folder());
        }

        void TearDown() override {
            BundleRuntime::end();
            build.reset();
        }

        // the build: the base bundle embedded with `files`, which it holds all of
        void makeBuild(const std::map<std::string, std::string>& files) {
            makeBuild(files, baseManifest());
        }

        void makeBuild(const std::map<std::string, std::string>& files, BundleManifest base) {
            testsupport::TestEmbedded embedded;
            std::vector<std::string> held;
            for (const auto& [path, data] : files) held.push_back(path);
            embedded.manifests.push_back(std::move(base));
            embedded.heldPaths.push_back(held);
            build.reset();
            build = std::make_unique<testsupport::ScopedContentPack>(
                testsupport::embeddedContent(embedded, files, {ed25519PublicKey(seed)}, 100));
        }

        static BundleManifest baseManifest(uint64_t stamp = 100) {
            BundleManifest manifest = testsupport::testManifest("base", stamp);
            manifest.startScene = 1;
            manifest.scenes.push_back({1, "Menu", "scenes/1.jscn", {1}, {1}});
            manifest.settings = nlohmann::json::object();
            return manifest;
        }

        static PlayerCapabilities capabilities() {
            PlayerCapabilities out;
            out.contentMajor = 1;
            out.platform = "linux";
            out.shaderLanguage = "glsl410";
            out.textureFamilies = {"desktop"};
            return out;
        }

        BundleStart startBundles(bool allowUnsigned = false) {
            BundleStartOptions options;
            options.folder = folder();
            options.capabilities = capabilities();
            options.engineHooks = false;
            options.allowUnsigned = allowUnsigned;
            options.localization = "l10n/manifest.json";
            options.registerContent = [this](const std::vector<player::GameScene>& scenes, const std::vector<player::GamePrefab>& prefabs) {
                registeredScenes.insert(registeredScenes.end(), scenes.begin(), scenes.end());
                registeredPrefabs.insert(registeredPrefabs.end(), prefabs.begin(), prefabs.end());
            };
            options.unregisterScenes = [this](const std::vector<uint32_t>& scenes) {
                unregisteredScenes.insert(unregisteredScenes.end(), scenes.begin(), scenes.end());
            };
            options.applySettings = [this](const nlohmann::json& settings, const std::vector<std::string>&) {
                appliedSettings.push_back(settings);
                return liveSettings;
            };
            options.applyWaitSeconds = applyWaitSeconds;
            return BundleRuntime::start(options);
        }

        BundleStart restart(bool allowUnsigned = false) {
            BundleRuntime::end();
            return startBundles(allowUnsigned);
        }

        TestBundleSpec spec(const std::string& name, uint64_t stamp, std::vector<TestBundleFile> files) const {
            TestBundleSpec out;
            out.manifest = testsupport::testManifest(name, stamp);
            out.files = std::move(files);
            out.signer = seed;
            return out;
        }

        testsupport::TestBundle writeBundle(const std::string& fileName, TestBundleSpec bundle) const {
            testsupport::TestBundle made = testsupport::makeTestBundle(std::move(bundle));
            EXPECT_TRUE(testsupport::writeTestFile(folder() / fileName, made.bytes));
            return made;
        }

        static std::string content(const std::string& path) {
            std::vector<unsigned char> bytes;
            if (!ContentFiles::read(path, bytes)) return "<unreadable>";
            return std::string(bytes.begin(), bytes.end());
        }

        static std::string statusOf(const std::string& name) {
            const std::optional<BundleInfo> found = Bundles::get(name);
            return found ? found->status : "<unknown>";
        }

        // the status of the file of that name in Bundles.list()
        static std::string fileStatus(const std::string& name, int64_t stamp) {
            for (const BundleInfo& info : Bundles::list())
                if (info.name == name && info.stamp == stamp && info.source == "file") return info.status;
            return "<unknown>";
        }

        void flipByte(const std::string& fileName, uint64_t offset) const {
            std::fstream file(folder() / fileName, std::ios::in | std::ios::out | std::ios::binary);
            ASSERT_TRUE(file.good());
            file.seekg(static_cast<std::streamoff>(offset));
            char byte = 0;
            file.read(&byte, 1);
            byte = static_cast<char>(byte ^ 0x5A);
            file.seekp(static_cast<std::streamoff>(offset));
            file.write(&byte, 1);
        }
    };

    std::string readText(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // A verified mount applies at frame start and calls back before onUpdate.
    void advanceMountFrame() {
        jobs::drainMainQueue();
        MainThreadQueue::drain();
    }

    BundleMountOptions whenMountedOption() {
        BundleMountOptions options;
        options.apply = "when_mounted";
        return options;
    }

    LuaFile luaModule(std::vector<std::string> exports, bool singleCopy) {
        LuaFile file;
        file.exportsOpen = false;
        file.exports = std::move(exports);
        file.singleCopy = singleCopy;
        return file;
    }

    // a scene on screen while it lives, as Engine and SceneManager know one
    struct RunningScene {
        Scene scene;
        uint32_t id;
        explicit RunningScene(uint32_t sceneId): id(sceneId) {
            Engine::addSceneLayer(&scene);
            SceneManager::setScenePtr(id, &scene);
        }
        ~RunningScene() {
            Engine::removeAllScenes();
            SceneManager::setScenePtr(id, nullptr);
        }
        RunningScene(const RunningScene&) = delete;
        RunningScene& operator=(const RunningScene&) = delete;
    };

    // a bundle's own key as the game gives it: 64 hex digits
    std::string ownKeyText(const CipherKey& key) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (uint8_t byte : key) {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        return out;
    }

    constexpr const char* kCoin = "0123456789abcdef0123456789abcdef";
    constexpr const char* kEconomy = "lua/shared/Economy.lua";

}

// R34: a build without bundles/index.json runs no bundle code: no folder is read, no state is
// written, no layer or Lua view is installed, the content generation stays, every read is the build's
TEST_F(BundleRuntimeTest, ABuildWithoutABundleIndexDoesNothing) {
    testsupport::ScopedContentPack plain(testsupport::ScopedContentPack::Files{{"assets/menu.txt", "build"}});
    writeBundle("alpha.jbundle", spec("alpha", 200, {{"assets/menu.txt", "bundle"}}));
    const uint64_t generation = ContentFiles::generation();
    test::TestSystem::get().backupExclusions.clear();

    const BundleStart started = startBundles();

    EXPECT_FALSE(started.active);
    EXPECT_TRUE(test::TestSystem::get().backupExclusions.empty()) << "no folder is touched for the backups";
    EXPECT_FALSE(Bundles::enabled());
    EXPECT_FALSE(BundleRuntime::active());
    EXPECT_EQ(ResourcePack::contentLayer(), nullptr);
    EXPECT_EQ(luaContentViews(), nullptr);
    EXPECT_EQ(ContentFiles::generation(), generation);
    EXPECT_TRUE(Bundles::list().empty());
    EXPECT_FALSE(std::filesystem::exists(folder() / kStateFileName));
    EXPECT_EQ(content("asset://menu.txt"), "build");
    EXPECT_EQ(Bundles::mountNow("data://bundles/alpha.jbundle", {}).error.code, "not_available");
}

// R15, R28, R46: each file is verified at every start; what fails is not a candidate and says why
TEST_F(BundleRuntimeTest, FilesAreVerifiedAtEveryStart) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("alpha.jbundle", spec("alpha", 200, {{"assets/alpha.txt", "alpha"}}));
    TestBundleSpec unsigned_ = spec("beta", 200, {{"assets/beta.txt", "beta"}});
    unsigned_.signer.reset();
    writeBundle("beta.jbundle", unsigned_);
    const testsupport::TestBundle tampered = writeBundle("gamma.jbundle", spec("gamma", 200, {{"assets/gamma.txt", "gamma"}}));
    // a byte of the envelope (the build stamp), which the signature covers
    flipByte("gamma.jbundle", BundlePack::HEADER_BYTES);
    TestBundleSpec otherKey = spec("delta", 200, {{"assets/delta.txt", "delta"}});
    otherKey.signer = testsupport::testSeed(9);
    writeBundle("delta.jbundle", otherKey);
    TestBundleSpec android = spec("epsilon", 200, {{"assets/epsilon.txt", "epsilon"}});
    android.manifest.platform = "android";
    writeBundle("epsilon.jbundle", android);
    TestBundleSpec newer = spec("zeta", 200, {{"assets/zeta.txt", "zeta"}});
    newer.editManifest = [](nlohmann::json& json) { json["schemaVersion"] = BundleManifest::SCHEMA_MAJOR + 1; };
    writeBundle("zeta.jbundle", newer);
    const testsupport::TestBundle good = testsupport::makeTestBundle(spec("eta", 200, {{"assets/eta.txt", "eta"}}));
    ASSERT_TRUE(testsupport::writeTestFile(folder() / "eta.jbundle", std::vector<uint8_t>(good.bytes.begin(), good.bytes.begin() + 40)));

    ASSERT_TRUE(startBundles().active);
    EXPECT_EQ(statusOf("alpha"), "active");
    EXPECT_EQ(content("asset://alpha.txt"), "alpha");
    EXPECT_EQ(statusOf("beta"), "bad_signature");
    EXPECT_NE(Bundles::get("beta")->reason.find("--allow-unsigned-bundles"), std::string::npos) << Bundles::get("beta")->reason;
    EXPECT_EQ(content("asset://beta.txt"), "<unreadable>");
    EXPECT_EQ(statusOf("gamma"), "bad_signature");
    EXPECT_EQ(statusOf("delta"), "bad_signature");
    EXPECT_EQ(statusOf("epsilon"), "wrong_platform");
    EXPECT_EQ(statusOf("zeta"), "needs_app_update");
    EXPECT_EQ(fileStatus("eta.jbundle", 0), "corrupt");
    EXPECT_EQ(statusOf("base"), "active");

    // a Development Build started with --allow-unsigned-bundles takes the unsigned one
    restart(true);
    EXPECT_EQ(statusOf("beta"), "active");
    EXPECT_EQ(content("asset://beta.txt"), "beta");

    // a file changed between two starts is refused at the second (nothing is cached)
    flipByte("alpha.jbundle", BundlePack::HEADER_BYTES);
    restart();
    EXPECT_EQ(statusOf("alpha"), "bad_signature");
    EXPECT_EQ(content("asset://alpha.txt"), "<unreadable>");
    (void)tampered;
}

// R32: a game with bundles keeps data://bundles/ out of the device's backups (Apple's storage
// guidelines: content the game can download again is not backed up), at every start, before a
// file of it is there
TEST_F(BundleRuntimeTest, TheBundlesFolderIsKeptOutOfBackups) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    test::TestSystem::get().backupExclusions.clear();

    ASSERT_TRUE(startBundles().active);
    restart();

    const std::vector<std::string> expected(2, watch::pathToUtf8(folder()));
    EXPECT_EQ(test::TestSystem::get().backupExclusions, expected);
}

// R16: the copy of the newer build serves a path, whatever order the files come in
TEST_F(BundleRuntimeTest, TheNewestCopyOfAPathServesItInEitherOrder) {
    makeBuild({{"assets/shared.txt", "embedded"}});
    writeBundle("a-first.jbundle", spec("one", 200, {{"assets/shared.txt", "one", true}}));
    writeBundle("z-last.jbundle", spec("two", 300, {{"assets/shared.txt", "two"}}));
    startBundles();
    EXPECT_EQ(content("asset://shared.txt"), "two");

    writeBundle("a-first.jbundle", spec("one", 400, {{"assets/shared.txt", "one", true}}));
    restart();
    EXPECT_EQ(content("asset://shared.txt"), "one");
    uint64_t size = 0;
    ASSERT_TRUE(ContentFiles::size("asset://shared.txt", size));
    EXPECT_EQ(size, 3u);
    EXPECT_TRUE(ContentFiles::exists("asset://shared.txt"));
}

// R15, R17, R18: a newer base file replaces the embedded menu, its settings and scenes apply; an
// older one is superseded and the build's copy stays
TEST_F(BundleRuntimeTest, ANewerBaseFileReplacesTheEmbeddedOneAndAnOlderOneIsIgnored) {
    makeBuild({{"assets/menu.txt", "embedded"}, {"scenes/1.jscn", "scene"}});
    TestBundleSpec older = spec("base", 50, {{"assets/menu.txt", "older"}, {"scenes/1.jscn", "older scene"}});
    older.manifest = baseManifest(50);
    writeBundle("base-old.jbundle", older);
    BundleStart started = startBundles();
    EXPECT_EQ(content("asset://menu.txt"), "embedded");
    EXPECT_EQ(fileStatus("base", 50), "superseded");
    EXPECT_TRUE(started.settings.is_null()) << "the embedded base's settings are game.json's";
    EXPECT_TRUE(started.scenes.empty());
    EXPECT_EQ(started.startScene, 1u);

    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer"}, {"scenes/1.jscn", "newer scene"}});
    newer.manifest = baseManifest(500);
    newer.manifest.settings = nlohmann::json{{"title", "Newer"}};
    writeBundle("base-new.jbundle", newer);
    started = restart();
    EXPECT_EQ(content("asset://menu.txt"), "newer");
    EXPECT_EQ(content("content://scenes/1.jscn"), "newer scene");
    EXPECT_EQ(fileStatus("base", 500), "active");
    EXPECT_EQ(started.settings.value("title", std::string()), "Newer");
    ASSERT_EQ(started.scenes.size(), 1u);
    EXPECT_EQ(started.scenes[0].name, "Menu");
}

// R26: a folder lists the union of what the build and the active bundles hold, each name once
TEST_F(BundleRuntimeTest, AFolderListsEveryActiveBundlesEntries) {
    makeBuild({{"assets/dir/a.txt", "a"}, {"assets/dir/both.txt", "build"}});
    writeBundle("extra.jbundle", spec("extra", 200, {{"assets/dir/b.txt", "b"}, {"assets/dir/both.txt", "bundle"}, {"assets/dir/sub/c.txt", "c"}}));
    startBundles();
    std::vector<ContentFiles::Entry> entries;
    ASSERT_TRUE(ContentFiles::list("asset://dir", entries));
    std::vector<std::string> names;
    for (const ContentFiles::Entry& entry : entries) names.push_back(entry.name + (entry.folder ? "/" : ""));
    EXPECT_EQ(names, (std::vector<std::string>{"a.txt", "b.txt", "both.txt", "sub/"}));
    EXPECT_EQ(content("asset://dir/both.txt"), "bundle");
}

// R26: the indexes read once are merged over the active bundles, the newest entry winning per key
TEST_F(BundleRuntimeTest, IndexesAreMergedOverTheActiveBundles) {
    CookedTextures::setProvider(nullptr, "");
    CookedTextures::reset();
    DataAsset::setIndexProvider(nullptr);
    const AssetMap::Resolver* resolver = AssetMap::getResolver();
    AssetMap::setResolver(nullptr);
    AssetMap::reset();

    auto textures = [](int width, const char* only) {
        return nlohmann::json{{"textures", {{"both.png", {{"file", "both.ktx2"}, {"width", width}}}, {only, {{"file", "x.ktx2"}, {"width", 1}}}}}}.dump();
    };
    auto dataAssets = [](const char* only, const char* module) {
        DataAsset::Index index;
        index.classes[only].module = std::string(only) + ".lua";
        index.classes["Both"].module = module;
        return DataAsset::encodeIndex(index);
    };
    auto audio = [](const char* only, double gain) {
        return nlohmann::json{{"format", AudioImportTable::FORMAT}, {"version", 1},
                              {"clips", {{"both.wav", {{"gain_db", gain}}}, {only, {{"gain_db", -1.0}}}}}}.dump();
    };
    const Guid baseGuid = Guid::parse("11111111111111111111111111111111");
    const Guid bothGuid = Guid::parse("22222222222222222222222222222222");
    const Guid bonusGuid = Guid::parse("33333333333333333333333333333333");
    auto assetMap = [&](const Guid& only, const char* onlyPath, const char* bothPath) {
        const std::vector<uint8_t> bytes = AssetMap::encode({{only, AssetType::Unknown, false, onlyPath}, {bothGuid, AssetType::Unknown, false, bothPath}});
        return std::string(bytes.begin(), bytes.end());
    };
    makeBuild({{"assets/je-cooked/desktop/index.json", textures(1, "base.png")},
               {"assets/je-dataassets.json", dataAssets("BaseItem", "old.lua")},
               {"assets/je-audio-imports.json", audio("base.wav", -2.0)},
               {"assets/assetmap.bin", assetMap(baseGuid, "base.png", "old/both.png")}});
    writeBundle("bonus.jbundle", spec("bonus", 200, {{"assets/je-cooked/desktop/index.json", textures(2, "bonus.png")},
                                                      {"assets/je-dataassets.json", dataAssets("BonusItem", "new.lua")},
                                                      {"assets/je-audio-imports.json", audio("bonus.wav", -6.0)},
                                                      {"assets/assetmap.bin", assetMap(bonusGuid, "bonus.png", "new/both.png")}}));
    startBundles();

    CookedTextureEntry entry;
    ASSERT_TRUE(CookedTextures::find("base.png", entry));
    ASSERT_TRUE(CookedTextures::find("bonus.png", entry));
    ASSERT_TRUE(CookedTextures::find("both.png", entry));
    EXPECT_EQ(entry.width, 2);

    const DataAsset::Index& index = DataAsset::index();
    EXPECT_TRUE(index.classes.count("BaseItem"));
    EXPECT_TRUE(index.classes.count("BonusItem"));
    ASSERT_TRUE(index.classes.count("Both"));
    EXPECT_EQ(index.classes.at("Both").module, "new.lua");

    ASSERT_TRUE(AudioImportTable::load(AudioImportTable::FILE_NAME));
    EXPECT_TRUE(AudioImportTable::find("base.wav").has_value());
    EXPECT_TRUE(AudioImportTable::find("bonus.wav").has_value());
    ASSERT_TRUE(AudioImportTable::find("both.wav").has_value());
    EXPECT_FLOAT_EQ(AudioImportTable::find("both.wav")->gainDb, -6.0f);

    std::string path;
    EXPECT_TRUE(AssetMap::findPath(baseGuid, path));
    EXPECT_TRUE(AssetMap::findPath(bonusGuid, path));
    ASSERT_TRUE(AssetMap::findPath(bothGuid, path));
    EXPECT_EQ(path, "new/both.png");

    AudioImportTable::clear();
    CookedTextures::reset();
    AssetMap::reset();
    AssetMap::setResolver(resolver);
}

// R48: the String Tables are the union of the active bundles' namespaces, a namespace two hold
// whole from the newer
TEST_F(BundleRuntimeTest, StringTablesAreMergedByNamespace) {
    Localization::resetForTesting();
    auto manifestOf = [](std::vector<std::pair<std::string, std::string>> namespaces) {
        LocalizationManifest manifest;
        manifest.languages = {"en"};
        for (const auto& [name, file] : namespaces) {
            LocalizationNamespace ns;
            ns.name = name;
            ns.sourceLanguage = "en";
            ns.files["en"] = file;
            manifest.namespaces.push_back(ns);
        }
        return manifest.toJson();
    };
    BundleManifest base = baseManifest();
    base.stringTables["menu"] = {"assets/l10n/menu.en.json"};
    base.stringTables["shared"] = {"assets/l10n/shared-base.en.json"};
    makeBuild({{"assets/l10n/manifest.json", manifestOf({{"menu", "l10n/menu.en.json"}, {"shared", "l10n/shared-base.en.json"}})}}, base);
    TestBundleSpec mini = spec("mini", 200, {{"assets/l10n/manifest.json", manifestOf({{"mini", "l10n/mini.en.json"}, {"shared", "l10n/shared-mini.en.json"}})}});
    mini.manifest.stringTables["mini"] = {"assets/l10n/mini.en.json"};
    mini.manifest.stringTables["shared"] = {"assets/l10n/shared-mini.en.json"};
    writeBundle("mini.jbundle", mini);
    startBundles();

    BundleRuntime::applyLocalization("l10n/manifest.json");
    std::map<std::string, std::string> files;
    for (const LocalizationNamespace& ns : Localization::getManifest().namespaces) files[ns.name] = ns.files.at("en");
    EXPECT_EQ(files, (std::map<std::string, std::string>{{"menu", "l10n/menu.en.json"},
                                                          {"mini", "l10n/mini.en.json"},
                                                          {"shared", "l10n/shared-mini.en.json"}}));
    Localization::resetForTesting();
}

// R19 At Next Start: a new name is active at once (its scenes register, its paths read); a newer
// build of an active one waits for the next start; what was served does not change
TEST_F(BundleRuntimeTest, MountingAddsANewBundleNowAndANewerBuildAtTheNextStart) {
    makeBuild({{"assets/menu.txt", "embedded"}, {"assets/shared.txt", "embedded"}});
    startBundles();
    TestBundleSpec mini = spec("minigame", 200, {{"assets/mini.txt", "mini"}, {"assets/shared.txt", "mini's"}, {"scenes/9.jscn", "scene"}});
    mini.manifest.scenes.push_back({9, "Mini", "scenes/9.jscn", {9}, {9}});
    mini.manifest.prefabs.push_back({"0123456789abcdef0123456789abcdef", "prefabs/Coin", "prefabs/0123456789abcdef0123456789abcdef.jpfb"});
    writeBundle("minigame.jbundle", mini);
    EXPECT_EQ(content("asset://mini.txt"), "<unreadable>");

    const uint64_t generation = ContentFiles::generation();
    BundleMountResult mounted = Bundles::mountNow("data://bundles/minigame.jbundle", {});
    EXPECT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(mounted.status, "active");
    EXPECT_EQ(mounted.activated, (std::vector<std::string>{"minigame"}));
    EXPECT_EQ(mounted.scenes, (std::vector<std::string>{"Mini"}));
    EXPECT_NE(ContentFiles::generation(), generation);
    EXPECT_EQ(content("asset://mini.txt"), "mini");
    EXPECT_EQ(content("asset://shared.txt"), "embedded") << "a path already served keeps its copy until the next start";
    ASSERT_EQ(registeredScenes.size(), 1u);
    EXPECT_EQ(registeredScenes[0].id, 9u);
    ASSERT_EQ(registeredPrefabs.size(), 1u);
    EXPECT_EQ(statusOf("minigame"), "active");
    EXPECT_FALSE(Bundles::mountNow("data://bundles/minigame.jbundle", {}).error) << "the same build again is no error";

    TestBundleSpec newerBase = spec("base", 500, {{"assets/menu.txt", "newer"}});
    newerBase.manifest = baseManifest(500);
    writeBundle("base.jbundle", newerBase);
    mounted = Bundles::mountNow("data://bundles/base.jbundle", {});
    EXPECT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(mounted.status, "pending_restart");
    EXPECT_EQ(mounted.waitingForRestart, (std::vector<std::string>{"base"}));
    EXPECT_EQ(content("asset://menu.txt"), "embedded");
    EXPECT_EQ(fileStatus("base", 500), "pending_restart");

    restart();
    EXPECT_EQ(content("asset://menu.txt"), "newer");
    EXPECT_EQ(content("asset://shared.txt"), "mini's");

    EXPECT_EQ(Bundles::mountNow("data://other/minigame.jbundle", {}).error.code, "not_in_bundle_directory");
    EXPECT_EQ(Bundles::mountNow("data://bundles/../minigame.jbundle", {}).error.code, "not_in_bundle_directory");
    // When Mounted: the build already active again changes nothing
    BundleMountOptions whenMounted;
    whenMounted.apply = "when_mounted";
    const BundleMountResult again = Bundles::mountNow("data://bundles/minigame.jbundle", whenMounted);
    EXPECT_FALSE(again.error) << again.error.message;
    EXPECT_EQ(again.status, "active");
    EXPECT_TRUE(again.activated.empty());
}

// R19, R36: Bundles.mount verifies on a job and calls back on the main thread
TEST_F(BundleRuntimeTest, MountCallsBackOnTheMainThreadQueue) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    startBundles();
    writeBundle("later.jbundle", spec("later", 200, {{"assets/later.txt", "later"}}));
    bool called = false;
    BundleMountResult got;
    testsupport::SingleBackgroundSlot background;
    Bundles::mount("data://bundles/later.jbundle", {}, [&](const BundleMountResult& result) {
        called = true;
        got = result;
    });
    background.drain();
    EXPECT_FALSE(called);
    MainThreadQueue::drain();
    ASSERT_TRUE(called);
    EXPECT_FALSE(got.error) << got.error.message;
    EXPECT_EQ(content("asset://later.txt"), "later");

    bool refused = false;
    Bundles::mount("data://bundles/missing.jbundle", {}, [&](const BundleMountResult& result) { refused = result.error.code == "corrupt"; });
    called = false;
    Bundles::mount("data://elsewhere.jbundle", {}, [&](const BundleMountResult& result) {
        called = true;
        got = result;
    });
    background.drain();
    MainThreadQueue::drain();
    EXPECT_TRUE(called);
    EXPECT_TRUE(refused) << "a file that is not there cannot be opened";
    EXPECT_EQ(got.error.code, "not_in_bundle_directory");
}

// R52, R54: a bundle with a key of its own is locked until the game gives the key; a wrong key is
// bad_key; the key is in no file afterwards; remember needs the project content key
TEST_F(BundleRuntimeTest, ABundleWithItsOwnKeyIsLockedUntilUnlocked) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    CipherKey key{};
    for (size_t i = 0; i < key.size(); i++) key[i] = static_cast<uint8_t>(i * 13 + 1);
    const std::string keyText = [&]() {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (uint8_t byte : key) {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        return out;
    }();
    TestBundleSpec secret = spec("secret", 200, {{"assets/secret.txt", "secret", true}});
    secret.ownKey = key;
    writeBundle("secret.jbundle", secret);
    startBundles();
    EXPECT_EQ(statusOf("secret"), "locked");
    EXPECT_EQ(content("asset://secret.txt"), "<unreadable>");

    BundleFileInfo info;
    ASSERT_FALSE(Bundles::info("data://bundles/secret.jbundle", info));
    EXPECT_TRUE(info.locked);
    EXPECT_EQ(info.name, "secret");
    EXPECT_EQ(info.stamp, 200);
    EXPECT_TRUE(info.scenes.empty()) << "a locked file tells its envelope only";

    std::string wrong = keyText;
    wrong[0] = wrong[0] == '0' ? '1' : '0';
    EXPECT_EQ(Bundles::unlock("secret", wrong, false).error.code, "bad_key");
    EXPECT_EQ(Bundles::unlock("secret", "not hex", false).error.code, "bad_key");
    EXPECT_EQ(Bundles::unlock("secret", keyText, true).error.code, "not_available") << "no project key to keep it with";
    EXPECT_EQ(statusOf("secret"), "bad_key");

    const BundleMountResult unlocked = Bundles::unlock("secret", keyText, false);
    EXPECT_FALSE(unlocked.error) << unlocked.error.message;
    EXPECT_EQ(statusOf("secret"), "active");
    EXPECT_EQ(content("asset://secret.txt"), "secret");

    // the same through mount's key option
    CipherKey second = key;
    second[0] ^= 0xFF;
    TestBundleSpec vault = spec("vault", 200, {{"assets/vault.txt", "vault"}});
    vault.ownKey = second;
    writeBundle("vault.jbundle", vault);
    BundleMountOptions withKey;
    withKey.key = std::string(keyText);
    withKey.key[0] = "0123456789abcdef"[second[0] >> 4];
    withKey.key[1] = "0123456789abcdef"[second[0] & 15];
    const BundleMountResult mounted = Bundles::mountNow("data://bundles/vault.jbundle", withKey);
    EXPECT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(content("asset://vault.txt"), "vault");

    // without remember the key was never written: the next start has it locked again
    BundleRuntime::end();
    for (const auto& entry : std::filesystem::directory_iterator(folder()))
        EXPECT_EQ(readText(entry.path()).find(keyText), std::string::npos) << entry.path();
    startBundles();
    EXPECT_EQ(statusOf("secret"), "locked");
}

// R28: an entry changed after a good start fails its read and marks its bundle corrupt
TEST_F(BundleRuntimeTest, AnEntryThatFailsItsHashMarksTheBundleCorrupt) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    const testsupport::TestBundle made = writeBundle("alpha.jbundle", spec("alpha", 200, {{"assets/x.txt", "the bytes"}, {"assets/y.txt", "fine"}}));
    startBundles();
    ASSERT_EQ(statusOf("alpha"), "active");
    flipByte("alpha.jbundle", made.offsets.at("assets/x.txt"));
    EXPECT_EQ(content("asset://x.txt"), "<unreadable>");
    const std::optional<BundleInfo> alpha = Bundles::get("alpha");
    ASSERT_TRUE(alpha.has_value());
    EXPECT_EQ(alpha->status, "corrupt");
    EXPECT_NE(alpha->reason.find("assets/x.txt"), std::string::npos) << alpha->reason;
    EXPECT_EQ(content("asset://y.txt"), "fine");
}

TEST_F(BundleRuntimeTest, MountingACompressedCopyKeepsTheSharedLuaModule) {
    const std::string path = "lua/shared/Popup.lua";
    const std::string source = "local M = {} function M.clear() M.ui = nil end return M";
    BundleManifest base = baseManifest();
    base.lua[path].sha256 = sha256Hex(source);
    makeBuild({{path, source}}, base);
    ASSERT_TRUE(startBundles().active);
    LuaChunkSource initial;
    ASSERT_NE(luaContentViews(), nullptr);
    ASSERT_TRUE(luaContentViews()->readLua(-1, "shared/Popup.lua", initial));

    TestBundleSpec game = spec("game", 200, {{path, source, true}});
    game.manifest.lua[path].sha256 = sha256Hex(source);
    writeBundle("game.jbundle", game);
    const auto same = Bundles::mountNow("data://bundles/game.jbundle", whenMountedOption());
    ASSERT_FALSE(same.error) << same.error.message;
    EXPECT_TRUE(same.replaced.empty());
    LuaChunkSource compressed;
    ASSERT_TRUE(luaContentViews()->readLua(-1, "shared/Popup.lua", compressed));
    EXPECT_NE(compressed.bundle, initial.bundle);
    EXPECT_EQ(compressed.identity, initial.identity);
    EXPECT_EQ(compressed.bytes, initial.bytes);

    CipherKey key{};
    ASSERT_TRUE(randomBytes(key));
    game.ownKey = key;
    game.manifest.buildStamp = 250;
    writeBundle("encrypted.jbundle", game);
    auto unlocked = whenMountedOption();
    unlocked.key = ownKeyText(key);
    const auto protectedCopy = Bundles::mountNow("data://bundles/encrypted.jbundle", unlocked);
    ASSERT_FALSE(protectedCopy.error) << protectedCopy.error.message;
    EXPECT_TRUE(protectedCopy.replaced.empty());
    LuaChunkSource encrypted;
    ASSERT_TRUE(luaContentViews()->readLua(-1, "shared/Popup.lua", encrypted));
    EXPECT_NE(encrypted.bundle, compressed.bundle);
    EXPECT_EQ(encrypted.identity, initial.identity);
    EXPECT_EQ(encrypted.bytes, initial.bytes);

    const std::string revised = "return {version=2}";
    TestBundleSpec update = spec("game", 300, {{path, revised, true}});
    update.manifest.lua[path].sha256 = sha256Hex(revised);
    writeBundle("update.jbundle", update);
    const auto changed = Bundles::mountNow("data://bundles/update.jbundle", whenMountedOption());
    ASSERT_FALSE(changed.error) << changed.error.message;
    EXPECT_EQ(changed.replaced, std::vector<std::string>{path});
    LuaChunkSource latest;
    ASSERT_TRUE(luaContentViews()->readLua(-1, "shared/Popup.lua", latest));
    EXPECT_NE(latest.identity, initial.identity);
}

// R21: the Lua views give the newest copy, and an older bundle broken against it its own
TEST_F(BundleRuntimeTest, LuaViewsGiveEachBundleTheCopyItRuns) {
    BundleManifest base = baseManifest();
    base.lua["lua/shared/Economy.lua"].exportsOpen = false;
    base.lua["lua/shared/Economy.lua"].exports = {"coins"};
    makeBuild({{"lua/shared/Economy.lua", "return {coins = 1}"}}, base);
    TestBundleSpec old = spec("old", 200, {{"lua/shared/Economy.lua", "return {oldName = 1}"}, {"lua/old/Main.lua", "x"}});
    old.manifest.lua["lua/shared/Economy.lua"].exportsOpen = false;
    old.manifest.lua["lua/shared/Economy.lua"].exports = {"oldName"};
    old.manifest.lua["lua/old/Main.lua"].uses["lua/shared/Economy.lua"] = {"oldName"};
    old.manifest.scenes.push_back({77, "Old", "scenes/77.jscn", {77}, {77}});
    writeBundle("old.jbundle", old);
    TestBundleSpec newer = spec("newer", 300, {{"lua/shared/Economy.lua", "return {newName = 1}"}});
    newer.manifest.lua["lua/shared/Economy.lua"].exportsOpen = false;
    newer.manifest.lua["lua/shared/Economy.lua"].exports = {"newName"};
    writeBundle("newer.jbundle", newer);
    startBundles();

    LuaContentViews* views = luaContentViews();
    ASSERT_NE(views, nullptr);
    LuaChunkSource newest;
    ASSERT_TRUE(views->readLua(-1, "shared/Economy.lua", newest));
    EXPECT_EQ(std::string(newest.bytes.begin(), newest.bytes.end()), "return {newName = 1}");
    const int oldBundle = views->bundleOfScene(77);
    ASSERT_GE(oldBundle, 0);
    LuaChunkSource own;
    ASSERT_TRUE(views->readLua(oldBundle, "shared/Economy.lua", own));
    EXPECT_EQ(std::string(own.bytes.begin(), own.bytes.end()), "return {oldName = 1}");
    EXPECT_EQ(own.bundle, oldBundle);
    EXPECT_NE(own.identity, newest.identity);
    EXPECT_EQ(views->bundleOfScene(12345), -1);
    LuaChunkSource none;
    EXPECT_FALSE(views->readLua(-1, "nowhere.lua", none));
    const std::optional<BundleInfo> info = Bundles::get("old");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->privateModules, (std::vector<std::string>{"lua/shared/Economy.lua"}));

    const uint64_t generation = views->generation();
    writeBundle("extra.jbundle", spec("extra", 400, {{"assets/extra.txt", "x"}}));
    EXPECT_FALSE(Bundles::mountNow("data://bundles/extra.jbundle", {}).error);
    EXPECT_NE(views->generation(), generation);
}

// R30, R31: a new bundle that fails two starts is disabled and the embedded build runs again;
// Bundles.enable retries it; a healthy start deletes the file it replaced
TEST_F(BundleRuntimeTest, StartupProtectionDisablesABundleThatFailsTwoStarts) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    TestBundleSpec broken = spec("base", 500, {{"assets/menu.txt", "broken"}});
    broken.manifest = baseManifest(500);
    writeBundle("base.jbundle", broken);

    for (int start = 0; start < 2; start++) {
        startBundles();
        EXPECT_EQ(content("asset://menu.txt"), "broken") << start;
        BundleRuntime::scriptError(1.0);
        BundleRuntime::end();
    }
    startBundles();
    EXPECT_EQ(content("asset://menu.txt"), "embedded");
    EXPECT_EQ(fileStatus("base", 500), "disabled");

    EXPECT_FALSE(Bundles::enable("base"));
    restart();
    EXPECT_EQ(content("asset://menu.txt"), "broken");
    BundleRuntime::cleanExit();

    // a healthy start lets the older build's file go
    TestBundleSpec fixed = spec("base", 600, {{"assets/menu.txt", "fixed"}});
    fixed.manifest = baseManifest(600);
    writeBundle("base-fixed.jbundle", fixed);
    restart();
    EXPECT_EQ(content("asset://menu.txt"), "fixed");
    BundleRuntime::startSceneLoaded(0.0);
    BundleRuntime::tick(kHealthyWindowSeconds - 1.0);
    EXPECT_TRUE(std::filesystem::exists(folder() / "base.jbundle"));
    BundleRuntime::tick(kHealthyWindowSeconds + 1.0);
    EXPECT_FALSE(std::filesystem::exists(folder() / "base.jbundle"));
    EXPECT_TRUE(std::filesystem::exists(folder() / "base-fixed.jbundle"));
}

// R31: the app catches up with a download that already passed probation on the previous build.
TEST_F(BundleRuntimeTest, AHealthyAppUpdateReleasesDownloadsItNowEmbeds) {
    makeBuild({{"assets/menu.txt", "old"}}, baseManifest(50));
    writeBundle("base.jbundle", spec("base", 100, {{"assets/menu.txt", "menu"}}));
    writeBundle("extra.jbundle", spec("extra", 200, {{"assets/extra.txt", "extra"}}));
    ASSERT_TRUE(startBundles().active);
    ASSERT_EQ(fileStatus("base", 100), "active");
    ASSERT_TRUE(Bundles::markHealthy());
    BundleRuntime::end();

    makeBuild({{"assets/menu.txt", "menu"}});
    writeBundle("older.jbundle", spec("base", 80, {{"assets/menu.txt", "older"}}));
    TestBundleSpec unsignedFile = spec("base", 60, {{"assets/menu.txt", "unsigned"}});
    unsignedFile.signer.reset();
    writeBundle("unsigned.jbundle", unsignedFile);
    ASSERT_TRUE(startBundles().active);
    ASSERT_EQ(fileStatus("base", 100), "superseded");
    ASSERT_EQ(fileStatus("base", 80), "superseded");
    BundleRuntime::startSceneLoaded(0.0);
    BundleRuntime::scriptError(1.0);
    BundleRuntime::tick(kHealthyWindowSeconds + 1.0);
    EXPECT_TRUE(std::filesystem::exists(folder() / "base.jbundle"));
    EXPECT_TRUE(std::filesystem::exists(folder() / "older.jbundle"));

    ASSERT_TRUE(restart().active);
    BundleRuntime::startSceneLoaded(0.0);
    BundleRuntime::tick(kHealthyWindowSeconds - 1.0);
    EXPECT_TRUE(std::filesystem::exists(folder() / "base.jbundle"));
    BundleRuntime::tick(kHealthyWindowSeconds + 1.0);
    EXPECT_FALSE(std::filesystem::exists(folder() / "base.jbundle"));
    EXPECT_FALSE(std::filesystem::exists(folder() / "older.jbundle"));
    EXPECT_EQ(fileStatus("base", 100), "<unknown>");
    EXPECT_EQ(content("asset://menu.txt"), "menu");
    EXPECT_TRUE(std::filesystem::exists(folder() / "unsigned.jbundle"));
    EXPECT_TRUE(std::filesystem::exists(folder() / "extra.jbundle"));
    EXPECT_EQ(content("asset://extra.txt"), "extra");
}

TEST_F(BundleRuntimeTest, AppCleanupKeepsADownloadThatArrivedDuringStartup) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("old.jbundle", spec("base", 80, {{"assets/menu.txt", "older"}}));
    writeBundle("base.jbundle", spec("base", 90, {{"assets/menu.txt", "old"}}));
    ASSERT_TRUE(startBundles().active);
    ASSERT_EQ(fileStatus("base", 90), "superseded");
    writeBundle("base.jbundle", spec("base", 200, {{"assets/menu.txt", "new"}}));
    EXPECT_FALSE(Bundles::markHealthy()) << "no bundle was on probation";
    EXPECT_FALSE(std::filesystem::exists(folder() / "old.jbundle"));
    ASSERT_TRUE(std::filesystem::exists(folder() / "base.jbundle"));
    ASSERT_TRUE(restart().active);
    EXPECT_EQ(fileStatus("base", 200), "active");
    EXPECT_EQ(content("asset://menu.txt"), "new");
}

// Startup cleanup must not claim either a later download or a replacement already registered
// for the next start. Both can arrive at paths previously occupied by fallback files.
TEST_F(BundleRuntimeTest, HealthyDownloadOnlyRetiresTheFallbackItStartedWith) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("old.jbundle", spec("base", 110, {{"assets/menu.txt", "old"}}));
    writeBundle("pending.jbundle", spec("base", 120, {{"assets/menu.txt", "older"}}));
    writeBundle("current.jbundle", spec("base", 200, {{"assets/menu.txt", "current"}}));
    ASSERT_TRUE(startBundles().active);
    ASSERT_EQ(fileStatus("base", 110), "superseded");
    ASSERT_EQ(fileStatus("base", 120), "superseded");
    ASSERT_EQ(fileStatus("base", 200), "active");

    writeBundle("old.jbundle", spec("base", 300, {{"assets/menu.txt", "new"}}));
    writeBundle("pending.jbundle", spec("base", 400, {{"assets/menu.txt", "later"}}));
    const auto mounted = Bundles::mountNow("data://bundles/pending.jbundle", {});
    ASSERT_FALSE(mounted.error) << mounted.error.message;
    ASSERT_EQ(mounted.status, "pending_restart");
    ASSERT_TRUE(Bundles::markHealthy());
    EXPECT_TRUE(std::filesystem::exists(folder() / "old.jbundle"));
    EXPECT_TRUE(std::filesystem::exists(folder() / "pending.jbundle"));
    EXPECT_EQ(fileStatus("base", 400), "pending_restart");
    EXPECT_EQ(content("asset://menu.txt"), "current");

    ASSERT_TRUE(restart().active);
    EXPECT_EQ(fileStatus("base", 300), "superseded");
    EXPECT_EQ(fileStatus("base", 400), "active");
    EXPECT_EQ(content("asset://menu.txt"), "later");
    ASSERT_TRUE(Bundles::markHealthy());
    EXPECT_FALSE(std::filesystem::exists(folder() / "old.jbundle"));
    EXPECT_FALSE(std::filesystem::exists(folder() / "current.jbundle"));
    EXPECT_TRUE(std::filesystem::exists(folder() / "pending.jbundle"));
}

// R25: only the Android index the player reads can supply a downloaded texture.
TEST_F(BundleRuntimeTest, AndroidChecksTheTextureFamilyInUseBeforeMounting) {
    struct ResetProvider {
        ~ResetProvider() { CookedTextures::setProvider(nullptr, ""); }
    } reset;
    auto provider = [](const std::string&, CookedTextureEntry&) { return false; };
    CookedTextures::setProvider(provider, "android_etc2");
    BundleManifest base = baseManifest();
    base.platform = "android";
    base.textureFamilies = {"mobile", "android_etc2"};
    makeBuild({{"assets/menu.txt", "embedded"}}, base);
    BundleStartOptions options;
    options.folder = folder();
    options.engineHooks = false;
    options.capabilities = capabilities();
    options.capabilities->platform = "android";
    options.capabilities->textureFamilies = base.textureFamilies;
    ASSERT_TRUE(BundleRuntime::start(options).active);

    TestBundleSpec game = spec("game", 200, {{"assets/game.txt", "game"}});
    game.manifest.platform = "android";
    game.manifest.textureFamilies = {"mobile"};
    writeBundle("game.jbundle", game);
    const std::string path = "data://bundles/game.jbundle";
    BundleFileInfo info;
    ASSERT_FALSE(Bundles::info(path, info));
    EXPECT_FALSE(info.compatible);
    EXPECT_NE(info.reason.find("android_etc2"), std::string::npos);
    EXPECT_EQ(Bundles::mountNow(path, {}).error.code, "wrong_platform");
    EXPECT_EQ(Bundles::mountNow(path, whenMountedOption()).error.code, "wrong_platform");
    EXPECT_EQ(content("asset://game.txt"), "<unreadable>");

    BundleRuntime::end();
    ASSERT_TRUE(BundleRuntime::start(options).active);
    EXPECT_EQ(statusOf("game"), "wrong_platform");
    EXPECT_EQ(statusOf("base"), "active");
    EXPECT_EQ(content("asset://game.txt"), "<unreadable>");
    CookedTextures::setProvider(provider, "mobile");
    ASSERT_FALSE(Bundles::info(path, info));
    EXPECT_TRUE(info.compatible);
    CookedTextures::setProvider(provider, "android_etc2");
    game.manifest.textureFamilies.push_back("android_etc2");
    game.manifest.buildStamp++;
    writeBundle("both.jbundle", game);
    ASSERT_FALSE(Bundles::mountNow("data://bundles/both.jbundle", whenMountedOption()).error);
    EXPECT_EQ(content("asset://game.txt"), "game");
}

// R66: a signed catalog compared with what is installed; an unsigned one is refused
TEST_F(BundleRuntimeTest, CompareReadsASignedCatalogAgainstWhatIsInstalled) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("mini.jbundle", spec("mini", 300, {{"assets/mini.txt", "mini"}}));
    // the catalog's build of gamma is on the device and refused there: not to be downloaded again
    TestBundleSpec gamma = spec("gamma", 400, {{"assets/gamma.txt", "gamma"}});
    gamma.manifest.platform = "android";
    writeBundle("gamma-400.jbundle", gamma);
    startBundles();

    BundleCatalog catalog;
    catalog.platform = "linux";
    catalog.shaderLanguage = "glsl410";
    auto entry = [](const std::string& name, int64_t stamp, const std::string& format) {
        CatalogEntry out;
        out.name = name;
        out.stamp = stamp;
        out.file = name + "-linux.jbundle";
        out.contentFormat = format;
        return out;
    };
    catalog.entries = {entry("base", 500, "1.15"), entry("mini", 300, "1.15"), entry("next", 900, "2.0"), entry("other", 100, "1.15"),
                       entry("gamma", 400, "1.15"), entry("phone", 600, "1.15")};
    catalog.entries.back().textureFamilies = {"mobile"};
    const std::string text = catalog.toJson();
    std::vector<uint8_t> file = encodeCatalogFile(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), 0, CipherNonce{});
    const std::vector<uint8_t> unsignedFile = file;
    setCatalogSignature(file, keyId(ed25519PublicKey(seed)), Ed25519Signature{});
    const Sha256::Digest digest = catalogSignedDigest(file);
    setCatalogSignature(file, keyId(ed25519PublicKey(seed)), ed25519Sign(seed, std::span<const uint8_t>(digest.data(), digest.size())));

    std::vector<BundleCompareRow> rows;
    ASSERT_FALSE(Bundles::compare(file, rows));
    std::map<std::string, std::string> status;
    for (const BundleCompareRow& row : rows) status[row.name] = row.status + (row.code.empty() ? "" : ":" + row.code);
    EXPECT_EQ(status, (std::map<std::string, std::string>{{"base", "update_available"},
                                                           {"mini", "up_to_date"},
                                                           {"next", "incompatible:needs_app_update"},
                                                           {"other", "not_installed"},
                                                           {"phone", "incompatible:wrong_platform"},
                                                           {"gamma", "installed_unusable:wrong_platform"}}));
    for (const BundleCompareRow& row : rows) {
        // one download target per build, beside the file in use (R31)
        EXPECT_EQ(row.path, "data://bundles/" + row.name + "-" + std::to_string(row.catalogStamp) + ".jbundle");
        if (row.name == "mini") {
            EXPECT_EQ(row.installedStatus, "active");
        }
        if (row.name == "gamma") {
            EXPECT_EQ(row.installedStatus, "wrong_platform");
        }
        if (row.name == "other") {
            EXPECT_EQ(row.installedStatus, "");
        }
    }

    EXPECT_EQ(Bundles::compare(unsignedFile, rows).code, "bad_signature");
    ASSERT_TRUE(testsupport::writeTestFile(dir.path() / "catalog.jcatalog", file));
    EXPECT_FALSE(Bundles::compareFile("data://catalog.jcatalog", rows));
    EXPECT_EQ(rows.size(), 6u);
}

// R19 When Mounted: a newer base mounted while the game runs serves its copies at once (the
// content generation moves), its new and replaced scenes and prefabs register, a scene it dropped
// stops loading, the settings that now apply go to the game, and what only the build's older base
// held is no longer read
TEST_F(BundleRuntimeTest, WhenMountedBringsTheRunningGameToTheNewTable) {
    SceneManager::clearAll();
    BundleManifest base = baseManifest();
    base.scenes.push_back({2, "Shop", "scenes/2.jscn", {2}, {2}});
    base.prefabs.push_back({kCoin, "prefabs/Coin", "prefabs/coin.jpfb"});
    makeBuild({{"assets/menu.txt", "embedded"}, {"assets/old.txt", "old"}, {"assets/same.txt", "same"}, {"scenes/1.jscn", "menu scene"},
               {"scenes/2.jscn", "shop scene"}, {"prefabs/coin.jpfb", "coin"}},
              base);
    startBundles();
    liveSettings.applied = {"tags"};
    liveSettings.waitsForRestart = {"physics3D"};
    liveSettings.localization = "l10n/manifest.json";

    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer", true}, {"assets/same.txt", "same"}, {"assets/added.txt", "added"},
                                              {"scenes/1.jscn", "newer menu scene"}, {"scenes/3.jscn", "arena scene"},
                                              {"prefabs/coin.jpfb", "newer coin"}});
    newer.manifest = baseManifest(500);
    newer.manifest.scenes.push_back({3, "Arena", "scenes/3.jscn", {3}, {3}});
    newer.manifest.prefabs.push_back({kCoin, "prefabs/Coin", "prefabs/coin.jpfb"});
    newer.manifest.settings = nlohmann::json{{"tags", {"Bonus"}}};
    writeBundle("base.jbundle", newer);
    ASSERT_EQ(BundleRuntime::loadInFlight(), "");
    const uint64_t generation = ContentFiles::generation();

    const BundleMountResult mounted = Bundles::mountNow("data://bundles/base.jbundle", whenMountedOption());
    ASSERT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(mounted.status, "active");
    EXPECT_EQ(mounted.activated, (std::vector<std::string>{"base"}));
    EXPECT_NE(ContentFiles::generation(), generation);
    EXPECT_EQ(content("asset://menu.txt"), "newer");
    EXPECT_EQ(content("asset://added.txt"), "added");
    EXPECT_EQ(content("content://scenes/1.jscn"), "newer menu scene");
    EXPECT_EQ(content("asset://old.txt"), "<unreadable>") << "only the build's base, superseded now, held it";
    EXPECT_EQ(fileStatus("base", 500), "active");

    std::vector<uint32_t> ids;
    for (const player::GameScene& scene : registeredScenes) ids.push_back(scene.id);
    std::sort(ids.begin(), ids.end());
    EXPECT_EQ(ids, (std::vector<uint32_t>{1, 3})) << "the replaced menu and the new arena";
    EXPECT_EQ(mounted.scenes, (std::vector<std::string>{"Arena"}));
    ASSERT_EQ(registeredPrefabs.size(), 1u);
    EXPECT_EQ(registeredPrefabs[0].guid, kCoin);
    EXPECT_EQ(unregisteredScenes, (std::vector<uint32_t>{2})) << "no active bundle serves the shop now";
    ASSERT_EQ(appliedSettings.size(), 1u);
    EXPECT_EQ(appliedSettings[0], newer.manifest.settings);
    EXPECT_EQ(mounted.settingsWaitingForRestart, (std::vector<std::string>{"physics3D"}));
    EXPECT_TRUE(mounted.stopped.empty());
    EXPECT_TRUE(mounted.kept.empty());
}

// R19 When Mounted: the apply waits for a frame with no load in flight, then runs (Bundles.mount)
TEST_F(BundleRuntimeTest, WhenMountedWaitsUntilNoLoadIsInFlight) {
    SceneManager::clearAll();
    makeBuild({{"assets/menu.txt", "embedded"}});
    startBundles();
    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer"}});
    newer.manifest = baseManifest(500);
    writeBundle("base.jbundle", newer);
    constexpr uint64_t kBuild = 0xB0D1E5;
    ResourceProgress::startBuild(kBuild, ResourceType::Texture, "art/big.png");
    EXPECT_NE(BundleRuntime::loadInFlight().find("art/big.png"), std::string::npos) << BundleRuntime::loadInFlight();

    bool called = false;
    BundleMountResult got;
    testsupport::SingleBackgroundSlot background;
    Bundles::mount("data://bundles/base.jbundle", whenMountedOption(), [&](const BundleMountResult& result) {
        called = true;
        got = result;
    });
    background.drain();
    for (int frame = 0; frame < 20 && !called; ++frame) advanceMountFrame();
    EXPECT_FALSE(called);
    EXPECT_EQ(content("asset://menu.txt"), "embedded");

    ResourceProgress::completeBuild(kBuild);
    advanceMountFrame();
    ASSERT_TRUE(called);
    EXPECT_FALSE(got.error) << got.error.message;
    EXPECT_EQ(got.status, "active");
    EXPECT_EQ(content("asset://menu.txt"), "newer");
}

// R19 When Mounted: a load that never ends past the wait: the file is mounted At Next Start and
// the error names what was in flight
TEST_F(BundleRuntimeTest, WhenMountedFallsBackToTheNextStartWhenALoadDoesNotEnd) {
    SceneManager::clearAll();
    makeBuild({{"assets/menu.txt", "embedded"}});
    applyWaitSeconds = 0.0; // the load is still in flight at the first opportunity to apply
    startBundles();
    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer"}});
    newer.manifest = baseManifest(500);
    writeBundle("base.jbundle", newer);
    constexpr uint64_t kBuild = 0xB0D1E6;
    ResourceProgress::startBuild(kBuild, ResourceType::Model, "models/huge.glb");

    bool called = false;
    BundleMountResult got;
    testsupport::SingleBackgroundSlot background;
    Bundles::mount("data://bundles/base.jbundle", whenMountedOption(), [&](const BundleMountResult& result) {
        called = true;
        got = result;
    });
    background.drain();
    advanceMountFrame();
    const bool answered = called;
    ResourceProgress::completeBuild(kBuild);
    if (!answered) advanceMountFrame(); // release a wrongly deferred callback before its captures die
    ASSERT_TRUE(answered);
    EXPECT_EQ(got.error.code, "restart_required");
    EXPECT_NE(got.error.message.find("models/huge.glb"), std::string::npos) << got.error.message;
    EXPECT_EQ(got.status, "pending_restart");
    EXPECT_EQ(content("asset://menu.txt"), "embedded");
    EXPECT_EQ(fileStatus("base", 500), "pending_restart");
}

// R19, R22 and the base rule: a newer base whose single-copy module the running minigame breaks
// refuses the minigame at once; its paths are no longer served and its scene no longer loads, the
// scene running now keeps running and is reported
TEST_F(BundleRuntimeTest, WhenMountedANewerBaseStopsTheBundleItRefusesAndItsRunningSceneStays) {
    SceneManager::clearAll();
    BundleManifest base = baseManifest();
    base.lua[kEconomy] = luaModule({"earn"}, true);
    base.lua["lua/menu/Main.lua"].uses[kEconomy] = {"earn"};
    makeBuild({{kEconomy, "return {earn = 1}"}, {"lua/menu/Main.lua", "menu"}, {"scenes/1.jscn", "menu scene"}}, base);
    TestBundleSpec puzzle = spec("puzzle", 500, {{kEconomy, "return {earn = 5}"}, {"lua/puzzle/Main.lua", "puzzle"},
                                                 {"scenes/2.jscn", "puzzle scene"}, {"assets/puzzle.txt", "puzzle"}});
    puzzle.manifest.scenes.push_back({2, "Puzzle", "scenes/2.jscn", {2}, {2}});
    puzzle.manifest.lua[kEconomy] = luaModule({"earn"}, true);
    puzzle.manifest.lua["lua/puzzle/Main.lua"].uses[kEconomy] = {"earn"};
    writeBundle("puzzle.jbundle", puzzle);
    startBundles();
    ASSERT_EQ(statusOf("puzzle"), "active");
    ASSERT_EQ(content("lua://shared/Economy.lua"), "return {earn = 5}");

    // base 400 reads Economy.bonus, which the newest copy (puzzle 500's) lacks
    TestBundleSpec newer = spec("base", 400, {{kEconomy, "return {earn = 4, bonus = 4}"}, {"lua/menu/Main.lua", "menu"},
                                              {"scenes/1.jscn", "menu scene 400"}});
    newer.manifest = baseManifest(400);
    newer.manifest.lua[kEconomy] = luaModule({"earn", "bonus"}, true);
    newer.manifest.lua["lua/menu/Main.lua"].uses[kEconomy] = {"earn", "bonus"};
    writeBundle("base.jbundle", newer);
    BundleMountResult mounted;
    {
        const RunningScene running(2);
        mounted = Bundles::mountNow("data://bundles/base.jbundle", whenMountedOption());
    }
    EXPECT_FALSE(mounted.error) << mounted.error.message;
    EXPECT_EQ(mounted.status, "active");
    ASSERT_EQ(mounted.stopped.size(), 1u);
    EXPECT_EQ(mounted.stopped[0].name, "puzzle");
    EXPECT_EQ(mounted.stopped[0].stamp, 500);
    EXPECT_NE(mounted.stopped[0].reason.find("'base'"), std::string::npos) << mounted.stopped[0].reason;
    EXPECT_EQ(mounted.stopped[0].runningScenes, (std::vector<std::string>{"Puzzle"}));
    EXPECT_EQ(statusOf("puzzle"), "needs_update");
    EXPECT_EQ(unregisteredScenes, (std::vector<uint32_t>{2}));
    EXPECT_EQ(content("asset://puzzle.txt"), "<unreadable>");
    EXPECT_EQ(content("lua://shared/Economy.lua"), "return {earn = 4, bonus = 4}");
    EXPECT_EQ(content("content://scenes/1.jscn"), "menu scene 400");
}

// R19: an active bundle the new table would refuse runs as it was for this session (kept)
TEST_F(BundleRuntimeTest, WhenMountedKeepsARunningBundleTheNewTableWouldRefuse) {
    SceneManager::clearAll();
    makeBuild({{"assets/menu.txt", "embedded"}});
    TestBundleSpec old = spec("old", 150, {{kEconomy, "return {earn = 1, spend = 1}"}, {"lua/old/Main.lua", "old"}});
    old.manifest.lua[kEconomy] = luaModule({"earn", "spend"}, true);
    old.manifest.lua["lua/old/Main.lua"].uses[kEconomy] = {"spend"};
    writeBundle("old.jbundle", old);
    startBundles();
    TestBundleSpec next = spec("next", 250, {{kEconomy, "return {earn = 2}"}});
    next.manifest.lua[kEconomy] = luaModule({"earn"}, true);
    writeBundle("next.jbundle", next);

    const BundleMountResult mounted = Bundles::mountNow("data://bundles/next.jbundle", whenMountedOption());
    EXPECT_FALSE(mounted.error) << mounted.error.message;
    ASSERT_EQ(mounted.kept.size(), 1u);
    EXPECT_EQ(mounted.kept[0].name, "old");
    EXPECT_NE(mounted.kept[0].reason.find("next start"), std::string::npos) << mounted.kept[0].reason;
    EXPECT_TRUE(mounted.stopped.empty());
    EXPECT_EQ(statusOf("old"), "active");
    EXPECT_EQ(statusOf("next"), "active");
}

// R30: a file mounted When Mounted is not on probation in the session that mounted it (a healthy
// start does not clear it); the next start puts it on probation like any new file
TEST_F(BundleRuntimeTest, ABundleMountedWhenMountedIsOnProbationAtTheNextStart) {
    SceneManager::clearAll();
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("extra.jbundle", spec("extra", 200, {{"assets/extra.txt", "extra"}}));
    startBundles();
    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer"}});
    newer.manifest = baseManifest(500);
    writeBundle("base.jbundle", newer);
    ASSERT_FALSE(Bundles::mountNow("data://bundles/base.jbundle", whenMountedOption()).error);
    const BundleFileId mountedId{"base", 500, std::filesystem::file_size(folder() / "base.jbundle")};
    const BundleFileId extraId{"extra", 200, std::filesystem::file_size(folder() / "extra.jbundle")};
    // what the startup protection state file says
    auto probation = [&](const BundleFileId& id) {
        BundleState state;
        state.load(folder() / kStateFileName);
        return state.status(id);
    };
    EXPECT_EQ(probation(extraId), Probation::OnProbation);
    EXPECT_EQ(probation(mountedId), Probation::Unseen);

    EXPECT_TRUE(Bundles::markHealthy());
    EXPECT_EQ(probation(extraId), Probation::Healthy);
    EXPECT_EQ(probation(mountedId), Probation::Unseen) << "this session's health is not the mounted file's";

    restart();
    EXPECT_EQ(content("asset://menu.txt"), "newer");
    EXPECT_EQ(probation(mountedId), Probation::OnProbation);
}

// R15, R16: what only the build's superseded copy of a bundle holds is not read, opened, counted
// as existing or listed; the active build's files are
TEST_F(BundleRuntimeTest, PathsOnlyASupersededEmbeddedBundleHoldsAreNotServed) {
    makeBuild({{"assets/menu.txt", "embedded"}, {"assets/dir/old.txt", "old"}, {"assets/dir/kept.txt", "kept"}});
    TestBundleSpec newer = spec("base", 500, {{"assets/menu.txt", "newer"}, {"assets/dir/kept.txt", "kept"}});
    newer.manifest = baseManifest(500);
    writeBundle("base.jbundle", newer);
    startBundles();
    EXPECT_EQ(content("asset://dir/old.txt"), "<unreadable>");
    EXPECT_FALSE(ContentFiles::exists("asset://dir/old.txt"));
    uint64_t size = 0;
    EXPECT_FALSE(ContentFiles::size("asset://dir/old.txt", size));
    File file;
    EXPECT_NE(file.open("asset://dir/old.txt"), static_cast<unsigned int>(FILEDATA_OK));
    std::vector<ContentFiles::Entry> entries;
    ASSERT_TRUE(ContentFiles::list("asset://dir", entries));
    std::vector<std::string> names;
    for (const ContentFiles::Entry& entry : entries) names.push_back(entry.name);
    EXPECT_EQ(names, (std::vector<std::string>{"kept.txt"}));
    EXPECT_EQ(content("asset://dir/kept.txt"), "kept");

    // nor does a loose copy stand in for it (a run beside the project's files), for the read
    // interface or for what asks FileData (an animation's and a particle system's asset paths)
    const std::string assetsBefore = test::TestSystem::get().getAssetPath();
    test::TempDir loose;
    loose.write("dir/old.txt", "loose");
    loose.write("dir/only-loose.txt", "loose");
    test::TestSystem::get().setAssetPath(loose.str());
    EXPECT_FALSE(ContentFiles::exists("asset://dir/old.txt"));
    EXPECT_FALSE(FileData::isAssetReadable("asset://dir/old.txt"));
    EXPECT_TRUE(FileData::isAssetReadable("asset://dir/only-loose.txt"));
    EXPECT_TRUE(FileData::isAssetReadable("asset://dir/kept.txt"));
    EXPECT_FALSE(FileData::isAssetReadable("asset://dir")) << "a folder is no asset";
    test::TestSystem::get().setAssetPath(assetsBefore);

    // the embedded build active again: its file is
    std::filesystem::remove(folder() / "base.jbundle");
    restart();
    EXPECT_EQ(content("asset://dir/old.txt"), "old");
    EXPECT_TRUE(ContentFiles::exists("asset://dir/old.txt"));
}

// R31: Bundles.remove deletes the builds that are there when it is called: a mounted one stays
// readable until the game ends, and a file downloaded to the same path afterwards is kept
TEST_F(BundleRuntimeTest, RemoveDeletesTheBuildsThatWereThereNotALaterDownloadToTheSamePath) {
    makeBuild({{"assets/menu.txt", "embedded"}});
    writeBundle("alpha.jbundle", spec("alpha", 200, {{"assets/alpha.txt", "alpha 200"}}));
    startBundles();
    ASSERT_EQ(statusOf("alpha"), "active");
    EXPECT_FALSE(Bundles::remove("alpha"));
    EXPECT_EQ(content("asset://alpha.txt"), "alpha 200") << "a mounted bundle stays until the game ends";

#if defined(_WIN32)
    // Windows deletes no open file: the removed build goes once nothing holds it
    EXPECT_TRUE(std::filesystem::exists(folder() / "alpha.jbundle"));
    restart();
    EXPECT_FALSE(std::filesystem::exists(folder() / "alpha.jbundle"));
#else
    // deleted at once; the game downloads a newer build to the same path in the same session
    EXPECT_FALSE(std::filesystem::exists(folder() / "alpha.jbundle"));
    writeBundle("alpha.jbundle", spec("alpha", 300, {{"assets/alpha.txt", "alpha 300"}}));
    BundleRuntime::end();
    EXPECT_TRUE(std::filesystem::exists(folder() / "alpha.jbundle")) << "the file downloaded after remove is not the one removed";
    startBundles();
    EXPECT_EQ(fileStatus("alpha", 300), "active");
    EXPECT_EQ(content("asset://alpha.txt"), "alpha 300");
#endif
}

// R54, R19: a locked bundle unlocked When Mounted makes its own new files readable at once, and
// at the next safe point serves its newer copies of files an active bundle served, and says so; At
// Next Start nothing already resolved changes
TEST_F(BundleRuntimeTest, UnlockingWhenMountedAppliesTheCopiesItReplacesAtTheNextSafePoint) {
    SceneManager::clearAll();
    makeBuild({{"assets/menu.txt", "embedded"}, {"assets/shared.txt", "embedded"}});
    CipherKey key{};
    for (size_t i = 0; i < key.size(); i++) key[i] = static_cast<uint8_t>(i * 7 + 3);
    TestBundleSpec vip = spec("vip", 300, {{"assets/shared.txt", "vip", true}, {"assets/vip.txt", "vip only"}});
    vip.ownKey = key;
    writeBundle("vip.jbundle", vip);
    startBundles();
    ASSERT_EQ(statusOf("vip"), "locked");
    bool called = false;
    BundleMountResult got;
    auto callback = [&](const BundleMountResult& result) {
        called = true;
        got = result;
    };

    // At Next Start: its new file now, the file already served stays as it was
    BundleUnlockOptions nextStart;
    nextStart.apply = "next_start";
    BundleMountResult now = Bundles::unlock("vip", ownKeyText(key), nextStart, callback);
    EXPECT_FALSE(now.error) << now.error.message;
    EXPECT_TRUE(now.applies.empty());
    EXPECT_EQ(content("asset://vip.txt"), "vip only");
    advanceMountFrame();
    ASSERT_TRUE(called);
    EXPECT_TRUE(got.replaced.empty());
    EXPECT_EQ(content("asset://shared.txt"), "embedded");

    // When Mounted: the rest at the next safe point, through the mount's apply
    restart();
    ASSERT_EQ(statusOf("vip"), "locked");
    BundleUnlockOptions whenMounted;
    whenMounted.apply = "when_mounted";
    called = false;
    now = Bundles::unlock("vip", ownKeyText(key), whenMounted, callback);
    EXPECT_FALSE(now.error) << now.error.message;
    EXPECT_EQ(now.applies, "next_frame");
    EXPECT_EQ(content("asset://vip.txt"), "vip only");
    EXPECT_EQ(content("asset://shared.txt"), "embedded") << "replacing what is served waits for the safe point";
    advanceMountFrame();
    ASSERT_TRUE(called);
    EXPECT_FALSE(got.error) << got.error.message;
    EXPECT_EQ(got.status, "active");
    EXPECT_EQ(got.replaced, (std::vector<std::string>{"assets/shared.txt"}));
    EXPECT_EQ(content("asset://shared.txt"), "vip");

    // a wrong key answers at once
    restart();
    std::string wrong = ownKeyText(key);
    wrong[0] = wrong[0] == '0' ? '1' : '0';
    EXPECT_EQ(Bundles::unlock("vip", wrong, whenMounted, nullptr).error.code, "bad_key");
    EXPECT_EQ(jobs::mainQueueSize(), 0u);
}

class BundleRuntimeBench : public BundleRuntimeTest {};

// R36, AC14: verifying a bundle file at start is one signature check and the hash of one
// manifest: under 2 ms a bundle on the Linux CI runner, enforced where perfSlack() asks for it
TEST_F(BundleRuntimeBench, VerifyingBundlesAtStart) {
    constexpr int kBundles = 20;
    constexpr int kFiles = 400;
    makeBuild({{"assets/menu.txt", "embedded"}});
    for (int b = 0; b < kBundles; b++) {
        std::vector<TestBundleFile> files;
        for (int i = 0; i < kFiles; i++)
            files.push_back({"assets/b" + std::to_string(b) + "/file" + std::to_string(i) + ".txt", "content of file " + std::to_string(i)});
        writeBundle("b" + std::to_string(b) + ".jbundle", spec("bundle-" + std::to_string(b), 200 + uint64_t(b), std::move(files)));
    }
    BundleVerifyOptions verify;
    verify.publicKeys = {ed25519PublicKey(seed)};
    const std::vector<std::filesystem::path> paths = listBundleFiles(folder());
    ASSERT_EQ(paths.size(), size_t(kBundles));
    std::vector<double> perBundle;
    for (int round = 0; round < 5; round++) {
        const auto start = std::chrono::steady_clock::now();
        for (const std::filesystem::path& path : paths) {
            const BundleFileCheck check = checkBundleFile(path, verify);
            ASSERT_TRUE(check.ok()) << check.reason;
        }
        perBundle.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kBundles);
    }
    std::sort(perBundle.begin(), perBundle.end());
    const double verifyMs = perBundle[perBundle.size() / 2];
    // the whole start too (the table, the layer, the startup protection state written), reported
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(startBundles().active);
    const double startMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    EXPECT_EQ(statusOf("bundle-0"), "active");
    std::printf("[bench] Bundle verification at start, %d files of %d entries: %.3f ms a bundle (median of 5); whole start %.3f ms, %.3f ms a "
                "bundle\n",
                kBundles, kFiles, verifyMs, startMs, startMs / kBundles);
    if (const double slack = testsupport::perfSlack(); slack > 0.0) {
        EXPECT_LT(verifyMs, 2.0 * slack);
    }
}

// R36, AC14: checking and unpacking a file of a bundle on read adds no more than 20% to reading it
// from an uncompressed, FNV-checked pack (a few MB of mixed entries), enforced where perfSlack()
// asks for it
TEST_F(BundleRuntimeBench, ReadingABundleEntryAgainstAnFnvCheckedPack) {
    std::mt19937 random(36);
    std::vector<std::pair<std::string, std::string>> plain;
    std::vector<TestBundleFile> stored;
    size_t bytes = 0;
    for (int i = 0; i < 24; i++) {
        // scripts, scenes and JSON: text, stored compressed (R49)
        std::string text;
        while (text.size() < 48 * 1024)
            text += "local value" + std::to_string(random() % 1000) + " = function(x) return x * " + std::to_string(random() % 97) + " end\n";
        // cooked textures, audio: already compressed, stored as they are
        std::string binary(64 * 1024, '\0');
        for (char& c : binary) c = static_cast<char>(random() & 0xFF);
        const std::string textKey = "assets/text" + std::to_string(i) + ".lua";
        const std::string binaryKey = "assets/binary" + std::to_string(i) + ".ktx2";
        plain.emplace_back(textKey, text);
        plain.emplace_back(binaryKey, binary);
        stored.push_back({textKey, text, true});
        stored.push_back({binaryKey, binary, false});
        bytes += text.size() + binary.size();
    }
    std::sort(plain.begin(), plain.end());
    ASSERT_TRUE(testsupport::writeTestFile(dir.path() / "content.jpak", testsupport::makeTestJPak(plain)));
    writeBundle("bench.jbundle", spec("bench", 200, stored));
    JPak jpak;
    std::string error;
    ASSERT_TRUE(jpak.openFile(dir.path() / "content.jpak", &error)) << error;
    BundlePack pack;
    ASSERT_EQ(pack.openFile(folder() / "bench.jbundle", &error), PackStatus::Ok) << error;

    auto timeRounds = [&](const std::function<void()>& readAll) {
        std::vector<double> times;
        for (int round = 0; round < 9; round++) {
            const auto start = std::chrono::steady_clock::now();
            readAll();
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    };
    std::vector<uint8_t> out;
    size_t read = 0;
    const double jpakMs = timeRounds([&]() {
        for (const auto& [key, data] : plain) {
            ASSERT_TRUE(jpak.read(key, out, &error)) << error;
            read += out.size();
        }
    });
    const double bundleMs = timeRounds([&]() {
        for (const auto& [key, data] : plain) {
            ASSERT_TRUE(pack.read(key, out, &error)) << error;
            read += out.size();
        }
    });
    EXPECT_EQ(read, bytes * 9 * 2);
    std::printf("[bench] Bundle entry read, %.2f MB of %zu entries (half zstd): .jpak v1 with FNV %.3f ms, bundle with SHA-256 and unpacking "
                "%.3f ms (%+.1f%%)\n",
                double(bytes) / (1024.0 * 1024.0), plain.size(), jpakMs, bundleMs, (bundleMs / jpakMs - 1.0) * 100.0);
    if (const double slack = testsupport::perfSlack(); slack > 0.0) {
        EXPECT_LT(bundleMs, jpakMs * (1.0 + 0.2 * slack));
    }
}

}  // namespace BundleRuntimeTest_cpp
