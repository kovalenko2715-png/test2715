// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The shader check as check_shader, `check --shaders` and hot reload run it: the compiler's log
// (#98: a call to a function of an engine include the shader did not include names the include
// to add), a fresh fork of every library shader passing it on every graphics API (#977: the
// manifest's rows behind features the variant leaves off are not checked against it), and a
// custom shader built without its project naming the fix (#980).

#include "util/ProjectChecks.h"

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "Engine.h"
#include "Project.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderBuilder.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderVariantCompiler.h"
#include "util/ProjectUtils.h"

#include <gtest/gtest.h>

#include "support/PosixCompat.h"
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace ProjectChecksShaderLogTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

TEST(ProjectChecksShaderLog, MissingIncludeNamesTheInclude){
    const nlohmann::json errors = ProjectChecks::parseShaderLog(
        "ERROR: shaders/toonish.frag:41: 'decodeNormalMap' : no matching overloaded function found\n"
        "ERROR: shaders/toonish.frag:52: 'undefinedThing' : undeclared identifier\n");
    ASSERT_EQ(errors.size(), 2u);
    const std::string first = errors[0].value("message", std::string());
    EXPECT_NE(first.find("no matching overloaded function found"), std::string::npos) << first;
    EXPECT_NE(first.find("#include \"includes/normal_map.glsl\""), std::string::npos) << first;
    EXPECT_EQ(errors[0].value("line", 0), 41);
    // a name no include defines keeps the compiler's text alone
    EXPECT_EQ(errors[1].value("message", std::string()), "'undefinedThing' : undeclared identifier");
}

// a custom shader is read from its project: without one the error says where to compile it
TEST(ProjectChecksShaderLog, CustomShaderWithoutProjectNamesTheFix){
    const uint16_t customId = ShaderPool::registerCustomShader("shaders/NoProjectFork");
    ShaderBuilder builder;
    try {
        (void)builder.buildShaderForExport(ShaderPool::getShaderKey(ShaderType::MESH, 0, customId), nullptr, ShaderBackend::GLES3);
        ADD_FAILURE() << "a custom shader built without a project";
    } catch (const std::runtime_error& e) {
        const std::string what = e.what();
        EXPECT_NE(what.find("shaders/NoProjectFork"), std::string::npos) << what;
        EXPECT_NE(what.find("open the project"), std::string::npos) << what;
        EXPECT_NE(what.find("check_shader"), std::string::npos) << what;
    }
}

// ---- forks of the library shaders on a headless project

struct ShaderForkHeadless {
    std::unique_ptr<Project> project;
    std::map<std::string, std::string> forks;   // library name -> fork base
};

ShaderForkHeadless& shaderForkHeadless() {
    static ShaderForkHeadless h = []() {
        ShaderForkHeadless out;
        const fs::path root = fs::temp_directory_path() / ("jasper-shader-fork-check-" + std::to_string(::getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "config");
        setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
        const fs::path dir = root / "project";
        fs::create_directories(dir / ".jasperengine");
        fs::create_directories(dir / "shaders");
        std::ofstream(dir / "project.yaml") << "name: shaderforkcheck\n";
        AppSettings::initialize();
        out.project.reset(new Project());
        editor::test::useProjectPaths(out.project.get());
        Engine::pauseGameEvents(true);
        Engine::setAsyncLoading(false);
        if (!out.project->loadProject(dir, false)) throw std::runtime_error("the test project did not load");
        return out;
    }();
    if (h.project) {
        editor::test::useProjectPaths(h.project.get());
        // fork files are read through the reader the last project load installed: another file's
        // project loaded since read this project's forks from its own folder (#1354: in seed
        // 7087's third iteration every fork check failed). This project's, and no manifest read
        // through another one's
        const Project* project = h.project.get();
        ShaderManifests::setForkReader([project](const std::string& relativePath, std::string& content) {
            return project->readShaderFile(relativePath, content);
        });
        ShaderManifests::clearForks();
    }
    return h;
}

// The forks a test writes under its own names leave with it: left in the shared project, a second
// run's fork found its target there and was refused (#1354)
struct ForksOfTheTest {
    std::vector<fs::path> paths;
    ~ForksOfTheTest() {
        std::error_code ec;
        for (const fs::path& path : paths) fs::remove_all(path, ec);
    }
};

// library:<name> forked to shaders/<forkName> as fork_shader writes it (ForkShaderCmd: the plan
// and its files), the .frag passed through `edit` first; its base, "" with a test failure. With
// `owner`, its files are removed when the owner goes
std::string forkLibraryShader(const std::string& name, ShaderType type, const std::string& forkName,
                              const std::function<void(std::string&)>& edit = nullptr, ForksOfTheTest* owner = nullptr) {
    Project* project = shaderForkHeadless().project.get();
    ProjectUtils::ShaderForkPlan plan = ProjectUtils::prepareShaderFork(project, type, "shaders", forkName, false, "library:" + name);
    if (!plan.valid) {
        ADD_FAILURE() << "fork of library:" << name << ": " << plan.error;
        return {};
    }
    if (edit) edit(plan.fragContent);
    if (!ProjectUtils::writeShaderFork(plan)) {
        ADD_FAILURE() << "fork of library:" << name << " not written";
        return {};
    }
    if (owner) {
        if (!plan.forkDirPath.empty()) owner->paths.push_back(plan.forkDirPath);
        owner->paths.push_back(plan.vertPath);
        owner->paths.push_back(plan.fragPath);
        for (const ProjectUtils::ShaderForkPlan::IncludeFile& include : plan.includeFiles) owner->paths.push_back(include.path);
    }
    return plan.base;
}

// the unedited fork of library:<name>, written once for every test
std::string libraryFork(const std::string& name, ShaderType type) {
    std::map<std::string, std::string>& forks = shaderForkHeadless().forks;
    auto it = forks.find(name);
    if (it == forks.end()) it = forks.emplace(name, forkLibraryShader(name, type, name)).first;
    return it->second;
}

// a mesh fork is drawn as its colour variant (RenderSystem::getSubmeshShaderReference), the rest by
// their base
std::string drawnReference(const std::string& base, ShaderType type, const std::vector<std::string>& features = {}) {
    return type == ShaderType::MESH ? ShaderReference::getColorVariantReference(base, features, MaterialBlendMode::AUTO)
                                    : ShaderReference::withFeatures(base, features);
}

// the error findings of the editor's shader check of `reference` (check_shader), one a line
std::string shaderCheckErrors(const std::string& reference, ShaderType type, std::optional<ShaderBackend> backend) {
    Project* project = shaderForkHeadless().project.get();
    ProjectChecks::ShaderUse use{reference, static_cast<int>(type)};
    const ShaderKey key = ProjectChecks::prepareShaderCheck(project, use);
    const ProjectChecks::ShaderCheck check = ProjectChecks::runShaderCheck(project, use, key, nullptr, backend);
    std::string errors;
    for (const ProjectChecks::Finding& finding : check.findings) {
        if (finding.severity == "error") errors += finding.path + ":" + std::to_string(finding.line) + ": " + finding.message + "\n";
    }
    if (!check.ok && errors.empty()) errors = check.log.empty() ? std::string("failed without a finding\n") : check.log;
    return errors;
}

// every library shader, forked and left as it is, passes the check for `backend`
void expectEveryLibraryForkPasses(ShaderBackend backend) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    ASSERT_TRUE(shaderForkHeadless().project);
    size_t checked = 0;
    for (const std::string& name : ShaderManifests::getLibraryShaderNames()) {
        const std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get("library:" + name);
        if (!manifest || !manifest->present) {
            ADD_FAILURE() << "library:" << name << " has no manifest";
            continue;
        }
        const std::string base = libraryFork(name, manifest->type);
        if (base.empty()) continue;
        EXPECT_EQ(shaderCheckErrors(drawnReference(base, manifest->type), manifest->type, backend), "")
            << "a fresh fork of library:" << name << " (" << ShaderPool::getShaderBackendCliToken(backend) << ")";
        checked++;
    }
    EXPECT_GT(checked, 0u);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForOpenGl) {
    expectEveryLibraryForkPasses(ShaderBackend::GLCore);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForOpenGlEs) {
    expectEveryLibraryForkPasses(ShaderBackend::GLES3);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForD3D11) {
    expectEveryLibraryForkPasses(ShaderBackend::D3D11);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForMetalMacOs) {
    expectEveryLibraryForkPasses(ShaderBackend::MetalMacOS);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForMetalIos) {
    expectEveryLibraryForkPasses(ShaderBackend::MetalIOS);
}

TEST(ProjectChecksShaderForkSlow, EveryLibraryForkPassesForVulkan) {
    expectEveryLibraryForkPasses(ShaderBackend::Vulkan);
}

// the library reference itself as check_shader resolves it, and the sprite fork with its palette on
TEST(ProjectChecksShaderForkSlow, SpritePaletteRowsFollowTheirFeatures) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    ASSERT_TRUE(shaderForkHeadless().project);
    EXPECT_EQ(shaderCheckErrors(drawnReference("library:sprite", ShaderType::MESH), ShaderType::MESH, std::nullopt), "")
        << "library:sprite without features";
    const std::string base = libraryFork("sprite", ShaderType::MESH);
    ASSERT_FALSE(base.empty());
    EXPECT_EQ(shaderCheckErrors(drawnReference(base, ShaderType::MESH), ShaderType::MESH, std::nullopt), "") << "the fork, no features";
    EXPECT_EQ(shaderCheckErrors(drawnReference(base, ShaderType::MESH, {"PALETTE_SWAP"}), ShaderType::MESH, std::nullopt), "")
        << "the fork with Palette Swap: includes/palette.glsl declares the textures";
}

// a @palette whose textures the shader does not declare still fails, whenever the binding is read
TEST(ProjectChecksShaderForkSlow, PaletteWithoutItsTexturesFails) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    ASSERT_TRUE(shaderForkHeadless().project);
    const std::string anchor = "// @name \"Unlit\"\n";
    auto addLines = [&anchor](const std::string& lines) {
        return [anchor, lines](std::string& frag) {
            const size_t at = frag.find(anchor);
            ASSERT_NE(at, std::string::npos) << "library:unlit's @name line";
            frag.insert(at + anchor.size(), lines);
        };
    };
    const std::string expected = "@palette 'u_palette' needs the texture2D 'u_paletteCells'";
    ForksOfTheTest forks;

    // always read
    const std::string always = forkLibraryShader("unlit", ShaderType::MESH, "palette_always",
                                                 addLines("// @palette u_palette \"Palette\"\n"), &forks);
    ASSERT_FALSE(always.empty());
    const std::string alwaysErrors = shaderCheckErrors(drawnReference(always, ShaderType::MESH), ShaderType::MESH, std::nullopt);
    EXPECT_NE(alwaysErrors.find(expected), std::string::npos) << alwaysErrors;

    // behind a feature: fine while it is off, an error once it is on
    const std::string gated = forkLibraryShader("unlit", ShaderType::MESH, "palette_gated",
                                                addLines("// @feature PAL \"Palette\"\n// @palette u_palette \"Palette\" feature=PAL\n"), &forks);
    ASSERT_FALSE(gated.empty());
    EXPECT_EQ(shaderCheckErrors(drawnReference(gated, ShaderType::MESH), ShaderType::MESH, std::nullopt), "") << "PAL off";
    const std::string onErrors = shaderCheckErrors(drawnReference(gated, ShaderType::MESH, {"PAL"}), ShaderType::MESH, std::nullopt);
    EXPECT_NE(onErrors.find(expected), std::string::npos) << onErrors;
}

// a line of code above the manifest: the check's findings say why the link failed, and the fix
TEST(ProjectChecksShaderForkSlow, ManifestBelowTheCodeIsReported) {
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    ASSERT_TRUE(shaderForkHeadless().project);
    ForksOfTheTest forks;
    const std::string base = forkLibraryShader("unlit", ShaderType::MESH, "code_first", [](std::string& frag) {
        ASSERT_EQ(frag.rfind("#version 450\n\n// @shader mesh\n", 0), 0u) << "library:unlit's first lines";
        frag.insert(13, "const float codeFirst = 1.0;\n");
    }, &forks);
    ASSERT_FALSE(base.empty());
    Project* project = shaderForkHeadless().project.get();
    ProjectChecks::ShaderUse use{drawnReference(base, ShaderType::MESH), static_cast<int>(ShaderType::MESH)};
    const ShaderKey key = ProjectChecks::prepareShaderCheck(project, use);
    const ProjectChecks::ShaderCheck check = ProjectChecks::runShaderCheck(project, use, key, nullptr, std::nullopt);
    std::string findings;
    int reported = 0;
    for (const ProjectChecks::Finding& finding : check.findings) {
        findings += finding.path + ":" + std::to_string(finding.line) + ": " + finding.severity + ": " + finding.message + "\n";
        if (finding.line == 4 && finding.severity == "warning" && finding.path.find("code_first.frag") != std::string::npos &&
                finding.message.find("@shader is after the first line of code (line 2)") != std::string::npos &&
                finding.message.find("move the shader's // @ lines above it") != std::string::npos) {
            reported++;
        }
    }
    // once: a check that compiles lists the manifest's findings, one that fails lists them after its error
    EXPECT_EQ(reported, 1) << findings;
}

}  // namespace ProjectChecksShaderLogTest_cpp
