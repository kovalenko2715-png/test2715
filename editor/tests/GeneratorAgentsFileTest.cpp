// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The AGENTS.md the editor writes into a project (#519): a newer editor refreshes the file while it
// is still the editor's own unedited text; once people or agents edit it, or when it predates the
// marker, it belongs to the project and is never changed.

#include <gtest/gtest.h>

#include "Generator.h"
#include "support/TestTempDir.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace GeneratorAgentsFileTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;
namespace fs = std::filesystem;

namespace {

    std::string agentsRead(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    void agentsWrite(const fs::path& path, const std::string& text) {
        std::ofstream(path, std::ios::binary) << text;
    }

    // what writeAgentsFile writes into an empty project
    std::string freshAgentsText(const fs::path& project) {
        Generator::writeAgentsFile(project, project / ".jasperengine");
        return agentsRead(project / "AGENTS.md");
    }

}

TEST(GeneratorAgentsFile, AFreshFileCarriesTheMarker) {
    TestTempDir dir("agents-fresh");
    const std::string text = freshAgentsText(dir.path());
    EXPECT_EQ(text.rfind("# JasperEngine Project Context\n", 0), 0u);
    EXPECT_TRUE(Generator::isUneditedAgentsText(text));
    EXPECT_EQ(agentsRead(dir.path() / "CLAUDE.md"), "@AGENTS.md\n");
}

TEST(GeneratorAgentsFile, AnOlderEditorsUneditedFileIsRefreshed) {
    TestTempDir dir("agents-refresh");
    const std::string current = freshAgentsText(dir.path());
    // what an older editor wrote: its version and guide, closed by its own marker
    const std::string older = Generator::withAgentsMarker("# JasperEngine Project Context\n\nMade with JasperEngine Editor version `v0.0.1`.\n");
    agentsWrite(dir.path() / "AGENTS.md", older);
    Generator::writeAgentsFile(dir.path(), dir.path() / ".jasperengine");
    EXPECT_EQ(agentsRead(dir.path() / "AGENTS.md"), current);
}

TEST(GeneratorAgentsFile, AnEditedFileIsLeftAlone) {
    TestTempDir dir("agents-edited");
    const std::string current = freshAgentsText(dir.path());
    const std::string edited = "Our rule: no globals.\n" + current;
    EXPECT_FALSE(Generator::isUneditedAgentsText(edited));
    agentsWrite(dir.path() / "AGENTS.md", edited);
    Generator::writeAgentsFile(dir.path(), dir.path() / ".jasperengine");
    EXPECT_EQ(agentsRead(dir.path() / "AGENTS.md"), edited);

    // written before the marker existed: whether it was edited is unknown, so it stays
    const std::string legacy = "# JasperEngine Project Context\n\nMade with JasperEngine Editor version `7f48d7e8d`.\n";
    EXPECT_FALSE(Generator::isUneditedAgentsText(legacy));
    agentsWrite(dir.path() / "AGENTS.md", legacy);
    Generator::writeAgentsFile(dir.path(), dir.path() / ".jasperengine");
    EXPECT_EQ(agentsRead(dir.path() / "AGENTS.md"), legacy);
}

}  // namespace GeneratorAgentsFileTest_cpp
