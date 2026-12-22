// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The engine's content readers see what a mounted pack holds (content bundles R26, AC9): each
// test mounts a .jpak that is the only holder of the file its reader reads. Each of these readers
// went to the file system around ResourcePack before, so the file was not found: shader variants
// and their listing, the warm-up list, a streamed sound's size, XML, the Lua File class and
// File.list. (A model's external image: GltfTexturePixelsTest; ranges, File and the listing
// merge: JPakTest.)

#include "asset/AssetMap.h"
#include "asset/ImportedAssets.h"
#include "audio/AudioImport.h"
#include "model/CookedModels.h"
#include "pool/ShaderPool.h"
#include "pool/SoundPool.h"
#include "script/LuaBinding.h"
#include "shader/RuntimeShaderCompiler.h"
#include "shader/ShaderDataSerializer.h"
#include "script/DataAsset.h"
#include "shader/ShaderWarmup.h"
#include "texture/CookedTextures.h"
#include "util/XMLUtils.h"

#include "TestPack.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ContentReadersTest_cpp {

using namespace jasperengine;

namespace {

    // a variant no other test asks for, and its .sdat
    const ShaderType READERS_SHADER_TYPE = ShaderType::MESH;
    const uint64_t READERS_SHADER_PROPERTIES = 0;

    std::string readersShaderName(){
        return ShaderPool::getShaderStr(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES) + "_" + ShaderPool::getShaderLangStr();
    }

    std::string readersShaderBytes(){
        ShaderData data;
        data.lang = ShaderLang::GLSL;
        data.version = 410;
        data.es = false;
        for (ShaderStageType type : {ShaderStageType::VERTEX, ShaderStageType::FRAGMENT}){
            ShaderStage stage;
            stage.type = type;
            stage.name = "main";
            stage.source = "#version 410\nvoid main(){}\n";
            stage.bytecode.data = nullptr;
            stage.bytecode.size = 0;
            data.stages.push_back(stage);
        }
        const ShaderKey key = ShaderPool::getStorageKey(ShaderPool::getShaderKey(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES));
        std::vector<unsigned char> bytes;
        std::string error;
        EXPECT_TRUE(ShaderDataSerializer::writeToBytes(bytes, key, data, &error)) << error;
        return std::string(bytes.begin(), bytes.end());
    }

    bool listsKey(const std::vector<ShaderKey>& keys, ShaderKey key){
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    }

    bool isMissing(const std::string& shaderStr){
        const std::vector<std::string> missing = ShaderPool::getMissingShaders();
        return std::find(missing.begin(), missing.end(), shaderStr) != missing.end();
    }

    // the error of running `code`, empty when it ran
    std::string runReadersLua(const std::string& code){
        lua_State* L = LuaBinding::getLuaState();
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    std::string readersLuaGlobal(const char* name){
        lua_State* L = LuaBinding::getLuaState();
        lua_getglobal(L, name);
        const char* value = lua_tostring(L, -1);
        std::string text = value ? value : "(not a string)";
        lua_pop(L, 1);
        lua_pushnil(L);
        lua_setglobal(L, name);
        return text;
    }

}

// ShaderPool loads a variant through ShaderDataSerializer::readFromFile and lists the build's
// variants (warm-up of all shaders) from the shader folder
TEST(ContentReaders, AShaderVariantOfAMountedPackIsReadAndListed){
    const ShaderKey key = ShaderPool::getShaderKey(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
    ShaderKey parsed;
    ASSERT_TRUE(ShaderPool::parseShaderStr(ShaderPool::getShaderStr(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES), parsed));
    ASSERT_TRUE(parsed == key);
    ASSERT_FALSE(listsKey(ShaderPool::getPrecompiledShaderKeys(), key)) << "the test's variant ships with the binary";

    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/shaders/" + readersShaderName() + ".sdat", readersShaderBytes()},
                                         {"assets/shaders/notes.txt", "not a variant"}});
    ShaderData read;
    std::string error;
    EXPECT_TRUE(ShaderDataSerializer::readFromFile("shader://" + readersShaderName() + ".sdat", ShaderPool::getStorageKey(key), read, &error))
        << error;
    EXPECT_EQ(read.stages.size(), 2u);
    EXPECT_TRUE(listsKey(ShaderPool::getPrecompiledShaderKeys(), key));
}

// A variant looked for and not found is not looked for again while the content stays; a mount
// that brings it is a change: the next lookup finds it, and it is no longer reported missing
TEST(ContentReaders, AVariantMountedAfterAMissIsFound){
    // a build without the runtime compiler, whose lookups are the build's alone
    struct CompilerOff {
        CompilerOff(){ RuntimeShaderCompiler::setEnabled(false); }
        ~CompilerOff(){ RuntimeShaderCompiler::setEnabled(true); }
    } compilerOff;
    const std::string shaderStr = ShaderPool::getShaderStr(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
    ShaderPool::remove(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
    ShaderPool::get(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
    ASSERT_TRUE(isMissing(shaderStr));
    ASSERT_TRUE(ShaderPool::isShaderBuildFailed(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES));
    {
        testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/shaders/" + readersShaderName() + ".sdat", readersShaderBytes()}});
        ShaderPool::get(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
        EXPECT_FALSE(isMissing(shaderStr));
        EXPECT_FALSE(ShaderPool::isShaderBuildFailed(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES));
    }
    ShaderPool::remove(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES);
}

// A build without an embedded list ships shader://warmup.json
TEST(ContentReaders, TheWarmUpListOfAMountedPackIsReplayed){
    ShaderWarmup::clear();
    ASSERT_EQ(ShaderWarmup::addShaderKeys({ShaderPool::getShaderKey(READERS_SHADER_TYPE, READERS_SHADER_PROPERTIES)}), 1u);
    const std::string list = ShaderWarmup::saveToString();
    ShaderWarmup::clear();
    ASSERT_TRUE(ShaderPool::getEmbeddedData("warmup").empty());
    {
        testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/shaders/warmup.json", list}});
        EXPECT_TRUE(ShaderWarmup::beginShipped());
        EXPECT_EQ(ShaderWarmup::getShaderCount(), 1u);
        ShaderWarmup::end();
    }
    ShaderWarmup::clear();
}

// A long clip streams: its size decides; a packed one plays from memory. A size asked before the
// mount is not the answer after it.
TEST(ContentReaders, AStreamedSoundsSizeIsItsPackedEntrys){
    const std::string clip = "sounds/content-readers-long.ogg";
    EXPECT_EQ(SoundPool::fileSize(clip), 0u);
    const std::string bytes(SoundPool::streamingThreshold + 100, 'x');
    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/" + clip, bytes}});
    EXPECT_EQ(SoundPool::fileSize(clip), bytes.size());
    EXPECT_EQ(SoundPool::fileSize("asset://" + clip), bytes.size());
    EXPECT_EQ(SoundPool::resolveLoadType(clip, AudioLoadType::Auto), AudioLoadType::CompressedInMemory);
}

TEST(ContentReaders, AnXmlFileOfAMountedPackIsRead){
    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/config/readers.xml", "<settings><speed>3</speed></settings>"}});
    EXPECT_EQ(XMLUtils::getValueForKey("asset://config/readers.xml", "settings", "speed"), "3");
}

// Lua's File class (File(path), :readString()) and File.list
TEST(ContentReaders, LuaFileAndFileListReadAMountedPack){
    testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{{"assets/bundled/notes.txt", "from the pack"},
                                         {"assets/bundled/more/a.txt", "a"},
                                         {"lua/bundled/mod.lua", "return 2"}});
    ASSERT_EQ(runReadersLua(R"lua(
        local notes = File()
        readersNotes = notes:open("asset://bundled/notes.txt", false) == 0 and notes:readString() or "(not opened)"
        notes:close()
        local mod = File()
        readersMod = mod:open("lua://bundled/mod.lua", false) == 0 and mod:readString() or "(not opened)"
        mod:close()
        readersList = table.concat(File.list("asset://bundled") or {}, ",")
    )lua"), "");
    EXPECT_EQ(readersLuaGlobal("readersNotes"), "from the pack");
    EXPECT_EQ(readersLuaGlobal("readersMod"), "return 2");
    EXPECT_EQ(readersLuaGlobal("readersList"), "more,notes.txt");
}

// The indexes read once (the cooked texture and model indexes, the imported assets, the data
// assets, the asset map, the audio import settings) are read again when what is mounted changes
TEST(ContentReaders, TheIndexesAreReadAgainAfterAMount){
    CookedTextures::setProvider(nullptr, CookedTextures::defaultFamily());
    CookedModels::setProvider(nullptr);
    ImportedAssets::setProvider(nullptr);
    ImportedAssets::setSheetProvider(nullptr);
    DataAsset::setIndexProvider(nullptr);
    AssetMap::setResolver(nullptr);
    AssetMap::reset();
    const Guid guid = Guid::parse("0123456789abcdef0123456789abcdef");
    auto found = [&guid](){
        CookedTextureEntry texture;
        CookedModelEntry model;
        std::string imported, path;
        return std::vector<bool>{CookedTextures::find("readers/a.png", texture), CookedModels::find("readers/a.glb", model),
                                 ImportedAssets::find("readers/a.fbx#mesh", imported), DataAsset::index().classes.count("ReadersData") > 0,
                                 AssetMap::findPath(guid, path)};
    };
    EXPECT_EQ(found(), std::vector<bool>(5, false));

    DataAsset::Index dataAssets;
    dataAssets.classes["ReadersData"].module = "readers/ReadersData.lua";
    AssetMap::Entry mapped;
    mapped.guid = guid;
    mapped.type = AssetType::Texture;
    mapped.path = "readers/a.png";
    const std::vector<uint8_t> assetMap = AssetMap::encode({mapped});
    {
        testsupport::ScopedContentPack pack(testsupport::ScopedContentPack::Files{
            {"assets/je-cooked/" + CookedTextures::defaultFamily() + "/index.json",
             R"({"textures": {"readers/a.png": {"file": "a.ktx2", "width": 4, "height": 4}}})"},
            {"assets/je-cooked/models/index.json",
             R"({"format": 1, "models": {"readers/a.glb": {"desktop": {"file": "a.glb"}, "mobile": {"file": "a.glb"}, "web": {"file": "a.glb"}}}})"},
            {"assets/je-imported/index.json",
             R"({"format": "jasperengine.imported", "version": 1, "files": {"readers/a.fbx#mesh": "je-imported/a.bin"}})"},
            {"assets/je-dataassets.json", DataAsset::encodeIndex(dataAssets)},
            {"assets/assetmap.bin", std::string(assetMap.begin(), assetMap.end())},
            {"assets/je-audio-imports.json",
             R"({"format": "jasperengine.audio-imports", "version": 1, "clips": {"readers/a.ogg": {"gain_db": -6}}})"}});
        EXPECT_EQ(found(), std::vector<bool>(5, true));
        // (read before a game's first clip)
        SoundPool::loadClip("readers/missing.ogg");
        EXPECT_TRUE(AudioImportTable::find("readers/a.ogg").has_value());
    }
    EXPECT_EQ(found(), std::vector<bool>(5, false));
    AudioImportTable::clear();
    AssetMap::reset();
}

}  // namespace ContentReadersTest_cpp
