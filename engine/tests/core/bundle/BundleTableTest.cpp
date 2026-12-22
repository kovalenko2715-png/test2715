// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The bundle table (docs/specs/content-bundles.md R15 to R26, R34, R35, R48, R54): statuses, the
// newest copy of every path whatever the order of the candidates, the Lua views and their breaks,
// single-copy refusals, the engine's compatibility checks, and both ways of mounting while the
// game runs, on small manifests built by hand.

#include <gtest/gtest.h>

#include "bundle/BundleTable.h"
#include "support/AllocationCounter.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace BundleTableTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;

    const std::string kShared = "lua/shared/Shared.lua";
    const std::string kUtil = "lua/shared/Util.lua";
    const std::string kEconomy = "lua/shared/Economy.lua";

    BundleManifest manifestOf(const std::string& name, uint64_t stamp) {
        BundleManifest m;
        m.name = name;
        m.buildStamp = stamp;
        m.platform = "linux";
        m.shaderLanguage = "glsl410";
        m.textureFamilies = {"desktop"};
        m.contentMajor = 1;
        m.contentMinor = 14;
        m.settings = {{"from", name + "@" + std::to_string(stamp)}};
        return m;
    }

    void addFile(BundleManifest& m, const std::string& key, const std::string& sha) {
        m.files[key] = {10, 20, "zstd", sha};
    }

    LuaFile exporting(std::vector<std::string> names, int compat = 0, bool singleCopy = false) {
        LuaFile file;
        file.exportsOpen = false;
        file.exports = std::move(names);
        file.compat = compat;
        file.singleCopy = singleCopy;
        return file;
    }

    void addLua(BundleManifest& m, const std::string& key, const std::string& sha, LuaFile info) {
        addFile(m, key, sha);
        m.lua[key] = std::move(info);
    }

    // `m`'s main script reads `names` from `module`
    void uses(BundleManifest& m, const std::string& module, std::vector<std::string> names) {
        const std::string main = "lua/" + m.name + "/Main.lua";
        if (!m.files.count(main)) addFile(m, main, m.name + "-main-" + std::to_string(m.buildStamp));
        m.lua[main].uses[module] = std::move(names);
    }

    void addScene(BundleManifest& m, uint32_t id, const std::string& name, const std::string& sha) {
        const std::string file = "scenes/" + std::to_string(id) + ".jscn";
        m.scenes.push_back({id, name, file, {id}, {id}});
        addFile(m, file, sha);
    }

    void addPrefab(BundleManifest& m, const std::string& guid, const std::string& sha) {
        const std::string file = "prefabs/" + guid + ".jpfb";
        m.prefabs.push_back({guid, "Prefabs/" + guid, file});
        addFile(m, file, sha);
    }

    BundleCandidate fileOf(BundleManifest m) {
        BundleCandidate c;
        c.path = "data://bundles/" + m.name + "-" + std::to_string(m.buildStamp) + ".jbundle";
        c.source = BundleSource::File;
        c.manifest = std::make_shared<const BundleManifest>(std::move(m));
        return c;
    }

    BundleCandidate embeddedOf(BundleManifest m) {
        BundleCandidate c;
        c.source = BundleSource::Embedded;
        c.manifest = std::make_shared<const BundleManifest>(std::move(m));
        return c;
    }

    PlayerCapabilities capabilities() {
        PlayerCapabilities caps;
        caps.contentMajor = 1;
        caps.platform = "linux";
        caps.shaderLanguage = "glsl410";
        caps.textureFamilies = {"desktop"};
        caps.modules = {"physics3d", "audio"};
        caps.hasScriptClass = [](const std::string& name) { return name == "PlayerController"; };
        return caps;
    }

    std::string label(const BundleTable& t, int bundle) {
        if (bundle < 0) return "-";
        const BundleCandidate& c = t.candidates()[size_t(bundle)];
        return c.manifest->name + "@" + std::to_string(c.manifest->buildStamp) + (c.source == BundleSource::Embedded ? "e" : "");
    }

    int indexOf(const BundleTable& t, const std::string& name, uint64_t stamp, BundleSource source = BundleSource::File) {
        for (size_t i = 0; i < t.candidates().size(); i++) {
            const BundleCandidate& c = t.candidates()[i];
            if (c.manifest->name == name && c.manifest->buildStamp == stamp && c.source == source) return int(i);
        }
        ADD_FAILURE() << "no candidate " << name << "@" << stamp;
        return -1;
    }

    const CandidateStatus& statusOf(const BundleTable& t, const std::string& name, uint64_t stamp,
                                    BundleSource source = BundleSource::File) {
        static const CandidateStatus none;
        const int i = indexOf(t, name, stamp, source);
        return i < 0 ? none : t.statuses()[size_t(i)];
    }

    std::string servedBy(const BundleTable& t, const std::string& key) {
        return label(t, t.find(key).bundle);
    }

    std::string sceneBy(const BundleTable& t, uint32_t id) {
        const ServedScene* scene = t.findScene(id);
        return scene ? label(t, scene->bundle) : "-";
    }

    std::string prefabBy(const BundleTable& t, const std::string& guid) {
        const ServedPrefab* prefab = t.findPrefab(guid);
        return prefab ? label(t, prefab->bundle) : "-";
    }

    std::string seenBy(const BundleTable& t, const std::string& name, uint64_t stamp, const std::string& key) {
        return label(t, t.resolveLua(indexOf(t, name, stamp), key).bundle);
    }

    std::vector<std::string> privateKeys(const CandidateStatus& status) {
        std::vector<std::string> keys;
        for (const PrivateModule& module : status.privateModules) keys.push_back(module.key);
        return keys;
    }

    bool contains(const std::string& text, const std::string& part) {
        return text.find(part) != std::string::npos;
    }

    void expectContainsAll(const std::string& text, std::initializer_list<std::string> parts) {
        for (const std::string& part : parts) EXPECT_TRUE(contains(text, part)) << "'" << part << "' in: " << text;
    }

    // everything a table decides, by name and stamp (not by candidate index), as text
    std::string dump(const BundleTable& t) {
        std::vector<std::string> lines;
        for (size_t i = 0; i < t.candidates().size(); i++) {
            const CandidateStatus& status = t.statuses()[i];
            std::string line = "bundle " + label(t, int(i)) + " " + statusName(status.status) + " [" + status.reason + "] module " +
                               status.module + " missing";
            for (const std::string& name : status.missing) line += " " + name;
            for (const PrivateModule& module : status.privateModules) line += " private " + module.key + " [" + module.reason + "]";
            if (status.status == BundleStatus::Active) {
                for (const auto& [key, info] : t.manifest(int(i)).lua) {
                    line += " sees " + key + "=" + label(t, t.resolveLua(int(i), key).bundle);
                    for (const auto& [module, names] : info.uses) line += " sees " + module + "=" + label(t, t.resolveLua(int(i), module).bundle);
                }
            }
            lines.push_back(line);
        }
        std::sort(lines.begin(), lines.end());
        std::string out;
        for (const std::string& line : lines) out += line + "\n";
        for (const std::string_view key : t.servedKeys()) out += "path " + std::string(key) + "=" + label(t, t.find(key).bundle) + "\n";
        for (const ServedScene& scene : t.scenes()) out += "scene " + std::to_string(scene.scene->id) + "=" + label(t, scene.bundle) + "\n";
        for (const ServedPrefab& prefab : t.prefabs()) out += "prefab " + prefab.prefab->guid + "=" + label(t, prefab.bundle) + "\n";
        for (const ServedStringTable& table : t.stringTables()) out += "strings " + std::string(table.name) + "=" + label(t, table.bundle) + "\n";
        out += "settings " + label(t, t.settingsBundle()) + " base " + label(t, t.baseBundle()) + " start " + std::to_string(t.startScene()) + "\n";
        return out;
    }

    // builds the table from every order of `candidates` and expects one result; returns it
    BundleTable expectOrderIndependent(const std::vector<BundleCandidate>& candidates) {
        const PlayerCapabilities caps = capabilities();
        std::vector<size_t> order(candidates.size());
        std::iota(order.begin(), order.end(), size_t(0));
        const BundleTable first = BundleTable::build(candidates, caps);
        const std::string expected = dump(first);
        int permutations = 0;
        while (std::next_permutation(order.begin(), order.end())) {
            std::vector<BundleCandidate> shuffled;
            for (const size_t i : order) shuffled.push_back(candidates[i]);
            EXPECT_EQ(dump(BundleTable::build(std::move(shuffled), caps)), expected) << "order permutation " << permutations;
            permutations++;
        }
        return first;
    }

    TEST(BundleTable, NoCandidatesAllocatesNothing) {
        const PlayerCapabilities caps = capabilities();
        std::vector<BundleCandidate> none;
        bool empty = false;
        bool found = true;
        uint64_t allocations = 0;
        {
            testsupport::ThreadAllocationCount count;
            const BundleTable table = BundleTable::build(std::move(none), caps);
            empty = table.empty();
            found = bool(table.find("assets/x.png")) || bool(table.resolveLua(0, "lua/main.lua")) || table.findScene(1) != nullptr;
            allocations = count.count();
        }
        EXPECT_TRUE(empty);
        EXPECT_FALSE(found);
        if (testsupport::countsAllocations()) {
            EXPECT_EQ(allocations, 0u) << "a player without bundles allocates nothing for them (R34)";
        }
    }

    TEST(BundleTable, TheNewestBuildOfANameIsActive) {
        BundleManifest embedded = manifestOf("base", 100);
        addFile(embedded, "assets/menu.png", "m100");
        BundleManifest newer = manifestOf("base", 200);
        addFile(newer, "assets/menu.png", "m200");
        BundleManifest older = manifestOf("base", 50);
        addFile(older, "assets/menu.png", "m50");

        const BundleTable t = expectOrderIndependent({embeddedOf(embedded), fileOf(newer), fileOf(older)});
        EXPECT_EQ(label(t, t.activeOf("base")), "base@200");
        EXPECT_EQ(servedBy(t, "assets/menu.png"), "base@200");
        const CandidateStatus& superseded = statusOf(t, "base", 100, BundleSource::Embedded);
        EXPECT_EQ(superseded.status, BundleStatus::Superseded);
        EXPECT_TRUE(contains(superseded.reason, "build 200")) << superseded.reason;
        EXPECT_EQ(statusOf(t, "base", 50).status, BundleStatus::Superseded);

        // an embedded bundle wins over an older file
        const BundleTable withoutNewer = expectOrderIndependent({embeddedOf(embedded), fileOf(older)});
        EXPECT_EQ(label(withoutNewer, withoutNewer.activeOf("base")), "base@100e");
        EXPECT_EQ(servedBy(withoutNewer, "assets/menu.png"), "base@100e");
        EXPECT_EQ(withoutNewer.activeOf("minigame"), -1);
    }

    TEST(BundleTable, TheNewestCopyServesEveryPathWhateverTheOrder) {
        BundleManifest base = manifestOf("base", 100);
        addFile(base, "assets/menu.png", "menu");
        addFile(base, "assets/shared.png", "s100");
        BundleManifest m1 = manifestOf("m1", 300);
        addFile(m1, "assets/shared.png", "s300-m1");
        addFile(m1, "assets/m1.png", "m1");
        BundleManifest m2 = manifestOf("m2", 200);
        addFile(m2, "assets/shared.png", "s200");
        addFile(m2, "assets/menu.png", "menu-m2");
        BundleManifest m3 = manifestOf("m3", 300);
        addFile(m3, "assets/shared.png", "s300-m3");
        addFile(m3, "assets/m3.png", "m3");

        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(m1), fileOf(m2), fileOf(m3)});
        // a tie of stamps goes to the name that sorts first
        EXPECT_EQ(servedBy(t, "assets/shared.png"), "m1@300");
        ASSERT_TRUE(t.find("assets/shared.png"));
        EXPECT_EQ(t.find("assets/shared.png").file->sha256, "s300-m1");
        EXPECT_EQ(servedBy(t, "assets/menu.png"), "m2@200");
        EXPECT_EQ(servedBy(t, "assets/m3.png"), "m3@300");
        EXPECT_EQ(servedBy(t, "assets/none.png"), "-");
        EXPECT_EQ(t.servedCount(), 4u);
        for (const char* name : {"base", "m1", "m2", "m3"}) EXPECT_GE(t.activeOf(name), 0) << name;
    }

    TEST(BundleTable, CopiesWithTheSameHashAreTheSameFile) {
        // the newest module's recorded lists differ, its bytes do not: no break, no private copy
        BundleManifest old = manifestOf("old", 100);
        addLua(old, kShared, "same", exporting({"a"}, 1));
        uses(old, kShared, {"a"});
        BundleManifest next = manifestOf("next", 200);
        addLua(next, kShared, "same", exporting({"b"}, 2, true));
        const BundleTable t = expectOrderIndependent({fileOf(old), fileOf(next)});
        EXPECT_EQ(statusOf(t, "old", 100).status, BundleStatus::Active);
        EXPECT_TRUE(statusOf(t, "old", 100).privateModules.empty());
        EXPECT_EQ(seenBy(t, "old", 100, kShared), "next@200");
    }

    TEST(BundleTable, OneSourceStoredTwoWaysIsOneModule) {
        // JasperArcade: base's build stores shared/App.lua raw, the minigame's .jbundle compressed, so
        // the pack hashes differ. Both read App.scene, a field another module assigns: no exported
        // name. One source is one module: no private copy, and no single-copy refusal
        auto app = [](const std::string& source) {
            LuaFile file = exporting({"background", "foreground"}, 0, true);
            file.sha256 = source;
            return file;
        };
        BundleManifest base = manifestOf("base", 100);
        addLua(base, kShared, "raw-bytes", app("app-source"));
        uses(base, kShared, {"background", "scene"});
        BundleManifest game = manifestOf("game", 200);
        addLua(game, kShared, "zstd-bytes", app("app-source"));
        uses(game, kShared, {"scene"});
        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(game)});
        EXPECT_EQ(statusOf(t, "game", 200).status, BundleStatus::Active) << statusOf(t, "game", 200).reason;
        EXPECT_TRUE(statusOf(t, "base", 100, BundleSource::Embedded).privateModules.empty());
        EXPECT_EQ(label(t, t.resolveLua(indexOf(t, "base", 100, BundleSource::Embedded), kShared).bundle), "game@200");

        // another source with the same lists is another module: base is broken against it (it reads
        // `scene`, which no copy exports), and the single-copy rule refuses the bundle that supplies it
        BundleManifest changed = manifestOf("game", 300);
        addLua(changed, kShared, "zstd-bytes-2", app("app-source-2"));
        uses(changed, kShared, {"scene"});
        const BundleTable u = expectOrderIndependent({embeddedOf(base), fileOf(changed)});
        EXPECT_EQ(statusOf(u, "game", 300).status, BundleStatus::NeedsUpdate);
    }

    TEST(BundleTable, ScenesAndPrefabsComeFromTheNewestHolder) {
        BundleManifest base = manifestOf("base", 100);
        addScene(base, 1, "Menu", "menu");
        addScene(base, 2, "Arcade", "arcade-100");
        addPrefab(base, "g1", "coin-100");
        addPrefab(base, "g2", "hat");
        BundleManifest game = manifestOf("game", 200);
        addScene(game, 2, "Arcade", "arcade-200");
        addScene(game, 3, "Bonus", "bonus");
        addPrefab(game, "g1", "coin-200");

        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(game)});
        ASSERT_EQ(t.scenes().size(), 3u);
        EXPECT_EQ(sceneBy(t, 1), "base@100e");
        EXPECT_EQ(sceneBy(t, 2), "game@200");
        EXPECT_EQ(sceneBy(t, 3), "game@200");
        ASSERT_NE(t.findScene(2), nullptr);
        EXPECT_EQ(t.findScene(2)->scene->file, "scenes/2.jscn");
        EXPECT_EQ(t.findScene(99), nullptr);
        ASSERT_EQ(t.prefabs().size(), 2u);
        EXPECT_EQ(prefabBy(t, "g1"), "game@200");
        EXPECT_EQ(prefabBy(t, "g2"), "base@100e");
        EXPECT_EQ(t.findPrefab("g9"), nullptr);
    }

    TEST(BundleTable, SettingsComeFromTheNewestActiveBundleAndTheStartSceneFromBase) {
        BundleManifest base = manifestOf("base", 100);
        base.startScene = 1;
        addScene(base, 1, "Menu", "menu");
        BundleManifest game = manifestOf("game", 200);
        game.startScene = 7;   // only base's counts
        BundleManifest locked = manifestOf("vip", 300);
        locked.key = BundleKey::Own;
        BundleManifest disabled = manifestOf("broken", 400);
        BundleCandidate lockedCandidate = fileOf(locked);
        lockedCandidate.locked = true;
        BundleCandidate disabledCandidate = fileOf(disabled);
        disabledCandidate.disabled = true;

        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(game), lockedCandidate, disabledCandidate});
        EXPECT_EQ(label(t, t.settingsBundle()), "game@200");
        EXPECT_EQ(t.manifest(t.settingsBundle()).settings["from"], "game@200");
        EXPECT_EQ(label(t, t.baseBundle()), "base@100e");
        EXPECT_EQ(t.startScene(), 1u);
    }

    TEST(BundleTable, StringTablesComeWholeFromTheNewestHolder) {
        BundleManifest base = manifestOf("base", 100);
        base.stringTables = {{"menu", {"l10n/menu/en.json"}}, {"shared", {"l10n/shared/en.json", "l10n/shared/es.json"}}};
        BundleManifest game = manifestOf("game", 200);
        game.stringTables = {{"game", {"l10n/game/en.json"}}, {"shared", {"l10n/shared/en.json"}}};

        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(game)});
        ASSERT_EQ(t.stringTables().size(), 3u);
        EXPECT_EQ(t.stringTables()[0].name, "game");
        EXPECT_EQ(t.stringTables()[1].name, "menu");
        EXPECT_EQ(label(t, t.stringTables()[1].bundle), "base@100e");
        EXPECT_EQ(t.stringTables()[2].name, "shared");
        EXPECT_EQ(label(t, t.stringTables()[2].bundle), "game@200");
        // whole: the newest holder's files, not a merge with the older one's
        EXPECT_EQ(*t.stringTables()[2].files, std::vector<std::string>{"l10n/shared/en.json"});
    }

    TEST(BundleTable, AnOldBundleKeepsItsOwnCopyWhenTheNewestLacksAName) {
        BundleManifest old = manifestOf("old", 100);
        addLua(old, kShared, "shared-old", exporting({"keep", "oldName"}));
        uses(old, kShared, {"keep", "oldName"});
        BundleManifest next = manifestOf("next", 200);
        addLua(next, kShared, "shared-new", exporting({"keep", "newName"}));
        uses(next, kShared, {"keep", "newName"});

        const BundleTable t = expectOrderIndependent({fileOf(old), fileOf(next)});
        const CandidateStatus& status = statusOf(t, "old", 100);
        EXPECT_EQ(status.status, BundleStatus::Active);
        ASSERT_EQ(privateKeys(status), std::vector<std::string>{kShared});
        const std::string& reason = status.privateModules[0].reason;
        expectContainsAll(reason, {"'old'", kShared, "'next'", "oldName"});
        EXPECT_FALSE(contains(reason, "keep")) << reason;
        EXPECT_EQ(seenBy(t, "old", 100, kShared), "old@100");
        ASSERT_TRUE(t.resolveLua(indexOf(t, "old", 100), kShared));
        EXPECT_EQ(t.resolveLua(indexOf(t, "old", 100), kShared).file->sha256, "shared-old");
        EXPECT_EQ(seenBy(t, "next", 200, kShared), "next@200");
        EXPECT_EQ(servedBy(t, kShared), "next@200");
        EXPECT_TRUE(statusOf(t, "next", 200).privateModules.empty());
    }

    TEST(BundleTable, ANewerBundleIsProtectedFromAnOlderModule) {
        // the newest stamp holds the older code (an export from an old checkout, D8): the bundle that
        // needs the newer module keeps its own copy (R21 is direction-free)
        BundleManifest stale = manifestOf("stale", 300);
        addLua(stale, kShared, "shared-v1", exporting({"keep"}));
        BundleManifest fresh = manifestOf("fresh", 200);
        addLua(fresh, kShared, "shared-v2", exporting({"keep", "newName"}));
        uses(fresh, kShared, {"keep", "newName"});

        const BundleTable t = expectOrderIndependent({fileOf(stale), fileOf(fresh)});
        EXPECT_EQ(privateKeys(statusOf(t, "fresh", 200)), std::vector<std::string>{kShared});
        EXPECT_TRUE(contains(statusOf(t, "fresh", 200).privateModules[0].reason, "newName"));
        EXPECT_EQ(seenBy(t, "fresh", 200, kShared), "fresh@200");
        EXPECT_EQ(servedBy(t, kShared), "stale@300");
    }

    TEST(BundleTable, OpenExportsNeverBreak) {
        BundleManifest old = manifestOf("old", 100);
        addLua(old, kShared, "shared-old", exporting({"oldName"}));
        uses(old, kShared, {"oldName"});
        BundleManifest next = manifestOf("next", 200);
        LuaFile open;   // a module the analyser could not follow
        addLua(next, kShared, "shared-new", open);
        const BundleTable t = expectOrderIndependent({fileOf(old), fileOf(next)});
        EXPECT_TRUE(statusOf(t, "old", 100).privateModules.empty());
        EXPECT_EQ(seenBy(t, "old", 100, kShared), "next@200");
    }

    TEST(BundleTable, ADifferentCompatBreaksAndTheSameDoesNot) {
        BundleManifest old = manifestOf("old", 100);
        addLua(old, kShared, "shared-old", exporting({"price"}, 1));
        uses(old, kShared, {"price"});
        BundleManifest next = manifestOf("next", 200);
        addLua(next, kShared, "shared-new", exporting({"price"}, 2));
        const BundleTable t = expectOrderIndependent({fileOf(old), fileOf(next)});
        ASSERT_EQ(privateKeys(statusOf(t, "old", 100)), std::vector<std::string>{kShared});
        const std::string& reason = statusOf(t, "old", 100).privateModules[0].reason;
        EXPECT_TRUE(contains(reason, "compat 2 where its own has 1")) << reason;
        EXPECT_EQ(seenBy(t, "old", 100, kShared), "old@100");

        BundleManifest same = manifestOf("next", 200);
        addLua(same, kShared, "shared-new", exporting({"price", "more"}, 1));
        const BundleTable t2 = expectOrderIndependent({fileOf(old), fileOf(same)});
        EXPECT_TRUE(statusOf(t2, "old", 100).privateModules.empty());
        EXPECT_EQ(seenBy(t2, "old", 100, kShared), "next@200");
    }

    TEST(BundleTable, AnAttachedScriptBreaksOnAPropertyTheNewestDoesNotDeclare) {
        const std::string enemy = "assets/Scripts/Enemy.lua";
        BundleManifest old = manifestOf("old", 100);
        LuaFile oldEnemy;
        oldEnemy.properties = {{"speed", "number"}, {"target", "entity"}};
        addLua(old, enemy, "enemy-old", oldEnemy);
        old.scriptProperties[enemy] = {{"speed", "number"}, {"target", "entity"}};

        // bundle:: by name: a unity build puts this source in one unit with tests that include
        // script/LuaBinding.h, whose jasperengine::ScriptProperty made the bare name ambiguous
        const auto tableWith = [&](std::vector<bundle::ScriptProperty> declared, int compat) {
            BundleManifest next = manifestOf("next", 200);
            LuaFile nextEnemy;
            nextEnemy.properties = std::move(declared);
            nextEnemy.compat = compat;
            addLua(next, enemy, "enemy-new", nextEnemy);
            return expectOrderIndependent({fileOf(old), fileOf(next)});
        };
        // the same properties, and more: the newest is shared
        const BundleTable same = tableWith({{"target", "entity"}, {"speed", "number"}, {"armor", "number"}}, 0);
        EXPECT_TRUE(statusOf(same, "old", 100).privateModules.empty());
        EXPECT_EQ(seenBy(same, "old", 100, enemy), "next@200");
        // a property whose kind changed
        const BundleTable kind = tableWith({{"speed", "string"}, {"target", "entity"}}, 0);
        ASSERT_EQ(privateKeys(statusOf(kind, "old", 100)), std::vector<std::string>{enemy});
        EXPECT_TRUE(contains(statusOf(kind, "old", 100).privateModules[0].reason, "speed (number)"));
        EXPECT_EQ(seenBy(kind, "old", 100, enemy), "old@100");
        // a property removed
        const BundleTable removed = tableWith({{"speed", "number"}}, 0);
        ASSERT_EQ(privateKeys(statusOf(removed, "old", 100)), std::vector<std::string>{enemy});
        EXPECT_TRUE(contains(statusOf(removed, "old", 100).privateModules[0].reason, "target (entity)"));
        // the same properties under another compat
        const BundleTable compat = tableWith({{"speed", "number"}, {"target", "entity"}}, 3);
        ASSERT_EQ(privateKeys(statusOf(compat, "old", 100)), std::vector<std::string>{enemy});
        EXPECT_EQ(seenBy(compat, "next", 200, enemy), "next@200");
    }

    TEST(BundleTable, AnOwnCopyRequiresInItsBundlesView) {
        // old's own Shared requires Util; it sees the newest Util while that has what Shared uses
        const auto oldBundle = [] {
            BundleManifest old = manifestOf("old", 100);
            LuaFile shared = exporting({"oldName"});
            shared.uses[kUtil] = {"helper"};
            addLua(old, kShared, "shared-old", shared);
            addLua(old, kUtil, "util-old", exporting({"helper"}));
            uses(old, kShared, {"oldName"});
            return old;
        };
        const auto nextBundle = [](std::vector<std::string> utilExports) {
            BundleManifest next = manifestOf("next", 200);
            addLua(next, kShared, "shared-new", exporting({"newName"}));
            LuaFile util = exporting(std::move(utilExports));
            util.uses[kShared] = {"newName"};
            addLua(next, kUtil, "util-new", util);
            return next;
        };
        const BundleTable t = expectOrderIndependent({fileOf(oldBundle()), fileOf(nextBundle({"helper", "more"}))});
        EXPECT_EQ(privateKeys(statusOf(t, "old", 100)), std::vector<std::string>{kShared});
        EXPECT_EQ(seenBy(t, "old", 100, kShared), "old@100");
        EXPECT_EQ(seenBy(t, "old", 100, kUtil), "next@200");
        // the newest Util, supplied by next, requires in next's view
        EXPECT_EQ(seenBy(t, "next", 200, kShared), "next@200");

        // the newest Util lacks what old's Shared reads from it: old keeps its own Util too
        const BundleTable t2 = expectOrderIndependent({fileOf(oldBundle()), fileOf(nextBundle({"more"}))});
        EXPECT_EQ(privateKeys(statusOf(t2, "old", 100)), (std::vector<std::string>{kShared, kUtil}));
        EXPECT_EQ(seenBy(t2, "old", 100, kUtil), "old@100");
        EXPECT_EQ(seenBy(t2, "next", 200, kUtil), "next@200");
        EXPECT_EQ(servedBy(t2, kUtil), "next@200");
    }

    TEST(BundleTable, ASingleCopyBreakLeavesTheBundleOut) {
        const auto oldBundle = [](bool singleCopy) {
            BundleManifest old = manifestOf("old", 100);
            addLua(old, kEconomy, "economy-old", exporting({"earn", "spend"}, 0, singleCopy));
            uses(old, kEconomy, {"earn", "spend"});
            addScene(old, 5, "OldGame", "old-scene");
            addPrefab(old, "old-prefab", "op");
            addFile(old, "assets/old.png", "old-png");
            old.stringTables = {{"old", {"l10n/old/en.json"}}};
            return old;
        };
        const auto nextBundle = [](bool singleCopy) {
            BundleManifest next = manifestOf("next", 200);
            addLua(next, kEconomy, "economy-new", exporting({"earn"}, 0, singleCopy));
            return next;
        };
        // single-copy in the newest copy, then in the old bundle's own
        for (const bool inNewest : {true, false}) {
            const BundleTable t = expectOrderIndependent({fileOf(oldBundle(!inNewest)), fileOf(nextBundle(inNewest))});
            const CandidateStatus& status = statusOf(t, "old", 100);
            EXPECT_EQ(status.status, BundleStatus::NeedsUpdate);
            EXPECT_EQ(status.module, kEconomy);
            EXPECT_EQ(status.missing, std::vector<std::string>{"spend"});
            expectContainsAll(status.reason, {"'old'", kEconomy, "single-copy", "spend", "'next'"});
            EXPECT_TRUE(status.privateModules.empty());
            // its files, scenes, prefabs and texts take no part
            EXPECT_EQ(t.activeOf("old"), -1);
            EXPECT_EQ(servedBy(t, "assets/old.png"), "-");
            EXPECT_EQ(t.findScene(5), nullptr);
            EXPECT_EQ(t.findPrefab("old-prefab"), nullptr);
            EXPECT_TRUE(t.stringTables().empty());
        }

        // an older build of the name that fits the newest Economy is used instead
        BundleManifest older = manifestOf("old", 50);
        addLua(older, kEconomy, "economy-older", exporting({"earn"}, 0, true));
        uses(older, kEconomy, {"earn"});
        const BundleTable t = expectOrderIndependent({fileOf(oldBundle(true)), fileOf(nextBundle(true)), fileOf(older)});
        EXPECT_EQ(statusOf(t, "old", 100).status, BundleStatus::NeedsUpdate);
        EXPECT_EQ(label(t, t.activeOf("old")), "old@50");
        EXPECT_EQ(seenBy(t, "old", 50, kEconomy), "next@200");
    }

    TEST(BundleTable, SingleCopyRefusalsSettleWhateverTheOrder) {
        const std::string x = "lua/shared/X.lua";
        // c's single-copy Economy refuses b; with b out, a's own X is the newest X and a runs. Had b
        // counted, a would be refused against b's X: a refusal is settled before the bundles after it
        BundleManifest c = manifestOf("c", 400);
        addLua(c, kEconomy, "economy-c", exporting({"v3"}, 0, true));
        BundleManifest b = manifestOf("b", 300);
        addLua(b, kEconomy, "economy-b", exporting({"v2"}, 0, true));
        uses(b, kEconomy, {"v2"});
        addLua(b, x, "x-b", exporting({"newer"}, 0, true));
        BundleManifest a = manifestOf("a", 200);
        addLua(a, x, "x-a", exporting({"older"}, 0, true));
        uses(a, x, {"older"});
        BundleManifest d = manifestOf("d", 100);
        addLua(d, x, "x-d", exporting({"older", "oldest"}, 0, true));
        uses(d, x, {"oldest"});

        const BundleTable t = expectOrderIndependent({fileOf(a), fileOf(b), fileOf(c), fileOf(d)});
        EXPECT_EQ(statusOf(t, "c", 400).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(t, "b", 300).status, BundleStatus::NeedsUpdate);
        EXPECT_EQ(statusOf(t, "a", 200).status, BundleStatus::Active);
        // and d is refused against a's X, the newest once b is out
        EXPECT_EQ(statusOf(t, "d", 100).status, BundleStatus::NeedsUpdate);
        EXPECT_TRUE(contains(statusOf(t, "d", 100).reason, "'a'")) << statusOf(t, "d", 100).reason;
        EXPECT_EQ(statusOf(t, "d", 100).missing, std::vector<std::string>{"oldest"});
        EXPECT_EQ(servedBy(t, x), "a@200");
        EXPECT_EQ(servedBy(t, kEconomy), "c@400");
    }

    TEST(BundleTable, ThePlayerRefusesWhatItCannotRun) {
        struct Case {
            const char* what;
            void (*change)(BundleManifest&);
            BundleStatus status;
            const char* inReason;
        };
        const Case cases[] = {
            {"platform", [](BundleManifest& m) { m.platform = "android"; }, BundleStatus::WrongPlatform, "android"},
            {"shader language", [](BundleManifest& m) { m.shaderLanguage = "spirv"; }, BundleStatus::WrongPlatform, "spirv"},
            {"texture families", [](BundleManifest& m) { m.textureFamilies = {"mobile", "android_etc2"}; }, BundleStatus::WrongPlatform, "mobile"},
            {"newer content major", [](BundleManifest& m) { m.contentMajor = 2; }, BundleStatus::NeedsAppUpdate, "2.14"},
            {"older content major", [](BundleManifest& m) { m.contentMajor = 0; }, BundleStatus::NeedsUpdate, "export the bundle again"},
            {"player module", [](BundleManifest& m) { m.modules = {"physics3d", "video"}; }, BundleStatus::NeedsAppUpdate, "video"},
            {"C++ script class", [](BundleManifest& m) { m.scriptClasses = {"PlayerController", "BossAI"}; }, BundleStatus::NeedsAppUpdate, "BossAI"},
        };
        for (const Case& c : cases) {
            BundleManifest refused = manifestOf("game", 200);
            addFile(refused, "assets/game.png", "new");
            c.change(refused);
            BundleManifest fallback = manifestOf("game", 100);
            addFile(fallback, "assets/game.png", "old");
            const BundleTable t = expectOrderIndependent({fileOf(refused), embeddedOf(fallback)});
            const CandidateStatus& status = statusOf(t, "game", 200);
            EXPECT_EQ(status.status, c.status) << c.what;
            EXPECT_TRUE(contains(status.reason, c.inReason)) << c.what << ": " << status.reason;
            EXPECT_TRUE(contains(status.reason, "'game'")) << c.what << ": " << status.reason;
            EXPECT_EQ(label(t, t.activeOf("game")), "game@100e") << c.what;
            EXPECT_EQ(servedBy(t, "assets/game.png"), "game@100e") << c.what;
        }

        // what passes: one texture family in common, a newer content minor, empty lists
        BundleManifest fits = manifestOf("fits", 100);
        fits.textureFamilies = {"mobile", "desktop"};
        fits.contentMinor = 99;
        fits.modules = {"audio"};
        fits.scriptClasses = {"PlayerController"};
        BundleManifest bare = manifestOf("bare", 100);
        bare.textureFamilies.clear();
        bare.shaderLanguage.clear();
        const BundleTable t = expectOrderIndependent({fileOf(fits), fileOf(bare)});
        EXPECT_EQ(statusOf(t, "fits", 100).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(t, "bare", 100).status, BundleStatus::Active);

        // a player that registers no C++ class
        PlayerCapabilities noClasses = capabilities();
        noClasses.hasScriptClass = nullptr;
        const BundleTable t2 = BundleTable::build({fileOf(fits)}, noClasses);
        EXPECT_EQ(t2.statuses()[0].status, BundleStatus::NeedsAppUpdate);
    }

    TEST(BundleTable, LockedAndDisabledBundlesTakeNoPart) {
        BundleManifest embedded = manifestOf("vip", 100);
        addFile(embedded, "assets/vip.png", "v100");
        BundleManifest own = manifestOf("vip", 200);
        own.key = BundleKey::Own;
        addFile(own, "assets/vip.png", "v200");
        BundleCandidate locked = fileOf(own);
        locked.locked = true;
        BundleManifest crashing = manifestOf("base", 300);
        addFile(crashing, "assets/menu.png", "crash");
        BundleCandidate disabled = fileOf(crashing);
        disabled.disabled = true;
        BundleManifest base = manifestOf("base", 100);
        addFile(base, "assets/menu.png", "menu");

        const BundleTable t = expectOrderIndependent({embeddedOf(embedded), locked, disabled, embeddedOf(base)});
        EXPECT_EQ(statusOf(t, "vip", 200).status, BundleStatus::Locked);
        EXPECT_TRUE(contains(statusOf(t, "vip", 200).reason, "Bundles.unlock")) << statusOf(t, "vip", 200).reason;
        EXPECT_EQ(statusOf(t, "base", 300).status, BundleStatus::Disabled);
        EXPECT_TRUE(contains(statusOf(t, "base", 300).reason, "Bundles.enable")) << statusOf(t, "base", 300).reason;
        EXPECT_EQ(servedBy(t, "assets/vip.png"), "vip@100e");
        EXPECT_EQ(servedBy(t, "assets/menu.png"), "base@100e");
        EXPECT_EQ(label(t, t.settingsBundle()), "base@100e");
    }

    TEST(BundleTable, AtNextStartAddsOnlyWhatIsNew) {
        BundleManifest base = manifestOf("base", 100);
        addFile(base, "assets/shared.png", "s100");
        addScene(base, 1, "Menu", "menu-100");
        addPrefab(base, "g1", "coin-100");
        addLua(base, kShared, "shared-100", exporting({"a"}));
        base.stringTables = {{"menu", {"l10n/menu/en.json"}}};
        BundleTable t = BundleTable::build({embeddedOf(base)}, capabilities());
        const size_t servedBefore = t.servedCount();

        BundleManifest game = manifestOf("game", 200);
        addFile(game, "assets/shared.png", "s200");
        addFile(game, "assets/game.png", "game");
        addScene(game, 1, "Menu", "menu-200");
        addScene(game, 7, "Game", "game-scene");
        addPrefab(game, "g1", "coin-200");
        addPrefab(game, "g7", "gem");
        addLua(game, kShared, "shared-200", exporting({"a", "b"}));
        uses(game, kShared, {"a", "b"});
        game.stringTables = {{"menu", {"l10n/menu/en.json"}}, {"game", {"l10n/game/en.json"}}};
        const NextStartMount mount = t.mountAtNextStart(fileOf(game), capabilities());

        EXPECT_EQ(mount.status, BundleStatus::Active);
        EXPECT_STREQ(mount.code(), "active");
        EXPECT_EQ(label(t, mount.candidate), "game@200");
        EXPECT_EQ(mount.addedPaths, (std::vector<std::string>{"assets/game.png", "lua/game/Main.lua", "prefabs/g7.jpfb", "scenes/7.jscn"}));
        EXPECT_EQ(mount.addedScenes, std::vector<uint32_t>{7});
        EXPECT_EQ(mount.addedPrefabs, std::vector<std::string>{"g7"});
        EXPECT_EQ(mount.addedStringTables, std::vector<std::string>{"game"});
        EXPECT_EQ(t.servedCount(), servedBefore + 4);
        // what was served stays served, the newer copies wait
        EXPECT_EQ(servedBy(t, "assets/shared.png"), "base@100e");
        EXPECT_EQ(servedBy(t, "scenes/1.jscn"), "base@100e");
        EXPECT_EQ(sceneBy(t, 1), "base@100e");
        EXPECT_EQ(sceneBy(t, 7), "game@200");
        EXPECT_EQ(prefabBy(t, "g1"), "base@100e");
        ASSERT_EQ(t.stringTables().size(), 2u);
        EXPECT_EQ(label(t, t.stringTables()[1].bundle), "base@100e");
        EXPECT_EQ(label(t, t.settingsBundle()), "base@100e");
        // the running Shared lacks what game reads: game gets its own copy (R21 against the table as it stands)
        EXPECT_EQ(servedBy(t, kShared), "base@100e");
        EXPECT_EQ(seenBy(t, "game", 200, kShared), "game@200");
        EXPECT_EQ(privateKeys(statusOf(t, "game", 200)), std::vector<std::string>{kShared});

        // the next start serves the newer copies
        const BundleTable next = BundleTable::build(t.candidates(), capabilities());
        EXPECT_EQ(servedBy(next, "assets/shared.png"), "game@200");
        EXPECT_EQ(label(next, next.settingsBundle()), "game@200");
    }

    TEST(BundleTable, AtNextStartANewerBuildOfAnActiveNameWaits) {
        BundleManifest base = manifestOf("base", 100);
        addFile(base, "assets/menu.png", "menu-100");
        BundleTable t = BundleTable::build({embeddedOf(base)}, capabilities());

        BundleManifest newer = manifestOf("base", 200);
        addFile(newer, "assets/menu.png", "menu-200");
        addFile(newer, "assets/extra.png", "extra");
        const NextStartMount mount = t.mountAtNextStart(fileOf(newer), capabilities());
        EXPECT_EQ(mount.status, BundleStatus::PendingRestart);
        EXPECT_STREQ(mount.code(), "pending_restart");
        EXPECT_TRUE(mount.addedPaths.empty());
        EXPECT_EQ(statusOf(t, "base", 200).status, BundleStatus::PendingRestart);
        EXPECT_EQ(servedBy(t, "assets/menu.png"), "base@100e");
        EXPECT_EQ(servedBy(t, "assets/extra.png"), "-");

        BundleManifest older = manifestOf("base", 50);
        EXPECT_EQ(t.mountAtNextStart(fileOf(older), capabilities()).status, BundleStatus::Superseded);
        BundleManifest elsewhere = manifestOf("base", 300);
        elsewhere.platform = "web";
        EXPECT_EQ(t.mountAtNextStart(fileOf(elsewhere), capabilities()).status, BundleStatus::WrongPlatform);

        const BundleTable next = BundleTable::build(t.candidates(), capabilities());
        EXPECT_EQ(label(next, next.activeOf("base")), "base@200");
        EXPECT_EQ(servedBy(next, "assets/extra.png"), "base@200");
    }

    TEST(BundleTable, AtNextStartASingleCopyBreakNeedsARestart) {
        BundleManifest base = manifestOf("base", 100);
        addLua(base, kEconomy, "economy-100", exporting({"earn"}, 0, true));
        uses(base, kEconomy, {"earn"});
        BundleTable t = BundleTable::build({embeddedOf(base)}, capabilities());
        const size_t servedBefore = t.servedCount();

        BundleManifest game = manifestOf("game", 200);
        addLua(game, kEconomy, "economy-200", exporting({"earn", "spend"}, 0, true));
        uses(game, kEconomy, {"earn", "spend"});
        addScene(game, 7, "Game", "game-scene");
        const NextStartMount mount = t.mountAtNextStart(fileOf(game), capabilities());
        EXPECT_TRUE(mount.restartRequired);
        EXPECT_STREQ(mount.code(), "restart_required");
        EXPECT_EQ(mount.status, BundleStatus::PendingRestart);
        EXPECT_TRUE(contains(mount.reason, "spend")) << mount.reason;
        EXPECT_TRUE(contains(mount.reason, kEconomy)) << mount.reason;
        EXPECT_EQ(t.servedCount(), servedBefore);
        EXPECT_EQ(t.findScene(7), nullptr);
        EXPECT_EQ(t.activeOf("game"), -1);

        // after a restart game's Economy is the newest and base still finds what it reads in it
        const BundleTable next = BundleTable::build(t.candidates(), capabilities());
        EXPECT_EQ(statusOf(next, "game", 200).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(next, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(servedBy(next, kEconomy), "game@200");
    }

    TEST(BundleTable, AtNextStartUnlocksAKnownBuild) {
        BundleManifest vip = manifestOf("vip", 200);
        vip.key = BundleKey::Own;
        addScene(vip, 9, "Vip", "vip");
        BundleCandidate locked = fileOf(vip);
        locked.locked = true;
        BundleTable t = BundleTable::build({locked}, capabilities());
        EXPECT_EQ(t.statuses()[0].status, BundleStatus::Locked);

        BundleCandidate unlocked = t.candidates()[0];
        unlocked.locked = false;
        const NextStartMount mount = t.mountAtNextStart(unlocked, capabilities());
        EXPECT_EQ(mount.candidate, 0);
        EXPECT_EQ(mount.status, BundleStatus::Active);
        EXPECT_EQ(t.candidates().size(), 1u);
        EXPECT_EQ(mount.addedScenes, std::vector<uint32_t>{9});
        EXPECT_EQ(t.mountAtNextStart(unlocked, capabilities()).status, BundleStatus::Active);
        EXPECT_EQ(t.candidates().size(), 1u);
    }

    TEST(BundleTable, WhenMountedReportsWhatChanged) {
        BundleManifest base = manifestOf("base", 100);
        addLua(base, kShared, "shared-100", exporting({"a"}));
        addLua(base, kUtil, "util", exporting({"u"}));
        addFile(base, "assets/menu.png", "menu-100");
        addFile(base, "assets/same.png", "same");
        addFile(base, "assets/old.png", "old");
        addScene(base, 1, "Menu", "menu-scene-100");
        addPrefab(base, "g1", "coin");
        base.stringTables = {{"menu", {"l10n/menu/en.json"}}};
        addFile(base, "l10n/menu/en.json", "texts-100");
        BundleManifest game = manifestOf("game", 150);
        addFile(game, "assets/game.png", "game");
        const BundleTable running = BundleTable::build({embeddedOf(base), fileOf(game)}, capabilities());

        BundleManifest newer = manifestOf("base", 200);
        newer.settings = {{"tags", {"a", "b"}}};
        addLua(newer, kShared, "shared-200", exporting({"a"}));
        addLua(newer, kUtil, "util", exporting({"u"}));
        addFile(newer, "assets/menu.png", "menu-200");
        addFile(newer, "assets/same.png", "same");
        addScene(newer, 1, "Menu", "menu-scene-200");
        addScene(newer, 2, "Shop", "shop");
        addPrefab(newer, "g1", "coin");
        addPrefab(newer, "g2", "gem");
        newer.stringTables = {{"menu", {"l10n/menu/en.json"}}};
        addFile(newer, "l10n/menu/en.json", "texts-200");
        const BundleTable::Rebuild rebuild = BundleTable::mountWhenMounted(running, fileOf(newer), capabilities());
        const BundleTable& t = rebuild.table;
        const TableDiff& diff = rebuild.diff;

        EXPECT_EQ(label(t, rebuild.candidate), "base@200");
        EXPECT_EQ(diff.changedLua, std::vector<std::string>{kShared});
        EXPECT_EQ(diff.changedFiles, (std::vector<std::string>{"assets/menu.png", "l10n/menu/en.json", "scenes/1.jscn"}));
        EXPECT_EQ(diff.addedPaths, (std::vector<std::string>{"prefabs/g2.jpfb", "scenes/2.jscn"}));
        EXPECT_EQ(diff.removedPaths, std::vector<std::string>{"assets/old.png"});
        EXPECT_EQ(diff.addedScenes, std::vector<uint32_t>{2});
        EXPECT_EQ(diff.replacedScenes, std::vector<uint32_t>{1});
        EXPECT_EQ(diff.addedPrefabs, std::vector<std::string>{"g2"});
        EXPECT_TRUE(diff.replacedPrefabs.empty());
        EXPECT_EQ(diff.changedStringTables, std::vector<std::string>{"menu"});
        EXPECT_TRUE(diff.settingsChanged);
        EXPECT_EQ(diff.becameActive, std::vector<int>{rebuild.candidate});
        EXPECT_EQ(diff.stoppedBeingActive, std::vector<int>{indexOf(t, "base", 100, BundleSource::Embedded)});
        EXPECT_TRUE(diff.keptRefused.empty());
        EXPECT_TRUE(diff.changedViews.empty());
        EXPECT_EQ(servedBy(t, "assets/same.png"), "base@200");
        // exactly what a start with these candidates builds
        EXPECT_EQ(dump(t), dump(BundleTable::build(t.candidates(), capabilities())));

        // the same build again changes nothing
        const BundleTable::Rebuild again = BundleTable::mountWhenMounted(t, fileOf(newer), capabilities());
        EXPECT_EQ(again.candidate, rebuild.candidate);
        EXPECT_TRUE(again.diff.changedLua.empty() && again.diff.changedFiles.empty() && again.diff.addedPaths.empty() &&
                    again.diff.removedPaths.empty() && again.diff.becameActive.empty() && !again.diff.settingsChanged);
    }

    TEST(BundleTable, WhenMountedARunningBundleARefusalWouldStopKeepsRunning) {
        BundleManifest old = manifestOf("old", 100);
        addLua(old, kEconomy, "economy-100", exporting({"earn", "spend"}, 0, true));
        uses(old, kEconomy, {"spend"});
        // shared runs menu's Shared, the newest until the mount
        BundleManifest shared = manifestOf("shared", 90);
        addLua(shared, kShared, "shared-90", exporting({"x"}));
        uses(shared, kShared, {"x"});
        BundleManifest menu = manifestOf("menu", 95);
        addLua(menu, kShared, "shared-95", exporting({"x"}));
        const BundleTable running = BundleTable::build({fileOf(old), fileOf(shared), fileOf(menu)}, capabilities());
        ASSERT_EQ(statusOf(running, "old", 100).status, BundleStatus::Active);
        ASSERT_EQ(seenBy(running, "shared", 90, kShared), "menu@95");

        BundleManifest next = manifestOf("next", 200);
        addLua(next, kEconomy, "economy-200", exporting({"earn"}, 0, true));
        addLua(next, kShared, "shared-200", exporting({"y"}));
        const BundleTable::Rebuild rebuild = BundleTable::mountWhenMounted(running, fileOf(next), capabilities());
        const BundleTable& t = rebuild.table;
        const int oldIndex = indexOf(t, "old", 100);
        EXPECT_EQ(rebuild.diff.keptRefused, std::vector<int>{oldIndex});
        EXPECT_EQ(statusOf(t, "old", 100).status, BundleStatus::Active);
        EXPECT_TRUE(contains(statusOf(t, "old", 100).reason, "spend")) << statusOf(t, "old", 100).reason;
        EXPECT_TRUE(contains(statusOf(t, "old", 100).reason, "next start")) << statusOf(t, "old", 100).reason;
        // it keeps the Economy it runs; everyone else gets the new one
        EXPECT_EQ(seenBy(t, "old", 100, kEconomy), "old@100");
        EXPECT_EQ(servedBy(t, kEconomy), "next@200");
        EXPECT_EQ(rebuild.diff.changedLua, (std::vector<std::string>{kEconomy, kShared}));
        // a bundle broken against a module that is not single-copy gets its own copy: its view changed
        EXPECT_EQ(seenBy(t, "shared", 90, kShared), "shared@90");
        ASSERT_EQ(rebuild.diff.changedViews.size(), 1u);
        EXPECT_EQ(label(t, rebuild.diff.changedViews[0].bundle), "shared@90");
        EXPECT_EQ(rebuild.diff.changedViews[0].key, kShared);
        EXPECT_TRUE(rebuild.diff.stoppedBeingActive.empty());

        // the next start refuses it
        const BundleTable start = BundleTable::build(t.candidates(), capabilities());
        EXPECT_EQ(statusOf(start, "old", 100).status, BundleStatus::NeedsUpdate);
    }

    TEST(BundleTable, WhenMountedAnUnlockedBundleTakesPart) {
        BundleManifest base = manifestOf("base", 100);
        BundleManifest vip = manifestOf("vip", 300);
        vip.key = BundleKey::Own;
        addScene(vip, 9, "Vip", "vip");
        BundleCandidate locked = fileOf(vip);
        locked.locked = true;
        const BundleTable running = BundleTable::build({embeddedOf(base), locked}, capabilities());
        EXPECT_EQ(label(running, running.settingsBundle()), "base@100e");

        BundleCandidate unlocked = locked;
        unlocked.locked = false;
        const BundleTable::Rebuild rebuild = BundleTable::mountWhenMounted(running, unlocked, capabilities());
        EXPECT_EQ(rebuild.candidate, 1);
        EXPECT_EQ(rebuild.table.candidates().size(), 2u);
        EXPECT_EQ(rebuild.diff.becameActive, std::vector<int>{1});
        EXPECT_EQ(rebuild.diff.addedScenes, std::vector<uint32_t>{9});
        EXPECT_TRUE(rebuild.diff.settingsChanged);
        EXPECT_EQ(label(rebuild.table, rebuild.table.settingsBundle()), "vip@300");
    }

    // the base rule: base holds and reads a single-copy Economy
    BundleManifest baseWithEconomy() {
        BundleManifest base = manifestOf("base", 100);
        base.startScene = 1;
        addScene(base, 1, "Menu", "menu");
        addLua(base, kEconomy, "economy-base", exporting({"earn", "spend"}, 0, true));
        uses(base, kEconomy, {"earn", "spend"});
        return base;
    }

    BundleManifest minigame(const std::string& name, uint64_t stamp, uint32_t scene, std::vector<std::string> economyExports, int compat = 0) {
        BundleManifest m = manifestOf(name, stamp);
        addScene(m, scene, name, name + "-scene");
        addFile(m, "assets/" + name + ".png", name + "-png");
        addLua(m, kEconomy, "economy-" + name, exporting(std::move(economyExports), compat, true));
        uses(m, kEconomy, {"earn"});
        return m;
    }

    TEST(BundleTable, BaseIsNeverRefusedForAnotherBundlesSingleCopyModule) {
        // arcade's newer Economy lacks what base reads: arcade is refused, not base
        const BundleTable t = expectOrderIndependent({embeddedOf(baseWithEconomy()), fileOf(minigame("arcade", 300, 3, {"earn"})),
                                                      fileOf(minigame("puzzle", 200, 2, {"earn", "spend"}))});
        const CandidateStatus& arcade = statusOf(t, "arcade", 300);
        EXPECT_EQ(arcade.status, BundleStatus::NeedsUpdate);
        EXPECT_EQ(arcade.module, kEconomy);
        EXPECT_EQ(arcade.missing, std::vector<std::string>{"spend"});
        expectContainsAll(arcade.reason, {"'arcade'", "'base'", kEconomy, "spend", "export base again"});
        EXPECT_EQ(statusOf(t, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(t, "puzzle", 200).status, BundleStatus::Active);
        // the next newest copy serves, and the refused bundle takes no part
        EXPECT_EQ(servedBy(t, kEconomy), "puzzle@200");
        EXPECT_EQ(t.startScene(), 1u);
        EXPECT_EQ(sceneBy(t, 1), "base@100e");
        EXPECT_EQ(sceneBy(t, 2), "puzzle@200");
        EXPECT_EQ(t.findScene(3), nullptr);
        EXPECT_EQ(servedBy(t, "assets/arcade.png"), "-");
        EXPECT_EQ(label(t, t.settingsBundle()), "puzzle@200");
    }

    TEST(BundleTable, TheBaseRuleTriesEveryNewerCopyInTurn) {
        // both minigames' copies break base, one by a name and one by compat: both are refused
        const BundleTable t = expectOrderIndependent({embeddedOf(baseWithEconomy()), fileOf(minigame("arcade", 300, 3, {"earn"})),
                                                      fileOf(minigame("puzzle", 200, 2, {"earn", "spend"}, 1))});
        EXPECT_EQ(statusOf(t, "arcade", 300).status, BundleStatus::NeedsUpdate);
        const CandidateStatus& puzzle = statusOf(t, "puzzle", 200);
        EXPECT_EQ(puzzle.status, BundleStatus::NeedsUpdate);
        EXPECT_TRUE(puzzle.missing.empty());
        expectContainsAll(puzzle.reason, {"'puzzle'", "'base'", "compat 1 where base's own has 0"});
        EXPECT_EQ(statusOf(t, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(servedBy(t, kEconomy), "base@100e");
        EXPECT_EQ(t.startScene(), 1u);
    }

    TEST(BundleTable, ACompatibleNewerSingleCopyModuleRefusesNothing) {
        const BundleTable t = expectOrderIndependent({embeddedOf(baseWithEconomy()), fileOf(minigame("arcade", 300, 3, {"earn", "spend", "bonus"})),
                                                      fileOf(minigame("puzzle", 200, 2, {"earn", "spend"}))});
        for (const char* name : {"arcade", "puzzle"}) EXPECT_GE(t.activeOf(name), 0) << name;
        EXPECT_EQ(statusOf(t, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(servedBy(t, kEconomy), "arcade@300");
        EXPECT_EQ(label(t, t.resolveLua(indexOf(t, "base", 100, BundleSource::Embedded), kEconomy).bundle), "arcade@300");
    }

    TEST(BundleTable, TwoMinigamesOverASingleCopyModuleRefuseTheOlder) {
        BundleManifest base = manifestOf("base", 100);
        base.startScene = 1;
        addScene(base, 1, "Menu", "menu");
        BundleManifest puzzle = minigame("puzzle", 200, 2, {"earn", "spend"});
        uses(puzzle, kEconomy, {"spend"});
        const BundleTable t = expectOrderIndependent({embeddedOf(base), fileOf(minigame("arcade", 300, 3, {"earn"})), fileOf(puzzle)});
        EXPECT_EQ(statusOf(t, "arcade", 300).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(t, "puzzle", 200).status, BundleStatus::NeedsUpdate);
        EXPECT_EQ(statusOf(t, "puzzle", 200).missing, std::vector<std::string>{"spend"});
        EXPECT_EQ(statusOf(t, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
    }

    TEST(BundleTable, ANewerBuildOfBaseRefusesTheBundlesItBreaks) {
        BundleManifest newBase = baseWithEconomy();
        newBase.buildStamp = 400;
        newBase.lua[kEconomy] = exporting({"earn"}, 0, true);
        newBase.files[kEconomy].sha256 = "economy-base-400";
        newBase.lua["lua/base/Main.lua"].uses[kEconomy] = {"earn"};
        BundleManifest puzzle = minigame("puzzle", 200, 2, {"earn", "spend"});
        uses(puzzle, kEconomy, {"spend"});
        const BundleTable t = expectOrderIndependent({embeddedOf(baseWithEconomy()), fileOf(newBase), fileOf(puzzle)});
        EXPECT_EQ(label(t, t.activeOf("base")), "base@400");
        EXPECT_EQ(statusOf(t, "puzzle", 200).status, BundleStatus::NeedsUpdate);
        EXPECT_TRUE(contains(statusOf(t, "puzzle", 200).reason, "'base'")) << statusOf(t, "puzzle", 200).reason;
    }

    TEST(BundleTable, WhenMountedTheBaseRuleRefusesTheMountedBundle) {
        const BundleTable running = BundleTable::build({embeddedOf(baseWithEconomy()), fileOf(minigame("puzzle", 200, 2, {"earn", "spend"}))},
                                                       capabilities());
        const BundleTable::Rebuild rebuild = BundleTable::mountWhenMounted(running, fileOf(minigame("arcade", 300, 3, {"earn"})), capabilities());
        const BundleTable& t = rebuild.table;
        EXPECT_EQ(statusOf(t, "arcade", 300).status, BundleStatus::NeedsUpdate);
        EXPECT_TRUE(contains(statusOf(t, "arcade", 300).reason, "export base again")) << statusOf(t, "arcade", 300).reason;
        EXPECT_EQ(statusOf(t, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(t, "puzzle", 200).status, BundleStatus::Active);
        EXPECT_TRUE(rebuild.diff.becameActive.empty());
        EXPECT_TRUE(rebuild.diff.stoppedBeingActive.empty());
        EXPECT_TRUE(rebuild.diff.keptRefused.empty());
        EXPECT_TRUE(rebuild.diff.changedLua.empty());
        EXPECT_TRUE(rebuild.diff.addedScenes.empty());
        EXPECT_EQ(t.startScene(), 1u);
    }

    TEST(BundleTable, AtNextStartTheBaseRuleRefusesTheIncomingBundle) {
        BundleTable t = BundleTable::build({embeddedOf(baseWithEconomy())}, capabilities());
        const size_t servedBefore = t.servedCount();
        // arcade itself reads only earn, which base's copy has; base could not use arcade's newer copy
        const NextStartMount arcade = t.mountAtNextStart(fileOf(minigame("arcade", 300, 3, {"earn"})), capabilities());
        EXPECT_EQ(arcade.status, BundleStatus::NeedsUpdate);
        EXPECT_STREQ(arcade.code(), "needs_update");
        expectContainsAll(arcade.reason, {"'arcade'", "'base'", "spend", "export base again"});
        EXPECT_EQ(t.servedCount(), servedBefore);
        EXPECT_EQ(t.findScene(3), nullptr);

        const NextStartMount puzzle = t.mountAtNextStart(fileOf(minigame("puzzle", 200, 2, {"earn", "spend"})), capabilities());
        EXPECT_EQ(puzzle.status, BundleStatus::Active);
        EXPECT_EQ(puzzle.addedScenes, std::vector<uint32_t>{2});
        EXPECT_EQ(servedBy(t, kEconomy), "base@100e");

        // the next start agrees
        const BundleTable next = BundleTable::build(t.candidates(), capabilities());
        EXPECT_EQ(statusOf(next, "arcade", 300).status, BundleStatus::NeedsUpdate);
        EXPECT_EQ(statusOf(next, "puzzle", 200).status, BundleStatus::Active);
        EXPECT_EQ(statusOf(next, "base", 100, BundleSource::Embedded).status, BundleStatus::Active);
        EXPECT_EQ(servedBy(next, kEconomy), "puzzle@200");
    }

    TEST(BundleTable, StatusNames) {
        EXPECT_STREQ(statusName(BundleStatus::Active), "active");
        EXPECT_STREQ(statusName(BundleStatus::Superseded), "superseded");
        EXPECT_STREQ(statusName(BundleStatus::PendingRestart), "pending_restart");
        EXPECT_STREQ(statusName(BundleStatus::Disabled), "disabled");
        EXPECT_STREQ(statusName(BundleStatus::Locked), "locked");
        EXPECT_STREQ(statusName(BundleStatus::NeedsUpdate), "needs_update");
        EXPECT_STREQ(statusName(BundleStatus::NeedsAppUpdate), "needs_app_update");
        EXPECT_STREQ(statusName(BundleStatus::WrongPlatform), "wrong_platform");
    }

    // R35: 20 bundles and 20 000 files under 10 ms on the Linux CI runner, enforced where
    // perfSlack() asks for it (the benchmark run)
    TEST(BundleTableBench, Build20BundlesOf20000Files) {
        constexpr int kBundles = 20;
        constexpr int kSharedPaths = 400; // paths every bundle holds
        constexpr int kOwn = 550;         // paths only one bundle holds
        constexpr int kModules = 50;      // Lua modules every bundle holds
        std::vector<BundleCandidate> candidates;
        size_t files = 0;
        for (int b = 0; b < kBundles; b++) {
            BundleManifest m = manifestOf("bundle-" + std::to_string(b), 1000 + uint64_t(b));
            const std::string sha = "sha-" + std::to_string(b);
            for (int i = 0; i < kSharedPaths; i++) addFile(m, "assets/shared/Texture" + std::to_string(i) + ".ktx2", sha);
            for (int i = 0; i < kOwn; i++) addFile(m, "assets/" + m.name + "/File" + std::to_string(i) + ".ktx2", sha);
            for (int i = 0; i < kModules; i++) {
                const std::string key = "lua/shared/Module" + std::to_string(i) + ".lua";
                // every other bundle's modules lack a name the others read: private copies to make
                LuaFile info = exporting({"f0", "f1", "f2", b % 2 ? "odd" : "even"});
                info.uses["lua/shared/Module" + std::to_string((i + 1) % kModules) + ".lua"] = {"f0", "f1", b % 2 ? "odd" : "even"};
                addLua(m, key, sha, info);
            }
            for (int s = 0; s < 5; s++) addScene(m, uint32_t(b * 10 + s + 1), m.name + "-scene" + std::to_string(s), sha);
            files += m.files.size();
            candidates.push_back(fileOf(std::move(m)));
        }
        ASSERT_GE(files, 20000u);

        const PlayerCapabilities caps = capabilities();
        std::vector<double> times;
        size_t served = 0;
        size_t privates = 0;
        for (int run = 0; run < 7; run++) {
            std::vector<BundleCandidate> copy = candidates;
            const auto start = std::chrono::steady_clock::now();
            const BundleTable t = BundleTable::build(std::move(copy), caps);
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            served = t.servedCount();
            privates = 0;
            for (const CandidateStatus& status : t.statuses()) privates += status.privateModules.size();
        }
        std::sort(times.begin(), times.end());
        const double median = times[times.size() / 2];
        std::printf("[bench] BundleTable::build %d bundles, %zu files (%zu paths served, %zu private modules): %.3f ms median of %zu\n",
                    kBundles, files, served, privates, median, times.size());
        EXPECT_EQ(served, size_t(kSharedPaths + kBundles * (kOwn + 5) + kModules));
        EXPECT_EQ(privates, size_t(kBundles / 2 * kModules));
        if (const double slack = testsupport::perfSlack(); slack > 0.0) {
            EXPECT_LT(median, 10.0 * slack);
        }
    }

}  // namespace BundleTableTest_cpp
