// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The runtime's Data Asset reader (an exported game's, docs/specs/S95-lua-runtime-gaps.md REQ-20 to
// REQ-24) and S106 R43 to R45 (AC11): it reads every attribute key of a data class's `properties` as
// the editor does, enums by inline options and by ---@enum module (named through the export's index,
// or by path); a stored value out of range or an enum name the list lacks is kept and warned about.

#include "script/DataAsset.h"
#include "script/LuaBinding.h"
#include "script/ScriptPropertyAttributes.h"
#include "Log.h"
#include "log/Logger.h"
#include "LogCapture.h"
#include "TempDir.h"
#include "TestSystem.h"

#include "lua.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace script_DataAssetTest_cpp {

using namespace jasperengine;

namespace {

    const char* kLootClass = R"(
package.loaded['enums.Kind'] = { 'Slime', { name = 'Bat', color = '#202020' }, { 'Ghost', { 1, 1, 1, 0.5 } } }
package.loaded['Loot'] = {
    properties = {
        { name = 'weight', type = 'float', default = 1, min = 0, max = 5, step = 0.25, tooltip = 'Kilograms', header = 'Body' },
        { name = 'count', type = 'int', min = 1, max = 99 },
        { name = 'story', type = 'string', multiline = true },
        { name = 'icon', type = 'asset', assetType = 'texture', required = true },
        { name = 'reach', type = 'float', default = 2, gizmo = 'radius', unit = 'cells' },
        { name = 'rarity', type = 'enum', options = { 'Common', 'Rare' }, default = 'Rare', gizmo = 'label' },
        { name = 'family', type = 'enum', enum = 'Kind' },
        { name = 'byPath', type = 'enum', enum = 'enums/Kind.lua' },
        { name = 'tags', type = 'list', of = 'enum', options = { 'Fire', 'Ice' } },
        { name = 'broken', type = 'vec2', gizmo = 'radius' },
    },
}
)";

    class DataAssetTest : public ::testing::Test {
    protected:
        lua_State* L = nullptr;
        test::TempDir dir;

        void SetUp() override {
            L = LuaBinding::getLuaState();
            ASSERT_NE(L, nullptr);
            test::TestSystem::get().setAssetPath(dir.str());
            DataAsset::setIndexProvider([]() {
                DataAsset::Index index;
                index.classes["Loot"].module = "Loot.lua";
                index.enums["Kind"] = "enums/Kind.lua";
                return index;
            });
            DataAsset::clear(L);
            ASSERT_EQ(lua(kLootClass), "");
        }

        void TearDown() override {
            lua("package.loaded['enums.Kind'] = nil; package.loaded['Loot'] = nil; dataAssetResult = nil");
            DataAsset::clear(L);
            DataAsset::setIndexProvider(nullptr);
            test::TestSystem::get().setAssetPath("");
        }

        std::string lua(const std::string& code) {
            if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK) {
                std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
                lua_pop(L, 1);
                return error;
            }
            return std::string();
        }

        std::vector<DataAsset::Field> lootSchema() {
            lua_getglobal(L, "package");
            lua_getfield(L, -1, "loaded");
            lua_getfield(L, -1, "Loot");
            std::vector<DataAsset::Field> fields = DataAsset::readSchema(L, -1, "Loot");
            lua_pop(L, 3);
            return fields;
        }
    };

    const DataAsset::Field& fieldNamed(const std::vector<DataAsset::Field>& fields, const std::string& name) {
        static const DataAsset::Field none;
        for (const DataAsset::Field& field : fields) {
            if (field.name == name) return field;
        }
        ADD_FAILURE() << "no field " << name;
        return none;
    }

    std::vector<std::string> optionNames(const ScriptPropertyAttributes& attributes) {
        std::vector<std::string> names;
        for (const ScriptEnumOption& option : attributes.enumOptions) names.push_back(option.name);
        return names;
    }

}

TEST_F(DataAssetTest, RuntimeReaderReadsEveryAttributeKey) {
    test::LogCapture log;
    const std::vector<DataAsset::Field> fields = lootSchema();
    Logger::flush();
    // a gizmo on a type it does not draw leaves the field out, warned (the editor refuses the script)
    ASSERT_EQ(fields.size(), 9u);
    EXPECT_EQ(log.count(D_LOG_WARN, "'broken' is left out: gizmo = \"radius\" needs an int or float property"), 1u);

    const ScriptPropertyAttributes& weight = fieldNamed(fields, "weight").attributes;
    EXPECT_TRUE(weight.hasMin && weight.hasMax);
    EXPECT_EQ(weight.min, 0.0);
    EXPECT_EQ(weight.max, 5.0);
    EXPECT_EQ(weight.step, 0.25);
    EXPECT_EQ(weight.tooltip, "Kilograms");
    EXPECT_EQ(weight.header, "Body");
    EXPECT_TRUE(fieldNamed(fields, "story").attributes.multiline);
    EXPECT_TRUE(fieldNamed(fields, "icon").attributes.required);
    EXPECT_EQ(fieldNamed(fields, "reach").attributes.gizmo, ScriptPropertyGizmo::Radius);
    EXPECT_EQ(fieldNamed(fields, "reach").attributes.unit, ScriptPropertyUnit::Cells);

    const DataAsset::Field& rarity = fieldNamed(fields, "rarity");
    EXPECT_EQ(rarity.type, ScriptPropertyType::Enum);
    EXPECT_EQ(rarity.attributes.gizmo, ScriptPropertyGizmo::Label);
    EXPECT_EQ(optionNames(rarity.attributes), (std::vector<std::string>{"Common", "Rare"}));
    // by module: named through the export's index, or by its path in the Lua folder
    for (const char* name : {"family", "byPath"}) {
        const ScriptPropertyAttributes& family = fieldNamed(fields, name).attributes;
        EXPECT_EQ(family.enumError, "") << name;
        EXPECT_EQ(optionNames(family), (std::vector<std::string>{"Slime", "Bat", "Ghost"})) << name;
        ASSERT_EQ(family.enumOptions.size(), 3u);
        EXPECT_TRUE(family.enumOptions[1].hasColor);
        EXPECT_NEAR(family.enumOptions[1].color.x, 32.0f / 255.0f, 1e-6f);
        EXPECT_EQ(family.enumOptions[2].color.w, 0.5f);
    }
    const DataAsset::Field& tags = fieldNamed(fields, "tags");
    EXPECT_EQ(tags.type, ScriptPropertyType::List);
    EXPECT_EQ(tags.elementType, ScriptPropertyType::Enum);
    EXPECT_EQ(optionNames(tags.attributes), (std::vector<std::string>{"Fire", "Ice"}));

    // a module the index does not know: kept, every value flagged
    ASSERT_EQ(lua("package.loaded['Loot'].properties[7].enum = 'Nowhere'"), "");
    const ScriptPropertyAttributes nowhere = fieldNamed(lootSchema(), "family").attributes;
    EXPECT_NE(nowhere.enumError.find("no enum module 'Nowhere'"), std::string::npos) << nowhere.enumError;
}

TEST_F(DataAssetTest, NewAssetTakesRangeAndEnumDefaults) {
    std::string error;
    ASSERT_TRUE(DataAsset::pushNew(L, "Loot", &error)) << error;
    lua_setglobal(L, "dataAssetResult");
    ASSERT_EQ(lua("assert(dataAssetResult.weight == 1, 'weight')\n"
                  "assert(dataAssetResult.count == 1, 'count: the nearest value of its range')\n"
                  "assert(dataAssetResult.rarity == 'Rare', 'rarity')\n"
                  "assert(dataAssetResult.family == 'Slime', 'family: the first name')\n"
                  "assert(#dataAssetResult.tags == 0, 'tags')"), "");
}

TEST_F(DataAssetTest, StoredValuesOutsideAreKeptAndWarned) {
    dir.write("loot.dataasset", R"({"version": 1, "class": "Loot", "values": {
        "weight": 12, "count": 3, "rarity": "Legendary", "family": "Bat", "tags": ["Ice", "Mud"], "icon": null}})");
    test::LogCapture log;
    std::string error;
    ASSERT_TRUE(DataAsset::push(L, "loot.dataasset", &error)) << error;
    lua_setglobal(L, "dataAssetResult");
    Logger::flush();
    // kept as stored
    ASSERT_EQ(lua("assert(dataAssetResult.weight == 12, 'weight')\n"
                  "assert(dataAssetResult.rarity == 'Legendary', 'rarity')\n"
                  "assert(dataAssetResult.family == 'Bat', 'family')\n"
                  "assert(dataAssetResult.tags[2] == 'Mud', 'tags')"), "");
    // and flagged
    EXPECT_EQ(log.count(D_LOG_WARN, "weight is 12, outside its range (between 0 and 5) (the value is kept; set weight between 0 and 5)"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "rarity is 'Legendary', not one of Common, Rare"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "tags[1] is 'Mud', not one of Fire, Ice"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "icon is required and unset"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "family is"), 0u) << "Bat is one of its names";
    EXPECT_EQ(log.count(D_LOG_WARN, "count is"), 0u);
}

TEST_F(DataAssetTest, ValueIssuesCheckTheStoredForm) {
    const std::vector<DataAsset::Field> fields = lootSchema();
    const DataAsset::Field& weight = fieldNamed(fields, "weight");
    EXPECT_TRUE(DataAsset::valueIssues(weight, "2.5").empty());
    const std::vector<ScriptPropertyIssue> high = DataAsset::valueIssues(weight, "5.5");
    ASSERT_EQ(high.size(), 1u);
    EXPECT_EQ(high[0].kind, ScriptPropertyIssueKind::OutOfRange);
    EXPECT_STREQ(scriptPropertyIssueKindName(high[0].kind), "out_of_range");
    const std::vector<ScriptPropertyIssue> icon = DataAsset::valueIssues(fieldNamed(fields, "icon"), R"({"path": ""})");
    ASSERT_EQ(icon.size(), 1u);
    EXPECT_EQ(icon[0].kind, ScriptPropertyIssueKind::RequiredUnset);
    EXPECT_TRUE(DataAsset::valueIssues(fieldNamed(fields, "icon"), R"({"path": "textures/coin.png"})").empty());
    const std::vector<ScriptPropertyIssue> tags = DataAsset::valueIssues(fieldNamed(fields, "tags"), R"(["Fire", "Mud", "Ice"])");
    ASSERT_EQ(tags.size(), 1u);
    EXPECT_EQ(tags[0].kind, ScriptPropertyIssueKind::InvalidEnum);
    EXPECT_EQ(tags[0].element, 1);
}

TEST_F(DataAssetTest, IndexCarriesEnumModules) {
    DataAsset::Index index;
    index.classes["Loot"].module = "Loot.lua";
    const std::string withoutEnums = DataAsset::encodeIndex(index);
    EXPECT_EQ(withoutEnums.find("enums"), std::string::npos) << "an index without enums reads as before";
    index.enums["Kind"] = "enums/Kind.lua";
    DataAsset::Index decoded;
    std::string error;
    ASSERT_TRUE(DataAsset::decodeIndex(DataAsset::encodeIndex(index), decoded, &error)) << error;
    EXPECT_EQ(decoded.enums, index.enums);
    ASSERT_TRUE(DataAsset::decodeIndex(withoutEnums, decoded, &error)) << error;
    EXPECT_TRUE(decoded.enums.empty());
}

}  // namespace script_DataAssetTest_cpp
