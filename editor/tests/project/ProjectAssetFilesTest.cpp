// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What the project writes and lists for its asset files, on a headless project: a .material's text
// keeps the identity and the line endings of the file it replaces, even one the asset database
// has not seen yet (BF23), export's texture list leaves out sources that were never in it, and a
// Title Art bake only the UI reads ships as its PNG, uncooked; a six-file sky's exported faces load
// with the CPU copy IBL reads (#995).

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "Engine.h"
#include "Project.h"
#include "pool/TextureDataPool.h"
#include "render/SystemRender.h"
#include "texture/CookedTextures.h"
#include "texture/IBLEnvironment.h"
#include "texture/Material.h"
#include "texture/TextureCookQueue.h"
#include "texture/TextureExport.h"
#include "command/CommandHistory.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"
#include "util/PngWriter.h"
#include "util/ProjectFileWrites.h"

#include "support/PosixCompat.h"
#include "support/TestTempDir.h"

#include "TestSystem.h"
#include "TextureLoadTestAccess.h"
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ProjectAssetFilesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct AssetFilesProject {
        bool ready = false;
        fs::path root;
        std::unique_ptr<Project> project;
    };

    AssetFilesProject& assetFilesProject() {
        static AssetFilesProject h = []() {
            AssetFilesProject out;
            out.root = fs::temp_directory_path() / ("jasper-project-asset-files-test-" + std::to_string(::getpid()));
            fs::remove_all(out.root);
            fs::create_directories(out.root / "config");
            setenv("XDG_CONFIG_HOME", (out.root / "config").c_str(), 1);
            const fs::path dir = out.root / "project";
            fs::create_directories(dir / ".jasperengine");
            fs::create_directories(dir / "assets");
            std::ofstream(dir / "project.yaml") << "name: assetfiles\nassetsDir: assets\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(dir, false);
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h;
    }

    [[maybe_unused]] std::string projectAssetFilesReadBytes(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

}

TEST(MaterialFileText, KeepsTheIdentityAndLineEndingsOfTheFileItReplaces) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    // copied in from outside: the database has not scanned it yet
    const std::string guid = "0123456789abcdef0123456789abcdef";
    const fs::path file = h.project->getAssetsPath() / "copied.material";
    std::ofstream(file, std::ios::binary) << "formatVersion: 1\r\nguid: " << guid << "\r\nmetallicFactor: 0.5\r\n";
    Material material;
    material.metallicFactor = 0.25f;
    const std::string text = h.project->materialFileText(file, material);
    EXPECT_NE(text.find("guid: " + guid), std::string::npos) << text;
    EXPECT_NE(text.find("\r\n"), std::string::npos) << "a file of a Windows checkout keeps its line endings";
    EXPECT_EQ(text.find("\n", text.find("\r\n") + 2), text.find("\r\n", text.find("\r\n") + 2) + 1) << "every line";
}

// an .exr has an identity, but export never cooked them: a project's export stays what it was
TEST(ProjectTextureSources, LeavesExrOutOfExport) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    const fs::path assets = h.project->getAssetsPath();
    std::ofstream(assets / "listed.png", std::ios::binary) << "png";
    std::ofstream(assets / "source.exr", std::ios::binary) << "exr";
    h.project->refreshAssetDatabase(true);
    ASSERT_FALSE(h.project->getAssetDatabase().getAssetGuid("assets/source.exr").isNull()) << "it has its identity";
    const std::vector<std::string> sources = projectTextureSources(*h.project, true);
    EXPECT_NE(std::find(sources.begin(), sources.end(), "listed.png"), sources.end());
    EXPECT_EQ(std::find(sources.begin(), sources.end(), "source.exr"), sources.end());
}

// S94 F50: a game cannot decode TIFF or PSB, so export cooks them; a reference that reads the
// source file itself (an HTML UI image) stops the export, naming the file and the reader
TEST(ProjectTextureSources, CooksTiffAndPsbAndRefusesTheirSourceReaders) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    const fs::path assets = h.project->getAssetsPath();
    {
        // a 1 x 1 grey baseline TIFF (little endian, one uncompressed strip)
        std::string tiff("II*\0\x08\0\0\0", 8);
        auto u16 = [&tiff](uint16_t v) { tiff += static_cast<char>(v & 0xff); tiff += static_cast<char>(v >> 8); };
        auto u32 = [&u16](uint32_t v) { u16(static_cast<uint16_t>(v & 0xffff)); u16(static_cast<uint16_t>(v >> 16)); };
        const uint16_t entries[][3] = {{256, 3, 1}, {257, 3, 1}, {258, 3, 8}, {259, 3, 1}, {262, 3, 1},
                                       {273, 4, 122}, {277, 3, 1}, {278, 3, 1}, {279, 4, 1}};
        u16(9);
        for (const auto& e : entries) {
            u16(e[0]);
            u16(e[1]);
            u32(1);
            u32(e[2]);
        }
        u32(0);
        tiff += static_cast<char>(200);
        std::ofstream(assets / "photo.tif", std::ios::binary) << tiff;
    }
    // what never read as a texture before TIFF support (a float bake, not a baseline TIFF) and
    // nothing references stays out of the export instead of failing it
    std::ofstream(assets / "bake.tif", std::ios::binary) << "tif";
    std::ofstream(assets / "art.psb", std::ios::binary) << "psb";
    h.project->refreshAssetDatabase(true);
    const std::vector<std::string> sources = projectTextureSources(*h.project, true);
    EXPECT_NE(std::find(sources.begin(), sources.end(), "photo.tif"), sources.end());
    EXPECT_NE(std::find(sources.begin(), sources.end(), "art.psb"), sources.end());
    std::map<std::string, TextureCookInputs> inputs;
    std::string error;
    h.project->getAssetIndex().waitUntilReady();
    ASSERT_TRUE(TextureExport::gather(*h.project, inputs, error)) << error;
    EXPECT_EQ(inputs.count("photo.tif"), 1u);
    EXPECT_EQ(inputs.count("bake.tif"), 0u);
    fs::remove(assets / "bake.tif");

    std::ofstream(assets / "menu.html") << "<html><body><img src=\"photo.tif\"/></body></html>\n";
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();
    EXPECT_FALSE(TextureExport::gather(*h.project, inputs, error));
    EXPECT_NE(error.find("photo.tif"), std::string::npos) << error;
    EXPECT_NE(error.find("menu.html"), std::string::npos) << "names the reader: " << error;
    fs::remove(assets / "menu.html");
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();
}

// A Title Art bake that only HTML or Lua UI reads (the arcade port's 13 titles): the .titleart's
// output edge says it makes the PNG, which is no use of it, so the export ships the PNG the UI
// reads and cooks nothing. A title a scene shows draws its bake through the cook (S81 R7): kept.
TEST(ProjectTextureSources, ATitleBakeOnlyTheUiReadsShipsUncooked) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    const fs::path assets = h.project->getAssetsPath();
    fs::create_directories(assets / "titles");
    std::ofstream(assets / "titles" / "h.titleart") << "{\"outputs\": [{\"id\": \"main\", \"content\": \"all\"}]}\n";
    const unsigned char pixels[4 * 4 * 4] = {200, 40, 40, 255};
    ASSERT_TRUE(writePng(assets / "titles" / "h.titleart.png", 4, 4, 4, pixels, 4 * 4));
    std::ofstream(assets / "titles.html") << "<html><body><img src=\"titles/h.titleart.png\"/></body></html>\n";
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();

    const std::string png = "titles/h.titleart.png";
    auto exportOf = [&](const char* folder) {
        std::map<std::string, TextureCookInputs> all;
        std::string error;
        EXPECT_TRUE(TextureExport::gather(*h.project, all, error)) << error;
        std::map<std::string, TextureCookInputs> inputs;
        if (all.count(png)) inputs.emplace(png, all.at(png));
        const fs::path out = h.root / folder / "assets";
        const TextureExportResult result = TextureExport::cookForExport(*h.project, inputs, {TextureFamily::Mobile}, out, 1, nullptr, nullptr);
        EXPECT_TRUE(result.ok) << result.error;
        EXPECT_FALSE(result.cookedSources.count(png)) << "the HTML UI still needs the PNG when the scene uses its cook";
        const std::string index = projectAssetFilesReadBytes(out / CookedTextures::kCookedDir / textureFamilyName(TextureFamily::Mobile) / "index.json");
        return std::make_pair(inputs.count(png) ? inputs.at(png).inference : TextureInference(), index);
    };
    {
        const auto [inference, index] = exportOf("export-ui");
        EXPECT_TRUE(inference.sourceOnly) << inference.reason;
        EXPECT_TRUE(inference.readsSource);
        EXPECT_EQ(inference.type, TextureImportType::UI) << inference.reason;
        EXPECT_EQ(index.find(png), std::string::npos) << "no cook of a PNG only the UI reads: " << index;
    }
    // a scene's Title Art Renderer shows it: its bake draws through the cook
    std::ofstream(assets / "Show.scene") << "id: 9\nname: Show\nscene: {}\nsceneType: scene_2d\nmainCamera: 0\nentities:\n"
                                            "  - type: Entity\n    entity: 1001\n    name: Logo\n    components:\n"
                                            "      titleart:\n        enabled: true\n        title: titles/h.titleart\n";
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();
    {
        const auto [inference, index] = exportOf("export-shown");
        EXPECT_FALSE(inference.sourceOnly) << inference.reason;
        bool shows = false;
        for (const TextureReferenceUse& use : inference.uses)
            shows = shows || (use.slot == TextureSlot::Color && use.where.find("Show.scene") != std::string::npos && use.where.find("h.titleart") != std::string::npos);
        EXPECT_TRUE(shows) << "the renderer's use names the scene and the title";
        EXPECT_NE(index.find(png), std::string::npos) << "a shown title's bake is cooked: " << index;
    }
    fs::remove(assets / "Show.scene");
    fs::remove(assets / "titles.html");
    fs::remove_all(assets / "titles");
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();
}

TEST(ProjectResolveAsset, AHitTouchesNothingAndAMissImportsOnlyThatPath) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    const fs::path assets = h.project->getAssetsPath();
    std::ofstream(assets / "known.txt") << "known\n";
    h.project->refreshAssetDatabase(true);
    ASSERT_TRUE(h.project->getAssetDatabase().lookupPath("assets/known.txt").found());

    // written since, by another program: no frame has looked
    std::ofstream(assets / "other.txt") << "other\n";
    std::ofstream(assets / "asked.txt") << "asked\n";
    EXPECT_TRUE(h.project->resolveAsset("assets/known.txt", "", AssetType::Unknown).found());
    EXPECT_FALSE(h.project->getAssetDatabase().lookupPath("assets/other.txt").found()) << "a hit walks no disk";

    EXPECT_TRUE(h.project->resolveAsset("assets/asked.txt", "", AssetType::Unknown).found()) << "a file on disk is not missing";
    EXPECT_FALSE(h.project->getAssetDatabase().lookupPath("assets/other.txt").found()) << "a miss imports the path asked for, alone";
    EXPECT_FALSE(h.project->resolveAsset("assets/absent.txt", "", AssetType::Unknown).found());
}

TEST(ProjectResolveAsset, AMissOutsideTheProjectImportsNothing) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    const fs::path outside = h.root / "outside.txt";
    std::ofstream(outside) << "not the project's\n";
    for (const std::string& asked : {std::string("../outside.txt"), std::string("assets/../../outside.txt"), outside.generic_string()}) {
        EXPECT_FALSE(h.project->resolveAsset(asked, "", AssetType::Unknown).found()) << asked;
        EXPECT_FALSE(h.project->importUnseenAsset(asked)) << asked;
    }
    std::error_code ec;
    EXPECT_FALSE(fs::exists(h.root / "outside.txt.meta", ec)) << "no identity is written next to a file outside the project";
}

// A tool that writes a new asset and then names it (edit_tile_rules output, then edit_tilemap and
// check_level): with the MCP server's sync hook, the database learns of the file from a disk walk
// a later frame applies. The file is an asset, with its GUID and meta, when the write returns; the
// walk landing after it writes nothing; undo takes file and meta, and redo gives back the same GUID.
TEST(ProjectFileWritesIdentity, ANewFileIsAnAssetWhenTheWriteReturnsAndRedoKeepsItsGuid) {
    AssetFilesProject& h = assetFilesProject();
    ASSERT_TRUE(h.ready);
    // the server's hook: it takes the files and leaves the database to the walk (never applied here)
    ProjectFileWrites::setSyncHook([](Project*, const std::vector<fs::path>&) { return true; });
    struct HookReset {
        ~HookReset() { ProjectFileWrites::setSyncHook({}); }
    } hookReset;
    const std::string relative = "assets/race/écran.tilerules";
    const fs::path path = FileUtils::pathFromUtf8(relative);
    const fs::path file = h.project->getProjectPath() / path;
    const fs::path meta = h.project->getProjectPath() / FileUtils::pathFromUtf8(relative + ".meta");
    const AssetDatabase& database = h.project->getAssetDatabase();
    // A previous file moved away carrying the GUID derived from this path. A new file here
    // needs a fresh GUID, so recomputing it on redo would actually break references.
    const std::string occupied = AssetDatabase::legacyGuid(path);
    fs::create_directories(file.parent_path());
    std::ofstream(file.parent_path() / "moved.tilerules") << "{}\n";
    std::ofstream(file.parent_path() / "moved.tilerules.meta") << "guid: " << occupied << "\n";
    h.project->refreshAssetDatabase(true);
    ASSERT_EQ(database.lookupPath("assets/race/moved.tilerules").guid.str(), occupied);
    std::string error;
    ASSERT_TRUE(ProjectFileWrites::writeUndoable(h.project.get(), {{file, "{\"values\": []}\n"}}, error,
                                                nullptr, nullptr, h.project->getProjectPath())) << error;

    const AssetDatabase::Resolution written = database.lookupPath(relative);
    ASSERT_TRUE(written.found()) << "the database knows the file when the write returns";
    EXPECT_NE(written.guid.str(), occupied);
    std::error_code ec;
    ASSERT_TRUE(fs::is_regular_file(meta, ec)) << "its meta is on disk";
    const std::string metaBytes = projectAssetFilesReadBytes(meta);
    const auto metaTime = fs::last_write_time(meta, ec);
    ASSERT_FALSE(ec) << ec.message();

    // the walk lands: the same asset, its meta not written again
    h.project->refreshAssetDatabase(true);
    EXPECT_EQ(database.lookupPath(relative).guid, written.guid);
    EXPECT_EQ(projectAssetFilesReadBytes(meta), metaBytes);
    const auto refreshedTime = fs::last_write_time(meta, ec);
    ASSERT_FALSE(ec) << ec.message();
    EXPECT_EQ(refreshedTime.time_since_epoch().count(), metaTime.time_since_epoch().count());

    ASSERT_TRUE(h.project->getProjectCommandHistory()->undo());
    EXPECT_FALSE(fs::exists(file, ec));
    EXPECT_FALSE(fs::exists(meta, ec)) << "no orphan meta after the creation is undone";
    h.project->refreshAssetDatabase(true);
    EXPECT_FALSE(database.lookupPath(relative).found());

    ASSERT_TRUE(h.project->getProjectCommandHistory()->redo());
    const AssetDatabase::Resolution redone = database.lookupPath(relative);
    ASSERT_TRUE(redone.found()) << "the database knows the file when the redo returns";
    EXPECT_EQ(redone.guid, written.guid) << "a redo gives the file back its GUID, not a new one";
    EXPECT_EQ(projectAssetFilesReadBytes(meta), metaBytes);
    h.project->refreshAssetDatabase(true);
    EXPECT_EQ(database.lookupPath(relative).guid, written.guid);

    ASSERT_TRUE(h.project->getProjectCommandHistory()->undo());
    fs::remove_all(h.project->getProjectPath() / "assets/race", ec);
    h.project->refreshAssetDatabase(true);
    h.project->getAssetIndex().waitUntilReady();
}

// #995: a Skybox of six PNG faces imported with the defaults, exported, loads in a game with the
// pixels IBL reads: each face keeps its block-compressed cook (BC on desktop, ASTC/ETC2 on mobile,
// the web's) and ships a CPU copy beside it, and the six are joined once all are in. A Reflection
// Probe's six faces get theirs too; faces of different sizes give no IBL and no crash.
TEST(ProjectTextureSources, SixFileSkyFacesShipTheCpuCopyIblReads) {
    ASSERT_TRUE(assetFilesProject().ready);   // the process's settings and engine paths
    jasperengine::test::TestTempDir dir{"sky-faces-export"};
    const fs::path root = dir.path();
    fs::create_directories(root / ".jasperengine");
    std::ofstream(root / "project.yaml") << "name: skyfaces\nassetsDir: assets\n";
    // three sets of six 64 px faces, each face one colour: the sky's, the probe's, and one with a 32 px face
    const char* const names[6] = {"px", "nx", "py", "ny", "pz", "nz"};
    auto faceColour = [](int set, int f) {
        return std::array<uint8_t, 3>{(uint8_t)(30 + 40 * f), (uint8_t)(220 - 30 * f), (uint8_t)(60 + 60 * set)};
    };
    auto facePaths = [&names](const std::string& set) {
        std::vector<std::string> paths;
        for (const char* name : names)
            paths.push_back(set + "/" + name + ".png");
        return paths;
    };
    const std::vector<std::string> sets = {"sky", "probe", "mixed"};
    for (size_t set = 0; set < sets.size(); set++) {
        fs::create_directories(root / "assets" / sets[set]);
        for (int f = 0; f < 6; f++) {
            const int size = (sets[set] == "mixed" && f == 3) ? 32 : 64;
            const std::array<uint8_t, 3> c = faceColour((int)set, f);
            std::vector<uint8_t> rgba((size_t)size * size * 4);
            for (size_t i = 0; i < (size_t)size * size; i++) {
                rgba[i * 4] = c[0];
                rgba[i * 4 + 1] = c[1];
                rgba[i * 4 + 2] = c[2];
                rgba[i * 4 + 3] = 255;
            }
            ASSERT_TRUE(writePng(root / "assets" / facePaths(sets[set])[(size_t)f], size, size, 4, rgba.data(), size * 4));
        }
    }
    auto cubeYaml = [&facePaths](const std::string& set) {
        std::string paths;
        for (const std::string& path : facePaths(set))
            paths += (paths.empty() ? "" : ", ") + path;
        return "{textureType: CUBE, cubeMode: faces, source: paths, paths: [" + paths + "], minFilter: linear, magFilter: linear, "
               "wrapU: repeat, wrapV: repeat, releaseDataAfterLoad: false}";
    };
    const std::string transform = "      transform:\n        position: [0, 0, 0]\n        rotation: [1, 0, 0, 0]\n        scale: [1, 1, 1]\n";
    std::ofstream(root / "Sky.scene") << "id: 1\nname: Sky\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\nentities:\n"
        << "  - type: Entity\n    entity: 1001\n    name: Skybox\n    components:\n" << transform
        << "      skybox:\n        useDefaultTexture: false\n        texture: " << cubeYaml("sky") << "\n"
        << "  - type: Entity\n    entity: 1002\n    name: Probe\n    components:\n" << transform
        << "      reflectionprobe:\n        mode: static\n        texture: " << cubeYaml("probe") << "\n"
        << "  - type: Entity\n    entity: 1003\n    name: Mixed Sky\n    components:\n" << transform
        << "      skybox:\n        useDefaultTexture: false\n        texture: " << cubeYaml("mixed") << "\n";

    auto owned = std::make_unique<Project>();
    Project& project = *owned;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(root, false));
    project.getAssetIndex().waitUntilReady();
    std::map<std::string, TextureCookInputs> inputs;
    for (const std::string& set : sets) {
        for (const std::string& path : facePaths(set)) {
            ASSERT_TRUE(gatherTextureInputs(project, path, inputs[path])) << path;
            EXPECT_EQ(inputs[path].settings.resolvedType(), TextureImportType::Default) << path;
        }
    }
    const std::vector<TextureFamily> families = {TextureFamily::Desktop, TextureFamily::Mobile, TextureFamily::Web};
    const fs::path out = root / "export" / "assets";
    const TextureExportResult result = TextureExport::cookForExport(project, inputs, families, out, 2, nullptr, nullptr);
    ASSERT_TRUE(result.ok) << result.error;

    // a game's device: every block format uploads as it is, so a face holds no CPU pixels of its own
    TextureFormatSupport device;
    for (size_t format = 0; format < kGpuTextureFormatCount; format++)
        device.set((GpuTextureFormat)format, true);
    for (TextureFamily family : families) {
        const fs::path cookedDir = out / CookedTextures::kCookedDir / textureFamilyName(family);
        std::ifstream in(cookedDir / "index.json", std::ios::binary);
        const nlohmann::json index = nlohmann::json::parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), nullptr, false);
        ASSERT_TRUE(index.is_object() && index.contains("textures")) << cookedDir;
        std::map<std::string, CookedTextureEntry> table;
        for (const auto& [source, value] : index["textures"].items()) {
            CookedTextureEntry entry;
            entry.file = (cookedDir / value["file"].get<std::string>()).string();
            entry.width = value.value("width", 0);
            entry.height = value.value("height", 0);
            entry.format = value.value("format", std::string());
            entry.levels = value.value("levels", 1);
            entry.faces = value.value("faces", 1);
            entry.bytes = value.value("bytes", (uint64_t)0);
            entry.tailBytes = value.value("tail", (uint64_t)0);
            for (const auto& flag : value.value("flags", nlohmann::json::array()))
                if (flag == "streamable") entry.flags |= TEXTURE_FLAG_STREAMABLE;
            if (value.contains("cpu")) {
                entry.cpuFile = (cookedDir / value["cpu"].get<std::string>()).string();
                EXPECT_TRUE(fs::is_regular_file(entry.cpuFile)) << entry.cpuFile << " ships";
            }
            table[source] = entry;
        }
        for (const std::string& set : sets) {
            for (const std::string& path : facePaths(set)) {
                ASSERT_TRUE(table.count(path)) << path << " " << textureFamilyName(family);
                EXPECT_FALSE(table[path].cpuFile.empty()) << path << " ships no CPU copy for " << textureFamilyName(family);
            }
        }
        // A failing assertion must clear the provider before its table goes away.
        struct RestoreLoading {
            bool async = Engine::isAsyncLoading();
            ~RestoreLoading() {
                CookedTextures::setProvider(nullptr, "");
                Engine::setAsyncLoading(async);
                SystemRender::setTextureFormatSupportOverride(nullptr);
            }
        } restore;
        SystemRender::setTextureFormatSupportOverride(&device);
        CookedTextures::setProvider([&table](const std::string& path, CookedTextureEntry& entry) {
            auto it = table.find(path);
            if (it == table.end())
                return false;
            entry = it->second;
            return true;
        }, textureFamilyName(family));

        // the game's loader (the faces and their copies read in parallel, joined once all are in) and
        // the synchronous one
        // "part": the sky with faces 0-3 cooked without their copy (cooked before a sky referenced
        // them, as the editor can have them for a moment): it loads with no error and no joined copy,
        // the load cannot know whether IBL will need one (RenderSystem asks the editor for it)
        for (const bool async : {true, false})
        for (const std::string& set : {std::string("sky"), std::string("mixed"), std::string("part")}) {
            Engine::setAsyncLoading(async);
            std::array<std::string, 6> paths;
            const std::string id = std::string("sky-faces-") + textureFamilyName(family) + "-" + set + (async ? "-async" : "-sync");
            const std::vector<std::string> setPaths = facePaths(set == "part" ? "sky" : set);
            for (int f = 0; f < 6; f++)
                paths[(size_t)f] = setPaths[(size_t)f];
            std::map<std::string, std::string> heldCopies;
            if (set == "part") {
                for (int f = 0; f < 4; f++)
                    heldCopies[setPaths[(size_t)f]] = std::exchange(table[setPaths[(size_t)f]].cpuFile, std::string());
            }
            const size_t errorsBefore = jasperengine::test::TestSystem::get().countLogs(D_LOG_ERROR);
            // remove() evicts only once the load result has let go of its pixels.
            struct Evict {
                const std::string& key;
                ~Evict() { TextureDataPool::remove(key); }
            } evict{id};
            TextureLoadResult loaded = TextureDataPool::loadFromFile(id, paths, 6);
            if (async) {
                // For these small faces the combine task includes all mips and any CPU copies.
                TextureLoadTestAccess::wait(id);
                loaded = TextureDataPool::loadFromFile(id, paths, 6);
            }
            ASSERT_EQ(loaded.state, ResourceLoadState::Finished) << textureFamilyName(family) << ": " << set << ": " << loaded.errorMessage;
            ASSERT_TRUE(loaded.data);
            if (set == "part") {
                for (const auto& [path, cpuFile] : heldCopies)
                    table[path].cpuFile = cpuFile;
                EXPECT_FALSE(loaded.data->at(0).getCpuCopy()) << "no copy joined from part of a sky";
                EXPECT_EQ(jasperengine::test::TestSystem::get().countLogs(D_LOG_ERROR), errorsBefore)
                    << "a load with faces missing their copy logs nothing: " << textureFamilyName(family);
            }
            if (set != "sky") {
                EXPECT_FALSE(IBLEnvironment::canGenerate(*loaded.data)) << textureFamilyName(family) << ": " << set;
                continue;
            }
            // the load finishes with all six copies or none: IBL never sees part of a sky
            ASSERT_TRUE(IBLEnvironment::canGenerate(*loaded.data)) << "IBL cannot read the cooked faces for " << textureFamilyName(family);
            std::vector<float> linear;
            ASSERT_TRUE(IBLEnvironment::linearFaces(*loaded.data, 4, linear));
            ASSERT_EQ(linear.size(), (size_t)6 * 4 * 4 * 3);
            for (int f = 0; f < 6; f++) {
                const std::array<uint8_t, 3> c = faceColour(0, f);
                for (int k = 0; k < 3; k++) {
                    const float expected = std::pow(c[(size_t)k] / 255.0f, 2.2f);
                    EXPECT_NEAR(linear[(size_t)(f * 16 + 5) * 3 + (size_t)k], expected, 0.02f)
                        << "face " << f << " channel " << k << " of " << textureFamilyName(family);
                }
            }
        }
    }
    editor::test::closeProject(project);
}

}  // namespace ProjectAssetFilesTest_cpp
