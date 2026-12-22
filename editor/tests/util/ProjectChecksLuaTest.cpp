// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// ProjectChecks::checkLuaScript, what `check --lua` and check_script report for a Lua script: a
// property named like a method of the script hides it (#402); Quaternion(x, y, z, RotationOrder.*),
// which LuaBridge takes as Quaternion(w, x, y, z), is named with its fix, Quaternion.euler (#383).

#include "util/ProjectChecks.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

namespace ProjectChecksLuaTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    ProjectChecks::LuaScriptCheck check(const std::string& code) {
        lua_State* L = ProjectChecks::newIsolatedLuaState(std::filesystem::path(), ProjectChecks::engineLuaGlobals());
        ProjectChecks::LuaScriptCheck result = ProjectChecks::checkLuaScript(code, "scripts/HCar.lua", L);
        ProjectChecks::closeIsolatedLuaState(L);
        return result;
    }

}

TEST(ProjectChecksLua, WarnsWhenAPropertyHidesAMethod) {
    const ProjectChecks::LuaScriptCheck result = check(
        "local Base = {}\n"
        "function Base:stunts() return 0 end\n"
        "local HCar = setmetatable({\n"
        "    properties = { { name = 'speed', type = 'number', default = 4 }, { name = 'stunts', type = 'integer' },\n"
        "                   { name = 'grip', type = 'number' } },\n"
        "}, { __index = Base })\n"
        "function HCar:init() end\n"
        "function HCar:speed()\n"
        "    return self.speed * 2\n"
        "end\n"
        "HCar.grip = 0.5\n"
        "return HCar\n");
    EXPECT_TRUE(result.findings.empty()) << "a warning, not an error: the script still loads";
    ASSERT_EQ(result.properties.size(), 3u);
    ASSERT_EQ(result.warnings.size(), 2u);
    const ProjectChecks::Finding* speed = nullptr;
    const ProjectChecks::Finding* stunts = nullptr;
    for (const ProjectChecks::Finding& warning : result.warnings) {
        EXPECT_EQ(warning.severity, "warning");
        EXPECT_EQ(warning.path, "scripts/HCar.lua");
        if (warning.message.find("property 'speed' hides the method 'speed'") != std::string::npos) speed = &warning;
        if (warning.message.find("property 'stunts' hides the method 'stunts'") != std::string::npos) stunts = &warning;
    }
    ASSERT_NE(speed, nullptr) << result.warnings[0].message;
    EXPECT_EQ(speed->line, 8) << "the method's line";
    // one the class inherits through __index
    ASSERT_NE(stunts, nullptr) << result.warnings[1].message;
    EXPECT_EQ(stunts->line, 2);
}

TEST(ProjectChecksLua, NoWarningWithoutACollision) {
    const ProjectChecks::LuaScriptCheck result = check(
        "local HCar = { properties = { { name = 'speed', type = 'number', default = 4 } } }\n"
        "function HCar:vx() return self.speed end\n"
        "return HCar\n");
    EXPECT_TRUE(result.findings.empty());
    EXPECT_TRUE(result.warnings.empty());
}

TEST(ProjectChecksLua, QuaternionWithARotationOrderIsAWarning) {
    const std::string code =
        "local M = {}\n"
        "function M:init()\n"
        "    self.a = Quaternion(10, math.rad(45), f(1, 2), RotationOrder.YXZ)\n"
        "    self.b = Quaternion( 1, 2, 3,\n"
        "        RotationOrder . ZXY )\n"
        "end\n"
        "return M\n";
    const std::vector<ProjectChecks::Finding> warnings = ProjectChecks::luaScriptWarnings(code, "scripts/a.lua");
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_EQ(warnings[0].severity, "warning");
    EXPECT_EQ(warnings[0].line, 3);
    EXPECT_EQ(warnings[0].path, "scripts/a.lua");
    EXPECT_NE(warnings[0].message.find("is Quaternion(w, x, y, z)"), std::string::npos) << warnings[0].message;
    EXPECT_EQ(warnings[0].suggestion, "Quaternion.euler(x, y, z, RotationOrder.YXZ)");
    EXPECT_EQ(warnings[1].line, 4);
    EXPECT_EQ(warnings[1].suggestion, "Quaternion.euler(x, y, z, RotationOrder.ZXY)");

    // checkLuaScript carries them once the script parses (no state: syntax only)
    const ProjectChecks::LuaScriptCheck check = ProjectChecks::checkLuaScript(code, "scripts/a.lua", nullptr);
    EXPECT_TRUE(check.findings.empty());
    EXPECT_EQ(check.warnings.size(), 2u);
}

TEST(ProjectChecksLua, OtherQuaternionCallsAreLeftAlone) {
    const std::string code =
        "local a = Quaternion.euler(10, 45, 0, RotationOrder.YXZ)\n"   // the factory
        "local b = Quaternion(1, 0, 0, 0)\n"                              // w, x, y, z
        "local c = Quaternion(10, 45, 0)\n"                               // Euler, default order
        "local d = MyQuaternion(1, 2, 3, RotationOrder.YXZ)\n"            // another function
        "local e = q:Quaternion(1, 2, 3, RotationOrder.YXZ)\n"            // a method
        "-- Quaternion(1, 2, 3, RotationOrder.YXZ) in a comment\n"
        "local f = \"Quaternion(1, 2, 3, RotationOrder.YXZ)\"\n"
        "local g = Quaternion(1, 2, {3, RotationOrder.YXZ})\n";           // three arguments
    EXPECT_TRUE(ProjectChecks::luaScriptWarnings(code, "b.lua").empty());
}

}  // namespace ProjectChecksLuaTest_cpp
