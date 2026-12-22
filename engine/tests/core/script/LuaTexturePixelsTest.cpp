// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Texture pixel writes from Lua (#1059, docs/specs/texture-pixel-writes.md AC1, AC4, AC5): Unity's
// Texture2D.SetPixel(s)/GetPixel(s) on a Texture.create texture and on a file texture imported with
// Read/Write. (0, 0) is the bottom-left texel, values are the stored bytes, a single pixel outside
// wraps or clamps by the texture's wrap, a rectangle must be inside (fillRect clips), the errors name
// the fix, and the calls leave no Lua garbage. Driven through Lua so main's binary runs them (and
// fails them: it has no such calls). The upload and what is drawn: TexturePixelsGpuTest.cpp.

#include "pool/TextureDataPool.h"
#include "script/LuaBinding.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "texture/TexturePrepare.h"

#include "LogCapture.h"
#include "TempDir.h"

#include "stb_image_write.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace LuaTexturePixelsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    std::string runPixelsLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    // the stored RGBA8 bytes of a Lua global Texture, rows top first
    const uint8_t* storedPixels(lua_State* L, const char* global){
        Texture* texture = luabridge::getGlobal(L, global).unsafe_cast<Texture*>();
        if (!texture || !texture->hasData())
            return nullptr;
        return static_cast<const uint8_t*>(texture->getData().getData());
    }

    // a 4 x 2 PNG: its top row red, its bottom row blue
    std::string pixelsPng(TempDir& dir, const std::string& name){
        std::vector<uint8_t> rgba(4 * 2 * 4);
        for (int i = 0; i < 8; i++){
            const bool top = i < 4;
            rgba[i * 4 + 0] = top ? 255 : 0;
            rgba[i * 4 + 1] = 0;
            rgba[i * 4 + 2] = top ? 0 : 255;
            rgba[i * 4 + 3] = 255;
        }
        const std::string path = dir.file(name + ".png").generic_string();
        stbi_write_png(path.c_str(), 4, 2, 4, rgba.data(), 4 * 4);
        return path;
    }

    // the import settings of these paths keep their pixels readable (Read/Write)
    struct ReadWritePaths {
        explicit ReadWritePaths(std::string match){
            TextureDataPool::setProcessingProvider([match](const std::string& path, TextureProcessing& out){
                if (path.find(match) == std::string::npos)
                    return false;
                out = TextureProcessing();
                out.keepSourceChannels = true;
                return true;
            });
        }
        ~ReadWritePaths(){
            TextureDataPool::setProcessingProvider(nullptr);
        }
    };

}

TEST(LuaTexturePixels, CreateCountsFromTheBottomLeftAndStoresBytes){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    ASSERT_EQ(runPixelsLua(L, R"lua(
        pixelsA = Texture.create(4, 2)
        assert(pixelsA.writable, "a created texture is writable")
        local r, g, b, a = pixelsA:getPixelRGBA(3, 1)
        assert(r == 0 and g == 0 and b == 0 and a == 0, "created transparent black")
        pixelsA:setPixel(0, 0, 1, 0, 0)
        pixelsA:setPixel(3, 1, Vector4(0.5, 2, -1, 0.25))
        local c = pixelsA:getPixel(3, 1)
        -- (a float: byte / 255 to single precision)
        assert(math.abs(c.x - 128 / 255) < 1e-6 and c.y == 1 and c.z == 0 and math.abs(c.w - 64 / 255) < 1e-6, "read back as byte / 255")
    )lua"), "");
    const uint8_t* bytes = storedPixels(L, "pixelsA");
    ASSERT_NE(bytes, nullptr);
    // (0, 0) is the first texel of the last stored row; (3, 1) the last of the first
    const uint8_t bottomLeft[4] = {255, 0, 0, 255};
    const uint8_t topRight[4] = {128, 255, 0, 64};
    for (int c = 0; c < 4; c++){
        EXPECT_EQ(bytes[(1 * 4 + 0) * 4 + c], bottomLeft[c]) << "channel " << c << " of (0, 0)";
        EXPECT_EQ(bytes[(0 * 4 + 3) * 4 + c], topRight[c]) << "channel " << c << " of (3, 1)";
    }
    EXPECT_EQ(runPixelsLua(L, "pixelsA = nil collectgarbage()"), "");
}

TEST(LuaTexturePixels, APixelOutsideWrapsOrClampsByTheTexturesWrap){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    EXPECT_EQ(runPixelsLua(L, R"lua(
        local t = Texture.create(4, 2)
        -- repeated (the default): -1 is the last column, 2 the first row again
        t:setPixel(-1, 2, 1, 1, 1, 1)
        assert(t:getPixel(3, 0).x == 1, "x wrapped to 3, y to 0")
        t.wrapU = TextureWrap.CLAMP_TO_EDGE
        t.wrapV = TextureWrap.CLAMP_TO_EDGE
        t:setPixel(10, -5, 0, 1, 0, 1)
        local r, g = t:getPixelRGBA(3, 0)
        assert(r == 0 and g == 1, "clamped to (3, 0)")
        assert(t:getPixelRGBA(-3, 9) == 0, "a read clamps the same way: (0, 1)")
    )lua"), "");
}

TEST(LuaTexturePixels, RectanglesAreFlatRowsFromTheBottomUp){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    EXPECT_EQ(runPixelsLua(L, R"lua(
        local t = Texture.create(3, 3)
        -- 2 x 2 at (1, 0): the first four numbers are (1, 0), then (2, 0), then the row above
        t:setPixels(1, 0, 2, 2, {1, 0, 0, 1,  0, 1, 0, 1,  0, 0, 1, 1,  1, 1, 1, 1})
        assert(t:getPixel(1, 0).x == 1 and t:getPixel(2, 0).y == 1, "the first row is the bottom one")
        assert(t:getPixel(1, 1).z == 1 and t:getPixel(2, 1).w == 1, "then the row above")
        local out = {}
        local got = t:getPixels(1, 0, 2, 2, out)
        assert(got == out and #out == 16, "out is filled and returned")
        assert(out[5] == 0 and out[6] == 1 and out[9] == 0 and out[11] == 1, "the same layout back")
        local fresh = t:getPixels(0, 0, 1, 1)
        assert(#fresh == 4 and fresh[4] == 0, "a new table without out")
        -- clipped: only (2, 2) of this rectangle is inside
        t:fillRect(2, 2, 5, 5, Vector4(0, 0, 0, 1))
        assert(t:getPixel(2, 2).w == 1 and t:getPixel(1, 2).w == 0, "fillRect clips to the texture")
        t:fillRect(-10, -10, 3, 3, 1, 1, 1, 1)
        assert(t:getPixel(0, 0).x == 0, "a rectangle wholly outside writes nothing")
    )lua"), "");
    std::string error = runPixelsLua(L, "Texture.create(3, 3):setPixels(2, 2, 2, 2, {})");
    EXPECT_NE(error.find("Texture:setPixels: the rectangle (2, 2, 2, 2) is not inside the texture, which is 3 x 3 texels"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture.create(3, 3):setPixels(0, 0, 2, 1, {1, 1, 1, 1})");
    EXPECT_NE(error.find("Texture:setPixels: values has 4 numbers, the 2 x 1 rectangle needs 8 (r, g, b, a a texel)"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture.create(3, 3):setPixels(0, 0, 1, 1, {1, 1, 'x', 1})");
    EXPECT_NE(error.find("Texture:setPixels: values[3] is not a number"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture.create(3, 3):getPixels(0, 1, 3, 3)");
    EXPECT_NE(error.find("Texture:getPixels: the rectangle (0, 1, 3, 3) is not inside"), std::string::npos) << error;
}

TEST(LuaTexturePixels, ErrorsNameTheFix){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    TempDir dir;
    const std::string plain = pixelsPng(dir, "plain");
    luabridge::setGlobal(L, plain, "pixelsPlainPath");
    std::string error = runPixelsLua(L, "Texture(pixelsPlainPath):setPixel(0, 0, 1, 1, 1)");
    EXPECT_NE(error.find("Texture:setPixel: '" + plain + "' was imported without Read/Write: turn on Read/Write in its import settings, "
                         "or make a texture of pixels with Texture.create(width, height)"), std::string::npos) << error;
    EXPECT_EQ(runPixelsLua(L, "assert(not Texture(pixelsPlainPath).writable)"), "");
    error = runPixelsLua(L, "Texture():getPixel(0, 0)");
    EXPECT_NE(error.find("Texture:getPixel: the texture names no image: make one with Texture.create(width, height)"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture(Framebuffer()):fillRect(0, 0, 1, 1, 1, 1, 1)");
    EXPECT_NE(error.find("Texture:fillRect: the texture is a Render Texture, which the GPU draws"), std::string::npos) << error;
    error = runPixelsLua(L, "pixelsTaken = Texture.create(2, 2, 'pixels|taken') Texture.create(2, 2, 'pixels|taken')");
    EXPECT_NE(error.find("Texture.create: the id 'pixels|taken' already names a texture: give another id, or none for a new one"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture.create(0, 4)");
    EXPECT_NE(error.find("Texture.create: 0 x 4 is not a texture size"), std::string::npos) << error;
    error = runPixelsLua(L, "Texture.create(2, 2):setPixel(0, 0, 'red')");
    EXPECT_NE(error.find("Texture:setPixel: the colour is a Vector4 or r, g, b [, a] numbers"), std::string::npos) << error;
    EXPECT_EQ(runPixelsLua(L, "pixelsTaken = nil collectgarbage()"), "");
}

// AC4, AC5: Read/Write marks a texture read from its source file CPU-readable, as its cook is
// (the editor's Play reads sources), so Lua reads and writes it; its first write lets its mip
// chain go
TEST(LuaTexturePixels, AReadWriteFileTextureIsWritable){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    LogCapture log;
    TempDir dir;
    const std::string path = pixelsPng(dir, "readwrite");
    ReadWritePaths readWrite("readwrite.png");
    luabridge::setGlobal(L, path, "pixelsReadWritePath");
    ASSERT_EQ(runPixelsLua(L, R"lua(
        pixelsFile = Texture(pixelsReadWritePath)
        pixelsFile:load()
        assert(pixelsFile.writable, "Read/Write")
        local r, g, b = pixelsFile:getPixelRGBA(0, 0)
        assert(r == 0 and b == 1, "the PNG's bottom row is blue")
        r, g, b = pixelsFile:getPixelRGBA(3, 1)
        assert(r == 1 and b == 0, "its top row red")
        pixelsFile:setPixel(1, 1, 0, 1, 0, 1)
        assert(pixelsFile:getPixel(1, 1).y == 1, "written")
        assert(pixelsFile:getPixel(0, 1).x == 1, "the rest kept")
    )lua"), "");
    Texture* texture = luabridge::getGlobal(L, "pixelsFile").unsafe_cast<Texture*>();
    ASSERT_NE(texture, nullptr);
    EXPECT_TRUE(texture->getData().getFlags() & TEXTURE_FLAG_CPU_READABLE);
    EXPECT_FALSE(texture->getData().hasLevels()) << "the mip chain went with the first write: no stale smaller level";
    EXPECT_EQ(runPixelsLua(L, "pixelsFile = nil collectgarbage()"), "");
    EXPECT_NO_ENGINE_ERRORS();
}

// One buffer per id: a write through one Texture of a file shows through every other Texture naming
// it, also after the shared pixels were released and loaded again by one of them
TEST(LuaTexturePixels, EveryTextureOfAnIdSharesItsPixels){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    LogCapture log;
    TempDir dir;
    const std::string path = pixelsPng(dir, "shared");
    ReadWritePaths readWrite("shared.png");
    luabridge::setGlobal(L, path, "pixelsSharedPath");
    EXPECT_EQ(runPixelsLua(L, R"lua(
        local a, b = Texture(pixelsSharedPath), Texture(pixelsSharedPath)
        a:setPixel(2, 0, 0, 1, 0, 1)
        assert(b:getPixel(2, 0).y == 1 and b:getPixel(2, 0).z == 0, "a write through a, read through b")
        -- released (by either: they share them), then loaded again by a write through a
        b:releaseData()
        a:setPixel(3, 0, 1, 1, 0, 1)
        local r, g = b:getPixelRGBA(3, 0)
        assert(r == 1 and g == 1, "b reads the buffer a loaded again and wrote")
        local copy = Texture(pixelsSharedPath)
        assert(copy:getPixel(3, 0).x == 1, "a third Texture of the file reads it too")
    )lua"), "");
    EXPECT_NO_ENGINE_ERRORS();
}

// R15: with the collector stopped, the pixel calls leave Lua's heap as it was
TEST(LuaTexturePixels, PixelCallsMakeNoGarbage){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    EXPECT_EQ(runPixelsLua(L, R"lua(
        local t = Texture.create(16, 16)
        local values, out = {}, {}
        for i = 1, 4 * 4 * 4 do values[i] = i / 64 end
        t:getPixels(0, 0, 4, 4, out)
        collectgarbage()
        collectgarbage("stop")
        local before = collectgarbage("count")
        for i = 1, 1000 do
            local x, y = i % 16, (i // 16) % 16
            t:setPixel(x, y, 0.5, 0.25, 1, 1)
            local r, g, b, a = t:getPixelRGBA(x, y)
            t:fillRect(x, y, 2, 2, r, g, b, a)
            t:setPixels(0, 0, 4, 4, values)
            t:getPixels(0, 0, 4, 4, out)
        end
        local after = collectgarbage("count")
        collectgarbage("restart")
        assert(after == before, "garbage: " .. (after - before) * 1024 .. " bytes")
    )lua"), "");
}

}  // namespace LuaTexturePixelsTest_cpp
