// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The names PrefabManager::findPrefab (and so PrefabAsset.load) resolves (#551): the
// project-relative path, the GUID, a bare file name of one prefab, and an assets-relative path
// ("duo/prefabs/DuoSpike.prefab", how particle textures and other asset paths of a script read).
// The handles registration hands out (content-bundles R12, R17): a prefab is registered by its GUID,
// its id is a handle of the running game that later registrations never change.

#include "Scene.h"
#include "manager/PrefabAsset.h"
#include "manager/PrefabManager.h"

#include <gtest/gtest.h>

namespace PrefabManagerTest_cpp {

using namespace jasperengine;

namespace {
    // the registry is process-wide: every test starts and ends empty
    class PrefabManagerTest : public ::testing::Test {
    protected:
        void SetUp() override{ PrefabManager::clearAll(); }
        void TearDown() override{ PrefabManager::clearAll(); }
    };

    bool noFactory(Scene*, Entity){ return true; }
}

TEST_F(PrefabManagerTest, AssetsRelativePathFindsTheProjectRelativeOne){
    const uint32_t spike = PrefabManager::registerPrefab("guid-spike", "assets/duo/prefabs/DuoSpike.prefab", &noFactory);
    const uint32_t bat = PrefabManager::registerPrefab("enemies/Bat.prefab", &noFactory);  // a project with its assets at its root
    ASSERT_NE(spike, 0u);
    ASSERT_NE(bat, 0u);

    EXPECT_EQ(PrefabManager::findPrefab("assets/duo/prefabs/DuoSpike.prefab"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("guid-spike"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("DuoSpike"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("duo/prefabs/DuoSpike.prefab"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("duo\\prefabs\\DuoSpike"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("./duo/prefabs/DuoSpike.prefab"), spike);
    EXPECT_EQ(PrefabManager::findPrefab("assets/enemies/Bat.prefab"), bat);
    EXPECT_EQ(PrefabManager::findPrefab("prefabs/DuoSpike.prefab"), 0u);  // not a suffix match

    EXPECT_EQ(PrefabAsset::load("duo/prefabs/DuoSpike.prefab").getId(), spike);
}

namespace {
    int built = 0;
    bool buildsOne(Scene*, Entity){ built = 1; return true; }
    bool buildsTwo(Scene*, Entity){ built = 2; return true; }
}

// A game registers its prefabs in game.json's order: handles 1, 2, 3, ..., what Lua's ids were when
// they were positions in that list
TEST_F(PrefabManagerTest, HandlesFollowTheRegistrationOrder){
    EXPECT_EQ(PrefabManager::registerPrefab("b0b0", "prefabs/Bullet", &noFactory), 1u);
    EXPECT_EQ(PrefabManager::registerPrefab("e0e0", "prefabs/Enemy", &noFactory), 2u);
    EXPECT_EQ(PrefabManager::registerPrefab("f0f0", "prefabs/Wheel", &noFactory), 3u);
    EXPECT_EQ(PrefabManager::findPrefabByGuid("e0e0"), 2u);
    EXPECT_EQ(PrefabManager::getPrefabGuid(3), "f0f0");

    // the next game starts again from 1
    PrefabManager::clearAll();
    EXPECT_EQ(PrefabManager::registerPrefab("f0f0", "prefabs/Wheel", &noFactory), 1u);
}

// Content mounted while the game runs registers more prefabs: they get new handles, and what a script
// already holds (an id, a PrefabAsset) keeps naming the same prefab
TEST_F(PrefabManagerTest, RegisteringLaterKeepsTheHandlesGiven){
    const uint32_t enemy = PrefabManager::registerPrefab("e0e0", "prefabs/Enemy", &noFactory);
    const uint32_t wheel = PrefabManager::registerPrefab("f0f0", "prefabs/Wheel", &noFactory);
    const PrefabAsset held = PrefabAsset::load("prefabs/Wheel");
    ASSERT_EQ(held.getId(), wheel);

    // a prefab sorting first, registered after startup
    const uint32_t apple = PrefabManager::registerPrefab("a0a0", "prefabs/Apple", &noFactory);
    EXPECT_NE(apple, 0u);
    EXPECT_NE(apple, enemy);
    EXPECT_NE(apple, wheel);
    EXPECT_EQ(PrefabManager::findPrefab("prefabs/Enemy"), enemy);
    EXPECT_EQ(PrefabManager::findPrefab("prefabs/Wheel"), wheel);
    EXPECT_EQ(held.getId(), wheel) << "a PrefabAsset taken before names the same prefab";
    EXPECT_EQ(PrefabManager::getPrefabCount(), 3);
}

// A newer copy of a prefab (a newer bundle's, R17) is registered by the same GUID: its factory
// replaces the old one under the handle the prefab had
TEST_F(PrefabManagerTest, RegisteringAGuidAgainReplacesItsFactoryAndKeepsItsHandle){
    const uint32_t first = PrefabManager::registerPrefab("e0e0", "prefabs/Enemy", &buildsOne);
    PrefabManager::registerPrefab("f0f0", "prefabs/Wheel", &noFactory);
    const uint32_t again = PrefabManager::registerPrefab("e0e0", "prefabs/Enemy", &buildsTwo);
    EXPECT_EQ(again, first);
    EXPECT_EQ(PrefabManager::getPrefabCount(), 2);

    Scene scene;
    built = 0;
    EXPECT_NE(PrefabManager::instantiate(first, &scene), NULL_ENTITY);
    EXPECT_EQ(built, 2) << "the newer factory builds it";

    // a prefab made in code (no GUID) is known by its name
    const uint32_t made = PrefabManager::registerPrefab("fx/sparkle", &buildsOne);
    EXPECT_EQ(PrefabManager::registerPrefab("fx/sparkle.prefab", &buildsTwo), made);
    EXPECT_EQ(PrefabManager::getPrefabCount(), 3);
}

}  // namespace PrefabManagerTest_cpp
