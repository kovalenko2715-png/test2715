// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spec S53 R5, R18: a model that requires an extension the engine cannot read reads as failed
// (its cook status, no measured numbers), and shows the loader's finding once, though the cook's
// record names the file by its asset path and the last load by its absolute path.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include "model/ModelAudit.h"
#include "model/ModelCookCache.h"
#include "model/ModelCookQueue.h"

#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>

namespace ModelAuditTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

TEST(ModelAudit, AnUnreadRequiredExtensionFailsAndShowsOneFinding){
    jasperengine::test::TestTempDir dir{"model-audit-unread"};
    fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/textures", dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const nlohmann::ordered_json gltf = {{"asset", {{"version", "2.0"}}}, {"extensionsUsed", {"VENDOR_required_test"}},
            {"extensionsRequired", {"VENDOR_required_test"}}, {"meshes", nlohmann::ordered_json::array()}};
    const fs::path file = dir.path() / "assets" / "models" / "unread.gltf";
    std::ofstream(file) << gltf.dump();
    auto project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    project->getAssetIndex().waitUntilReady();
    ModelCookQueue& queue = ModelCookQueue::get();
    queue.attach(project.get());
    const std::string assetPath = "models/unread.gltf";
    ASSERT_TRUE(queue.waitFor({assetPath}, {ModelFamily::Desktop}, 60.0));

    // what a load of the source reports, by its absolute path
    GltfDiagnostic loaded;
    loaded.severity = GltfDiagnosticSeverity::Error;
    loaded.extension = "VENDOR_required_test";
    loaded.message = "glTF " + file.generic_string() + " requires VENDOR_required_test, which the engine does not read; it is loaded without it";
    loaded.fix = "export the model again without VENDOR_required_test";
    ModelLoadDiagnostics::set(file.generic_string(), {loaded});

    const ModelAuditRow row = ModelAudit::row(*project, assetPath, ModelFamily::Desktop);
    EXPECT_EQ(row.status(), "failed");
    ASSERT_TRUE(row.hasState);
    EXPECT_EQ(row.state.status, ModelCookStatus::Failed);
    EXPECT_EQ(row.diagnostics.size(), 1u) << "the cook's record and the last load name one finding";
    const long long errors = std::count_if(row.issues.begin(), row.issues.end(), [](const ModelIssue& issue){ return issue.severity == "error"; });
    EXPECT_EQ(errors, 1);
    ASSERT_FALSE(row.issues.empty());
    EXPECT_EQ(row.issues[0].code, "gltf-required-extension");
    const nlohmann::json json = nlohmann::json::parse(ModelAudit::toJson(row, true).dump());
    EXPECT_EQ(json["status"], "failed");
    EXPECT_EQ(json["cook"]["status"], "failed");
    EXPECT_FALSE(json["cook"].contains("record"));

    ModelLoadDiagnostics::clear(file.generic_string());
    queue.attach(nullptr);
    closeProject(*project);
}

// The cook's surface checks (ModelCookRecord::openMeshes, holedMeshes, facetedMeshes) as Audit
// issues: a hole in a closed shape is a warning (#585: a kit pillar without its top), other open
// meshes information, faceted normals offering Normals Calculate while the normals are imported
// (#376)
TEST(ModelAudit, OpenEdgesWarnOfHolesAndFacetedNormalsAreInformational){
    ModelAuditRow row;
    row.assetPath = "models/kit.glb";
    row.headerRead = true;
    row.hasState = true;
    row.state.status = ModelCookStatus::Cooked;
    row.state.record.openMeshes = {"Pillar: 16 open edges in 1 loop, at its top (y 4)", "Leaf: 24 open edges in 1 loop, around x 0..1, y 0..0.075, z 0..1"};
    row.state.record.holedMeshes = {"Pillar: 16 open edges in 1 loop, at its top (y 4)"};
    row.state.record.facetedMeshes = {"Bottle: 15 of 16 soft edges drawn hard"};
    row.resolved.normals = ModelNormals::Import;
    auto find = [](const std::vector<ModelIssue>& issues, const std::string& code, const std::string& severity) -> const ModelIssue* {
        for (const ModelIssue& issue : issues)
            if (issue.code == code && issue.severity == severity) return &issue;
        return nullptr;
    };

    std::vector<ModelIssue> issues = ModelAudit::issues(row);
    const ModelIssue* hole = find(issues, "mesh-open-edges", "warning");
    ASSERT_NE(hole, nullptr);
    EXPECT_EQ(hole->fix, ModelIssue::Fix::None);
    EXPECT_NE(hole->message.find("Pillar: 16 open edges in 1 loop, at its top (y 4)"), std::string::npos) << hole->message;
    EXPECT_EQ(hole->message.find("Leaf"), std::string::npos) << hole->message;
    const ModelIssue* open = find(issues, "mesh-open-edges", "info");
    ASSERT_NE(open, nullptr);
    EXPECT_NE(open->message.find("Leaf: 24 open edges"), std::string::npos) << open->message;
    EXPECT_EQ(open->message.find("Pillar"), std::string::npos) << open->message;
    const ModelIssue* faceted = find(issues, "mesh-faceted", "info");
    ASSERT_NE(faceted, nullptr);
    EXPECT_EQ(faceted->fix, ModelIssue::Fix::Settings);
    EXPECT_EQ(faceted->settings, Json({{"normals", "calculate"}}));
    EXPECT_NE(faceted->message.find("Bottle"), std::string::npos) << faceted->message;

    // a record of an older cook has no holes: its open meshes stay information
    ModelAuditRow older = row;
    older.state.record.holedMeshes.clear();
    EXPECT_EQ(find(ModelAudit::issues(older), "mesh-open-edges", "warning"), nullptr);
    EXPECT_NE(find(ModelAudit::issues(older), "mesh-open-edges", "info"), nullptr);

    // calculated normals have nothing to fix; a stale record tells nothing until its recook
    row.resolved.normals = ModelNormals::Calculate;
    EXPECT_EQ(find(ModelAudit::issues(row), "mesh-faceted", "info"), nullptr);
    row.state.stale = true;
    EXPECT_EQ(find(ModelAudit::issues(row), "mesh-open-edges", "warning"), nullptr);

    const nlohmann::json record = nlohmann::json::parse(ModelAudit::recordJson(row.state.record).dump());
    EXPECT_EQ(record["open_meshes"].size(), 2u);
    EXPECT_EQ(record["holed_meshes"], nlohmann::json::array({"Pillar: 16 open edges in 1 loop, at its top (y 4)"}));
    EXPECT_EQ(record["faceted_meshes"], nlohmann::json::array({"Bottle: 15 of 16 soft edges drawn hard"}));
}

// #585's gap: an OBJ is never cooked, so the Audit reads it from the file as the engine's loader
// does (quads in two triangles, a face naming a missing position left out) and gives it the same
// open-surface issue, and nothing about cooks or settings
TEST(ModelAudit, AnObjIsReadFromItsFileWithTheSameOpenSurfaceRule){
    jasperengine::test::TestTempDir dir{"model-audit-obj"};
    const fs::path file = dir.path() / "Pillar.obj";
    // a 1 x 4 x 1 box: its sides and bottom as quads, its top missing, and a face past the positions
    auto write = [&](bool top){
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "o Pillar\n"
               "v 0 0 0\nv 1 0 0\nv 1 4 0\nv 0 4 0\nv 0 0 1\nv 1 0 1\nv 1 4 1\nv 0 4 1\n"
               "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 1 5 8 4\n"
               "f 1 9 2\n";
        if (top)
            out << "f 4 8 7 3\n";
    };
    write(false);
    ModelHeader header;
    std::string error;
    ASSERT_TRUE(readObjHeader(file, header, error)) << error;
    EXPECT_EQ(header.triangles, 10);
    EXPECT_EQ(header.vertices, 8);
    EXPECT_EQ(header.openMeshes, std::vector<std::string>{"Pillar: 4 open edges in 1 loop, at its top (y 4)"});
    EXPECT_EQ(header.holedMeshes, header.openMeshes);

    ModelAuditRow row;
    row.assetPath = "models/Pillar.obj";
    row.obj = true;
    row.headerRead = true;
    row.header = header;
    const std::vector<ModelIssue> issues = ModelAudit::issues(row);
    ASSERT_EQ(issues.size(), 1u);
    EXPECT_EQ(issues[0].code, "mesh-open-edges");
    EXPECT_EQ(issues[0].severity, "warning");
    EXPECT_NE(issues[0].message.find("Pillar.obj has holes in a closed shape (Pillar: 4 open edges in 1 loop, at its top (y 4))"), std::string::npos)
        << issues[0].message;
    EXPECT_EQ(row.status(), "source");

    // the file changed (its size): read again, now closed
    write(true);
    ASSERT_TRUE(readObjHeader(file, header, error)) << error;
    EXPECT_EQ(header.triangles, 12);
    EXPECT_TRUE(header.openMeshes.empty());
    row.header = header;
    EXPECT_TRUE(ModelAudit::issues(row).empty());

    fs::remove(file);
    EXPECT_FALSE(readObjHeader(file, header, error));
}

// check --models and the editor share an OBJ's reading through the project's model cache: a
// process that has not read the file finds it there (keyed by the bytes, not the time)
TEST(ModelAudit, AnObjsReadingIsKeptInTheModelCache){
    jasperengine::test::TestTempDir dir{"model-audit-obj-cache"};
    const fs::path file = dir.path() / "Crate.obj";
    {
        std::ofstream out(file, std::ios::binary);
        out << "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 1\nv 1 0 1\nv 1 1 1\nv 0 1 1\n"
               "f 1 4 3 2\nf 5 6 7 8\nf 1 2 6 5\nf 2 3 7 6\nf 1 5 8 4\n";
    }
    ModelCookCache cache;
    cache.open(dir.path() / "cache", 0);
    ModelHeader header;
    std::string error;
    ASSERT_TRUE(readObjHeader(file, header, error, &cache)) << error;
    EXPECT_EQ(header.holedMeshes, std::vector<std::string>{"Crate: 4 open edges in 1 loop, at its top (y 1)"});
    fs::path record;
    for (const auto& entry : fs::recursive_directory_iterator(dir.path() / "cache"))
        if (entry.path().filename().string().find(".obj.json") != std::string::npos)
            record = entry.path();
    ASSERT_FALSE(record.empty());
    nlohmann::json json;
    {
        std::ifstream in(record);
        json = nlohmann::json::parse(in);
    }
    json["triangles"] = 999;
    {
        std::ofstream out(record, std::ios::binary | std::ios::trunc);
        out << json.dump();
    }
    // the same bytes at a later time: this process's memory misses, the cache answers
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
    ASSERT_TRUE(readObjHeader(file, header, error, &cache)) << error;
    EXPECT_EQ(header.triangles, 999);
    EXPECT_EQ(header.holedMeshes.size(), 1u);
    cache.close();
}

}  // namespace ModelAuditTest_cpp
