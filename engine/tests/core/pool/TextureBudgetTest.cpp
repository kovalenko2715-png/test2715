// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// Spec S14 R12 / AC13: the texture quality setting drops top mips of streamable cooked textures
// and leaves their logical size; the memory budget drops one more mip from the largest
// streamable texture until the resident bytes fit, each keeping at least 64 px, never touching
// sprites and UI.

#include "Engine.h"
#include "jobs/JobSystem.h"
#include "pool/TextureDataPool.h"
#include "texture/CookedTextures.h"
#include "texture/Ktx2.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"

#include "TempDir.h"
#include "TextureLoadTestAccess.h"

#include <gtest/gtest.h>

#include <fstream>
#include <map>

namespace TextureBudgetTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // a 256 px RGBA8 cook with its full chain, as the raw writer stores it
    std::vector<uint8_t> budgetKtx2(int seed){
        std::vector<std::vector<uint8_t>> levels;
        int size = 256;
        while (true){
            std::vector<uint8_t> level((size_t)size * size * 4);
            for (size_t i = 0; i < level.size(); i++)
                level[i] = (uint8_t)((i * 31 + (size_t)seed * 17 + (size_t)size) & 0xFF);
            levels.push_back(std::move(level));
            if (size == 1)
                break;
            size /= 2;
        }
        Ktx2::WriteDesc desc;
        desc.format = GpuTextureFormat::RGBA8;
        desc.srgb = true;
        desc.width = desc.height = 256;
        for (const std::vector<uint8_t>& level : levels)
            desc.levels.push_back(std::span<const uint8_t>(level));
        std::vector<uint8_t> out;
        std::string error;
        EXPECT_TRUE(Ktx2::write(desc, out, error)) << error;
        return out;
    }

    class TextureBudget : public ::testing::Test {
    protected:
        TempDir dir;
        std::map<std::string, CookedTextureEntry> entries;
        std::vector<std::string> ids;
        const int quality = TextureDataPool::getTextureQuality();
        const uint64_t budget = TextureDataPool::getMemoryBudget();
        const bool async = Engine::isAsyncLoading();

        void addCooked(const std::string& assetPath, bool streamable, int seed){
            const std::vector<uint8_t> bytes = budgetKtx2(seed);
            const std::string file = dir.file(assetPath + ".ktx2").generic_string();
            std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            CookedTextureEntry entry;
            entry.file = file;
            entry.width = entry.height = 256;
            entry.format = "RGBA8";
            entry.flags = streamable ? TEXTURE_FLAG_STREAMABLE : 0;
            entry.levels = 9;
            entry.bytes = bytes.size();
            entry.tailBytes = bytes.size();
            entries[assetPath] = entry;
        }

        void SetUp() override{
            Engine::setAsyncLoading(false);
            TextureDataPool::setMemoryBudget(0);
            TextureDataPool::setTextureQuality(0);
            if (quality || budget) settle();
            for (int i = 0; i < 4; i++)
                addCooked("budget/texture" + std::to_string(i) + ".png", true, i);
            addCooked("budget/sprite.png", false, 9);
            std::map<std::string, CookedTextureEntry>* table = &entries;
            CookedTextures::setProvider([table](const std::string& path, CookedTextureEntry& out){
                auto it = table->find(path);
                if (it == table->end())
                    return false;
                out = it->second;
                return true;
            }, "desktop");
        }

        void TearDown() override{
            for (const std::string& id : ids)
                TextureDataPool::remove(id);
            Engine::setAsyncLoading(async);
            TextureDataPool::setMemoryBudget(budget);
            TextureDataPool::setTextureQuality(quality);
            settle();
            CookedTextures::setProvider(nullptr, "");
        }

        std::shared_ptr<std::array<TextureData, 6>> load(const std::string& path){
            ids.push_back(path);
            const auto result = TextureDataPool::loadFromFile(path, {path, "", "", "", "", ""}, 1);
            EXPECT_EQ(result.state, ResourceLoadState::Finished) << path << ": " << result.errorMessage;
            return result.data;
        }

        // The budget plans every drop in one pass. Each fixture file holds its entire
        // raw mip chain, so adopting those reloads must not start another one.
        void settle(){
            TextureDataPool::update();
            for (const TextureResidentInfo& info : TextureDataPool::getResidentTextures()){
                const auto reload = TextureLoadTestAccess::pending(info.id, true);
                if (!reload) continue;
                reload.wait();
                EXPECT_EQ(reload.status(), jobs::TaskStatus::Completed) << info.id;
            }
            TextureDataPool::update();
            EXPECT_EQ(TextureDataPool::pendingWorkCount(), 0u) << TextureDataPool::describeLoading(8, false);
        }

        TextureResidentInfo resident(const std::string& id){
            for (const TextureResidentInfo& info : TextureDataPool::getResidentTextures())
                if (info.id == id)
                    return info;
            ADD_FAILURE() << id << " is not resident";
            return {};
        }
    };

}

TEST_F(TextureBudget, QualityDropsTopMipsAndKeepsTheLogicalSize){
    TextureDataPool::setTextureQuality(1);
    auto data = load("budget/texture0.png");
    ASSERT_TRUE(data);
    const TextureResidentInfo info = resident("budget/texture0.png");
    EXPECT_TRUE(info.cooked);
    EXPECT_TRUE(info.streamable);
    EXPECT_EQ(info.storedWidth, 128);
    EXPECT_EQ(info.logicalWidth, 256);
    EXPECT_EQ(info.droppedLevels, 1);
    // a quarter of the bytes: half the edge
    EXPECT_EQ(info.bytes, (uint64_t)((128 * 128 + 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1) * 4));
    EXPECT_EQ(data->at(0).getOriginalWidth(), 256);
    // sprites and UI keep every level
    load("budget/sprite.png");
    EXPECT_EQ(resident("budget/sprite.png").storedWidth, 256);
    // back to full quality: the next update reloads it
    TextureDataPool::setTextureQuality(0);
    settle();
    EXPECT_EQ(resident("budget/texture0.png").storedWidth, 256);
}

TEST_F(TextureBudget, TheLargestStreamableDropsUntilItFits){
    // the pool is the process's: what earlier tests left resident counts against the budget too
    const uint64_t others = TextureDataPool::getResidentBytes();
    for (int i = 0; i < 4; i++)
        load("budget/texture" + std::to_string(i) + ".png");
    load("budget/sprite.png");
    const uint64_t full = TextureDataPool::getResidentBytes();
    EXPECT_GT(full - others, 1700000u);

    TextureDataPool::setMemoryBudget(others + 1000000);
    settle();
    EXPECT_LE(TextureDataPool::getResidentBytes(), others + 1000000u);
    int dropped = 0;
    for (int i = 0; i < 4; i++){
        const TextureResidentInfo info = resident("budget/texture" + std::to_string(i) + ".png");
        dropped += info.storedWidth < 256 ? 1 : 0;
        EXPECT_EQ(info.logicalWidth, 256);
    }
    EXPECT_EQ(dropped, 3);      // three drops fit it, the fourth stays whole
    EXPECT_EQ(resident("budget/sprite.png").storedWidth, 256);

    // a budget that cannot be met: every streamable texture keeps 64 px, the sprite all of it
    TextureDataPool::setMemoryBudget(100000);
    settle();
    for (int i = 0; i < 4; i++)
        EXPECT_EQ(resident("budget/texture" + std::to_string(i) + ".png").storedWidth, 64);
    EXPECT_EQ(resident("budget/sprite.png").storedWidth, 256);

    // no budget: everything comes back
    TextureDataPool::setMemoryBudget(0);
    settle();
    EXPECT_EQ(TextureDataPool::getResidentBytes(), full);
}

}  // namespace TextureBudgetTest_cpp
