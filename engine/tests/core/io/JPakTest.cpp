// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "io/JPak.h"
#include "io/ResourcePack.h"
#include "io/ContentFiles.h"
#include "io/File.h"
#include "TempDir.h"
#include "TestSystem.h"
#include "TestPack.h"

#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace JPakTest_cpp {

using namespace jasperengine;

namespace {

    std::vector<uint8_t> makePack(const std::vector<std::pair<std::string, std::string>>& files, bool corrupt = false,
                                  uint32_t version = JPak::VERSION) {
        return testsupport::makeTestJPak(files, corrupt, version);
    }

    std::string jPakAsString(const std::vector<uint8_t>& bytes) {
        return std::string(bytes.begin(), bytes.end());
    }

}

TEST(JPak, ReadsEntriesFromMemoryAndFile) {
    const std::vector<std::pair<std::string, std::string>> files = {
        {"game.json", "{\"schemaVersion\":1}"},
        {"assets/images/logo.png", std::string(1000, 'p')},
        {"lua/main.lua", "print('hi')"},
        {"empty.txt", ""},
    };
    const std::vector<uint8_t> bytes = makePack(files);

    JPak memoryPack;
    std::string error;
    ASSERT_TRUE(memoryPack.openMemory(bytes, &error)) << error;
    ASSERT_EQ(memoryPack.entries().size(), 4u);
    for (const auto& [path, data] : files) {
        std::vector<uint8_t> out;
        ASSERT_TRUE(memoryPack.read(path, out, &error)) << path << ": " << error;
        EXPECT_EQ(jPakAsString(out), data);
        std::span<const uint8_t> view;
        ASSERT_TRUE(memoryPack.view(path, view, &error)) << error;
        EXPECT_EQ(std::string(view.begin(), view.end()), data);
    }
    for (const JPak::Entry& entry : memoryPack.entries()) EXPECT_EQ(entry.offset % JPak::ALIGNMENT, 0u);

    test::TempDir dir;
    const auto path = dir.write("content.jpak", jPakAsString(bytes));
    JPak filePack;
    ASSERT_TRUE(filePack.openFile(path, &error)) << error;
    std::vector<uint8_t> out;
    ASSERT_TRUE(filePack.read("assets/images/logo.png", out, &error)) << error;
    EXPECT_EQ(jPakAsString(out), files[1].second);
    EXPECT_FALSE(filePack.read("assets/missing.png", out, &error));
    EXPECT_NE(error.find("assets/missing.png"), std::string::npos);
}

TEST(JPak, CorruptEntryFailsItsCheck) {
    const std::vector<uint8_t> bytes = makePack({{"a.txt", "aaaa"}, {"b.txt", "bbbbbbbb"}}, true);
    JPak pack;
    std::string error;
    ASSERT_TRUE(pack.openMemory(bytes, &error)) << error;
    std::vector<uint8_t> out;
    EXPECT_TRUE(pack.read("a.txt", out, &error));
    EXPECT_FALSE(pack.read("b.txt", out, &error));
    EXPECT_NE(error.find("b.txt"), std::string::npos);
    EXPECT_NE(error.find("FNV"), std::string::npos);
    std::span<const uint8_t> view;
    EXPECT_FALSE(pack.view("b.txt", view, &error));
}

TEST(JPak, RefusesIllegalPathsAndCaseCollisions) {
    for (const char* path : {"/abs.txt", "C:/x.txt", "a/../b.txt", "a/./b.txt", "a//b.txt", "a\\b.txt", "a/"}) {
        const std::vector<uint8_t> bytes = makePack({{path, "x"}});
        JPak pack;
        std::string error;
        EXPECT_FALSE(pack.openMemory(bytes, &error)) << path;
        EXPECT_NE(error.find("illegal"), std::string::npos) << error;
    }
    const std::vector<uint8_t> bytes = makePack({{"Foo.png", "1"}, {"foo.png", "2"}});
    JPak pack;
    std::string error;
    EXPECT_FALSE(pack.openMemory(bytes, &error));
    EXPECT_NE(error.find("case"), std::string::npos) << error;
}

TEST(JPak, RefusesNewerVersionsAndBadMagic) {
    JPak pack;
    std::string error;
    EXPECT_FALSE(pack.openMemory(makePack({{"a", "b"}}, false, 2), &error));
    EXPECT_NE(error.find("version 2"), std::string::npos) << error;
    std::vector<uint8_t> bad = makePack({{"a", "b"}});
    bad[0] = 'X';
    EXPECT_FALSE(pack.openMemory(bad, &error));
    EXPECT_NE(error.find("magic"), std::string::npos) << error;
    const std::vector<uint8_t> truncated(bad.begin(), bad.begin() + 10);
    EXPECT_FALSE(pack.openMemory(truncated, &error));
}

TEST(JPak, PackKeysOfTheEnginePaths) {
    EXPECT_EQ(ResourcePack::packKey("asset://images/a.png"), "assets/images/a.png");
    EXPECT_EQ(ResourcePack::packKey("lua://main.lua"), "lua/main.lua");
    EXPECT_EQ(ResourcePack::packKey("shader://MESH_x.sdat"), "assets/shaders/MESH_x.sdat");
    EXPECT_EQ(ResourcePack::packKey("content://scenes/3.jscn"), "scenes/3.jscn");
    EXPECT_EQ(ResourcePack::packKey("models/../textures/a.png"), "assets/textures/a.png");
    EXPECT_EQ(ResourcePack::packKey("data://save.json"), "");
    EXPECT_EQ(ResourcePack::packKey("/abs/path.png"), "");
}

TEST(JPak, MountedPackServesDataOpens) {
    static const std::vector<uint8_t> bytes = makePack({{"assets/hello.txt", "hello pack"}, {"game.json", "{}"}});
    std::string error;
    ASSERT_TRUE(ResourcePack::mountContentPack(bytes, &error)) << error;
    EXPECT_TRUE(ResourcePack::contains("asset://hello.txt"));
    EXPECT_TRUE(ResourcePack::contains("content://game.json"));
    std::vector<unsigned char> out;
    ASSERT_TRUE(ResourcePack::read("asset://hello.txt", out));
    EXPECT_EQ(std::string(out.begin(), out.end()), "hello pack");
    std::unique_ptr<unsigned char[]> owned;
    unsigned int size = 0;
    ASSERT_TRUE(ResourcePack::readOwned("hello.txt", owned, size));
    EXPECT_EQ(std::string(reinterpret_cast<char*>(owned.get()), size), "hello pack");
    EXPECT_FALSE(ResourcePack::contains("asset://nothing.txt"));
    // an empty one cannot be mounted
    EXPECT_FALSE(ResourcePack::mountContentPack(std::span<const uint8_t>(), &error));
    ResourcePack::unmountContentPack();
    EXPECT_FALSE(ResourcePack::contains("asset://hello.txt"));
}

// A video or a streamed sound inside a .jpak reads in parts, as MediaByteSource's PackSource
// reads it: the size first, then positions (the reader knew only resources.pak)
TEST(JPak, AMountedPacksEntryReadsInRanges) {
    std::string video(70000, '\0');
    for (size_t i = 0; i < video.size(); i++) video[i] = static_cast<char>(i * 7 + 3);
    test::TempDir dir;
    for (bool inMemory : {false, true}) {
        SCOPED_TRACE(inMemory ? "a pack in memory" : "a pack file");
        const std::vector<std::pair<std::string, std::string>> files = {{"assets/videos/intro.mp4", video}};
        std::unique_ptr<testsupport::ScopedContentPack> pack = inMemory
            ? std::make_unique<testsupport::ScopedContentPack>(files)
            : std::make_unique<testsupport::ScopedContentPack>(files, dir.file("content.jpak").string());
        uint64_t size = 0;
        ASSERT_TRUE(ResourcePack::size("asset://videos/intro.mp4", size));
        EXPECT_EQ(size, video.size());
        ResourcePack::RangeReader reader;
        ASSERT_TRUE(reader.open("asset://videos/intro.mp4"));
        EXPECT_EQ(reader.size(), video.size());
        unsigned char part[1000];
        ASSERT_TRUE(reader.readRange(65000, part, sizeof(part)));
        EXPECT_EQ(std::string(reinterpret_cast<char*>(part), sizeof(part)), video.substr(65000, sizeof(part)));
        ASSERT_TRUE(reader.readRange(0, part, 16));
        EXPECT_EQ(std::string(reinterpret_cast<char*>(part), 16), video.substr(0, 16));
        EXPECT_FALSE(reader.readRange(video.size() - 10, part, 11));
    }
}

// File reads a packed entry as Data does (the Lua File class, XML settings, shader files, the
// warm-up list): pack first, in parts, no FILE; a write is never the pack's
TEST(JPak, AFileOpensTheMountedPacksEntry) {
    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/notes/a.txt", "0123456789"}, {"lua/data.lua", "return 1"}});
    File file;
    ASSERT_EQ(file.open("asset://notes/a.txt"), (unsigned int)FileErrors::FILEDATA_OK);
    EXPECT_EQ(file.getFilePtr(), nullptr);
    EXPECT_EQ(file.length(), 10u);
    file.seek(4);
    EXPECT_EQ(file.pos(), 4u);
    unsigned char bytes[16] = {};
    EXPECT_EQ(file.read(bytes, 3), 3u);
    EXPECT_EQ(std::string(reinterpret_cast<char*>(bytes), 3), "456");
    EXPECT_EQ(file.eof(), 0);
    EXPECT_EQ(file.read(bytes, sizeof(bytes)), 3u);
    EXPECT_NE(file.eof(), 0);
    file.seek(0);
    EXPECT_EQ(file.readString(), "0123456789");
    File lua("lua://data.lua");
    EXPECT_EQ(lua.readString(), "return 1");
    File missing;
    EXPECT_NE(missing.open("asset://notes/b.txt"), (unsigned int)FileErrors::FILEDATA_OK);
}

// One lookup order for every query: the pack, then the loose files; a folder lists both
TEST(JPak, ContentFilesSeeThePackThenTheLooseFiles) {
    test::TempDir assets;
    assets.write("levels/loose.json", "{}");
    assets.write("levels/both.json", "{\"loose\":1}");
    assets.write("levels/sub/deep.json", "{}");
    test::TestSystem::get().setAssetPath(assets.str());
    {
        testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/levels/packed.json", "[1]"},
                                             {"assets/levels/both.json", "{\"packed\":1}"},
                                             {"assets/levels/more/x.json", "{}"},
                                             {"assets/elsewhere.json", "{}"}});
        EXPECT_TRUE(ContentFiles::exists("asset://levels/packed.json"));
        EXPECT_TRUE(ContentFiles::exists("levels/loose.json"));
        EXPECT_FALSE(ContentFiles::exists("asset://levels/none.json"));
        EXPECT_FALSE(ContentFiles::exists("asset://levels/sub"));   // a folder is no file
        uint64_t size = 0;
        ASSERT_TRUE(ContentFiles::size("asset://levels/both.json", size));
        EXPECT_EQ(size, std::string("{\"packed\":1}").size());
        ASSERT_TRUE(ContentFiles::size("asset://levels/loose.json", size));
        EXPECT_EQ(size, 2u);
        std::vector<unsigned char> bytes;
        ASSERT_TRUE(ContentFiles::read("asset://levels/both.json", bytes));
        EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "{\"packed\":1}");
        std::span<const uint8_t> inPlace;
        ASSERT_TRUE(ContentFiles::view("asset://levels/packed.json", inPlace));
        EXPECT_EQ(std::string(inPlace.begin(), inPlace.end()), "[1]");
        std::string index;
        EXPECT_EQ(ContentFiles::readIndex("levels/both.json", [&index](const std::string& text) { index += text; }), 1u);
        EXPECT_EQ(index, "{\"packed\":1}");
        EXPECT_EQ(ContentFiles::readIndex("levels/none.json", [](const std::string&) { ADD_FAILURE(); }), 0u);

        std::vector<ContentFiles::Entry> entries;
        ASSERT_TRUE(ContentFiles::list("asset://levels", entries));
        std::vector<std::string> shown;
        for (const ContentFiles::Entry& entry : entries) shown.push_back(entry.name + (entry.folder ? "/" : ""));
        EXPECT_EQ(shown, (std::vector<std::string>{"both.json", "loose.json", "more/", "packed.json", "sub/"}));
        entries.clear();
        EXPECT_FALSE(ContentFiles::list("asset://nowhere", entries));
        EXPECT_TRUE(entries.empty());
    }
    test::TestSystem::get().setAssetPath("");
}

// What is mounted changing is what a cache of the content compares
TEST(JPak, MountingChangesTheContentGeneration) {
    const uint64_t before = ContentFiles::generation();
    {
        testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"a.txt", "a"}});
        EXPECT_NE(ContentFiles::generation(), before);
        const uint64_t mounted = ContentFiles::generation();
        EXPECT_EQ(ContentFiles::generation(), mounted);   // reads leave it
        EXPECT_TRUE(ResourcePack::contains("content://a.txt"));
        EXPECT_EQ(ContentFiles::generation(), mounted);
    }
    const uint64_t unmounted = ContentFiles::generation();
    EXPECT_NE(unmounted, before);
    // a pack that does not mount changes nothing
    std::string error;
    EXPECT_FALSE(ResourcePack::mountContentPack(std::span<const uint8_t>(), &error));
    EXPECT_EQ(ContentFiles::generation(), unmounted);
}

}  // namespace JPakTest_cpp
