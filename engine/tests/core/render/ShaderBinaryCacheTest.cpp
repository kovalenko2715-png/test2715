// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The on-device cache of compiled shader programs (render/ShaderBinaryCache.h, spec S32 deviation 10):
// an entry round-trips with its format, a damaged or foreign one reads as absent and goes, a scan
// knows what a previous run wrote and removes other devices' directories and leftover temporaries,
// the total stays under the cap (oldest first), and a clear empties it.

#include "render/ShaderBinaryCache.h"

#include "io/AtomicFile.h"

#include "TempDir.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <vector>

namespace ShaderBinaryCacheTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    std::vector<uint8_t> shaderCacheBlob(size_t size, uint8_t seed){
        std::vector<uint8_t> data(size);
        for (size_t i = 0; i < size; i++)
            data[i] = (uint8_t)(seed + i * 7);
        return data;
    }

    // the only file of a directory (an entry)
    std::filesystem::path shaderCacheOnlyFile(const std::string& directory){
        std::filesystem::path found;
        for (const auto& entry : std::filesystem::directory_iterator(directory))
            found = entry.path();
        return found;
    }

}

TEST(ShaderBinaryCache, AnEntryRoundTripsWithItsFormat){
    TempDir dir;
    ShaderBinaryCache cache;
    cache.open(dir.str(), "gl", "Mesa|llvmpipe|4.5|0x875f|engine 1");
    cache.scan();
    const ShaderCacheKey key = ShaderBinaryCache::makeKey({"vertex source", "fragment source"});
    EXPECT_FALSE(cache.contains(key));
    const std::vector<uint8_t> blob = shaderCacheBlob(4737, 3);
    ASSERT_TRUE(cache.write(key, 0x875f, blob.data(), blob.size()));
    EXPECT_TRUE(cache.contains(key));
    EXPECT_EQ(cache.getEntryCount(), 1u);

    // a later run on the same device knows it from the scan
    ShaderBinaryCache later;
    later.open(dir.str(), "gl", "Mesa|llvmpipe|4.5|0x875f|engine 1");
    later.scan();
    ASSERT_TRUE(later.contains(key));
    uint32_t format = 0;
    std::vector<uint8_t> read;
    ASSERT_TRUE(later.read(key, format, read));
    EXPECT_EQ(format, 0x875fu);
    EXPECT_EQ(read, blob);
}

TEST(ShaderBinaryCache, TheRenderThreadSeesThePublishedIndexWhileAWriteIsPending){
    TempDir dir;
    ShaderBinaryCache cache;
    cache.open(dir.str(), "gl", "device");
    cache.scan();
    const auto first = ShaderBinaryCache::makeKey({"first"});
    const auto next = ShaderBinaryCache::makeKey({"next"});
    const auto blob = shaderCacheBlob(128, 1);
    ASSERT_TRUE(cache.write(first, 1, blob.data(), blob.size()));
    const auto bytes = cache.getBytes();
    const auto directory = cache.getDirectory();

    bool foundFirst = false, foundNext = false;
    size_t count = 0;
    uint64_t observedBytes = 0;
    std::promise<void> observed;
    std::thread reader;
    io::setAtomicFileFaultInjector([&, writer = std::this_thread::get_id()](std::string_view step, const std::filesystem::path& path){
        if (writer == std::this_thread::get_id() && step == "rename" && path.parent_path() == directory && !reader.joinable()){
            reader = std::thread([&](){
                foundFirst = cache.contains(first);
                foundNext = cache.contains(next);
                count = cache.getEntryCount();
                observedBytes = cache.getBytes();
                observed.set_value();
            });
            // A broken reader would wait for this rename. Release it so the test reports
            // which index it saw instead of hanging the binary.
            observed.get_future().wait_for(std::chrono::seconds(5));
        }
        return std::error_code{};
    });
    const bool saved = cache.write(next, 1, blob.data(), blob.size());
    io::setAtomicFileFaultInjector(nullptr);
    ASSERT_TRUE(reader.joinable());
    reader.join();
    ASSERT_TRUE(saved);
    EXPECT_TRUE(foundFirst);
    EXPECT_FALSE(foundNext);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(observedBytes, bytes);
    EXPECT_TRUE(cache.contains(next));
    EXPECT_EQ(cache.getEntryCount(), 2u);
}

TEST(ShaderBinaryCache, KeysOfDifferentInputsDiffer){
    EXPECT_FALSE(ShaderBinaryCache::makeKey({"ab", "c"}) == ShaderBinaryCache::makeKey({"a", "bc"}));
    EXPECT_FALSE(ShaderBinaryCache::makeKey({"vs", "fs"}) == ShaderBinaryCache::makeKey({"vs", "fs2"}));
    EXPECT_TRUE(ShaderBinaryCache::makeKey({"vs", "fs"}) == ShaderBinaryCache::makeKey({"vs", "fs"}));
}

TEST(ShaderBinaryCache, ADamagedEntryReadsAsAbsentAndGoes){
    TempDir dir;
    ShaderBinaryCache cache;
    cache.open(dir.str(), "gl", "device");
    cache.scan();
    const ShaderCacheKey key = ShaderBinaryCache::makeKey({"damaged"});
    const std::vector<uint8_t> blob = shaderCacheBlob(1000, 9);
    ASSERT_TRUE(cache.write(key, 1, blob.data(), blob.size()));
    // one byte of the data flipped: the checksum no longer matches
    const std::filesystem::path file = shaderCacheOnlyFile(cache.getDirectory());
    {
        std::fstream stream(file, std::ios::in | std::ios::out | std::ios::binary);
        stream.seekp(-10, std::ios::end);
        stream.put((char)0x5a);
    }
    uint32_t format = 0;
    std::vector<uint8_t> read;
    EXPECT_FALSE(cache.read(key, format, read));
    EXPECT_TRUE(read.empty());
    EXPECT_FALSE(cache.contains(key));
    EXPECT_FALSE(std::filesystem::exists(file)) << "a damaged entry is removed";
}

TEST(ShaderBinaryCache, AnotherProgramsEntryUnderTheNameReadsAsAbsent){
    TempDir dir;
    ShaderBinaryCache cache;
    cache.open(dir.str(), "gl", "device");
    cache.scan();
    const ShaderCacheKey key = ShaderBinaryCache::makeKey({"one"});
    const std::vector<uint8_t> blob = shaderCacheBlob(64, 1);
    ASSERT_TRUE(cache.write(key, 1, blob.data(), blob.size()));
    // the same file name asked with another length (a hash collision): the header says no
    ShaderCacheKey other = key;
    other.length += 1;
    std::filesystem::rename(shaderCacheOnlyFile(cache.getDirectory()),
                            std::filesystem::path(cache.getDirectory()) /
                                (shaderCacheOnlyFile(cache.getDirectory()).filename().string().substr(0, 17) + std::to_string(other.length) + ".bin"));
    cache.scan();
    uint32_t format = 0;
    std::vector<uint8_t> read;
    EXPECT_TRUE(cache.contains(other));
    EXPECT_FALSE(cache.read(other, format, read));
    EXPECT_FALSE(cache.contains(other));
}

TEST(ShaderBinaryCache, AScanRemovesOtherDevicesAndLeftovers){
    TempDir dir;
    ShaderBinaryCache old;
    old.open(dir.str(), "gl", "driver 1.0");
    old.scan();
    const std::vector<uint8_t> blob = shaderCacheBlob(128, 2);
    ASSERT_TRUE(old.write(ShaderBinaryCache::makeKey({"a"}), 1, blob.data(), blob.size()));
    const std::string oldDirectory = old.getDirectory();
    // another backend's directory stays
    ShaderBinaryCache vulkan;
    vulkan.open(dir.str(), "vulkan", "driver 1.0");
    vulkan.scan();
    ASSERT_TRUE(vulkan.write(ShaderBinaryCache::makeKey({"a"}), 1, blob.data(), blob.size()));

    ShaderBinaryCache updated;
    updated.open(dir.str(), "gl", "driver 2.0");
    std::filesystem::create_directories(updated.getDirectory());
    { std::ofstream(std::filesystem::path(updated.getDirectory()) / ".x.bin.123-1.je-tmp") << "partial"; }
    updated.scan();
    EXPECT_FALSE(std::filesystem::exists(oldDirectory)) << "the old driver's entries go";
    EXPECT_TRUE(std::filesystem::exists(vulkan.getDirectory())) << "another backend's stay";
    EXPECT_EQ(updated.getEntryCount(), 0u);
    EXPECT_TRUE(std::filesystem::is_empty(updated.getDirectory())) << "a write's temporary goes";
}

TEST(ShaderBinaryCache, TheTotalStaysUnderTheCapOldestFirst){
    TempDir dir;
    ShaderBinaryCache cache;
    // about three entries of 1000 bytes and their headers
    cache.open(dir.str(), "gl", "device", 3300);
    cache.scan();
    const std::vector<uint8_t> blob = shaderCacheBlob(1000, 4);
    const ShaderCacheKey keys[4] = {ShaderBinaryCache::makeKey({"0"}), ShaderBinaryCache::makeKey({"1"}),
                                    ShaderBinaryCache::makeKey({"2"}), ShaderBinaryCache::makeKey({"3"})};
    for (const ShaderCacheKey& key : keys){
        ASSERT_TRUE(cache.write(key, 1, blob.data(), blob.size()));
    }
    EXPECT_LE(cache.getBytes(), 3300u);
    EXPECT_FALSE(cache.contains(keys[0])) << "the oldest went";
    EXPECT_TRUE(cache.contains(keys[3]));
    EXPECT_EQ(cache.getEntryCount(), 3u);

    // a later run with a smaller cap trims what the scan finds, the oldest first (by the files'
    // times, given here: two writes can share a timestamp on a coarse file system)
    const auto now = std::filesystem::file_time_type::clock::now();
    for (int i = 1; i < 4; i++){
        char name[64];
        std::snprintf(name, sizeof(name), "%016llx-%llu.bin", (unsigned long long)keys[i].hash, (unsigned long long)keys[i].length);
        std::filesystem::last_write_time(std::filesystem::path(cache.getDirectory()) / name, now - std::chrono::hours(4 - i));
    }
    ShaderBinaryCache later;
    later.open(dir.str(), "gl", "device", 2200);
    later.scan();
    EXPECT_EQ(later.getEntryCount(), 2u);
    EXPECT_TRUE(later.contains(keys[3]));
}

TEST(ShaderBinaryCache, AClearEmptiesItAndWritesGoOn){
    TempDir dir;
    ShaderBinaryCache cache;
    cache.open(dir.str(), "gl", "device");
    cache.scan();
    const std::vector<uint8_t> blob = shaderCacheBlob(256, 5);
    const ShaderCacheKey key = ShaderBinaryCache::makeKey({"k"});
    ASSERT_TRUE(cache.write(key, 1, blob.data(), blob.size()));
    cache.clear();
    EXPECT_FALSE(cache.contains(key));
    EXPECT_EQ(cache.getBytes(), 0u);
    EXPECT_FALSE(std::filesystem::exists(cache.getDirectory()));
    ASSERT_TRUE(cache.write(key, 1, blob.data(), blob.size()));
    EXPECT_TRUE(cache.contains(key));
}

TEST(ShaderBinaryCache, AClosedCacheDoesNothing){
    TempDir dir;
    ShaderBinaryCache cache;
    const std::vector<uint8_t> blob = shaderCacheBlob(16, 6);
    EXPECT_FALSE(cache.write(ShaderBinaryCache::makeKey({"k"}), 1, blob.data(), blob.size()));
    EXPECT_FALSE(cache.contains(ShaderBinaryCache::makeKey({"k"})));
    EXPECT_TRUE(std::filesystem::is_empty(dir.path()));
}

}
