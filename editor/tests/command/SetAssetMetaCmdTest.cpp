// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spec S53 R14 (AC9): SetAssetMetaCmd tells every write listener, so a texture's and a model's
// import settings applied in one session both queue their cooks again (one listener slot let the
// queue attached last silence the other), and one listener going leaves the others.
// S14 R2 (Deviations 30, #993): opening a project and letting its texture cooks settle writes the
// inferred settings of a texture into its .meta only from its first use, once, said on one Console
// line; a texture nothing uses keeps its meta (Unity's or the editor's) byte for byte, and a reopen
// writes nothing.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/JobsTestUtil.h"
#include "support/TestTempDir.h"

#include "command/CommandHistory.h"
#include "command/type/SetAssetMetaCmd.h"
#include "model/ModelCookQueue.h"
#include "texture/TextureCookQueue.h"
#include "Log.h"
#include "Out.h"
#include "util/PngWriter.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

namespace SetAssetMetaCmdTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    // the texture fixture project (a glTF model and PNG textures), loaded headless
    std::unique_ptr<Project> setAssetMetaCmdLoadFixture(const fs::path& dir){
        fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/textures", dir, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        if (!project->loadProject(dir, false))
            return nullptr;
        return project;
    }

}

TEST(SetAssetMetaCmd, EveryWriteListenerHearsEveryWrite){
    jasperengine::test::TestTempDir dir{"meta-listeners"};
    std::unique_ptr<Project> project = setAssetMetaCmdLoadFixture(dir.path());
    ASSERT_TRUE(project);
    int first = 0, second = 0;
    const int a = 0, b = 0;
    SetAssetMetaCmd::addWriteListener(&a, [&](Project*, const fs::path&, const std::string&){ first++; });
    SetAssetMetaCmd::addWriteListener(&b, [&](Project*, const fs::path&, const std::string&){ second++; });
    SetAssetMetaCmd command(project.get(), "assets/textures/ao.png", "import.textureImporter", YAML::Load("{version: 1, maxSize: 512}"));
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
    // undo is a write too
    command.undo();
    EXPECT_EQ(first, 2);
    EXPECT_EQ(second, 2);
    // a listener added again under its key replaces itself; removing one keeps the other
    SetAssetMetaCmd::addWriteListener(&a, [&](Project*, const fs::path&, const std::string&){ first += 10; });
    SetAssetMetaCmd::removeWriteListener(&b);
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(first, 12);
    EXPECT_EQ(second, 2);
    SetAssetMetaCmd::removeWriteListener(&a);
    closeProject(*project);
}

TEST(SetAssetMetaCmd, TextureAndModelAppliesBothRecook){
    jasperengine::test::TestTempDir dir{"meta-two-queues"};
    std::unique_ptr<Project> project = setAssetMetaCmdLoadFixture(dir.path());
    ASSERT_TRUE(project);
    project->getAssetIndex().waitUntilReady();
    TextureCookQueue& textures = TextureCookQueue::get();
    ModelCookQueue& models = ModelCookQueue::get();
    textures.attach(project.get());
    models.attach(project.get());
    const std::string texture = "textures/gradient.png", model = "models/panel.gltf";
    textures.request(texture, TextureFamily::Desktop);
    models.request(model, ModelFamily::Desktop);
    // nothing pending: what a settings write queues again is its own doing
    textures.cancelAll();
    models.cancelAll();
    ASSERT_FALSE(textures.isPending(texture, TextureFamily::Desktop));
    ASSERT_FALSE(models.isPending(model, ModelFamily::Desktop));

    // one Apply of each importer, in one undo step
    CommandHistory* history = project->getProjectCommandHistory();
    InteractiveEdit edit = history->beginInteractive("Set Import Settings");
    history->addCommand(new SetAssetMetaCmd(project.get(), "assets/" + texture, "import.textureImporter", YAML::Load("{version: 1, maxSize: 512}")));
    history->addCommand(new SetAssetMetaCmd(project.get(), "assets/" + model, "import.modelImporter", YAML::Load("{version: 1, meshCompression: medium}")));
    edit.commit();
    EXPECT_TRUE(textures.isPending(texture, TextureFamily::Desktop)) << "the texture queue heard its write";
    EXPECT_TRUE(models.isPending(model, ModelFamily::Desktop)) << "the model queue heard its write";

    // undo of the Apply restores the sidecars and recooks both again
    textures.cancelAll();
    models.cancelAll();
    ASSERT_TRUE(history->undo());
    const YAML::Node restored = SetAssetMetaCmd::read(dir.path() / "assets" / model, "import.modelImporter");
    EXPECT_TRUE(!restored || restored.IsNull()) << "the model had no settings before the Apply";
    EXPECT_TRUE(textures.isPending(texture, TextureFamily::Desktop));
    EXPECT_TRUE(models.isPending(model, ModelFamily::Desktop));

    textures.attach(nullptr);
    models.attach(nullptr);
    closeProject(*project);
}

namespace {

    void metaOnOpenWrite(const fs::path& path, const std::string& text){
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    std::string metaOnOpenRead(const fs::path& path){
        std::ifstream in(path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }

    void metaOnOpenPng(const fs::path& path){
        const unsigned char pixels[4 * 4 * 4] = {200, 40, 40, 255};
        fs::create_directories(path.parent_path());
        ASSERT_TRUE(writePng(path, 4, 4, 4, pixels, 4 * 4));
    }

    // every file of the project but the editor's own folder, by content
    std::map<std::string, std::string> metaOnOpenFiles(const fs::path& root){
        std::map<std::string, std::string> files;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root)){
            const fs::path relative = entry.path().lexically_relative(root);
            if (!entry.is_regular_file() || *relative.begin() == ".jasperengine")
                continue;
            files[relative.generic_string()] = metaOnOpenRead(entry.path());
        }
        return files;
    }

    std::vector<std::string> metaOnOpenChanged(const std::map<std::string, std::string>& before, const std::map<std::string, std::string>& after){
        std::vector<std::string> changed;
        for (const auto& [path, text] : after){
            auto it = before.find(path);
            if (it == before.end() || it->second != text) changed.push_back(path);
        }
        for (const auto& [path, text] : before)
            if (!after.count(path)) changed.push_back(path + " (removed)");
        return changed;
    }

    std::vector<std::string> metaOnOpenLines(uint64_t since){
        std::vector<std::string> lines;
        for (const jasperengine::editor::LogEntry& entry : Out::getLogsSince(since))
            if (entry.message.rfind("Texture import:", 0) == 0) lines.push_back(entry.message);
        return lines;
    }

    // what the editor's loop does once a project is open: the asset scan, then the texture queue's
    // scan of every texture, until its plans, cooks and meta writes are done
    std::unique_ptr<Project> metaOnOpenOpen(const fs::path& dir){
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        if (!project->loadProject(dir, false))
            return nullptr;
        project->getAssetIndex().waitUntilReady();
        TextureCookQueue& queue = TextureCookQueue::get();
        queue.attach(project.get());
        testsupport::SingleBackgroundSlot background;
        project->updateAssetScan();
        queue.update();
        // Each texture can need a plan, a cook and a swap. One receipt per FIFO
        // before the next editor frame collects the completed jobs.
        for (int stages = 3 * queue.getProgress().total + 1; stages > 0 && queue.isBusy(); --stages){
            background.drain();
            background.drain(jobs::GateClass::Heavy);
            project->updateAssetScan();
            queue.update();
        }
        return project;
    }

    void metaOnOpenClose(std::unique_ptr<Project>& project){
        TextureCookQueue::get().attach(nullptr);
        closeProject(*project);
        project.reset();
    }

    YAML::Node metaOnOpenImporter(const std::string& text){
        const YAML::Node root = YAML::Load(text);
        return root["import"] ? root["import"]["textureImporter"] : YAML::Node();
    }

    // (a default YAML::Node is a defined null, true as a condition)
    bool metaOnOpenHasImporter(const std::string& text){
        const YAML::Node importer = metaOnOpenImporter(text);
        return importer.IsDefined() && importer.IsMap();
    }

    const char* const UNITY_META_BODY =
        "TextureImporter:\n"
        "  serializedVersion: 12\n"
        "  mipmaps:\n"
        "    enableMipMap: 0\n"
        "  spriteMode: 1\n"
        "  spritePivot: {x: 0.5, y: 0.5}\n"
        "  userData: \n"
        "  assetBundleName: \n";

    std::string unityMeta(const std::string& guid){
        return "fileFormatVersion: 2\nguid: " + guid + "\n" + UNITY_META_BODY;
    }

    std::string engineMeta(const std::string& guid, const std::string& importer = std::string()){
        return "metaVersion: 1\nguid: " + guid + "\n" + (importer.empty() ? std::string() : "import:\n  textureImporter:\n" + importer);
    }

    const char* const NO_REFERENCES = "    version: 1\n    type: default\n    inferredFrom: no references\n";

}

TEST(TextureMetaOnOpen, OnlyAFirstUseWritesAndAReopenWritesNothing){
    // the Console's store (main() starts it in the editor): what the open says is read from it
    if (!Out::memorySinkId()) Out::startLogging();
    jasperengine::test::TestTempDir dir{"meta-on-open"};
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/textures", dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const fs::path ui = dir.path() / "assets" / "ui";
    const std::map<std::string, std::string> metas = {
        // nothing uses them: their metas stay as they are
        {"unity_unused.png", unityMeta("1a2b3c4d5e6f40718293a4b5c6d7e801")},
        {"engine_unused.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e802")},
        {"provisional_unused.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e803", NO_REFERENCES)},
        // used: their first use is written down once
        {"unity_normal.png", unityMeta("1a2b3c4d5e6f40718293a4b5c6d7e804")},
        {"engine_occlusion.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e805")},
        // stored from no reference, used now: given way to the use, unless the use says the same
        {"provisional_normal.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e806", NO_REFERENCES)},
        {"provisional_colour.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e807", NO_REFERENCES)},
        // the user's (a key an edit added): never touched
        {"authored_normal.png", engineMeta("1a2b3c4d5e6f40718293a4b5c6d7e808", std::string(NO_REFERENCES) + "    maxSize: 256\n")},
    };
    for (const auto& [name, text] : metas){
        metaOnOpenPng(ui / name);
        metaOnOpenWrite(ui / (name + ".meta"), text);
    }
    auto slot = [](const char* key, const char* name){
        return std::string(key) + ": {textureType: 2D, source: path, path: ui/" + name + ", minFilter: linear, magFilter: linear, wrapU: repeat, wrapV: repeat, releaseDataAfterLoad: true}\n";
    };
    metaOnOpenWrite(dir.path() / "materials" / "UiA.material",
                    "name: materials/UiA.material\nbaseColorFactor: [1, 1, 1, 1]\n" + slot("baseColorTexture", "provisional_colour.png") +
                    slot("normalTexture", "unity_normal.png") + slot("occlusionTexture", "engine_occlusion.png"));
    metaOnOpenWrite(dir.path() / "materials" / "UiB.material",
                    "name: materials/UiB.material\nbaseColorFactor: [1, 1, 1, 1]\n" + slot("normalTexture", "provisional_normal.png"));
    metaOnOpenWrite(dir.path() / "materials" / "UiC.material",
                    "name: materials/UiC.material\nbaseColorFactor: [1, 1, 1, 1]\n" + slot("normalTexture", "authored_normal.png"));

    // the first open
    const std::map<std::string, std::string> before = metaOnOpenFiles(dir.path());
    uint64_t since = Out::lastLogId();
    std::unique_ptr<Project> project = metaOnOpenOpen(dir.path());
    ASSERT_TRUE(project);
    ASSERT_FALSE(TextureCookQueue::get().isBusy()) << "the texture cooks settled";
    // nothing uses sky.hdr: its type comes from its extension every session, in memory
    TextureCookInputs sky;
    ASSERT_TRUE(gatherTextureInputs(*project, "textures/sky.hdr", sky));
    EXPECT_FALSE(sky.hasSettings);
    EXPECT_EQ(sky.settings.resolvedType(), TextureImportType::HDR);
    metaOnOpenClose(project);
    const std::map<std::string, std::string> first = metaOnOpenFiles(dir.path());
    EXPECT_FALSE(metaOnOpenHasImporter(first.at("assets/textures/sky.hdr.meta"))) << first.at("assets/textures/sky.hdr.meta");
    for (const char* unused : {"unity_unused.png", "engine_unused.png", "provisional_unused.png", "provisional_colour.png", "authored_normal.png"}){
        const std::string meta = std::string("assets/ui/") + unused + ".meta";
        EXPECT_EQ(first.at(meta), before.at(meta)) << meta << " is byte-identical";
    }
    // a Unity meta gains only the import section: no metaVersion line of the editor's
    const std::string unity = first.at("assets/ui/unity_normal.png.meta");
    EXPECT_EQ(unity.rfind(before.at("assets/ui/unity_normal.png.meta"), 0), 0u) << unity;
    EXPECT_EQ(unity.find("metaVersion"), std::string::npos) << unity;
    EXPECT_EQ(metaOnOpenImporter(unity)["type"].as<std::string>(""), "normal") << unity;
    EXPECT_NE(metaOnOpenImporter(unity)["inferredFrom"].as<std::string>("").find("UiA.material"), std::string::npos) << unity;
    EXPECT_EQ(metaOnOpenImporter(first.at("assets/ui/engine_occlusion.png.meta"))["type"].as<std::string>(""), "single_channel");
    const std::string provisional = first.at("assets/ui/provisional_normal.png.meta");
    EXPECT_EQ(metaOnOpenImporter(provisional)["type"].as<std::string>(""), "normal") << provisional;
    EXPECT_NE(metaOnOpenImporter(provisional)["inferredFrom"].as<std::string>("").find("UiB.material"), std::string::npos) << provisional;
    // the fixture's own textures (no metas): a used one is written down at the first open, an unused one not
    EXPECT_EQ(metaOnOpenImporter(first.at("assets/textures/normal.png.meta"))["type"].as<std::string>(""), "normal");
    EXPECT_FALSE(metaOnOpenHasImporter(first.at("assets/textures/gradient.png.meta"))) << first.at("assets/textures/gradient.png.meta");
    // one Console line, its count the metas whose import settings the open wrote
    int importerWrites = 0;
    for (const auto& [path, text] : first){
        if (path.size() < 5 || path.compare(path.size() - 5, 5, ".meta") != 0) continue;
        auto was = before.find(path);
        if (!metaOnOpenHasImporter(text)) continue;
        const bool had = was != before.end() && metaOnOpenHasImporter(was->second);
        if (!had || YAML::Dump(metaOnOpenImporter(text)) != YAML::Dump(metaOnOpenImporter(was->second))) importerWrites++;
    }
    std::vector<std::string> lines = metaOnOpenLines(since);
    ASSERT_EQ(lines.size(), 1u) << "one line for the open";
    EXPECT_EQ(lines[0].rfind("Texture import: " + std::to_string(importerWrites) + " .meta file(s)", 0), 0u) << lines[0];
    EXPECT_NE(lines[0].find("commit"), std::string::npos) << lines[0];

    // the reopen: no file written, nothing said
    since = Out::lastLogId();
    project = metaOnOpenOpen(dir.path());
    ASSERT_TRUE(project);
    metaOnOpenClose(project);
    const std::map<std::string, std::string> second = metaOnOpenFiles(dir.path());
    EXPECT_EQ(metaOnOpenChanged(first, second), std::vector<std::string>()) << "files the reopen wrote";
    EXPECT_EQ(metaOnOpenLines(since), std::vector<std::string>());

    // an explicit edit: only its asset's meta changes, by its import section
    project = metaOnOpenOpen(dir.path());
    ASSERT_TRUE(project);
    SetAssetMetaCmd edit(project.get(), "assets/ui/unity_unused.png", TextureImportSettings::metaKey, YAML::Load("{version: 1, maxSize: 256}"));
    ASSERT_TRUE(edit.execute());
    metaOnOpenClose(project);
    const std::map<std::string, std::string> third = metaOnOpenFiles(dir.path());
    EXPECT_EQ(metaOnOpenChanged(second, third), std::vector<std::string>{"assets/ui/unity_unused.png.meta"});
    const std::string edited = third.at("assets/ui/unity_unused.png.meta");
    EXPECT_EQ(edited.rfind(second.at("assets/ui/unity_unused.png.meta"), 0), 0u) << edited;
    EXPECT_EQ(edited.find("metaVersion"), std::string::npos) << edited;
    EXPECT_EQ(metaOnOpenImporter(edited)["maxSize"].as<int>(0), 256) << edited;
}

// #1127: a sprite's own image infers sprite; the other textures its material's shader samples
// infer what their @texture lines say (a library shader's too), so they keep their mips. A meta an
// earlier rule wrote (the Dou port's gold, sprite) is inferred again once, said file by file; one
// the user edited, one whose reference is gone, and one whose reason still holds stay as they are.
TEST(TextureMetaOnOpen, SpriteShaderTexturesInferByTheirManifest){
    if (!Out::memorySinkId()) Out::startLogging();
    jasperengine::test::TestTempDir dir{"meta-sprite-shader"};
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/textures", dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    metaOnOpenWrite(dir.path() / "project.yaml", metaOnOpenRead(dir.path() / "project.yaml") + "  - filepath: Sprites.scene\n");
    metaOnOpenWrite(dir.path() / "assets" / "shaders" / "fx.vert", "// a fork of the sprite shader\n");
    metaOnOpenWrite(dir.path() / "assets" / "shaders" / "fx.frag",
                    "// @texture u_douGoldTexture white \"Gold\"\n"
                    "// @texture u_douNoiseTexture noise \"Noise\" linear\n");
    const std::string field = "MeshComponent.submeshes[0].material.";
    auto sprite = [](const std::string& where){ return "    version: 1\n    type: sprite\n    inferredFrom: \"sprite: " + where + "\"\n"; };
    const fs::path ui = dir.path() / "assets" / "ui";
    const std::map<std::string, std::string> metas = {
        // what nightly-20261213 wrote: inferred again
        {"gold.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e801", sprite(field + "shaderTextures.u_douGoldTexture of Sprites.scene"))},
        {"noise.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e802",
                                 "    version: 1\n    type: default\n    inferredFrom: \"colour: " + field + "shaderTextures.u_douNoiseTexture of Sprites.scene\"\n")},
        // the user's (a key an edit added): kept
        {"edited.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e803",
                                  sprite(field + "shaderTextures.u_douGoldTexture of Sprites.scene") + "    maxSize: 256\n")},
        // its reason's reference is gone (another scene's): kept
        {"gone.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e804", sprite(field + "baseColorTexture of Old.scene"))},
        // the image a sprite draws: its reason holds, kept
        {"sheet.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e805", sprite(field + "baseColorTexture of Sprites.scene"))},
        // first uses
        {"ramp.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e806")},
        {"glow.png", engineMeta("2a2b3c4d5e6f40718293a4b5c6d7e807")},
    };
    for (const auto& [name, text] : metas){
        metaOnOpenPng(ui / name);
        metaOnOpenWrite(ui / (name + ".meta"), text);
    }
    auto texture = [](const std::string& name){
        return "{textureType: 2D, source: path, path: ui/" + name + ", minFilter: linear, magFilter: linear, wrapU: repeat, wrapV: repeat, releaseDataAfterLoad: true}";
    };
    auto entity = [&](int id, const std::string& material, bool isSprite){
        return "  - type: Entity\n    entity: " + std::to_string(id) + "\n    name: E" + std::to_string(id) + "\n    components:\n"
               "      transform:\n        position: [0, 0, 0]\n        rotation: [1, 0, 0, 0]\n        scale: [1, 1, 1]\n"
               "      mesh:\n        submeshes:\n          - material:\n" + material +
               (isSprite ? std::string("      sprite:\n        width: 16\n        height: 16\n") : std::string());
    };
    metaOnOpenWrite(dir.path() / "Sprites.scene",
                    "id: 2\nname: Sprites\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\nentities:\n" +
                    entity(1001, "              baseColorTexture: " + texture("sheet.png") + "\n"
                                 "              shader: assets/shaders/fx\n"
                                 "              shaderTextures:\n"
                                 "                u_douGoldTexture: " + texture("gold.png") + "\n"
                                 "                u_douNoiseTexture: " + texture("noise.png") + "\n", true) +
                    entity(1002, "              baseColorTexture: " + texture("sheet.png") + "\n"
                                 "              shader: assets/shaders/fx\n"
                                 "              shaderTextures:\n"
                                 "                u_douGoldTexture: " + texture("edited.png") + "\n", true) +
                    // a Pixel FX ramp on the library sprite shader (S48 R9): exact texels, a sprite
                    entity(1003, "              baseColorTexture: " + texture("sheet.png") + "\n"
                                 "              shader: library:sprite#DISSOLVE\n"
                                 "              shaderTextures:\n"
                                 "                u_fxRampTexture: " + texture("ramp.png") + "\n"
                                 "                u_overlayTexture: " + texture("glow.png") + "\n", true) +
                    entity(1004, "              baseColorTexture: " + texture("gone.png") + "\n", false));

    const std::map<std::string, std::string> before = metaOnOpenFiles(dir.path());
    // the shader is a .vert/.frag pair: its manifest is read by the reference, never asked of a lone
    // .vert (nightly-20261215 logged "has no manifest" for each pair, from the inference's worker)
    const uint64_t logBefore = jasperengine::Log::getLastId();
    uint64_t since = Out::lastLogId();
    std::unique_ptr<Project> project = metaOnOpenOpen(dir.path());
    ASSERT_TRUE(project);
    ASSERT_FALSE(TextureCookQueue::get().isBusy()) << "the texture cooks settled";
    metaOnOpenClose(project);
    const std::map<std::string, std::string> first = metaOnOpenFiles(dir.path());
    auto importer = [&](const char* name){ return metaOnOpenImporter(first.at(std::string("assets/ui/") + name + ".meta")); };

    const YAML::Node gold = importer("gold.png");
    EXPECT_EQ(gold["type"].as<std::string>(""), "default") << YAML::Dump(gold);
    EXPECT_NE(gold["inferredFrom"].as<std::string>("").find("u_douGoldTexture"), std::string::npos) << YAML::Dump(gold);
    // its cook keeps its mips
    TextureImportSettings goldSettings;
    ASSERT_TRUE(TextureImportSettings::parse(gold, goldSettings));
    EXPECT_TRUE(goldSettings.resolve(TextureFamily::Desktop, TextureProjectSettings()).mipmaps) << YAML::Dump(gold);
    const YAML::Node noise = importer("noise.png");
    EXPECT_EQ(noise["type"].as<std::string>(""), "default") << YAML::Dump(noise);
    EXPECT_FALSE(noise["srgb"].as<bool>(true)) << "@texture ... linear: " << YAML::Dump(noise);
    EXPECT_EQ(importer("ramp.png")["type"].as<std::string>(""), "sprite") << YAML::Dump(importer("ramp.png"));
    EXPECT_EQ(importer("glow.png")["type"].as<std::string>(""), "default") << YAML::Dump(importer("glow.png"));
    for (const char* kept : {"edited.png", "gone.png", "sheet.png"}){
        const std::string meta = std::string("assets/ui/") + kept + ".meta";
        EXPECT_EQ(first.at(meta), before.at(meta)) << meta << " is byte-identical";
    }
    // said once, file by file, old type -> new type
    bool said = false;
    for (const std::string& line : metaOnOpenLines(since)){
        if (line.find("inferred again") == std::string::npos) continue;
        said = true;
        EXPECT_NE(line.find("assets/ui/gold.png: sprite -> default"), std::string::npos) << line;
        EXPECT_NE(line.find("assets/ui/noise.png: default -> default (linear)"), std::string::npos) << line;
        EXPECT_EQ(line.find("edited.png"), std::string::npos) << line;
    }
    EXPECT_TRUE(said) << "a Console line names the metas inferred again";

    // the reopen: nothing written, nothing said
    since = Out::lastLogId();
    project = metaOnOpenOpen(dir.path());
    ASSERT_TRUE(project);
    metaOnOpenClose(project);
    EXPECT_EQ(metaOnOpenChanged(first, metaOnOpenFiles(dir.path())), std::vector<std::string>()) << "files the reopen wrote";
    EXPECT_EQ(metaOnOpenLines(since), std::vector<std::string>());
    // both opens: no shader asked for a manifest it has not
    for (const jasperengine::LogEntry& entry : jasperengine::Log::getEntries(0, jasperengine::logLevelBit(jasperengine::LogLevel::Error), logBefore)){
        EXPECT_EQ(entry.message.find("has no manifest to read"), std::string::npos) << entry.message;
    }
}

}  // namespace SetAssetMetaCmdTest_cpp
