// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S90 R1-R3, AC1: the .procmat kind over S23's graph model.

#include "../../procmat/NodeLibrary.h"
#include "../../procmat/PassPlanner.h"
#include "../../procmat/ProceduralBake.h"
#include "../../procmat/ProceduralMaterialKind.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

namespace GraphProcMatTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor::procmat;
// its own name: another Json is in sight in some unity units
using GraphProcMatJson = jasperengine::editor::procmat::Json;

namespace {

    const char* SAMPLE = R"({
  "formatVersion": 1,
  "kind": "procedural_material",
  "kindVersion": 1,
  "nextId": 5,
  "nodes": [
    {
      "id": "n1",
      "type": "perlin",
      "position": [0, 0],
      "params": {
        "scale_x": 8,
        "seed": 3
      }
    },
    {
      "id": "n2",
      "type": "blend",
      "position": [200, 0],
      "params": {
        "blend_type": "multiply"
      },
      "anUnknownNodeKey": true
    },
    {
      "id": "n3",
      "type": "material_output",
      "position": [400, 0],
      "params": {}
    }
  ],
  "edges": [
    {
      "id": "e4",
      "from": {
        "node": "n1",
        "port": "output"
      },
      "to": {
        "node": "n3",
        "port": "roughness"
      }
    }
  ],
  "variables": [],
  "groups": [],
  "viewport": {
    "offset": [0, 0],
    "zoom": 1.0
  },
  "metadata": {},
  "guid": "0123456789abcdef0123456789abcdef",
  "anUnknownFileKey": {"kept": [1, 2, 3]}
}
)";

    class GraphProcMatTest : public ::testing::Test {
    protected:
        void SetUp() override {
            library = NodeLibrary::shipped();
            ASSERT_TRUE(library);
            graph::GraphRegistry::get().registerKind(makeProceduralMaterialKind(library));
        }
        void TearDown() override { graph::GraphRegistry::get().unregisterKind(PROCEDURAL_MATERIAL_KIND); }

        std::vector<std::string> paramIssues(const char* type, const graph::Json& params) {
            graph::Graph file;
            file.kind = PROCEDURAL_MATERIAL_KIND;
            graph::Node node;
            node.id = "n1";
            node.type = type;
            node.params = params;
            file.nodes.push_back(std::move(node));
            std::vector<std::string> codes;
            for (const graph::Issue& issue : graph::validate(file)) {
                if (issue.severity == graph::Severity::Error) codes.push_back(issue.code);
            }
            return codes;
        }

        std::shared_ptr<const NodeLibrary> library;
    };

}

TEST_F(GraphProcMatTest, RoundTripsByteIdentically) {
    graph::LoadReport report;
    const graph::Graph first = graph::load(SAMPLE, report);
    ASSERT_TRUE(report.ok) << report.error;
    EXPECT_FALSE(report.unknownKind);
    EXPECT_EQ(report.migratedFrom, 0);
    const std::string written = graph::save(first);
    graph::LoadReport again;
    const graph::Graph second = graph::load(written, again);
    ASSERT_TRUE(again.ok);
    EXPECT_EQ(graph::save(second), written);
    EXPECT_NE(written.find("\"guid\": \"0123456789abcdef0123456789abcdef\""), std::string::npos) << "R1: the GUID is in the file";
    EXPECT_NE(written.find("anUnknownFileKey"), std::string::npos) << "R40: unknown keys stay at file level";
    EXPECT_NE(written.find("anUnknownNodeKey"), std::string::npos);
}

TEST_F(GraphProcMatTest, MigratesFromAnOlderKindVersion) {
    // the kind as a later build would have it: version 2, where perlin's scale_x was renamed
    graph::GraphKindDesc kind = makeProceduralMaterialKind(library);
    kind.kindVersion = 2;
    kind.migrations.push_back({2, [](graph::Json& file) {
        for (graph::Json& node : file["nodes"]) {
            if (node.value("type", std::string()) != "perlin") continue;
            node["params"]["scale_u"] = node["params"]["scale_x"];
            node["params"].erase("scale_x");
        }
    }});
    graph::GraphRegistry::get().registerKind(std::move(kind));

    graph::LoadReport report;
    const graph::Graph file = graph::load(SAMPLE, report);
    ASSERT_TRUE(report.ok) << report.error;
    EXPECT_EQ(report.migratedFrom, 1);
    EXPECT_EQ(file.kindVersion, 2);
    const graph::Node* perlin = file.findNode("n1");
    ASSERT_TRUE(perlin);
    EXPECT_EQ(perlin->params.value("scale_u", 0.0), 8.0);
    EXPECT_FALSE(perlin->params.contains("scale_x"));
}

TEST_F(GraphProcMatTest, TheCatalogComesFromTheDescriptors) {
    auto kind = graph::GraphRegistry::get().kindForExtension(".procmat");
    ASSERT_TRUE(kind);
    EXPECT_EQ(kind->id, "procedural_material");
    EXPECT_EQ(kind->kindVersion, 1);
    EXPECT_TRUE(kind->acyclic);
    EXPECT_EQ(kind->nodeTypes.size(), library->descriptors().size() + 2 - NodeLibrary::leftOutNodes().size()) << "the descriptors, material_output and buffer";

    const graph::NodeTypeDesc* perlin = graph::GraphRegistry::nodeType(*kind, "perlin");
    ASSERT_TRUE(perlin);
    EXPECT_EQ(perlin->displayName, "Value") << "the catalog's name wins over the descriptor's";
    EXPECT_EQ(perlin->category, "Noise");
    ASSERT_EQ(perlin->ports.size(), 1u);
    EXPECT_EQ(perlin->ports[0].id, "output");
    EXPECT_EQ(perlin->ports[0].type, "f");
    const auto scale = std::find_if(perlin->params.begin(), perlin->params.end(), [](const graph::ParamDesc& param) { return param.name == "scale_x"; });
    ASSERT_NE(scale, perlin->params.end());
    EXPECT_EQ(scale->kind, "float");
    EXPECT_EQ(scale->min, 1.0);
    EXPECT_EQ(scale->max, 32.0);

    const graph::NodeTypeDesc* blend = graph::GraphRegistry::nodeType(*kind, "blend");
    ASSERT_TRUE(blend);
    const auto mode = std::find_if(blend->params.begin(), blend->params.end(), [](const graph::ParamDesc& param) { return param.name == "blend_type"; });
    ASSERT_NE(mode, blend->params.end());
    // a file names enum values; the descriptor stores its default as an index
    const GraphProcMatJson* descriptor = library->descriptor("blend");
    ASSERT_NE(descriptor, nullptr);
    const GraphProcMatJson& definition = *std::find_if((*descriptor)["parameters"].begin(), (*descriptor)["parameters"].end(), [](const GraphProcMatJson& p) { return p["name"] == "blend_type"; });
    EXPECT_EQ(mode->defaultValue, enumValueIds(definition).at(definition["default"].get<size_t>()));
    EXPECT_NE(std::find(mode->enumValues.begin(), mode->enumValues.end(), "hard_light"), mode->enumValues.end());

    EXPECT_TRUE(graph::GraphRegistry::canConnect(kind.get(), "f", "rgba")) << "the library's own conversion";
    EXPECT_FALSE(graph::GraphRegistry::canConnect(kind.get(), "sdf2d", "tex3d"));
}

TEST_F(GraphProcMatTest, AGenericNodesPortsFollowItsSize) {
    auto kind = graph::GraphRegistry::get().kind(PROCEDURAL_MATERIAL_KIND);
    const graph::NodeTypeDesc* blend = graph::GraphRegistry::nodeType(*kind, "blend2");
    ASSERT_TRUE(blend);
    ASSERT_TRUE(blend->dynamicPorts);
    const auto inputs = [&](int size) {
        std::vector<std::string> ids;
        for (const graph::Port& port : blend->dynamicPorts(graph::Json{{"generic_size", size}})) {
            if (port.direction == graph::PortDirection::In) ids.push_back(port.id);
        }
        return ids;
    };
    const auto two = inputs(2);
    EXPECT_NE(std::find(two.begin(), two.end(), "l2"), two.end());
    const std::vector<std::string> one = inputs(1);
    EXPECT_EQ(std::find(one.begin(), one.end(), "l2"), one.end());
}

TEST_F(GraphProcMatTest, AValueOfTheWrongTypeIsAnError) {
    const std::vector<std::string> paramType = {"param-type"};
    EXPECT_TRUE(paramIssues("perlin", {{"scale_x", 8}}).empty());
    // R3: text is what could reach GLSL, and a float field takes numbers only
    EXPECT_EQ(paramIssues("perlin", {{"scale_x", "1.0); return vec4(0.0); //"}}), paramType);
    EXPECT_EQ(paramIssues("perlin", {{"scale_x", "$(expr:1+1)"}}), paramType);
    EXPECT_EQ(paramIssues("perlin", {{"scale_x", true}}), paramType);
    EXPECT_EQ(paramIssues("perlin", {{"seed", 1.5}}), paramType);
    EXPECT_EQ(paramIssues("blend", {{"blend_type", "not_a_mode"}}), std::vector<std::string>{"param-range"}) << "S23's strict check, once";
    EXPECT_EQ(paramIssues("blend", {{"blend_type", 99}}), paramType);
    EXPECT_TRUE(paramIssues("blend", {{"blend_type", "multiply"}}).empty());
    EXPECT_TRUE(paramIssues("blend", {{"blend_type", 2}}).empty());
    EXPECT_EQ(paramIssues("colorize", {{"gradient", "red"}}), paramType);
    graph::Json keys = graph::Json::array();
    for (int i = 0; i < 33; i++) keys.push_back({{"pos", i / 33.0}, {"r", 0}, {"g", 0}, {"b", 0}, {"a", 1}});
    EXPECT_EQ(paramIssues("colorize", {{"gradient", {{"points", keys}}}}), paramType) << "R26: at most 32 keys";
    keys.erase(keys.size() - 1);
    EXPECT_TRUE(paramIssues("colorize", {{"gradient", {{"points", keys}}}}).empty());
}

TEST_F(GraphProcMatTest, APlanRefusesWhatTheValidationOnlyWarnsAbout) {
    graph::Graph file;
    file.kind = PROCEDURAL_MATERIAL_KIND;
    graph::Node node;
    node.id = "n1";
    node.type = "perlin";
    node.params = {{"scale_x", 1000}};
    file.nodes.push_back(node);
    PassPlan plan;
    std::string error;
    PlanOptions options;
    options.size = 64;
    EXPECT_FALSE(planGraph(file, library, {{"out", "n1", "output"}}, options, plan, error));
    EXPECT_NE(error.find("outside its range"), std::string::npos) << error;
    file.nodes[0].params = {{"scale_x", 8}};
    error.clear();
    EXPECT_TRUE(planGraph(file, library, {{"out", "n1", "output"}}, options, plan, error)) << error;
}

TEST_F(GraphProcMatTest, AStoredVersionThisBuildLacksIsRefused) {
    // R2: drawing it with today's code would change its look silently
    graph::Graph file;
    file.kind = PROCEDURAL_MATERIAL_KIND;
    graph::Node node;
    node.id = "n1";
    node.type = "perlin";
    node.passthrough = {{"typeVersion", 2}};
    file.nodes.push_back(node);
    bool found = false;
    for (const graph::Issue& issue : graph::validate(file)) found = found || (issue.code == "param-type" && issue.message.find("version") != std::string::npos);
    EXPECT_TRUE(found);
    PassPlan plan;
    std::string error;
    PlanOptions options;
    options.size = 64;
    EXPECT_FALSE(planGraph(file, library, {{"out", "n1", "output"}}, options, plan, error));
    file.nodes[0].passthrough = {{"typeVersion", 1}};
    EXPECT_TRUE(planGraph(file, library, {{"out", "n1", "output"}}, options, plan, error)) << error;
}

TEST_F(GraphProcMatTest, EveryCatalogPresetIsAValidNode) {
    // what Assets > Create and the search would place: an entry's values pass the check they will meet
    int checked = 0;
    for (const auto& [id, descriptor] : library->descriptors()) {
        const GraphProcMatJson* entry = library->catalogEntry(id);
        if (!entry || !entry->contains("parameters")) continue;
        graph::Node node;
        node.id = "n1";
        node.type = id;
        for (auto it = (*entry)["parameters"].begin(); it != (*entry)["parameters"].end(); ++it) {
            // a preset's enum is an index, and only the graph's own values are ranges to hold
            node.params[it.key()] = *it;
        }
        for (const std::string& problem : checkNodeParameters(descriptor, node, false)) ADD_FAILURE() << id << ": " << problem;
        checked++;
    }
    EXPECT_GT(checked, 150) << "the catalog has presets for most nodes";
}

TEST_F(GraphProcMatTest, AMisspelledParameterIsAnErrorWithASuggestion) {
    // R28: the kind is strict, so edit_graph refuses what validate reports as an error
    auto kind = graph::GraphRegistry::get().kind(PROCEDURAL_MATERIAL_KIND);
    ASSERT_TRUE(kind);
    EXPECT_TRUE(kind->strictParams);
    graph::Graph file;
    file.kind = PROCEDURAL_MATERIAL_KIND;
    graph::Node node;
    node.id = "n1";
    node.type = "perlin";
    node.params = {{"scale_z", 8}};
    file.nodes.push_back(node);
    const std::vector<graph::Issue> issues = graph::validate(file);
    const auto unknown = std::find_if(issues.begin(), issues.end(), [](const graph::Issue& issue) { return issue.code == "unknown-param"; });
    ASSERT_NE(unknown, issues.end());
    EXPECT_EQ(unknown->severity, graph::Severity::Error);
    EXPECT_NE(unknown->suggestion.find("scale_x"), std::string::npos) << unknown->suggestion;
    file.nodes[0].params = {{"scale_x", 1000}};
    bool range = false;
    for (const graph::Issue& issue : graph::validate(file)) range = range || (issue.code == "param-range" && issue.severity == graph::Severity::Error);
    EXPECT_TRUE(range) << "out of range is an error too";
}

TEST_F(GraphProcMatTest, ShapesAndImagesHaveBounds) {
    // R3: every number that becomes a cast, a table or a loop in GLSL has a range a file cannot leave
    const std::vector<std::string> paramType = {"param-type"};
    const auto image = [](double w, double h, double bpp, graph::Json px, size_t colors) {
        graph::Json palette = graph::Json::array();
        for (size_t i = 0; i < colors; i++) palette.push_back({{"r", 0}, {"g", 0}, {"b", 0}, {"a", 1}});
        return graph::Json{{"w", w}, {"h", h}, {"bpp", bpp}, {"pl", palette}, {"px", px}};
    };
    EXPECT_TRUE(paramIssues("pixels", {{"pixels", image(8, 8, 1, {42, 42}, 2)}}).empty()) << "the library's own default";
    EXPECT_EQ(paramIssues("pixels", {{"pixels", image(1e300, 8, 1, {42, 42}, 2)}}), paramType);
    EXPECT_EQ(paramIssues("pixels", {{"pixels", image(8, 8, 1, {42}, 2)}}), paramType) << "too few words";
    EXPECT_EQ(paramIssues("pixels", {{"pixels", image(8, 8, 1, {1e300, 42}, 2)}}), paramType);
    EXPECT_EQ(paramIssues("pixels", {{"pixels", image(4, 4, 2, {3}, 2)}}), paramType) << "pixel 0 is colour 3 of 2";
    EXPECT_EQ(paramIssues("pixels", {{"pixels", image(4, 4, 1, {0}, 3)}}), paramType) << "3 colours in 1 bit";
    graph::Json points = graph::Json::array();
    for (int i = 0; i < 65; i++) points.push_back({{"x", 0}, {"y", 0}});
    EXPECT_EQ(paramIssues("sdpolygon", {{"polygon", {{"points", points}}}}), paramType);
    const graph::Json corners = graph::Json::array({{{"x", 0}, {"y", 0}}, {{"x", 1}, {"y", 0}}, {{"x", 0}, {"y", 1}}, {{"x", 1}, {"y", 1}}});
    EXPECT_TRUE(paramIssues("distort", {{"lattice", {{"points", corners}, {"size", {{"x", 1}, {"y", 1}}}}}}).empty());
    EXPECT_EQ(paramIssues("distort", {{"lattice", {{"points", corners}, {"size", {{"x", 1e300}, {"y", 1}}}}}}), paramType);
    EXPECT_EQ(paramIssues("distort", {{"lattice", {{"points", corners}, {"size", {{"x", 2}, {"y", 1}}}}}}), paramType) << "6 points for 2 x 1";
    // a generic node's ports from a huge size: clamped as a number, never cast first
    const graph::NodeTypeDesc* blend = graph::GraphRegistry::nodeType(*graph::GraphRegistry::get().kind(PROCEDURAL_MATERIAL_KIND), "blend2");
    ASSERT_TRUE(blend && blend->dynamicPorts);
    EXPECT_FALSE(blend->dynamicPorts(graph::Json{{"generic_size", 1e300}}).empty());
}

// ---- #607: a hand-edited file is checked as a bake will read it, when it is read

namespace {

    // a .procmat as a hand edit leaves it, read as every reader of a file reads it
    graph::Graph graphProcMatFile(const graph::Json& nodes, const graph::Json& edges) {
        const graph::Json file = {{"formatVersion", 1}, {"kind", PROCEDURAL_MATERIAL_KIND}, {"kindVersion", 1}, {"nextId", 20}, {"nodes", nodes}, {"edges", edges}};
        graph::LoadReport report;
        graph::Graph loaded = graph::load(file.dump(), report);
        EXPECT_TRUE(report.ok) << "a load never refuses a graph for what it says: " << report.error;
        return loaded;
    }

    graph::Json graphProcMatEdge(const char* id, const char* fromNode, const std::string& fromPort, const char* toNode, const std::string& toPort) {
        return {{"id", id}, {"from", {{"node", fromNode}, {"port", fromPort}}}, {"to", {{"node", toNode}, {"port", toPort}}}};
    }

    const graph::Issue* graphProcMatError(const std::vector<graph::Issue>& issues, const std::string& code) {
        for (const graph::Issue& issue : issues) {
            if (issue.code == code && issue.severity == graph::Severity::Error) return &issue;
        }
        return nullptr;
    }

    std::string graphProcMatCodes(const std::vector<graph::Issue>& issues) {
        std::string codes;
        for (const graph::Issue& issue : issues) codes += std::string(codes.empty() ? "" : ", ") + graph::severityName(issue.severity) + " " + issue.code + ": " + issue.message;
        return codes;
    }

    std::string graphProcMatOutPort(const NodeLibrary& library, const char* type) {
        for (const graph::Port& port : nodePorts(*library.descriptor(type), 1)) {
            if (port.direction == graph::PortDirection::Out) return port.id;
        }
        return {};
    }

}

// The kinds S23's validation already refused on main, pinned at the file readers' layer (the watcher's
// import, write_file, get_graph and validate_graph, check, bake all read a file through validateFile): each
// is an error when the file is read, not first at bake
TEST_F(GraphProcMatTest, HandEditedGraphsAreErrorsWhenRead) {
    const graph::Json output = {{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}};
    const graph::Json toOutput = graph::Json::array({graphProcMatEdge("e1", "n1", "output", "out", "base_color")});
    struct Case {
        const char* what;
        graph::Graph file;
        const char* code;
        const char* node;
    };
    const std::string blendOut = graphProcMatOutPort(*library, "blend");
    const std::string circleOut = graphProcMatOutPort(*library, "sdcircle");
    std::vector<Case> cases;
    cases.push_back({"an unknown node type", graphProcMatFile({{{"id", "n1"}, {"type", "perln"}}, output}, toOutput), "unknown-node-type", "n1"});
    cases.push_back({"a connection to a node that is gone",
                     graphProcMatFile({{{"id", "n1"}, {"type", "perlin"}}, output}, graph::Json::array({graphProcMatEdge("e1", "n9", "output", "out", "base_color")})), "dangling-edge", "n9"});
    cases.push_back({"a connection to a port that is not there",
                     graphProcMatFile({{{"id", "n1"}, {"type", "perlin"}}, output}, graph::Json::array({graphProcMatEdge("e1", "n1", "output", "out", "colour")})), "dangling-edge", "out"});
    cases.push_back({"a connection of the wrong type",
                     graphProcMatFile({{{"id", "n1"}, {"type", "sdcircle"}}, output}, graph::Json::array({graphProcMatEdge("e1", "n1", circleOut, "out", "base_color")})), "type-mismatch", "out"});
    cases.push_back({"a cycle", graphProcMatFile({{{"id", "n1"}, {"type", "blend"}}, {{"id", "n2"}, {"type", "blend"}}, output},
                                                 {graphProcMatEdge("e1", "n1", blendOut, "n2", "s1"), graphProcMatEdge("e2", "n2", blendOut, "n1", "s1"),
                                                  graphProcMatEdge("e3", "n2", blendOut, "out", "base_color")}),
                     "cycle", "n1"});
    cases.push_back({"a parameter out of range (the game's perlin scale_x)",
                     graphProcMatFile({{{"id", "n1"}, {"type", "perlin"}, {"params", {{"scale_x", 100}}}}, output}, toOutput), "param-range", "n1"});
    cases.push_back({"an unknown parameter key", graphProcMatFile({{{"id", "n1"}, {"type", "perlin"}, {"params", {{"scale_q", 1}}}}, output}, toOutput),
                     "unknown-param", "n1"});
    for (const Case& c : cases) {
        const std::vector<graph::Issue> issues = graph::validateFile(c.file);
        const graph::Issue* error = graphProcMatError(issues, c.code);
        ASSERT_TRUE(error) << c.what << ": " << graphProcMatCodes(issues);
        EXPECT_EQ(error->nodeId, c.node) << c.what;
    }
}

// What only the bake refused on main (its plan), now an error of the file as read; an edit's validation
// never plans (S90 R7), so it stays out of it
TEST_F(GraphProcMatTest, WhatTheBakeRefusesIsAnErrorWhenAFileIsRead) {
    const graph::Graph noOutput = graphProcMatFile(graph::Json::array({{{"id", "n1"}, {"type", "perlin"}}}), graph::Json::array());
    const graph::Graph unconnected = graphProcMatFile({{{"id", "n1"}, {"type", "perlin"}}, {{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}}}, graph::Json::array());
    // a node that reads its input as a texture, with nothing on that input: validate only warns
    std::string reader, readerOut;
    for (const auto& [id, descriptor] : library->descriptors()) {
        if (NodeLibrary::leftOutReason(id)) continue;
        std::string required, out;
        std::set<std::string> defaulted;
        for (const graph::Json& input : expandedInputs(descriptor, 1)) {
            if (input.contains("default")) defaulted.insert(input.value("name", std::string()));
        }
        for (const graph::Port& port : nodePorts(descriptor, 1)) {
            // (an input with a default is required only when it is read as a texture)
            if (port.direction == graph::PortDirection::In && !port.optional && defaulted.count(port.id) && required.empty()) required = port.id;
            if (port.direction == graph::PortDirection::Out && out.empty() && (port.type == "rgba" || port.type == "rgb" || port.type == "f")) out = port.id;
        }
        if (required.empty() || out.empty()) continue;
        reader = id;
        readerOut = out;
        break;
    }
    ASSERT_FALSE(reader.empty()) << "the library has a node that reads an input as a texture";
    const graph::Graph textureless = graphProcMatFile({{{"id", "n1"}, {"type", reader}}, {{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}}},
                                                      graph::Json::array({graphProcMatEdge("e1", "n1", readerOut, "out", "base_color")}));
    // the planner names the node by its type only, and a second (unwired) node has it: `node` is best effort, absent here
    const graph::Graph twoReaders = graphProcMatFile({{{"id", "n1"}, {"type", reader}}, {{"id", "n2"}, {"type", reader}}, {{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}}},
                                                     graph::Json::array({graphProcMatEdge("e1", "n1", readerOut, "out", "base_color")}));
    struct Case {
        const char* what;
        const graph::Graph* file;
        const char* code;
        const char* node;
    };
    for (const Case& c : {Case{"no Material Output", &noOutput, "no-output", ""}, Case{"nothing on the Material Output", &unconnected, "no-output", "out"},
                          Case{"an input read as a texture left unconnected", &textureless, "does-not-bake", "n1"},
                          Case{"the same, with a second node of that type", &twoReaders, "does-not-bake", ""}}) {
        EXPECT_FALSE(graphProcMatError(graph::validate(*c.file), c.code)) << c.what << ": an edit's validation does not plan";
        const std::vector<graph::Issue> issues = graph::validateFile(*c.file);
        const graph::Issue* error = graphProcMatError(issues, c.code);
        ASSERT_TRUE(error) << c.what << ": " << graphProcMatCodes(issues);
        EXPECT_EQ(error->nodeId, c.node) << c.what << " (" << reader << "): " << error->message;
        EXPECT_FALSE(error->suggestion.empty()) << c.what << ": the error names the fix";
        // the bake's refusal is the same text, so the build's warning and check say what bake says
        const std::string text = graphErrorsText("assets/m.procmat", issues);
        EXPECT_NE(text.find(error->message), std::string::npos) << text;
        EXPECT_NE(text.find(error->suggestion), std::string::npos) << text;
    }
}

// Old graphs stay valid: the starter, the committed fixture and every catalog preset on a Material
// Output pass the file check; its cost is what a load pays (printed, not asserted)
TEST_F(GraphProcMatTest, ValidGraphsStayValidAndTheCheckIsCheap) {
    EXPECT_TRUE(graph::validateFile(starterProceduralMaterial("0123456789abcdef0123456789abcdef")).empty());
    const std::filesystem::path brick = std::filesystem::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/procmat-baked/assets/brick_wall.procmat";
    std::ifstream in(brick, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(text.empty()) << brick;
    graph::LoadReport report;
    const graph::Graph brickWall = graph::load(text, report);
    ASSERT_TRUE(report.ok) << report.error;
    const int runs = 20;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < runs; i++) {
        const std::vector<graph::Issue> issues = graph::validateFile(brickWall);
        if (i == 0) {
            EXPECT_TRUE(graphProcMatCodes(issues).empty()) << graphProcMatCodes(issues);
        }
    }
    const double brickMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / runs;
    std::printf("[ procmat ] validateFile(brick_wall.procmat, %zu nodes, %zu edges): %.3f ms\n", brickWall.nodes.size(), brickWall.edges.size(), brickMs);

    // every node type as the product adds it (edit_graph's and the window's addNode: the type's defaults, never a
    // catalog entry's values), on a Material Output: what a user's graph holds passes the build's check
    int checked = 0, needsInput = 0;
    double slowest = 0.0, total = 0.0;
    std::string slowestId;
    int ownParams = 0;
    for (const auto& [id, descriptor] : library->descriptors()) {
        if (NodeLibrary::leftOutReason(id)) continue;
        // its own parameters first, alone: a node the material check below skips still holds what addNode wrote
        graph::Graph alone = graphProcMatFile(graph::Json::array(), graph::Json::array());
        graph::apply(alone, {"addNode", {{"node", {{"type", id}, {"position", {0, 0}}}}}});
        for (const graph::Issue& issue : graph::validate(alone)) {
            if (issue.code == "param-range" || issue.code == "unknown-param") {
                ADD_FAILURE() << id << " as addNode makes it holds " << issue.code << ": " << issue.message;
            }
        }
        ownParams++;
        std::string out;
        bool required = false;
        for (const graph::Port& port : nodePorts(descriptor, 1)) {
            required = required || (port.direction == graph::PortDirection::In && !port.optional);
            if (port.direction == graph::PortDirection::Out && out.empty() && (port.type == "rgba" || port.type == "rgb" || port.type == "f")) out = port.id;
        }
        // a node that needs an input or draws no colour is no material by itself
        if (required || out.empty()) {
            needsInput++;
            continue;
        }
        graph::Graph file = graphProcMatFile(graph::Json::array({{{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}}}), graph::Json::array());
        const graph::GraphOp added = graph::apply(file, {"addNode", {{"node", {{"type", id}, {"position", {0, 0}}}}}});
        const std::string node = added.args.value("id", std::string());
        graph::apply(file, {"connect", {{"from", {{"node", node}, {"port", out}}}, {"to", {{"node", "out"}, {"port", "base_color"}}}}});
        start = std::chrono::steady_clock::now();
        const std::vector<graph::Issue> issues = graph::validateFile(file);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        total += ms;
        if (ms > slowest) {
            slowest = ms;
            slowestId = id;
        }
        for (const graph::Issue& issue : issues) {
            if (issue.severity == graph::Severity::Error) {
                ADD_FAILURE() << id << " as addNode makes it reports " << issue.code << ": " << issue.message;
            }
        }
        checked++;
    }
    EXPECT_EQ(ownParams, checked + needsInput) << "every node type's own parameters are checked";
    EXPECT_GT(checked, 100) << "most node types are a material by themselves";
    std::printf("[ procmat ] validateFile over %d node types as addNode makes them (%d need an input): %.1f ms in all, slowest %s %.3f ms\n", checked,
                needsInput, total, slowestId.c_str(), slowest);
}

// #607: a graph an older import's default went into (iching's columns 0, before the importer settled
// defaults inside their range: test_import_mm_nodes.py): the error names the node, the parameter, its
// range and the repair
TEST_F(GraphProcMatTest, AnOldOutOfRangeDefaultSaysItsRepair) {
    const graph::Graph old = graphProcMatFile({{{"id", "n1"}, {"type", "iching"}, {"params", {{"columns", 0}}}}, {{"id", "out"}, {"type", MATERIAL_OUTPUT_NODE}}},
                                              graph::Json::array({graphProcMatEdge("e1", "n1", graphProcMatOutPort(*library, "iching"), "out", "base_color")}));
    const std::vector<graph::Issue> issues = graph::validateFile(old);
    const graph::Issue* error = graphProcMatError(issues, "param-range");
    ASSERT_TRUE(error) << graphProcMatCodes(issues);
    EXPECT_EQ(error->nodeId, "n1");
    EXPECT_NE(error->message.find("'columns' = 0 is outside [2.0, 32.0]"), std::string::npos) << error->message;
    EXPECT_EQ(error->suggestion, "set 'columns' to a value in [2.0, 32.0]");
}

// The catalog entries whose values name parameters their type no longer has (arc_pavement's columns, blend2's
// amount, sdshow's cx, 29 types in all) never reach a file: addNode writes the type's own defaults
TEST_F(GraphProcMatTest, AStaleCatalogEntryNeverReachesAFile) {
    for (const char* id : {"arc_pavement", "blend2", "sdshow", "perlin"}) {
        const GraphProcMatJson* entry = library->catalogEntry(id);
        ASSERT_TRUE(entry && entry->contains("parameters")) << id;
        graph::Graph file = graphProcMatFile(graph::Json::array(), graph::Json::array());
        const graph::GraphOp added = graph::apply(file, {"addNode", {{"node", {{"type", id}, {"position", {0, 0}}}}}});
        const graph::Node* node = file.findNode(added.args.value("id", std::string()));
        ASSERT_TRUE(node) << id;
        const std::string saved = graph::save(file);
        for (auto it = node->params.begin(); it != node->params.end(); ++it) {
            const graph::NodeTypeDesc* type = graph::GraphRegistry::nodeType(*graph::GraphRegistry::get().kind(PROCEDURAL_MATERIAL_KIND), id);
            ASSERT_TRUE(type);
            EXPECT_TRUE(std::any_of(type->params.begin(), type->params.end(), [&](const graph::ParamDesc& p) { return p.name == it.key(); }))
                << id << " saved '" << it.key() << "', which its type does not declare: " << saved;
        }
        for (const graph::Issue& issue : graph::validate(file)) {
            EXPECT_NE(issue.code, "unknown-param") << id << ": " << issue.message;
        }
    }
}

}  // namespace GraphProcMatTest_cpp
