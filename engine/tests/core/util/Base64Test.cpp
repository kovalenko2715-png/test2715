// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "util/Base64.h"
#include "script/LuaBinding.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace Base64Test_cpp {

using namespace jasperengine;

namespace {
    std::string base64Decode(const std::string& encoded){
        const std::vector<unsigned char> bytes = Base64::decode(encoded);
        return std::string(bytes.begin(), bytes.end());
    }

    // runs a chunk; "" on success, else the error message
    std::string runBase64Lua(const std::string& code){
        lua_State* L = LuaBinding::getLuaState();
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }
}

TEST(Base64, DecodingStopsAtTheFirstNonAlphabetCharacter){
    EXPECT_EQ(base64Decode("Zm9v!YmFy"), "foo");
}

// #1000: the Lua API (UtilClassesLua.cpp) over Lua byte strings

TEST(Base64Lua, EncodesAndDecodesTheRfc4648Vectors){
    ASSERT_NE(LuaBinding::getLuaState(), nullptr);
    EXPECT_EQ(runBase64Lua(R"(
        local vectors = {{"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"},
                         {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"}}
        for _, v in ipairs(vectors) do
            local text = Base64.encode(v[1])
            assert(text == v[2], "encode('" .. v[1] .. "') is " .. tostring(text))
            local bytes, err = Base64.decode(v[2])
            assert(bytes == v[1] and err == nil, "decode('" .. v[2] .. "') is " .. tostring(bytes) .. ", " .. tostring(err))
        end
        -- padding may be left out
        assert(Base64.decode("Zg") == "f" and Base64.decode("Zm9vYmE") == "fooba", "unpadded text decodes")
    )"), "");
}

TEST(Base64Lua, RoundTripsZerosAndEveryByteValue){
    ASSERT_NE(LuaBinding::getLuaState(), nullptr);
    EXPECT_EQ(runBase64Lua(R"(
        local all = {}
        for i = 0, 255 do all[#all + 1] = string.char(i) end
        local bytes = table.concat(all)
        assert(#bytes == 256)
        local back = Base64.decode(Base64.encode(bytes))
        assert(back == bytes, "every byte value round-trips, got " .. tostring(back and #back))
        local zeros = "a\0\0b\0"
        assert(Base64.encode(zeros) == "YQAAYgA=", "zeros are encoded: " .. Base64.encode(zeros))
        assert(Base64.decode("YQAAYgA=") == zeros, "zeros are decoded")
        assert(Base64.encode("\251\255\191") == "+/+/", "the + / alphabet")
    )"), "");
}

TEST(Base64Lua, MalformedTextIsNilAndAMessage){
    ASSERT_NE(LuaBinding::getLuaState(), nullptr);
    EXPECT_EQ(runBase64Lua(R"(
        local function refused(text, expected)
            local ok, bytes, err = pcall(Base64.decode, text)
            assert(ok, "decode raised on " .. tostring(text) .. ": " .. tostring(bytes))
            assert(bytes == nil, tostring(text) .. " decoded to " .. tostring(bytes))
            assert(type(err) == "string" and err:find(expected, 1, true),
                   tostring(text) .. ": the message is " .. tostring(err) .. ", expected " .. expected)
        end
        refused("Zm9v!YmFy", "invalid character '!' at byte 5")
        refused("Zm9v YmFy", "whitespace is not accepted")
        refused("Zm9v\nYmFy", "whitespace is not accepted")
        refused("-_-_", "URL-safe")
        refused("Zm9v\0", "invalid byte 0x00 at byte 5")
        refused("Zg=x", "padding before more text")
        refused("Zg=", "wrong padding")
        refused("Z===", "more than two")
        refused("Zm9vY", "truncated")
        refused(nil, "text must be a string, got nil")
        refused(12, "text must be a string, got number")
        local ok, err = pcall(Base64.encode, nil)
        assert(not ok and tostring(err):find("Base64.encode: bytes must be a string", 1, true), "encode(nil) raises: " .. tostring(err))
    )"), "");
}

}  // namespace Base64Test_cpp
