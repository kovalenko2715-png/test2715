// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R105, AC53: what an export ships of a .vfx. The reference slash (tools/fixtures/vfx) has a
// `preview`; with a `library` entry added, the shipped text has neither and keeps everything else as
// the document reads it. Its bake files are its siblings named after its stem, shipped only while
// current; the built-in patterns it uses ship, and no other. AC44: the shaders' notice ships with a
// build that has a Visual Effect shader variant, and not without one.

#include "Exporter.h"
#include "pool/ShaderPool.h"
#include "render/Render.h"
#include "support/ExporterTestAccess.h"
#include "support/PosixCompat.h"
#include "vfx/VfxBuiltinResources.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxExport.h"
#include "vfx/VfxLibrary.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace VfxExportTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

std::string readFixture(const char* name) {
    std::ifstream file(std::filesystem::path(JASPER_TEST_REPO_DIR) / "tools" / "fixtures" / "vfx" / name, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

std::string readAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void writeAll(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / ("jasper-vfx-export-" + name + "-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

// a bake index of `recipe` (VfxBaked.h's format)
std::string bakeIndex(const std::string& stem, const std::string& recipe) {
    return R"({"format": "jasperengine.vfxbake", "version": 1, "image": ")" + stem + R"(.vfxbake.png", "size": [32, 16], "fps": 10,
 "frame_count": 2, "cell_size": [16, 16], "source_size": [16, 16], "pivot": [0.5, 0.5], "world_size": 1, "additive": true,
 "recipe": ")" + recipe + R"(", "cells": [[0, 0, 16, 16], [16, 0, 16, 16]], "frames": [0, 1]})";
}

TEST(VfxExport, ShipsNoPreviewOrLibrary) {
    const std::string fixture = readFixture("reference_slash.vfx");
    ASSERT_FALSE(fixture.empty());
    vfx::Json root = vfx::Json::parse(fixture);
    ASSERT_TRUE(root.contains("preview")) << "the fixture has a preview to strip";
    root["library"] = {{"id", "slash/test"}, {"name", {{"en", "Test"}}}, {"tags", vfx::Json::array({"slash"})}};
    const std::string withLibrary = vfx::VfxCodec::canonicalText(root) + "\n";

    std::string shipped;
    ASSERT_TRUE(vfxedit::strippedForExport(withLibrary, shipped));
    const vfx::Json out = vfx::Json::parse(shipped);
    EXPECT_FALSE(out.contains("preview")) << shipped;
    EXPECT_FALSE(out.contains("library")) << shipped;

    // the rest is the document as it reads
    vfx::VfxDocument before;
    vfx::VfxDocument after;
    std::vector<vfx::Issue> issues;
    ASSERT_TRUE(vfx::VfxCodec::read(withLibrary, before, issues));
    ASSERT_TRUE(vfx::VfxCodec::read(shipped, after, issues));
    vfx::Json expected = vfx::VfxCodec::toJson(before);
    expected.erase("preview");
    expected.erase("library");
    EXPECT_EQ(vfx::VfxCodec::canonicalText(vfx::VfxCodec::toJson(after)), vfx::VfxCodec::canonicalText(expected));

    // a text that does not read ships as it is
    std::string untouched = "kept";
    EXPECT_FALSE(vfxedit::strippedForExport("{not json", untouched));
    EXPECT_EQ(untouched, "kept");
}

TEST(VfxExport, BakeFilesAreNamedAfterTheEffect) {
    EXPECT_EQ(vfxedit::bakeFileNames("Effects/slash.vfx"), (std::vector<std::string>{"slash.vfxbake.png", "slash.vfxbake.json"}));
}

TEST(VfxExport, BakeIsCurrentByItsRecipe) {
    vfx::VfxDocument document;
    std::vector<vfx::Issue> issues;
    ASSERT_TRUE(vfx::VfxCodec::read(readFixture("reference_slash.vfx"), document, issues));
    std::string why;
    EXPECT_TRUE(vfxedit::bakeIsCurrent(document, bakeIndex("slash", vfx::bakeRecipeHash(document)), &why)) << why;
    EXPECT_FALSE(vfxedit::bakeIsCurrent(document, bakeIndex("slash", "0000000000000000"), &why));
    EXPECT_NE(why.find("older"), std::string::npos) << why;
    EXPECT_FALSE(vfxedit::bakeIsCurrent(document, "{not json", &why));
}

// AC53: the shipped effect has no preview or library and still reads; the built-in pattern it uses
// ships (written from the editor's when the project never got it) and no other pattern does; a
// current bake ships beside its effect, a stale one is left out and reported
TEST(VfxExport, ShipsStrippedEffectsTheirPatternsAndCurrentBakes) {
    const fs::path root = scratch("content");
    const fs::path src = root / "project" / "assets";
    const fs::path dst = root / "export" / "assets";

    vfx::VfxDocument slash;
    std::vector<vfx::Issue> issues;
    ASSERT_TRUE(vfx::VfxCodec::read(readFixture("reference_slash.vfx"), slash, issues));
    vfx::Layer shell;
    shell.id = "shell";
    shell.name = "Shell";
    shell.type = vfx::LayerType::Mesh;
    shell.order = (int)slash.layers.size();
    shell.values["pattern"] = vfx::tokenValue("waves");
    slash.layers.set(shell.id, shell);
    slash.hasLibrary = true;
    slash.library.id = "slash/test";
    slash.library.nameEn = "Test";
    slash.preview.figure = true;
    const std::vector<std::string> named = vfxedit::collectBuiltinResources(slash);
    ASSERT_FALSE(named.empty());
    const std::string slashText = vfx::VfxCodec::write(slash);
    // as copyAssets leaves it: the effect, and the stale bake's index (a data file always ships)
    for (const fs::path& base : {src, dst}) writeAll(base / "fx" / "slash.vfx", slashText);
    writeAll(src / "fx" / "slash.vfxbake.json", bakeIndex("slash", "0000000000000000"));
    writeAll(src / "fx" / "slash.vfxbake.png", "png");
    writeAll(dst / "fx" / "slash.vfxbake.json", bakeIndex("slash", "0000000000000000"));

    vfx::VfxDocument plain = vfxedit::makeNewVisualEffect();
    const std::string plainText = vfx::VfxCodec::write(plain);
    for (const fs::path& base : {src, dst}) writeAll(base / "fx" / "plain.vfx", plainText);
    vfx::VfxDocument plainRead;
    ASSERT_TRUE(vfx::VfxCodec::read(plainText, plainRead, issues));
    writeAll(src / "fx" / "plain.vfxbake.json", bakeIndex("plain", vfx::bakeRecipeHash(plainRead)));
    writeAll(src / "fx" / "plain.vfxbake.png", "png");

    std::vector<std::string> warnings;
    std::string error;
    ASSERT_TRUE(vfxedit::exportVisualEffect(src, dst, fs::path("fx") / "slash.vfx", warnings, error)) << error;
    ASSERT_TRUE(vfxedit::exportVisualEffect(src, dst, fs::path("fx") / "plain.vfx", warnings, error)) << error;

    const std::string shipped = readAll(dst / "fx" / "slash.vfx");
    const vfx::Json json = vfx::Json::parse(shipped);
    EXPECT_FALSE(json.contains("preview")) << shipped;
    EXPECT_FALSE(json.contains("library")) << shipped;
    vfx::VfxDocument shippedDoc;
    ASSERT_TRUE(vfx::VfxCodec::read(shipped, shippedDoc, issues));
    EXPECT_TRUE(vfx::validate(shippedDoc, issues)) << "the stripped effect is valid";
    EXPECT_EQ(shippedDoc.layers.size(), slash.layers.size());

    // the patterns and sprites it names, and nothing else under vfx/
    std::set<std::string> written;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dst / "vfx", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) written.insert(it->path().lexically_relative(dst).generic_string());
    }
    EXPECT_EQ(written, std::set<std::string>(named.begin(), named.end()));
    std::string bytes;
    ASSERT_TRUE(vfxedit::vfxBuiltinResource("vfx/patterns/waves.png", bytes));
    EXPECT_EQ(readAll(dst / "vfx" / "patterns" / "waves.png"), bytes);

    EXPECT_FALSE(fs::exists(dst / "fx" / "slash.vfxbake.json")) << "a stale bake is left out";
    EXPECT_FALSE(fs::exists(dst / "fx" / "slash.vfxbake.png"));
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("fx/slash.vfx"), std::string::npos) << warnings[0];
    EXPECT_TRUE(fs::exists(dst / "fx" / "plain.vfxbake.json")) << "a current bake ships";
    EXPECT_EQ(readAll(dst / "fx" / "plain.vfxbake.png"), "png");
    fs::remove_all(root);
}

// AC44: the notice ships with a Visual Effect shader, the Halftone pass or a built-in pattern or sprite image
TEST(VfxExport, ShaderNoticeShipsOnlyWithVfxShaders) {
    const fs::path target = scratch("notice");
    writeAll(target / "shaderlib" / "library" / "LICENSE.vfx-lab.txt", "MIT notice\n");
    const fs::path notice = target / ExporterTestAccess::vfxLicensePath();

    Exporter withVfx;
    std::string error;
    ASSERT_TRUE(ExporterTestAccess::writeVfxLicense(withVfx, {ShaderPool::getShaderKey(ShaderType::VFX_SCREEN, 0)}, target, error)) << error;
    EXPECT_EQ(readAll(notice), "MIT notice\n");

    Exporter surface;
    const uint16_t custom = ShaderPool::registerCustomShader("library:vfx_surface");
    ASSERT_NE(custom, 0u);
    fs::remove(notice);
    ASSERT_TRUE(ExporterTestAccess::writeVfxLicense(surface, {ShaderPool::getShaderKey(ShaderType::MESH, 0, custom)}, target, error)) << error;
    EXPECT_TRUE(fs::exists(notice)) << "a library:vfx_* variant ships it too";

    // the Halftone pass's grid constants are ported: a Look's or a hand-listed pass ships it
    Exporter halftone;
    const uint16_t halftoneId = ShaderPool::registerCustomShader("library:halftone");
    ASSERT_NE(halftoneId, 0u);
    fs::remove(notice);
    ASSERT_TRUE(ExporterTestAccess::writeVfxLicense(halftone, {ShaderPool::getShaderKey(ShaderType::POSTPROCESS, 0, halftoneId)}, target, error))
        << error;
    EXPECT_TRUE(fs::exists(notice)) << "the library:halftone pass ships it";

    Exporter without;
    ASSERT_TRUE(ExporterTestAccess::writeVfxLicense(without, {ShaderPool::getShaderKey(ShaderType::MESH, 0)}, target, error)) << error;
    EXPECT_FALSE(fs::exists(notice)) << "a build without a Visual Effect shader has no notice";

    // a built-in pattern or sprite among the exported assets ships it with no Visual Effect shader
    // (an effect of Particles layers only)
    for (const char* image : {"project/assets/vfx/patterns/clouds.png", "project/assets/vfx/sprites/star.png"}) {
        writeAll(target / image, "png");
        Exporter images;
        ASSERT_TRUE(ExporterTestAccess::writeVfxLicense(images, {ShaderPool::getShaderKey(ShaderType::MESH, 0)}, target, error)) << error;
        EXPECT_TRUE(fs::exists(notice)) << image << " ships it";
        fs::remove(target / image);
        fs::remove(notice);
    }
    fs::remove_all(target);
}

}  // namespace VfxExportTest_cpp
