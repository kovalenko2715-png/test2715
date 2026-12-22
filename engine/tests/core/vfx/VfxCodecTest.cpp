// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace VfxCodecTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;
namespace fs = std::filesystem;

namespace {

    fs::path repoDir(){
        return fs::path(JASPER_TEST_REPO_DIR);
    }

    std::string readText(const fs::path& path){
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    std::string describe(const std::vector<Issue>& issues){
        std::string text;
        for (const Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    const Issue* findIssue(const std::vector<Issue>& issues, const std::string& code){
        for (const Issue& i : issues){
            if (i.code == code) return &i;
        }
        return nullptr;
    }

    size_t countIssues(const std::vector<Issue>& issues, const std::string& code){
        size_t n = 0;
        for (const Issue& i : issues){
            if (i.code == code) n++;
        }
        return n;
    }

}

// AC1: a document with every v1 member and every field of every layer kind (each at a value that
// is not its default) reads without an issue and writes back to the same bytes
TEST(VfxCodec, RoundTripCanonical){
    const std::string text = readText(repoDir() / "engine/tests/core/fixtures/vfx/every_field_v1.vfx");
    ASSERT_FALSE(text.empty());
    VfxDocument doc;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
    EXPECT_TRUE(issues.empty()) << describe(issues);

    // every field of every kind holds a non-default value in some layer of that kind
    for (size_t t = 0; t < (size_t)LayerType::Count; t++){
        const LayerType type = (LayerType)t;
        std::set<std::string> seen;
        for (const auto& entry : doc.layers){
            if (entry.value.type != type) continue;
            for (const auto& value : entry.value.values)
                seen.insert(value.first);
        }
        for (const FieldDesc& field : fieldsOf(type))
            EXPECT_TRUE(seen.count(field.key)) << layerTypeKey(type) << "." << field.key << " is not covered by the fixture";
    }

    // a few values as typed reads
    const Layer* blade = doc.layers.find("b1");
    ASSERT_NE(blade, nullptr);
    EXPECT_EQ(blade->type, LayerType::Ribbon);
    EXPECT_FLOAT_EQ(numberOf(*blade, "width"), 1.1f);
    EXPECT_EQ(tokenOf(*blade, "gradient"), "main");
    EXPECT_EQ(placementMode(blade->placement), PlacementMode::Travelling);
    const Layer* dust = doc.layers.find("s2");
    ASSERT_NE(dust, nullptr);
    EXPECT_FALSE(dust->enabled);
    EXPECT_FALSE(dust->hasDuration);
    EXPECT_TRUE(dust->inlineEmitter.is_object());
    const Layer* sparks = doc.layers.find("s1");
    ASSERT_NE(sparks, nullptr);
    EXPECT_EQ(sparks->start.marker, "impact");
    EXPECT_FLOAT_EQ(sparks->start.offset, 0.02f);
    EXPECT_EQ(placementMode(sparks->placement), PlacementMode::Pinned);
    ASSERT_NE(doc.markers.find("impact"), nullptr);
    EXPECT_EQ(doc.markers.find("impact")->sound, "Sounds/slash_hit.soundevent");
    ASSERT_NE(doc.paths.find("flight"), nullptr);
    EXPECT_EQ(doc.paths.find("flight")->spline.knotCount(), 3u);
    ASSERT_NE(doc.exposed.find("power"), nullptr);
    EXPECT_EQ(doc.exposed.find("power")->targets[0].mode, TargetMode::Scale);
    EXPECT_TRUE(doc.loop);
    EXPECT_TRUE(doc.hasLibrary);
    EXPECT_EQ(doc.library.nameJa, "三日月斬り");

    const std::string written = VfxCodec::write(doc);
    EXPECT_EQ(written, text);
    VfxDocument again;
    std::vector<Issue> againIssues;
    ASSERT_TRUE(VfxCodec::read(written, again, againIssues)) << describe(againIssues);
    EXPECT_EQ(VfxCodec::write(again), written);
}

// AC1: members this build does not know survive a read and a write, in place
TEST(VfxCodec, KeepsUnknownMembers){
    const std::string text = R"({
  "format": "jasperengine.vfx", "version": 1, "duration": 1, "seed": 1,
  "markers": {"impact": {"time": 0.2, "label": "hit"}},
  "paths": {"arc": {"template": "arc", "radius": 2, "color": "#ff0000"}},
  "exposed": {"power": {"type": "float", "default": 1, "min": 0, "max": 2, "unit": "m"},
              "mood": {"type": "emotion", "default": "calm"}},
  "layers": {
    "r1": {"name": "R", "type": "ribbon", "order": 0, "start": 0, "duration": 0.5,
           "placement": {"path": "arc", "wobble": true}, "width": 0.3, "glowRadius": 3},
    "h1": {"name": "Holo", "type": "hologram", "order": 1, "start": 0, "flicker": [1, 2]}
  },
  "preview": {"figure": true, "grid": false},
  "futureRoot": {"a": [1, 2]}
})";
    VfxDocument doc;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
    for (const Issue& i : issues)
        EXPECT_FALSE(i.error) << describe(issues);
    EXPECT_EQ(countIssues(issues, "unknown_key"), 7u) << describe(issues);
    EXPECT_EQ(countIssues(issues, "unknown_type"), 2u) << describe(issues);
    const Issue* glow = nullptr;
    for (const Issue& i : issues){
        if (i.path == "layers.r1.glowRadius") glow = &i;
    }
    ASSERT_NE(glow, nullptr) << describe(issues);
    EXPECT_TRUE(glow->unknownKey);
    EXPECT_EQ(glow->layer, "r1");

    const Layer* holo = doc.layers.find("h1");
    ASSERT_NE(holo, nullptr);
    EXPECT_FALSE(holo->known());
    EXPECT_EQ(holo->unknownType, "hologram");

    const std::string written = VfxCodec::write(doc);
    const Json out = Json::parse(written);
    EXPECT_EQ(out["futureRoot"], Json::parse(R"({"a": [1, 2]})"));
    EXPECT_EQ(out["markers"]["impact"]["label"], "hit");
    EXPECT_EQ(out["paths"]["arc"]["color"], "#ff0000");
    EXPECT_EQ(out["exposed"]["power"]["unit"], "m");
    EXPECT_EQ(out["exposed"]["mood"]["type"], "emotion");
    EXPECT_EQ(out["exposed"]["mood"]["default"], "calm");
    EXPECT_EQ(out["layers"]["r1"]["glowRadius"], 3);
    EXPECT_EQ(out["layers"]["r1"]["placement"]["wobble"], true);
    EXPECT_EQ(out["layers"]["h1"]["type"], "hologram");
    EXPECT_EQ(out["layers"]["h1"]["flicker"], Json::parse("[1, 2]"));
    EXPECT_EQ(out["preview"]["grid"], false);
    // unknown members come after the known ones: the root's last member is the unknown one
    EXPECT_EQ(out.begin().key(), "format");
    EXPECT_EQ((--out.end()).key(), "futureRoot");

    // and a second round changes nothing
    VfxDocument again;
    std::vector<Issue> againIssues;
    ASSERT_TRUE(VfxCodec::read(written, again, againIssues));
    EXPECT_EQ(VfxCodec::write(again), written);
}

// AC2: a file of a newer version loads, says so, and is never saved over
TEST(VfxCodec, RefusesToSaveOverNewer){
    const int newer = VfxCodec::currentVersion() + 1;
    const std::string text = R"({"format": "jasperengine.vfx", "version": )" + std::to_string(newer) +
                             R"(, "duration": 2, "seed": 3, "layers": {"h1": {"name": "Hit", "type": "screen", "order": 0,
                             "start": 0, "duration": 0.25, "flashAmount": 0.5}}, "newThing": 1})";
    VfxDocument doc;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
    EXPECT_TRUE(doc.newerVersion);
    EXPECT_EQ(doc.fileVersion, newer);
    const Issue* issue = findIssue(issues, "version_newer");
    ASSERT_NE(issue, nullptr) << describe(issues);
    EXPECT_FALSE(issue->error);
    // what this build understands is there to look at
    ASSERT_NE(doc.layers.find("h1"), nullptr);
    EXPECT_FLOAT_EQ(numberOf(*doc.layers.find("h1"), "flashAmount"), 0.5f);

    std::string reason;
    EXPECT_FALSE(VfxCodec::canSave(doc, &reason));
    EXPECT_NE(reason.find("newer"), std::string::npos) << reason;

    // a file of this version saves
    VfxDocument current;
    std::vector<Issue> currentIssues;
    ASSERT_TRUE(VfxCodec::read(VfxCodec::write(VfxDocument()), current, currentIssues)) << describe(currentIssues);
    EXPECT_FALSE(current.newerVersion);
    EXPECT_TRUE(VfxCodec::canSave(current));
}

// R51, AC54: a Ribbon above 8,192 vertices is a validation error naming Strands and Segments
TEST(VfxCodec, RibbonVertexCap){
    VfxDocument doc;
    doc.duration = 1.0f;
    doc.paths.set("arc", makeTemplatePath("arc"));
    Layer ribbon;
    ribbon.id = "r1";
    ribbon.name = "Bolt";
    ribbon.type = LayerType::Ribbon;
    ribbon.hasPlacement = true;
    ribbon.placement.path = "arc";
    ASSERT_TRUE(setValue(ribbon, "strands", numberValue(24.0f)).ok);
    doc.layers.set("r1", ribbon);

    // 24 strands x (160 + 1) x 2 = 7,728: within the cap
    std::vector<Issue> issues;
    EXPECT_EQ(ribbonVertexCount(*doc.layers.find("r1")), 7728u);
    EXPECT_TRUE(validate(doc, issues)) << describe(issues);
    EXPECT_EQ(findIssue(issues, "ribbon_vertex_cap"), nullptr);

    // 24 x (200 + 1) x 2 = 9,648: refused, naming both fields
    ASSERT_TRUE(setValue(*doc.layers.find("r1"), "segments", numberValue(200.0f)).ok);
    issues.clear();
    EXPECT_FALSE(validate(doc, issues));
    const Issue* cap = findIssue(issues, "ribbon_vertex_cap");
    ASSERT_NE(cap, nullptr) << describe(issues);
    EXPECT_TRUE(cap->error);
    EXPECT_EQ(cap->layer, "r1");
    EXPECT_NE(cap->message.find("Strands"), std::string::npos) << cap->message;
    EXPECT_NE(cap->message.find("Segments"), std::string::npos) << cap->message;
    EXPECT_NE(cap->message.find("9648"), std::string::npos) << cap->message;

    // the cap holds through the file: written and read back, the error is the same
    VfxDocument back;
    std::vector<Issue> readIssues;
    ASSERT_TRUE(VfxCodec::read(VfxCodec::write(doc), back, readIssues)) << describe(readIssues);
    issues.clear();
    EXPECT_FALSE(validate(back, issues));
    EXPECT_NE(findIssue(issues, "ribbon_vertex_cap"), nullptr);
}

// D16: the reference slash and blast load and validate without a single issue, and are canonical
// (with the spark Particles layer M3 adds to each)
TEST(VfxCodec, ReferenceFixturesLoadClean){
    const struct {
        const char* file;
        size_t layers;
    } fixtures[] = {{"reference_slash.vfx", 4}, {"reference_blast.vfx", 5}};
    for (const auto& f : fixtures){
        SCOPED_TRACE(f.file);
        const std::string text = readText(repoDir() / "tools/fixtures/vfx" / f.file);
        ASSERT_FALSE(text.empty());
        VfxDocument doc;
        std::vector<Issue> issues;
        ASSERT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
        EXPECT_TRUE(issues.empty()) << describe(issues);
        EXPECT_TRUE(validate(doc, issues)) << describe(issues);
        EXPECT_TRUE(issues.empty()) << describe(issues);
        EXPECT_EQ(doc.layers.size(), f.layers);
        EXPECT_EQ(VfxCodec::write(doc), text);
    }
}

TEST(VfxCodec, FatalErrorsFailTheRead){
    VfxDocument doc;
    std::vector<Issue> issues;
    EXPECT_FALSE(VfxCodec::read("{\"format\": ", doc, issues));
    ASSERT_FALSE(issues.empty());
    EXPECT_EQ(issues.back().code, "not_json");
    issues.clear();
    EXPECT_FALSE(VfxCodec::read(R"({"format": "jasperengine.titleart", "version": 1})", doc, issues));
    ASSERT_FALSE(issues.empty());
    EXPECT_EQ(issues.back().code, "bad_format");
    issues.clear();
    EXPECT_FALSE(VfxCodec::read(R"({"format": "jasperengine.vfx", "version": "one"})", doc, issues));
    ASSERT_FALSE(issues.empty());
    EXPECT_EQ(issues.back().code, "bad_version");
}

TEST(VfxCodec, WrongValuesTakeTheirDefaultWithAWarning){
    const std::string text = R"({"format": "jasperengine.vfx", "version": 1, "duration": 1, "seed": 1, "layers": {
      "m1": {"name": "M", "type": "mesh", "order": 0, "start": 0, "duration": 0.5,
             "shape": "cube", "spikeCount": 1000, "innerRadius": "wide", "tiling": [1, 2, 3]}}})";
    VfxDocument doc;
    std::vector<Issue> issues;
    ASSERT_TRUE(VfxCodec::read(text, doc, issues)) << describe(issues);
    const Layer* mesh = doc.layers.find("m1");
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(tokenOf(*mesh, "shape"), "ring");
    EXPECT_FLOAT_EQ(numberOf(*mesh, "spikeCount"), 400.0f);
    EXPECT_FLOAT_EQ(numberOf(*mesh, "innerRadius"), 0.78f);
    EXPECT_EQ(vector2Of(*mesh, "tiling"), Vector2(8.0f, 1.0f));
    EXPECT_EQ(countIssues(issues, "bad_value"), 3u) << describe(issues);
    EXPECT_EQ(countIssues(issues, "out_of_range"), 1u) << describe(issues);
    for (const Issue& i : issues)
        EXPECT_FALSE(i.error) << describe(issues);
}

}
