// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// HotReloadService::apply on a headless project (S05 AC10), fed change sets directly (no
// watcher): a texture that fails to decode keeps the old one and is tried once more; a shader
// include reaches only the forks that include it; an open scene changed on disk gets its bar
// and is left as it is; the file kinds the funnel dispatches on.

#include "support/EditorTestSupport.h"
#include "support/JobsTestUtil.h"
#include "support/ManualClock.h"
#include "support/ModelFixtures.h"
#include "support/SystemTestAccess.h"
#include "TempDir.h"

#include "Project.h"
#include "Scene.h"
#include "animation/ClipBinding.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/ModelLoadCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "dialogue/DialogueKind.h"
#include "dialogue/DialogueProgram.h"
#include "dialogue/DialogueRunner.h"
#include "dialogue/DialogueVariables.h"
#include "graph/Graph.h"
#include "graph/GraphDocument.h"
#include "graph/GraphRegistry.h"
#include "io/watch/FileWatchService.h"
#include "object/Model.h"
#include "pool/TextureDataPool.h"
#include "procmat/ProceduralMaterialKind.h"
#include "project/ProjectFileList.h"
#include "mcp/McpValues.h"
#include "render/PostProcessingProfile.h"
#include "reload/HotReloadService.h"
#include "reload/handlers/ReloadHandlers.h"
#include "subsystem/MeshSystem.h"
#include "texture/Texture.h"
#include "Log.h"
#include "util/AssetDatabase.h"
#include "util/FbxImporter.h"
#include "util/PngWriter.h"
#include "vfx/VfxCodec.h"
#include "vfx/VisualEffectDocument.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace jasperengine::editor {

    // the queue of the scenes' model reloads, which the editor's frames run (Project::refreshFbxImports)
    struct ModelReloadTestAccess {
        static void queue(Project& project, const std::filesystem::path& fbx) { project.queueModelReload(fbx); }
        static std::filesystem::path apply(Project& project) { return project.applyModelReloads(true); }
        static void finishPendingAssetScan(Project& project) {
            // A second watcher batch can arrive while the first walk is running.
            if (!project.assetScan.isValid()) project.updateAssetScan();
            while (project.assetScan.isValid()) {
                project.assetScan.wait();
                project.updateAssetScan();
                if (project.assetScanRequested) project.updateAssetScan();
            }
        }
    };

}

namespace HotReloadServiceTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::test;

namespace fs = std::filesystem;

namespace {

    void hotReloadServiceWriteText(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    void writeSolidPng(const fs::path& path, unsigned char r, unsigned char g, unsigned char b) {
        std::vector<unsigned char> pixels;
        for (int i = 0; i < 4 * 4; i++) pixels.insert(pixels.end(), {r, g, b, 255});
        ASSERT_TRUE(writePng(path, 4, 4, 4, pixels.data(), 4 * 4));
    }

    class HotReloadServiceTests : public ::testing::Test {
    protected:
        TempDir dir;
        Project project;
        HotReloadService& service = HotReloadService::get();

        void SetUp() override {
            editor::test::ensureEngine();
            dir.write("HotReload/project.yaml", "name: HotReload\nassetsDir: assets\nluaDir: scripts\n");
            fs::create_directories(dir.path() / "HotReload" / "assets");
            ASSERT_TRUE(project.loadProject(dir.path() / "HotReload", false));
            // (a project resets the engine's settings: textures load on this thread from here)
            Engine::setAsyncLoading(false);
            service.attach(project);
        }
        void TearDown() override {
            service.detach();
            // closes the project's scenes as a project switch does
            project.releaseScenes();
        }
        void finishGraphScan() {
            FileWatchService::get().pump(50.0);
            if (ProjectFileList* list = project.getProjectFileList(); list && list->priming())
                (void)list->files(false);
            testsupport::SingleBackgroundSlot background;
            service.update();
            project.updateAssetScan();
            background.drain();
            service.update();
            EXPECT_FALSE(service.graphScanRunning());
        }
        void drain() {
            testsupport::SingleBackgroundSlot{}.drain();
            service.update();
        }
        void settle() {
            jasperengine::test::ManualClock clock;
            // Each update can spend its whole texel allowance on one decode.
            const auto pending = service.reloadingCount();
            for (size_t i = 0; i <= pending && !service.idle(); ++i) {
                drain();
                if (service.idle()) return;
                clock.elapsed += std::chrono::milliseconds(500);
                service.update();
            }
            EXPECT_TRUE(service.idle());
        }
    };

}

TEST_F(HotReloadServiceTests, TextureFailureKeepsTheOldOneAndRetriesOnce) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "tex.png";
    writeSolidPng(file, 255, 0, 0);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());
    const std::string id = texture.getId();
    const uint32_t generation = TextureDataPool::generation(id);

    // a file that is not an image any more
    hotReloadServiceWriteText(file, "not a png");
    jasperengine::test::ManualClock clock;
    ApplyResult result = service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    ASSERT_EQ(result.pending.size(), 1u);
    drain();
    clock.elapsed = std::chrono::milliseconds(499);
    service.update();
    drain();
    HotReloadService::Record record;
    EXPECT_FALSE(service.lastRecordOf("assets/hr/tex.png", record)) << "the retry ran early";
    clock.elapsed += std::chrono::milliseconds(1);
    service.update();
    drain();
    ASSERT_TRUE(service.lastRecordOf("assets/hr/tex.png", record));
    EXPECT_FALSE(record.ok);
    EXPECT_EQ(record.attempts, 2) << "a failure is tried once more";
    EXPECT_EQ(TextureDataPool::generation(id), generation) << "the old pixels stay";
    EXPECT_EQ(static_cast<unsigned char*>(texture.getData().getData())[0], 255);
    bool problem = false;
    for (const Json& item : service.takeLateProblems()) problem = problem || item.value("path", std::string()) == "assets/hr/tex.png";
    EXPECT_TRUE(problem) << "a problem names the file";

    // and a good file after it reloads (generation up, every copy sees it)
    writeSolidPng(file, 0, 255, 0);
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    ASSERT_TRUE(service.lastRecordOf("assets/hr/tex.png", record));
    EXPECT_TRUE(record.ok);
    EXPECT_EQ(TextureDataPool::generation(id), generation + 1);
    ASSERT_TRUE(texture.load());
    EXPECT_EQ(static_cast<unsigned char*>(texture.getData().getData())[1], 255);
}

namespace {

    // a solid 4x4 PNG's bytes
    std::string hotReloadPngBytes(const fs::path& scratch, unsigned char r, unsigned char g, unsigned char b) {
        const fs::path made = scratch / "made.png";
        writeSolidPng(made, r, g, b);
        std::ifstream in(made, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // `parts` of `of` of them written to `path` (a copy still going on)
    void hotReloadWritePart(const fs::path& path, const std::string& bytes, size_t parts, size_t of) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size() * parts / of));
    }

}

// #1060: a texture read while another program was still writing it (an scp into assets/) failed
// its reload and its retry. The file is not broken: the reload says it changed while it was read,
// at info, with no problem for the next MCP call, and the watcher's report of the finished file
// reloads it.
TEST_F(HotReloadServiceTests, AReloadOfAFileStillBeingWrittenSaysSoAndIsNoProblem) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "copying.png";
    writeSolidPng(file, 255, 0, 0);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());
    const std::string id = texture.getId();
    const uint32_t generation = TextureDataPool::generation(id);
    const std::string green = hotReloadPngBytes(dir.path(), 0, 255, 0);
    service.takeLateProblems();

    hotReloadWritePart(file, green, 1, 3);
    ApplyResult result = service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    ASSERT_EQ(result.pending.size(), 1u);
    // more of it lands before the retry, which fails on it too
    hotReloadWritePart(file, green, 2, 3);
    settle();
    HotReloadService::Record record;
    ASSERT_TRUE(service.lastRecordOf("assets/hr/copying.png", record));
    EXPECT_FALSE(record.ok);
    EXPECT_EQ(record.attempts, 2);
    EXPECT_NE(record.error.find("changed while it was read"), std::string::npos) << record.error;
    EXPECT_EQ(record.error.find("orrupt"), std::string::npos) << record.error;
    for (const Json& item : service.takeLateProblems()) {
        EXPECT_NE(item.value("path", std::string()), "assets/hr/copying.png") << "not a problem: " << item.dump();
    }
    EXPECT_EQ(TextureDataPool::generation(id), generation) << "the old pixels stay";

    // the copy ends: the watcher's report of it reloads the texture
    hotReloadWritePart(file, green, 3, 3);
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    ASSERT_TRUE(service.lastRecordOf("assets/hr/copying.png", record));
    EXPECT_TRUE(record.ok) << record.error;
    EXPECT_EQ(TextureDataPool::generation(id), generation + 1);
}

// #1060's path through the real watcher: an MCP call's barrier delivers a texture whose copy is
// half done (its reload fails), and the end of the copy is delivered as a change of its own that
// loads it. Nothing retries on a timer for that: the second change does it. (It passed before
// #1060's fix too: it pins the recovery the fix relies on.)
TEST_F(HotReloadServiceTests, ATextureWrittenInTwoHalvesLoadsWhenTheSecondHalfLands) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "halves.png";
    writeSolidPng(file, 255, 0, 0);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());
    const std::string id = texture.getId();
    const uint32_t generation = TextureDataPool::generation(id);
    const std::string green = hotReloadPngBytes(dir.path(), 0, 255, 0);

    service.startWatching(project);
    ASSERT_TRUE(FileWatchService::get().isAttached());
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    const uint64_t serial = service.lastSerial();

    hotReloadWritePart(file, green, 1, 2);
    // what an MCP call does while the copy runs: the barrier delivers the half at once
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    HotReloadService::Record record;
    settle();
    const bool failed = service.lastRecordOf("assets/hr/halves.png", record) && record.serial > serial && !record.ok;

    {
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out.write(green.data() + green.size() / 2, static_cast<std::streamsize>(green.size() - green.size() / 2));
    }
    // Deliver the second write through the same watcher, then adopt its decode.
    EXPECT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    settle();
    const bool loaded = TextureDataPool::generation(id) == generation + 1;
    service.stopWatching();
    EXPECT_TRUE(failed) << "the half was read and its reload failed";
    ASSERT_TRUE(loaded) << "the second half's change reloaded it";
    ASSERT_TRUE(texture.load());
    EXPECT_EQ(static_cast<unsigned char*>(texture.getData().getData())[1], 255);
}

namespace {

    // the journal change `sequence` of `file` (what the watcher delivers and McpAutoSync passes on)
    ChangeSet journalChange(const fs::path& file, uint64_t sequence) {
        ChangeSet set = ChangeSet::fromPaths({file});
        set.changes[0].sequence = sequence;
        return set;
    }

    void setMtime(const fs::path& file, fs::file_time_type time) {
        std::error_code ec;
        fs::last_write_time(file, time, ec);
        ASSERT_FALSE(ec) << ec.message();
    }

    unsigned char firstTexel(Texture& texture) {
        return static_cast<unsigned char*>(texture.getData().getData())[0];
    }

}

TEST_F(HotReloadServiceTests, AppliedOnceThenCurrent) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "once.png";
    writeSolidPng(file, 10, 20, 30);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());
    writeSolidPng(file, 40, 50, 60);
    const uint64_t before = service.reloadCount();
    service.apply(journalChange(file, 7), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 1);
    // the same journal change again (an MCP call's pick-up of what the watcher reloaded, just
    // after the save): reported, not redone
    ApplyResult again = service.apply(journalChange(file, 7), ApplyOptions());
    EXPECT_TRUE(again.pending.empty());
    ASSERT_EQ(again.reloaded.size(), 1u);
    EXPECT_EQ(again.reloaded[0]["path"], "assets/hr/once.png");
    settle();
    EXPECT_EQ(service.reloadCount(), before + 1);
}

TEST_F(HotReloadServiceTests, SettledStampSaysCurrent) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "settled.png";
    writeSolidPng(file, 10, 20, 30);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());
    writeSolidPng(file, 40, 50, 60);
    setMtime(file, fs::file_time_type::clock::now() - std::chrono::seconds(10));
    const uint64_t before = service.reloadCount();
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 1);
    // the file as reloaded, stamped long after its write: a path with no journal change is current
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 1);
}

// Two saves in one timestamp tick keep the mtime and the size: a stamp taken that close to the
// write does not say the second one is the first; the bytes do
TEST_F(HotReloadServiceTests, RacyStampComparesTheBytes) {
    const fs::path file = project.getProjectPath() / "assets" / "hr" / "racy.png";
    writeSolidPng(file, 10, 20, 30);
    Texture texture(file.string());
    ASSERT_TRUE(texture.load());

    // one tick for every save, ahead of the clock: racy however slowly the test runs (sanitizers)
    const fs::file_time_type tick = fs::file_time_type::clock::now() + std::chrono::hours(1);
    writeSolidPng(file, 40, 50, 60);
    setMtime(file, tick);
    service.apply(journalChange(file, 11), ApplyOptions());
    settle();
    ASSERT_TRUE(texture.load());
    EXPECT_EQ(firstTexel(texture), 40);

    // the next save, same size, same tick, read later through a path (no journal change) and
    // through the watcher's next journal change
    const uintmax_t size = fs::file_size(file);
    writeSolidPng(file, 70, 80, 90);
    setMtime(file, tick);
    ASSERT_EQ(fs::file_size(file), size) << "the same stat (time and size) as the save reloaded";
    const uint64_t before = service.reloadCount();
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 1) << "a racy stamp with other bytes is not current";
    ASSERT_TRUE(texture.load());
    EXPECT_EQ(firstTexel(texture), 70);

    writeSolidPng(file, 100, 110, 120);
    setMtime(file, tick);
    ASSERT_EQ(fs::file_size(file), size);
    service.apply(journalChange(file, 12), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 2) << "a new journal change of a racy stamp reloads";
    ASSERT_TRUE(texture.load());
    EXPECT_EQ(firstTexel(texture), 100);

    // the same bytes again (the watcher's change for the save a path reload already read): current
    service.apply(journalChange(file, 13), ApplyOptions());
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 2) << "a racy stamp with the same bytes is current";

    // the editor's own write is the one it reloaded (it knows what it wrote)
    ChangeSet own = ChangeSet::fromPaths({file});
    own.changes[0].origin = ChangeOrigin::Editor;
    service.apply(own, ApplyOptions());
    settle();
    EXPECT_EQ(service.reloadCount(), before + 2);
}

TEST_F(HotReloadServiceTests, ShaderIncludeReachesOnlyItsForks) {
    const fs::path root = project.getProjectPath();
    hotReloadServiceWriteText(root / "shaders" / "lib" / "common.glsl", "float common() { return 1.0; }\n");
    hotReloadServiceWriteText(root / "shaders" / "a.vert", "#version 450\nvoid main() {}\n");
    hotReloadServiceWriteText(root / "shaders" / "a.frag", "#version 450\n#include \"lib/common.glsl\"\nvoid main() {}\n");
    hotReloadServiceWriteText(root / "shaders" / "b.vert", "#version 450\nvoid main() {}\n");
    hotReloadServiceWriteText(root / "shaders" / "b.frag", "#version 450\nvoid main() {}\n");
    const std::set<std::string> changed = {"shaders/lib/common.glsl"};
    EXPECT_TRUE(reload::shaderSourcesReach(&project, "shaders/a", 0, changed)) << "a includes it";
    EXPECT_FALSE(reload::shaderSourcesReach(&project, "shaders/b", 0, changed)) << "b does not";
    EXPECT_TRUE(reload::shaderSourcesReach(&project, "shaders/b", 0, {"shaders/b.frag"})) << "its own entry point";
}

TEST_F(HotReloadServiceTests, OpenSceneChangedOnDiskShowsTheBarAndStays) {
    SceneProject* scene = nullptr;
    for (SceneProject& candidate : project.getScenes()) {
        if (candidate.scene && !candidate.filepath.empty()) scene = &candidate;
    }
    if (!scene) {
        // a new project's scene is saved on its first save
        ASSERT_TRUE(project.saveSceneNow(project.getSelectedSceneId(), "scenes/Main.scene"));
        scene = project.getSelectedScene();
    }
    ASSERT_NE(scene, nullptr);
    const size_t entities = scene->entities.size();
    const fs::path file = project.getProjectPath() / scene->filepath;
    // another program appends to it
    {
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out << "\n# edited outside\n";
    }
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    EXPECT_TRUE(service.hasExternalChange(scene->id)) << "the Scene view shows Reload / Keep Mine";
    EXPECT_EQ(scene->entities.size(), entities) << "never reloaded on its own";
    service.keepMine(scene->id);
    EXPECT_FALSE(service.hasExternalChange(scene->id));
}

TEST_F(HotReloadServiceTests, EditorWritesFanOutButDoNotTouchScenes) {
    SceneProject* scene = project.getSelectedScene();
    ASSERT_NE(scene, nullptr);
    if (scene->filepath.empty()) {
        ASSERT_TRUE(project.saveSceneNow(scene->id, "scenes/Main.scene"));
    }
    FileChange change;
    change.kind = FileChangeKind::Modified;
    change.path = project.getProjectPath() / project.getScene(scene->id)->filepath;
    change.origin = ChangeOrigin::Editor;
    ChangeSet set;
    set.changes.push_back(change);
    service.apply(set, ApplyOptions());
    EXPECT_FALSE(service.hasExternalChange(scene->id)) << "the editor's own save is no external change";
}

// S90 review I4: the editor's own writes of a graph file (an agent's write_file, a delete in the Project
// window) reach its open document, which then never writes a deleted file back
TEST_F(HotReloadServiceTests, EditorWritesAndDeletesReachAnOpenGraph) {
    graph::GraphKindDesc kind;
    kind.id = "reload_test";
    kind.fileExtension = ".rtgraph";
    graph::NodeTypeDesc box;
    box.id = "box";
    kind.nodeTypes = {box};
    graph::GraphRegistry::get().registerKind(kind);
    const fs::path file = project.getProjectPath() / "assets" / "flow.rtgraph";
    auto graphText = [](const std::string& nodes) {
        return R"({"formatVersion": 1, "kind": "reload_test", "kindVersion": 1, "nextId": 9, "nodes": [)" + nodes + R"(], "edges": []})";
    };
    hotReloadServiceWriteText(file, graphText(R"({"id": "n1", "type": "box", "position": [0, 0]})"));
    std::string error;
    std::shared_ptr<GraphDocument> document = GraphDocument::open(&project, file.string(), &error);
    ASSERT_TRUE(document) << error;

    auto apply = [&](FileChangeKind changeKind) {
        FileChange change;
        change.kind = changeKind;
        change.path = file;
        change.origin = ChangeOrigin::Editor;
        ChangeSet set;
        set.changes.push_back(change);
        service.apply(set, ApplyOptions());
    };
    hotReloadServiceWriteText(file, graphText(R"({"id": "n1", "type": "box", "position": [0, 0]}, {"id": "n2", "type": "box", "position": [9, 9]})"));
    apply(FileChangeKind::Modified);
    EXPECT_EQ(document->graph().nodes.size(), 2u) << "write_file's content reached the document";

    fs::remove(file);
    apply(FileChangeKind::Removed);
    EXPECT_FALSE(document->editable()) << "a deleted file's document is read-only";
    EXPECT_FALSE(document->apply({{"moveNodes", {{"positions", {{"n1", {5, 5}}}}}}}, "", &error));
    EXPECT_FALSE(fs::exists(file)) << "never written back";
    GraphDocument::closeAll();
    graph::GraphRegistry::get().unregisterKind("reload_test");
}

// VFX AC43: another program's write of a .vfx reloads its open document; the document's listeners
// and the observers (previews, live instances) hear it as a change on disk
TEST_F(HotReloadServiceTests, VisualEffectChangeReloadsItsOpenDocument) {
    std::string error;
    std::shared_ptr<vfxedit::VisualEffectDocument> document =
        vfxedit::VisualEffectDocuments::create(&project, "assets/fx/blast.vfx", nullptr, "", &error);
    ASSERT_TRUE(document) << error;
    vfxedit::VfxChangeOrigin heard = vfxedit::VfxChangeOrigin::Person;
    const int listener = document->addListener([&](vfxedit::VfxChangeOrigin origin) { heard = origin; });
    int observed = 0;
    const int observer = vfxedit::VisualEffectDocuments::addObserver([&](const fs::path&, vfxedit::VfxChangeOrigin) { observed++; });

    vfx::VfxDocument changed = document->doc();
    changed.duration = 0.75f;
    hotReloadServiceWriteText(document->absolutePath(), vfx::VfxCodec::write(changed));
    service.apply(ChangeSet::fromPaths({document->absolutePath()}), ApplyOptions());
    settle();
    EXPECT_EQ(document->doc().duration, 0.75f) << "the open document took the file";
    EXPECT_EQ(heard, vfxedit::VfxChangeOrigin::Disk);
    EXPECT_EQ(observed, 1);
    HotReloadService::Record record;
    ASSERT_TRUE(service.lastRecordOf("assets/fx/blast.vfx", record));
    EXPECT_EQ(record.kind, "vfx");
    EXPECT_TRUE(record.ok);

    vfxedit::VisualEffectDocuments::removeObserver(observer);
    document->removeListener(listener);
    vfxedit::VisualEffectDocuments::closeAll();
}

// scene-rendering-controls R10: another program's write of a .postprofile reaches the volumes
// using it on their next resolve (the library reads the file again); one nothing read yet is left
// for its first use
namespace {
    // the editor's Platform answers the project's assets folder for assets-relative paths: the same
    // here, for the profile library's reads (restored at the end of the test)
    class HotReloadPostAssetsSystem : public System {
    public:
        std::string assets;
        std::string getAssetPath() override { return assets; }
        int getScreenWidth() override { return 1280; }
        int getScreenHeight() override { return 720; }
    };
    struct HotReloadPostSystemScope {
        HotReloadPostAssetsSystem system;
        System* previous = nullptr;
        explicit HotReloadPostSystemScope(const std::string& assets) { system.assets = assets; previous = SystemTestAccess::swap(&system); }
        ~HotReloadPostSystemScope() { SystemTestAccess::swap(previous); }
    };
}

TEST_F(HotReloadServiceTests, PostProfileChangeReachesItsVolumes) {
    HotReloadPostSystemScope assetsSystem(project.getAssetsPath().string());
    const fs::path file = project.getAssetsPath() / "PostProcessingProfiles" / "hot.postprofile";
    // the key the volumes' references and the reload handler use
    const std::string key = project.normalizeToAssetsRelative(file).generic_string();
    PostProcessingSettings values;
    values.exposure = -1.0f;
    hotReloadServiceWriteText(file, PostProcessingProfileIO::write(PostProcessingProfileData::fromSettings(values, "hot")));
    std::shared_ptr<const PostProcessingProfileData> before = PostProcessingProfileLibrary::get(key);
    ASSERT_TRUE(before) << "the volumes read it";
    EXPECT_FLOAT_EQ(before->values.exposure, -1.0f);
    const uint32_t version = PostProcessingProfileLibrary::version(key);

    values.exposure = -3.0f;
    hotReloadServiceWriteText(file, PostProcessingProfileIO::write(PostProcessingProfileData::fromSettings(values, "hot")));
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    settle();
    EXPECT_NE(PostProcessingProfileLibrary::version(key), version);
    std::shared_ptr<const PostProcessingProfileData> after = PostProcessingProfileLibrary::get(key);
    ASSERT_TRUE(after);
    EXPECT_FLOAT_EQ(after->values.exposure, -3.0f) << "the next resolve reads the new file";
    HotReloadService::Record record;
    ASSERT_TRUE(service.lastRecordOf(reload::rel(project, file), record));
    EXPECT_EQ(record.kind, "postprofile");
    EXPECT_TRUE(record.ok);
    PostProcessingProfileLibrary::clear();
}

TEST(ModelReloadTests, HierarchyMismatchIsReportedNotRebuilt) {
    editor::test::ensureEngine();
    TempDir dir;
    const fs::path file = dir.path() / "model.gltf";
    auto gltf = [](const std::string& nodes, const std::string& roots) {
        return "{\"asset\": {\"version\": \"2.0\"}, \"scene\": 0, \"scenes\": [{\"nodes\": [" + roots + "]}], \"nodes\": [" + nodes + "]}";
    };
    hotReloadServiceWriteText(file, gltf("{\"name\": \"Root\", \"children\": [1]}, {\"name\": \"Arm\"}", "0"));
    std::shared_ptr<MeshSystem::ModelReload> first = MeshSystem::parseModelForReload(file.string());
    MeshSystem::adoptModelReload(first);   // what the scene loaded

    // the same nodes with other contents: rebuilt in place
    hotReloadServiceWriteText(file, gltf("{\"name\": \"Root\", \"children\": [1], \"translation\": [1, 0, 0]}, {\"name\": \"Arm\"}", "0"));
    std::string why;
    EXPECT_TRUE(MeshSystem::modelHierarchyMatches(*MeshSystem::parseModelForReload(file.string()), why)) << why;

    // a node more: no rebuild, a reason that names it
    hotReloadServiceWriteText(file, gltf("{\"name\": \"Root\", \"children\": [1, 2]}, {\"name\": \"Arm\"}, {\"name\": \"Leg\"}", "0"));
    EXPECT_FALSE(MeshSystem::modelHierarchyMatches(*MeshSystem::parseModelForReload(file.string()), why));
    EXPECT_NE(why.find("nodes"), std::string::npos) << why;

    // a broken file throws with the parser's message (the reload keeps the old one)
    hotReloadServiceWriteText(file, "{ not json");
    EXPECT_THROW(MeshSystem::parseModelForReload(file.string()), std::runtime_error);
}

namespace {

    // Root > Arm (a triangle), and Leg (a triangle) under Root when `leg`; Root marked as the
    // model's own GameObject (Collapse Single Root, spec S94 F51) when `collapsed`
    void writeArmModel(const fs::path& file, bool leg, bool collapsed) {
        editor::test::GltfBuild build;
        nlohmann::ordered_json primitive = {{"attributes", {{"POSITION", build.addFloats({0, 0, 0, 1, 0, 0, 0, 1, 0}, 3, 34962, true)}}},
                                            {"indices", build.addIndices({0, 1, 2}, 5123)}};
        build.json["meshes"].push_back({{"name", "Tri"}, {"primitives", {primitive}}});
        nlohmann::ordered_json root = {{"name", "Root"}, {"translation", {0.0, 0.9, 0.0}}, {"children", leg ? nlohmann::ordered_json::array({1, 2}) : nlohmann::ordered_json::array({1})}};
        build.json["nodes"] = nlohmann::ordered_json::array({root, {{"name", "Arm"}, {"mesh", 0}}});
        if (leg) build.json["nodes"].push_back({{"name", "Leg"}, {"mesh", 0}});
        nlohmann::ordered_json scene = {{"nodes", {0}}};
        if (collapsed) scene["extras"] = {{"jasperengineModelRoot", true}};
        build.json["scenes"] = nlohmann::ordered_json::array({scene});
        build.json["scene"] = 0;
        const std::vector<uint8_t> bytes = build.glb();
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    Entity hotReloadNamed(Scene& scene, Entity root, const std::string& name) {
        for (Entity child : anim::getChildren(&scene, root)) {
            if (scene.getEntityName(child) == name) return child;
            const Entity below = hotReloadNamed(scene, child, name);
            if (below != NULL_ENTITY) return below;
        }
        return NULL_ENTITY;
    }

    // a GameObject the user hangs on a model node
    Entity hangHat(Scene& scene, Entity node) {
        const Entity hat = scene.createUserEntity();
        scene.addComponent<Transform>(hat);
        scene.setEntityName(hat, "Hat");
        scene.addEntityChild(node, hat, false);
        return hat;
    }

}

TEST(ModelReloadTests, ANodeAddedKeepsWhatTheUserHungOnTheOthers) {
    // main's rule: a reload pairs the GameObjects by name, so the user's additions stay
    editor::test::ensureEngine();
    TempDir dir;
    const fs::path file = dir.path() / "arm.glb";
    writeArmModel(file, false, false);
    Scene scene;
    Model model(&scene);
    model.setPreserveHierarchy(true);
    std::shared_ptr<MeshSystem> meshes = scene.getSystem<MeshSystem>();
    ASSERT_TRUE(meshes->loadGLTF(model.getEntity(), file.string()));
    const Entity arm = hotReloadNamed(scene, model.getEntity(), "Arm");
    ASSERT_NE(arm, NULL_ENTITY);
    const Entity hat = hangHat(scene, arm);

    writeArmModel(file, true, false);
    MeshSystem::adoptModelReload(MeshSystem::parseModelForReload(file.string()));
    EXPECT_TRUE(meshes->reloadModelFile(file.string()));
    meshes->createOrUpdateModel(model.getEntity(), scene.getComponent<ModelComponent>(model.getEntity()),
                                scene.getComponent<MeshComponent>(model.getEntity()));
    EXPECT_TRUE(scene.isEntityCreated(arm)) << "the Arm GameObject is the one it was";
    ASSERT_TRUE(scene.isEntityCreated(hat));
    EXPECT_EQ(scene.getComponent<Transform>(hat).parent, arm) << "the user's Hat stays on it";
}

TEST(ModelReloadTests, ACollapseChangeIsLeftToTheImportsReload) {
    // Collapse Single Root turned on, then off: every node moves under the model, so the hot
    // reload neither calls it the same hierarchy nor pairs its GameObjects by name (the editor's
    // reload of the import rebuilds them and puts the user's additions back, ModelLoadCmd)
    editor::test::ensureEngine();
    for (bool collapsedBefore : {false, true}) {
        SCOPED_TRACE(collapsedBefore ? "turned off" : "turned on");
        TempDir dir;
        const fs::path file = dir.path() / "arm.glb";
        writeArmModel(file, false, collapsedBefore);
        Scene scene;
        Model model(&scene);
        model.setPreserveHierarchy(true);
        std::shared_ptr<MeshSystem> meshes = scene.getSystem<MeshSystem>();
        ASSERT_TRUE(meshes->loadGLTF(model.getEntity(), file.string()));
        const Entity arm = hotReloadNamed(scene, model.getEntity(), "Arm");
        ASSERT_NE(arm, NULL_ENTITY);
        const Entity hat = hangHat(scene, arm);
        const auto loaded = scene.getComponent<ModelComponent>(model.getEntity()).gltfModel;

        writeArmModel(file, false, !collapsedBefore);
        std::shared_ptr<MeshSystem::ModelReload> parsed = MeshSystem::parseModelForReload(file.string());
        std::string why;
        EXPECT_FALSE(MeshSystem::modelHierarchyMatches(*parsed, why));
        EXPECT_NE(why.find("Collapse Single Root"), std::string::npos) << why;
        MeshSystem::adoptModelReload(parsed);
        EXPECT_FALSE(meshes->reloadModelFile(file.string())) << "no GameObject of the other layout reloads";
        EXPECT_EQ(scene.getComponent<ModelComponent>(model.getEntity()).gltfModel, loaded);
        EXPECT_TRUE(scene.isEntityCreated(arm));
        ASSERT_TRUE(scene.isEntityCreated(hat));
        EXPECT_EQ(scene.getComponent<Transform>(hat).parent, arm);
    }
}

TEST_F(HotReloadServiceTests, AQueuedModelReloadSaysLoadingUntilItRuns) {
    // #992: a new import of an FBX reaches the scenes' models on a later frame (applyModelReloads); in
    // between, a model of it is not the file as it is, and get_model_info / get_entity say loading
    SceneProject* scene = project.getSelectedScene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->scene, nullptr);
    const fs::path fbx = (project.getAssetsPath() / "models" / "crate.fbx").lexically_normal();
    hotReloadServiceWriteText(fbx, "; an FBX the test never converts");
    const Entity entity = scene->scene->createUserEntity();
    scene->scene->addComponent<Transform>(entity);
    scene->scene->addComponent<ModelComponent>(entity);
    scene->scene->getComponent<ModelComponent>(entity).filename = std::string("models/crate.fbx");
    EXPECT_FALSE(project.isModelReloadPending("models/crate.fbx"));
    EXPECT_FALSE(mcp::McpValues::isModelLoading(&project, scene->id, entity));

    ModelReloadTestAccess::queue(project, fbx);
    EXPECT_TRUE(project.isModelReloadPending("models/crate.fbx")) << "the reload has not run";
    EXPECT_TRUE(mcp::McpValues::isModelLoading(&project, scene->id, entity)) << "get_model_info says loading";

    // nothing of it is loaded, so the reload has nothing to wait for and ends here
    EXPECT_TRUE(ModelReloadTestAccess::apply(project).empty());
    EXPECT_FALSE(project.isModelReloadPending("models/crate.fbx"));
    EXPECT_FALSE(mcp::McpValues::isModelLoading(&project, scene->id, entity));
    scene->scene->destroyEntity(entity);
}

namespace {

    struct ArcadeNode {
        const char* name;
        double x;
        double y;
        double z;
    };

    // the arcade port's ArcadeScene.fbx in small: nodes each drawing a 2 m cube, under the file's
    // root (metres, y up); `note` changes the file's bytes and nothing of its nodes
    std::string arcadeFbx(const std::vector<ArcadeNode>& nodes, const std::string& note) {
        std::string text =
            "; FBX 7.4.0 project file\n; " + note + "\n"
            "FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
            "GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
            "\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",100\n\t}\n}\n"
            "Documents:  {\n\tCount: 1\n\tDocument: 1000, \"\", \"Scene\" {\n\t\tRootNode: 0\n\t}\n}\n"
            "Objects:  {\n"
            "\tGeometry: 100, \"Geometry::Cube\", \"Mesh\" {\n"
            "\t\tVertices: *24 {\n\t\t\ta: -1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1\n\t\t}\n"
            "\t\tPolygonVertexIndex: *24 {\n\t\t\ta: 0,3,2,-2,4,5,6,-8,0,1,5,-5,3,7,6,-3,0,4,7,-4,1,2,6,-6\n\t\t}\n"
            "\t\tGeometryVersion: 124\n\t}\n";
        std::string connections;
        for (size_t i = 0; i < nodes.size(); i++) {
            char values[512];
            std::snprintf(values, sizeof(values),
                          "\tModel: %d, \"Model::%s\", \"Mesh\" {\n\t\tVersion: 232\n\t\tProperties70:  {\n"
                          "\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",%.8g,%.8g,%.8g\n"
                          "\t\t\tP: \"Lcl Rotation\", \"Lcl Rotation\", \"\", \"A\",0,0,0\n"
                          "\t\t\tP: \"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",1,1,1\n\t\t}\n\t}\n",
                          200 + static_cast<int>(i), nodes[i].name, nodes[i].x, nodes[i].y, nodes[i].z);
            text += values;
            const std::string id = std::to_string(200 + i);
            connections += "\tC: \"OO\"," + id + ",0\n\tC: \"OO\",100," + id + "\n";
        }
        return text + "}\nConnections:  {\n" + connections + "}\n";
    }

    const ArcadeNode kArcades{"Arcades", 2.99241874, 8.39878, 11.51492};
    const ArcadeNode kPlane{"Plane", 0.0, 7.7743487, 0.0};

    // the FBX and its sidecar written, and converted now (what the editor's import queue does)
    void importArcade(Project& project, const fs::path& fbx, const std::string& text, bool collapse) {
        hotReloadServiceWriteText(fbx, text);
        hotReloadServiceWriteText(fs::path(fbx.string() + ".meta"), std::string("import:\n  modelImporter:\n    version: 1\n    collapseSingleRoot: ") +
                                                                    (collapse ? "true" : "false") + "\n");
        const FbxImporter::Result result = FbxImporter::import(fbx, project.getImportedModelPath(fbx), project.getAssetsPath(), true);
        ASSERT_TRUE(result.success) << result.error;
    }

    // a new import of the file, reloaded into the open scenes as the editor's frames do
    void reimportArcade(Project& project, const fs::path& fbx, const std::string& text, bool collapse) {
        importArcade(project, fbx, text, collapse);
        ModelReloadTestAccess::queue(project, fbx);
        EXPECT_TRUE(ModelReloadTestAccess::apply(project).empty());
    }

    // a Model GameObject loaded by the editor's own command, as create_entity makes one
    Entity createArcadeModel(Project& project, uint32_t sceneId, const std::string& path, bool preserve) {
        CreateEntityCmd* create = new CreateEntityCmd(&project, sceneId, "ArcadeScene", EntityCreationType::MODEL);
        create->setQuiet(true);
        CommandHandle::get(sceneId)->addCommandNoMerge(create);
        const Entity entity = create->getEntity();
        project.getScene(sceneId)->scene->getComponent<ModelComponent>(entity).preserveHierarchy = preserve;
        CommandHandle::get(sceneId)->addCommandNoMerge(new ModelLoadCmd(&project, sceneId, entity, path));
        return entity;
    }

    float partX(Scene& scene, Entity model, const std::string& name) {
        const Entity part = hotReloadNamed(scene, model, name);
        return part != NULL_ENTITY ? scene.getComponent<Transform>(part).position.x : -1000.0f;
    }

    // the model's GameObjects named `name`
    int partsNamed(Scene& scene, Entity root, const std::string& name) {
        int count = 0;
        for (Entity child : anim::getChildren(&scene, root)) {
            count += (scene.getEntityName(child) == name ? 1 : 0) + partsNamed(scene, child, name);
        }
        return count;
    }

    std::string joinedWarnings(Project& project) {
        std::string text;
        for (const std::string& line : project.takeModelReloadWarnings()) text += line + "\n";
        return text;
    }

}

TEST_F(HotReloadServiceTests, AReimportKeepsWhatTheSceneSetOnTheModelsParts) {
    // the arcade port (no issue): Menu.scene placed ArcadeScene.fbx's part Arcades at X 4.8 (the
    // file says 2.99) and was saved; a reimport of the FBX reloaded the open scene's model, which
    // put the part back at the file's X and marked the scene unsaved, and the export shipped that.
    // A part keeps its GameObject and what the scene set on it by node name; a field still at the
    // old file's value takes the new one; a node the file adds gets a part, one it drops loses its
    // part (said once, and to an export's report)
    SceneProject* sceneProject = project.getSelectedScene();
    ASSERT_NE(sceneProject, nullptr);
    ASSERT_NE(sceneProject->scene, nullptr);
    const uint32_t sceneId = sceneProject->id;
    Scene& scene = *sceneProject->scene;
    CommandHistory* history = CommandHandle::get(sceneId);
    struct Layout { const char* name; bool preserve; bool collapse; };
    for (const Layout& layout : {Layout{"flat_parts", false, false}, Layout{"node_hierarchy", true, false},
                                 Layout{"flat_collapsed", false, true}, Layout{"hierarchy_collapsed", true, true}}) {
        SCOPED_TRACE(layout.name);
        const fs::path fbx = (project.getAssetsPath() / "models" / (std::string("arcade_") + layout.name + ".fbx")).lexically_normal();
        const fs::path glb = project.getImportedModelPath(fbx);
        importArcade(project, fbx, arcadeFbx({kArcades, kPlane}, "first"), layout.collapse);
        const Entity model = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        const Entity arcades = hotReloadNamed(scene, model, "Arcades");
        const Entity plane = hotReloadNamed(scene, model, "Plane");
        ASSERT_NE(arcades, NULL_ENTITY);
        ASSERT_NE(plane, NULL_ENTITY);
        const float fileX = partX(scene, model, "Arcades");
        const float planeX = partX(scene, model, "Plane");
        const float sceneX = fileX + 1.80758126f;   // 4.8 in the port
        scene.getComponent<Transform>(arcades).position.x = sceneX;
        scene.getComponent<Transform>(arcades).needUpdate = true;
        sceneProject->isModified = false;   // saved
        joinedWarnings(project);

        // the same nodes, other bytes: a new import whose nodes say what they said
        reimportArcade(project, fbx, arcadeFbx({kArcades, kPlane}, "second"), layout.collapse);
        const ModelComponent& loaded = scene.getComponent<ModelComponent>(model);
        ASSERT_TRUE(loaded.gltfModel);
        EXPECT_TRUE(FbxImporter::isCurrentImport(*loaded.gltfModel, glb)) << "the model reloaded the new import";
        std::printf("[reimport %s] Arcades x: file %.6f, scene %.6f, after the reimport %.6f; scene unsaved: %d\n", layout.name, fileX,
                    sceneX, partX(scene, model, "Arcades"), sceneProject->isModified ? 1 : 0);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f) << "the X the scene set stays";
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades) << "the same GameObject (what refers to it still does)";
        EXPECT_NEAR(partX(scene, model, "Plane"), planeX, 1e-4f);
        EXPECT_FALSE(sceneProject->isModified) << "nothing the scene stores changed";
        EXPECT_TRUE(history->undo());
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_TRUE(history->redo());
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_FALSE(sceneProject->isModified);

        // the file moves both parts: Plane, which the scene left where the file put it, follows; the
        // X the scene set on Arcades stays
        const ArcadeNode movedArcades{"Arcades", 3.5, kArcades.y, kArcades.z};
        const ArcadeNode movedPlane{"Plane", 1.0, kPlane.y, kPlane.z};
        reimportArcade(project, fbx, arcadeFbx({movedArcades, movedPlane}, "third"), layout.collapse);
        const float movedPlaneX = partX(scene, model, "Plane");
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f) << "the X the scene set stays";
        EXPECT_GT(std::fabs(movedPlaneX - planeX), 0.5f) << "Plane takes the file's new X";
        EXPECT_TRUE(sceneProject->isModified) << "Plane's X in the scene changed";
        // one undo: the values before the reimport
        EXPECT_TRUE(history->undo());
        EXPECT_NEAR(partX(scene, model, "Plane"), planeX, 1e-4f);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_TRUE(history->redo());
        EXPECT_NEAR(partX(scene, model, "Plane"), movedPlaneX, 1e-4f);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);

        // a node added: a part of its own with the file's values; the others are the same GameObjects
        sceneProject->isModified = false;
        const ArcadeNode cabinet{"Cabinet", -2.0, 1.0, 0.0};
        reimportArcade(project, fbx, arcadeFbx({movedArcades, movedPlane, cabinet}, "added"), layout.collapse);
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), plane);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_NE(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY) << "the new node's part";
        EXPECT_TRUE(sceneProject->isModified) << "the scene has a part more";
        EXPECT_TRUE(history->undo());
        EXPECT_EQ(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY) << "undo takes the new part away";
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_FALSE(sceneProject->isModified);
        EXPECT_TRUE(history->redo());
        EXPECT_NE(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);

        // a node dropped: its part goes, said once; what the user hung on it moves to the model
        // where it stands; Arcades is untouched
        const Entity hat = scene.createUserEntity();
        scene.addComponent<Transform>(hat);
        scene.setEntityName(hat, "Hat");
        scene.addEntityChild(plane, hat, false);
        scene.getComponent<Transform>(hat).position = Vector3(0.0f, 1.0f, 0.0f);
        sceneProject->entities.push_back(hat);
        sceneProject->isModified = false;
        joinedWarnings(project);
        reimportArcade(project, fbx, arcadeFbx({movedArcades, cabinet}, "removed"), layout.collapse);
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY) << "the dropped node's part is gone";
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        ASSERT_TRUE(scene.isEntityCreated(hat));
        EXPECT_EQ(scene.getComponent<Transform>(hat).parent, model) << "the Hat moves to the model";
        EXPECT_TRUE(sceneProject->isModified);
        const std::string warnings = joinedWarnings(project);
        EXPECT_NE(warnings.find("'Plane'"), std::string::npos) << warnings;
        EXPECT_NE(warnings.find("1 GameObject(s) hung on them"), std::string::npos) << warnings;
        EXPECT_TRUE(history->undo());
        const Entity planeBack = hotReloadNamed(scene, model, "Plane");
        ASSERT_NE(planeBack, NULL_ENTITY) << "undo puts the part back";
        EXPECT_EQ(scene.getComponent<Transform>(hat).parent, planeBack) << "with the Hat on it";
        EXPECT_NEAR(scene.getComponent<Transform>(hat).position.y, 1.0f, 1e-4f);
        EXPECT_FALSE(sceneProject->isModified);
        EXPECT_TRUE(history->redo());
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY);
        EXPECT_EQ(scene.getComponent<Transform>(hat).parent, model);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        joinedWarnings(project);

        // the file now has two nodes called Arcades: the importer names the second Arcades_2, so the
        // part stays with the first one in the file (its name), the other gets a part of its own
        const ArcadeNode second{"Arcades", 6.0, kArcades.y, kArcades.z};
        reimportArcade(project, fbx, arcadeFbx({movedArcades, second, cabinet}, "duplicate"), layout.collapse);
        EXPECT_EQ(partsNamed(scene, model, "Arcades"), 1);
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_NE(hotReloadNamed(scene, model, "Arcades_2"), NULL_ENTITY);

        // a Model placed now from the same file puts its parts where the reimport did
        const Entity fresh = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        EXPECT_NEAR(partX(scene, fresh, "Cabinet"), partX(scene, model, "Cabinet"), 1e-4f);
        EXPECT_NEAR(partX(scene, fresh, "Arcades_2"), partX(scene, model, "Arcades_2"), 1e-4f);
    }
}

TEST_F(HotReloadServiceTests, RemovedPartsLeaveTheModelInOneStepAndAReimportKeepsThemOut) {
    // #1061: a model's Removed Parts, set as set_properties does (ModelLoadCmd::setRemovedParts):
    // the part goes in one undo step, the other parts keep their GameObjects and what the scene set
    // on them, another model of the file stays whole, a reimport keeps the part out, and the empty
    // list brings it back with the file's values
    SceneProject* sceneProject = project.getSelectedScene();
    ASSERT_NE(sceneProject, nullptr);
    ASSERT_NE(sceneProject->scene, nullptr);
    const uint32_t sceneId = sceneProject->id;
    Scene& scene = *sceneProject->scene;
    CommandHistory* history = CommandHandle::get(sceneId);
    const ArcadeNode cabinet{"Cabinet", -2.0, 1.0, 0.0};
    auto setParts = [&](Entity model, const std::vector<std::string>& parts) {
        std::string error;
        Command* command = ModelLoadCmd::setRemovedParts(&project, sceneId, model, parts, error);
        EXPECT_NE(command, nullptr) << error;
        if (command) history->addCommandNoMerge(command);
    };
    struct Layout { const char* name; bool preserve; };
    for (const Layout& layout : {Layout{"flat_parts", false}, Layout{"node_hierarchy", true}}) {
        SCOPED_TRACE(layout.name);
        const fs::path fbx = (project.getAssetsPath() / "models" / (std::string("removed_") + layout.name + ".fbx")).lexically_normal();
        importArcade(project, fbx, arcadeFbx({kArcades, kPlane, cabinet}, "first"), false);
        const Entity model = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        const Entity other = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        const Entity arcades = hotReloadNamed(scene, model, "Arcades");
        ASSERT_NE(arcades, NULL_ENTITY);
        ASSERT_NE(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY);
        const float sceneX = partX(scene, model, "Arcades") + 1.5f;
        scene.getComponent<Transform>(arcades).position.x = sceneX;
        scene.getComponent<Transform>(arcades).needUpdate = true;

        sceneProject->isModified = false;   // saved before the edit
        setParts(model, {"Plane"});
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY) << "the part is gone";
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades) << "the others keep their GameObjects";
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f) << "and what the scene set on them";
        EXPECT_NE(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_NE(hotReloadNamed(scene, other, "Plane"), NULL_ENTITY) << "another model of the file is whole";
        EXPECT_TRUE(sceneProject->isModified);
        EXPECT_TRUE(history->undo());
        EXPECT_NE(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY) << "one undo brings it back";
        EXPECT_TRUE(scene.getComponent<ModelComponent>(model).removedParts.empty());
        EXPECT_TRUE(history->redo());
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY);
        EXPECT_EQ(scene.getComponent<ModelComponent>(model).removedParts, (std::vector<std::string>{"Plane"}));

        // Moving Cabinet proves the model without Plane actually took the reimport.
        const float cabinetX = partX(scene, model, "Cabinet");
        const ArcadeNode movedPlane{"Plane", 1.0, kPlane.y, kPlane.z};
        const ArcadeNode movedCabinet{"Cabinet", -3.0, cabinet.y, cabinet.z};
        reimportArcade(project, fbx, arcadeFbx({kArcades, movedPlane, movedCabinet}, "second"), false);
        ASSERT_NE(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_GT(std::fabs(partX(scene, model, "Cabinet") - cabinetX), 0.5f);
        EXPECT_EQ(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY) << "the reimport makes no part for a removed node";
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        const float filePlaneX = partX(scene, other, "Plane");

        // the empty list: the part comes back with the file's values
        setParts(model, {});
        ASSERT_NE(hotReloadNamed(scene, model, "Plane"), NULL_ENTITY) << "restored";
        EXPECT_NEAR(partX(scene, model, "Plane"), filePlaneX, 1e-4f) << "at the file's value";
        EXPECT_NEAR(partX(scene, model, "Arcades"), sceneX, 1e-4f);
        EXPECT_EQ(hotReloadNamed(scene, model, "Arcades"), arcades);

        // a selection of two models, one step: both lose Cabinet, one undo brings both back
        {
            std::string error;
            auto* both = new MultiPropertyCmd();
            for (Entity each : {model, other}) {
                Command* command = ModelLoadCmd::setRemovedParts(&project, sceneId, each, {"Cabinet"}, error);
                ASSERT_NE(command, nullptr) << error;
                both->addCommand(std::unique_ptr<Command>(command));
            }
            history->addCommandNoMerge(both);
        }
        EXPECT_EQ(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_EQ(hotReloadNamed(scene, other, "Cabinet"), NULL_ENTITY);
        EXPECT_TRUE(history->undo());
        EXPECT_NE(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_NE(hotReloadNamed(scene, other, "Cabinet"), NULL_ENTITY);
        EXPECT_TRUE(history->redo());
        EXPECT_EQ(hotReloadNamed(scene, model, "Cabinet"), NULL_ENTITY);
        EXPECT_EQ(hotReloadNamed(scene, other, "Cabinet"), NULL_ENTITY);

        // an older editor's save: the list holds Plane and the scene its GameObject; setting the
        // list again removes it
        ASSERT_NE(hotReloadNamed(scene, other, "Plane"), NULL_ENTITY);
        scene.getComponent<ModelComponent>(other).removedParts = {"Cabinet", "Plane"};
        setParts(other, {"Cabinet", "Plane"});
        EXPECT_EQ(hotReloadNamed(scene, other, "Plane"), NULL_ENTITY) << "set again, the stale part goes";

        // what cannot be left out says why and what to do
        std::string error;
        EXPECT_EQ(ModelLoadCmd::setRemovedParts(&project, sceneId, model, {"Arcades", "Plane", "Cabinet"}, error), nullptr);
        EXPECT_NE(error.find("no mesh"), std::string::npos) << error;
        EXPECT_NE(error.find("delete the model"), std::string::npos) << error;
        error.clear();
        EXPECT_EQ(ModelLoadCmd::setRemovedParts(&project, sceneId, model, {""}, error), nullptr);
        EXPECT_NE(error.find("delete"), std::string::npos) << error;
    }
}

TEST_F(HotReloadServiceTests, DeleteOnAPartLeavesItOutAndKeepOnlyThisPartKeepsOne) {
    // #1061: Delete on a part of a model (Hierarchy, the Delete key, MCP delete_entities: one
    // DeleteEntityCmd) leaves it out of its model in the same undo step as the other GameObjects
    // deleted with it, for each model of the selection; Keep Only This Part leaves out the others
    SceneProject* sceneProject = project.getSelectedScene();
    ASSERT_NE(sceneProject, nullptr);
    ASSERT_NE(sceneProject->scene, nullptr);
    const uint32_t sceneId = sceneProject->id;
    Scene& scene = *sceneProject->scene;
    CommandHistory* history = CommandHandle::get(sceneId);
    const ArcadeNode cabinet{"Cabinet", -2.0, 1.0, 0.0};
    struct Layout { const char* name; bool preserve; };
    for (const Layout& layout : {Layout{"flat_parts", false}, Layout{"node_hierarchy", true}}) {
        SCOPED_TRACE(layout.name);
        const fs::path fbx = (project.getAssetsPath() / "models" / (std::string("deleted_") + layout.name + ".fbx")).lexically_normal();
        importArcade(project, fbx, arcadeFbx({kArcades, kPlane, cabinet}, "first"), false);
        const Entity first = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        const Entity second = createArcadeModel(project, sceneId, fbx.generic_string(), layout.preserve);
        const Entity crate = scene.createUserEntity();
        scene.addComponent<Transform>(crate);
        scene.setEntityName(crate, "Crate");
        sceneProject->entities.push_back(crate);
        const Entity plane = hotReloadNamed(scene, first, "Plane");
        const Entity secondCabinet = hotReloadNamed(scene, second, "Cabinet");
        ASSERT_NE(plane, NULL_ENTITY);
        ASSERT_NE(secondCabinet, NULL_ENTITY);
        const Entity arcades = hotReloadNamed(scene, first, "Arcades");

        // one selection: a part of each model and a GameObject of the scene
        auto* remove = new DeleteEntityCmd(&project, sceneId, std::vector<Entity>{plane, secondCabinet, crate});
        history->addCommandNoMerge(remove);
        ASSERT_EQ(remove->getRemovedModelParts().size(), 2u);
        EXPECT_EQ(remove->getRemovedModelParts()[0].model, first);
        EXPECT_EQ(remove->getRemovedModelParts()[1].model, second);
        EXPECT_EQ(hotReloadNamed(scene, first, "Plane"), NULL_ENTITY) << "the part left its model";
        EXPECT_EQ(hotReloadNamed(scene, second, "Cabinet"), NULL_ENTITY);
        EXPECT_FALSE(scene.isEntityCreated(crate)) << "the plain GameObject is deleted";
        EXPECT_EQ(hotReloadNamed(scene, first, "Arcades"), arcades) << "the other parts stay the same GameObjects";
        EXPECT_EQ(scene.getComponent<ModelComponent>(first).removedParts, (std::vector<std::string>{remove->getRemovedModelParts()[0].path}));
        EXPECT_NE(scene.getComponent<ModelComponent>(first).removedParts[0].find("Plane"), std::string::npos);
        EXPECT_TRUE(history->undo());
        EXPECT_NE(hotReloadNamed(scene, first, "Plane"), NULL_ENTITY) << "one undo: the parts";
        EXPECT_NE(hotReloadNamed(scene, second, "Cabinet"), NULL_ENTITY);
        EXPECT_TRUE(scene.isEntityCreated(crate)) << "and the GameObject";
        EXPECT_TRUE(scene.getComponent<ModelComponent>(first).removedParts.empty());
        EXPECT_TRUE(history->redo());
        EXPECT_EQ(hotReloadNamed(scene, first, "Plane"), NULL_ENTITY);
        EXPECT_EQ(hotReloadNamed(scene, second, "Cabinet"), NULL_ENTITY);
        EXPECT_FALSE(scene.isEntityCreated(crate));

        // the last parts of a model: refused (the list's reason), nothing changes
        const Entity secondArcades = hotReloadNamed(scene, second, "Arcades");
        const Entity secondPlane = hotReloadNamed(scene, second, "Plane");
        ASSERT_NE(secondArcades, NULL_ENTITY);
        ASSERT_NE(secondPlane, NULL_ENTITY);
        auto* refused = new DeleteEntityCmd(&project, sceneId, std::vector<Entity>{secondArcades, secondPlane});
        EXPECT_FALSE(history->addCommandNoMerge(refused));
        EXPECT_EQ(hotReloadNamed(scene, second, "Arcades"), secondArcades);
        EXPECT_EQ(hotReloadNamed(scene, second, "Plane"), secondPlane);

        // a part deleted with its model goes with it
        auto* whole = new DeleteEntityCmd(&project, sceneId, std::vector<Entity>{secondArcades, second});
        EXPECT_TRUE(history->addCommandNoMerge(whole));
        EXPECT_TRUE(whole->getRemovedModelParts().empty());
        EXPECT_FALSE(scene.isEntityCreated(second));
        EXPECT_TRUE(history->undo());
        EXPECT_TRUE(scene.isEntityCreated(second));

        // Keep Only This Part: Arcades alone stays
        std::string error;
        Command* keep = ModelLoadCmd::keepOnlyPart(&project, sceneId, arcades, error);
        ASSERT_NE(keep, nullptr) << error;
        history->addCommandNoMerge(keep);
        EXPECT_EQ(hotReloadNamed(scene, first, "Arcades"), arcades);
        EXPECT_EQ(hotReloadNamed(scene, first, "Cabinet"), NULL_ENTITY);
        EXPECT_EQ(hotReloadNamed(scene, first, "Plane"), NULL_ENTITY);
        EXPECT_TRUE(history->undo());
        EXPECT_NE(hotReloadNamed(scene, first, "Cabinet"), NULL_ENTITY) << "one undo";
        EXPECT_EQ(hotReloadNamed(scene, first, "Plane"), NULL_ENTITY) << "the earlier removal stays";
        EXPECT_EQ(ModelLoadCmd::keepOnlyPart(&project, sceneId, second, error), nullptr) << "a model is no part of a model";
    }
}

TEST(ModelImportNodesTest, AGlbAndItsParseReadTheSameNodes) {
    // what a reimport pairs the parts by: FbxImporter::readNodes reads the .glb's JSON and a loaded parse alike
    TempDir dir;
    const fs::path file = dir.path() / "nodes.glb";
    writeArmModel(file, true, true);
    ModelImportNodes fromFile;
    ASSERT_TRUE(FbxImporter::readNodes(file, fromFile));
    EXPECT_EQ(fromFile.names, (std::vector<std::string>{"Root", "Arm", "Leg"}));
    EXPECT_EQ(fromFile.collapsedRoot, 0);
    EXPECT_EQ(fromFile.meshes, (std::vector<bool>{false, true, true}));
    editor::test::ensureEngine();
    Scene scene;
    Model model(&scene);
    model.setPreserveHierarchy(true);
    ASSERT_TRUE(scene.getSystem<MeshSystem>()->loadGLTF(model.getEntity(), file.string()));
    const ModelComponent& loaded = scene.getComponent<ModelComponent>(model.getEntity());
    ASSERT_TRUE(loaded.gltfModel);
    ModelImportNodes fromParse;
    FbxImporter::readNodes(*loaded.gltfModel, fromParse);
    EXPECT_TRUE(fromParse.sameNodes(fromFile));
    fromParse.names[2] = "Arm";
    EXPECT_FALSE(fromParse.sameNodes(fromFile));
}

TEST(HotReloadKinds, FilesByKind) {
    EXPECT_EQ(reload::kindOf("a/b.PNG"), "texture");
    EXPECT_EQ(reload::kindOf("a/b.svg"), "texture");
    EXPECT_EQ(reload::kindOf("a/b.cube"), "texture");
    EXPECT_EQ(reload::kindOf("a/b.glb"), "model");
    EXPECT_EQ(reload::kindOf("a/b.material"), "material");
    EXPECT_EQ(reload::kindOf("a/b.glsl"), "shader");
    EXPECT_EQ(reload::kindOf("a/b.ogg"), "audio");
    EXPECT_EQ(reload::kindOf("a/b.ttf"), "font");
    EXPECT_EQ(reload::kindOf("a/b.lua"), "script");
    EXPECT_EQ(reload::kindOf("a/b.css"), "ui");
    EXPECT_EQ(reload::kindOf("a/b.scene"), "scene");
    EXPECT_EQ(reload::kindOf("a/b.prefab"), "prefab");
    EXPECT_EQ(reload::kindOf("a/b.shake"), "animation") << "Shake Presets: read again, their problems reported";
    EXPECT_EQ(reload::kindOf("a/b.vfx"), "vfx");
    EXPECT_EQ(reload::kindOf("project.yaml"), "project");
    EXPECT_EQ(reload::kindOf("a/b.bin"), "");
    EXPECT_TRUE(reload::isEditorOwnedFile("assets/terrain_maps/terrain_edit_height.png"));
    EXPECT_FALSE(reload::isEditorOwnedFile("assets/maps/terrain_edit_height.png"));
}

TEST(HotReloadKinds, ChangeSetFromPathsAsksTheDisk) {
    TempDir dir;
    hotReloadServiceWriteText(dir.path() / "there.txt", "x");
    ChangeSet set = ChangeSet::fromPaths({dir.path() / "there.txt", dir.path() / "gone.txt"});
    ASSERT_EQ(set.changes.size(), 2u);
    EXPECT_EQ(set.changes[0].kind, FileChangeKind::Modified);
    EXPECT_EQ(set.changes[1].kind, FileChangeKind::Removed);
    EXPECT_EQ(set.changes[0].origin, ChangeOrigin::External);
}

// S04's identity follows a rename made by another program through the watcher alone: the
// database looks at the disk when a batch arrives (no poll), the GUID stays with the file and
// the old path no longer resolves. With the meta carried along (git mv), and without it (a file
// manager renaming the image only: the orphan meta is adopted, S04 R5).
TEST_F(HotReloadServiceTests, ExternalRenameKeepsTheGuidThroughTheWatcher) {
    AssetDatabase& database = project.getAssetDatabase();
    const fs::path folder = project.getProjectPath() / "assets" / "hr";
    writeSolidPng(folder / "hero.png", 10, 20, 30);
    writeSolidPng(folder / "villain.png", 40, 50, 60);
    project.refreshAssetDatabase(true);
    // R5 gives the orphan meta to the renamed file by the content hash the index has of the old
    // one (without a hash it needs the same file name, which a rename never keeps). The hashes
    // are computed in the background after the refresh: a loaded machine had not done the
    // villain's yet when it was renamed, and the villain got a new identity.
    database.waitForBackgroundWork();
    const std::string hero = database.getGuid("assets/hr/hero.png");
    const std::string villain = database.getGuid("assets/hr/villain.png");
    ASSERT_FALSE(hero.empty());
    ASSERT_FALSE(villain.empty());
    ASSERT_TRUE(fs::exists(folder / "hero.png.meta"));

    service.startWatching(project);
    ASSERT_TRUE(FileWatchService::get().isAttached());
    ASSERT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));

    fs::rename(folder / "hero.png", folder / "hero_moved.png");
    fs::rename(folder / "hero.png.meta", folder / "hero_moved.png.meta");
    fs::rename(folder / "villain.png", folder / "villain_moved.png");
    // Drain the rename batch before adopting the scan it requested. A forced
    // refresh here would hide a dropped watcher event.
    EXPECT_TRUE(FileWatchService::get().flush(std::chrono::milliseconds(5000)));
    service.update();
    ModelReloadTestAccess::finishPendingAssetScan(project);
    const bool followed = database.getPath(hero).generic_string() == "assets/hr/hero_moved.png" &&
                          database.getPath(villain).generic_string() == "assets/hr/villain_moved.png";
    service.stopWatching();
    ASSERT_TRUE(followed) << "hero at " << database.getPath(hero) << ", villain at " << database.getPath(villain);
    EXPECT_EQ(database.getGuid("assets/hr/hero_moved.png"), hero);
    EXPECT_EQ(database.getGuid("assets/hr/villain_moved.png"), villain);
    EXPECT_TRUE(database.getGuid("assets/hr/hero.png").empty());
    EXPECT_TRUE(database.getGuid("assets/hr/villain.png").empty());
    // the orphan meta went with its file
    EXPECT_TRUE(fs::exists(folder / "villain_moved.png.meta"));
    EXPECT_FALSE(fs::exists(folder / "villain.png.meta"));
}

// Without the watcher nothing looks at the disk on its own any more (S04's 2 s poll is gone):
// only a forced refresh (Assets > Refresh, a tool answering from the database) sees a rename
TEST_F(HotReloadServiceTests, NoAssetPollWithoutTheWatcher) {
    AssetDatabase& database = project.getAssetDatabase();
    const fs::path folder = project.getProjectPath() / "assets" / "hr";
    writeSolidPng(folder / "still.png", 1, 2, 3);
    project.refreshAssetDatabase(true);
    const std::string guid = database.getGuid("assets/hr/still.png");
    ASSERT_FALSE(guid.empty());

    fs::rename(folder / "still.png", folder / "still_moved.png");
    fs::rename(folder / "still.png.meta", folder / "still_moved.png.meta");
    // Give an unsolicited background walk a chance to publish before checking the old path.
    project.updateAssetScan();
    ModelReloadTestAccess::finishPendingAssetScan(project);
    EXPECT_EQ(database.getPath(guid).generic_string(), "assets/hr/still.png") << "something polled";
    project.refreshAssetDatabase(true);
    EXPECT_EQ(database.getPath(guid).generic_string(), "assets/hr/still_moved.png");
}

// #607: a .procmat edited while the editor was closed says what the bake will refuse when the project
// opens (the next MCP call's problems, the Console once), and the watcher's import of a change says it too
TEST_F(HotReloadServiceTests, AGraphEditedWhileClosedIsReportedWhenTheProjectOpens) {
    procmat::registerProceduralMaterialKind();
    const fs::path file = project.getProjectPath() / "assets" / "mats" / "offline.procmat";
    const std::string noOutput = R"({"formatVersion": 1, "kind": "procedural_material", "kindVersion": 1, "nextId": 3,
        "nodes": [{"id": "n1", "type": "perlin", "position": [0, 0]}], "edges": []})";
    hotReloadServiceWriteText(file, noOutput);
    // the project opens again
    service.detach();
    service.attach(project);
    finishGraphScan();
    const Json reported = service.takeLateProblems();
    const auto hasNoOutput = [](const Json& problems) {
        return std::any_of(problems.begin(), problems.end(), [](const Json& p) {
            return p.value("path", std::string()) == "assets/mats/offline.procmat" && p.value("code", std::string()) == "no-output" && p.value("severity", std::string()) == "error";
        });
    };
    EXPECT_TRUE(hasNoOutput(reported)) << "the open check reports it: " << reported.dump();
    for (const Json& problem : reported) {
        if (problem.value("code", std::string()) == "no-output") {
            EXPECT_FALSE(problem.value("suggestion", std::string()).empty()) << "with the fix";
        }
    }
    // the watcher's import of the same file: the same error
    Json imported = Json::array();
    reload::addGraphFileProblems(project, file, imported);
    EXPECT_TRUE(hasNoOutput(imported)) << imported.dump();
}

// #607: the Console's line comes once per content (the open check, then the watcher only for a change),
// and a project without graph files costs the open check nothing
TEST_F(HotReloadServiceTests, AGraphsErrorsReachTheConsoleOncePerContent) {
    finishGraphScan();
    EXPECT_EQ(service.graphFilesScanned(), 0u) << "no graph file, nothing read";
    procmat::registerProceduralMaterialKind();
    const fs::path file = project.getProjectPath() / "assets" / "mats" / "logged.procmat";
    const auto withScale = [](int scale) {
        return R"({"formatVersion": 1, "kind": "procedural_material", "kindVersion": 1, "nextId": 5, "nodes": [
            {"id": "n1", "type": "perlin", "position": [0, 0], "params": {"scale_x": )" + std::to_string(scale) + R"(}},
            {"id": "n2", "type": "material_output", "position": [300, 0]}],
            "edges": [{"id": "e3", "from": {"node": "n1", "port": "output"}, "to": {"node": "n2", "port": "base_color"}}]})";
    };
    hotReloadServiceWriteText(file, withScale(100));
    const fs::path root = project.getProjectPath();
    reload::GraphFileFindings found = reload::graphFileFindings(root, file);
    EXPECT_NE(found.consoleLine.find("node 'n1'"), std::string::npos) << found.consoleLine;
    EXPECT_NE(found.consoleLine.find("scale_x"), std::string::npos) << found.consoleLine;
    EXPECT_TRUE(reload::logGraphFindings(found));
    EXPECT_FALSE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "the same content: not again";
    // the asset database then writes the new file's GUID into it (the watcher read the save first): the
    // editor's write, not a new content (seen once in the merge queue as the same line twice)
    ASSERT_TRUE(AssetDatabase::writeInFileIdentity(file, Guid::parse("0123456789abcdef0123456789abcdef"), {}));
    found = reload::graphFileFindings(root, file);
    EXPECT_NE(found.consoleLine.find("scale_x"), std::string::npos) << found.consoleLine;
    EXPECT_FALSE(reload::logGraphFindings(found)) << "its GUID written in: not again";
    // the GUID kept, the graph changed (another value out of range): a new content
    {
        std::ifstream in(file, std::ios::binary);
        const std::string stamped((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        graph::LoadReport report;
        graph::Graph changed = graph::load(stamped, report);
        ASSERT_TRUE(report.ok) << report.error;
        ASSERT_TRUE(changed.passthrough.contains("guid")) << stamped;
        ASSERT_NE(changed.findNode("n1"), nullptr);
        changed.findNode("n1")->params["scale_x"] = 300;
        hotReloadServiceWriteText(file, graph::save(changed));
    }
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "the GUID kept, a new value: again";
    hotReloadServiceWriteText(file, withScale(200));
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "a new content with errors: again";
    hotReloadServiceWriteText(file, withScale(8));
    found = reload::graphFileFindings(root, file);
    EXPECT_TRUE(found.consoleLine.empty());
    EXPECT_FALSE(reload::logGraphFindings(found));
    hotReloadServiceWriteText(file, withScale(200));
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "broken again after a fix: told again";
    // removed (the watcher's removal reaches the graphs as a document gone), then written again as it was
    fs::remove(file);
    service.apply(ChangeSet::fromPaths({file}), ApplyOptions());
    hotReloadServiceWriteText(file, withScale(200));
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "removed and written again: told again";
    // a file that is not a graph keeps its text as its content: the same text once, another text again
    hotReloadServiceWriteText(file, "{ not json");
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "not a graph file: told";
    EXPECT_FALSE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "the same broken text: not again";
    hotReloadServiceWriteText(file, "{ not json either");
    EXPECT_TRUE(reload::logGraphFindings(reload::graphFileFindings(root, file))) << "another broken text: again";
}

// dialogue-graphs.md R12, AC9: a dialogue edited while a runner plays it: the presented line's new
// text reaches onLine again; once its node is deleted the runner stops with a warning naming it
TEST_F(HotReloadServiceTests, DialogueEditInPlayKeepsTheRunner) {
    dialogue::registerDialogueKind();
    dialogue::Programs::clear();
    dialogue::Variables::reset();
    const fs::path file = project.getProjectPath() / "assets" / "talk.dialogue";
    auto dialogueText = [](const std::string& lines) {
        return R"({"formatVersion": 1, "kind": "dialogue", "kindVersion": 1, "nextId": 9, "nodes": [)"
               R"({"id": "n1", "type": "entry", "position": [0, 0], "params": {"name": "start"}})" + lines +
               R"(], "edges": [{"id": "e5", "from": {"node": "n1", "port": "next"}, "to": {"node": "n2", "port": "in"}}],)"
               R"( "metadata": {"namespace": "talk"}})";
    };
    const std::string line = R"(, {"id": "n2", "type": "line", "position": [200, 0], "params": {"speaker": "guard", "text": "%TEXT%"}})";
    auto withText = [&](const std::string& text) {
        std::string out = line;
        out.replace(out.find("%TEXT%"), 6, text);
        return dialogueText(out);
    };
    hotReloadServiceWriteText(file, withText("Halt."));
    std::string error;
    std::shared_ptr<const dialogue::Program> program = dialogue::Programs::load(file.string(), &error);
    ASSERT_TRUE(program) << error;
    dialogue::Runner runner;
    std::vector<std::string> lines;
    runner.onLine = [&](dialogue::Runner&, const dialogue::Line& shown) { lines.push_back(shown.text); };
    runner.setDialogue(program);
    ASSERT_TRUE(runner.start());
    ASSERT_EQ(lines, std::vector<std::string>{"Halt."});

    auto apply = [&]() {
        FileChange change;
        change.kind = FileChangeKind::Modified;
        change.path = file;
        change.origin = ChangeOrigin::External;
        ChangeSet set;
        set.changes.push_back(change);
        service.apply(set, ApplyOptions());
    };
    hotReloadServiceWriteText(file, withText("Halt! Who goes there?"));
    apply();
    EXPECT_EQ(lines, (std::vector<std::string>{"Halt.", "Halt! Who goes there?"})) << "the presented line is sent again";
    EXPECT_EQ(runner.getState(), dialogue::RunnerState::Line);
    EXPECT_EQ(runner.getCurrentNode(), "n2");

    std::vector<std::string> warnings;
    const LogListenerId listener = Log::addListener([&](const jasperengine::LogEntry& entry) {
        if (entry.level == LogLevel::Warn && entry.message.find("n2") != std::string::npos) warnings.push_back(entry.message);
    });
    std::string ended = "-";
    runner.onEnd = [&](dialogue::Runner&, const std::string& result) { ended = result; };
    hotReloadServiceWriteText(file, dialogueText(""));
    apply();
    Log::removeListener(listener);
    EXPECT_EQ(runner.getState(), dialogue::RunnerState::Ended);
    EXPECT_EQ(ended, "");
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("gone"), std::string::npos) << warnings[0];
    dialogue::Programs::clear();
}

}  // namespace HotReloadServiceTest_cpp
