// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPaths.h"

#include <string>
#include <vector>

namespace VfxDocumentTest_cpp {

using namespace jasperengine;
using namespace jasperengine::vfx;

namespace {

    std::string describe(const std::vector<Issue>& issues){
        std::string text;
        for (const Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    Layer screenLayer(const std::string& id, int order){
        Layer layer;
        layer.id = id;
        layer.name = id;
        layer.type = LayerType::Screen;
        layer.order = order;
        layer.duration = 0.2f;
        return layer;
    }

}

// R3, AC3: a layer attached to a marker starts at the marker's time plus its offset, moving the
// marker moves every attached layer and no other, and a missing marker is reported, not fatal
TEST(VfxDocument, MarkersDriveStarts){
    VfxDocument doc;
    doc.duration = 1.5f;
    Marker impact;
    impact.time = 0.12f;
    doc.markers.set("impact", impact);

    Layer attached = screenLayer("a", 0);
    attached.start.marker = "impact";
    attached.start.offset = 0.02f;
    Layer atMarker = screenLayer("b", 1);
    atMarker.start.marker = "impact";
    Layer fixed = screenLayer("c", 2);
    fixed.start.seconds = 0.5f;
    Layer orphan = screenLayer("d", 3);
    orphan.start.marker = "windup";
    orphan.start.offset = 0.1f;
    doc.layers.set("a", attached);
    doc.layers.set("b", atMarker);
    doc.layers.set("c", fixed);
    doc.layers.set("d", orphan);

    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("a")), 0.14f);
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("b")), 0.12f);
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("c")), 0.5f);
    EXPECT_FLOAT_EQ(layerEnd(doc, *doc.layers.find("a")), 0.34f);

    doc.markers.find("impact")->time = 0.3f;
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("a")), 0.32f);
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("b")), 0.3f);
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("c")), 0.5f);

    // the missing marker counts as 0: the layer still has a time, and validation says why
    EXPECT_FLOAT_EQ(resolveStart(doc, *doc.layers.find("d")), 0.1f);
    std::vector<Issue> issues;
    EXPECT_TRUE(validate(doc, issues)) << describe(issues);
    ASSERT_EQ(issues.size(), 1u) << describe(issues);
    EXPECT_EQ(issues[0].code, "missing_marker");
    EXPECT_FALSE(issues[0].error);
    EXPECT_EQ(issues[0].layer, "d");
    EXPECT_NE(issues[0].message.find("windup"), std::string::npos);

    // the attachment survives the file: read back, the same starts
    VfxDocument back;
    std::vector<Issue> readIssues;
    ASSERT_TRUE(VfxCodec::read(VfxCodec::write(doc), back, readIssues)) << describe(readIssues);
    EXPECT_TRUE(readIssues.empty()) << describe(readIssues);
    EXPECT_EQ(back.layers.find("a")->start.marker, "impact");
    EXPECT_FLOAT_EQ(resolveStart(back, *back.layers.find("a")), 0.32f);
    EXPECT_FLOAT_EQ(resolveStart(back, *back.layers.find("d")), 0.1f);
}

TEST(VfxDocument, OrderedLayersAndFreshIds){
    VfxDocument doc;
    doc.layers.set("layer1", screenLayer("layer1", 2));
    doc.layers.set("layer2", screenLayer("layer2", 0));
    doc.layers.set("layer4", screenLayer("layer4", 2));
    const std::vector<const Layer*> ordered = orderedLayers(doc);
    ASSERT_EQ(ordered.size(), 3u);
    EXPECT_EQ(ordered[0]->id, "layer2");
    // equal orders keep file order
    EXPECT_EQ(ordered[1]->id, "layer1");
    EXPECT_EQ(ordered[2]->id, "layer4");
    EXPECT_EQ(uniqueLayerId(doc), "layer3");
    EXPECT_EQ(uniqueLayerId(doc, "blade"), "blade1");
    doc.paths.set("arc1", makeTemplatePath("arc"));
    EXPECT_EQ(uniquePathId(doc, "arc"), "arc2");

    // removing an entry keeps the others' order
    EXPECT_TRUE(doc.layers.erase("layer1"));
    ASSERT_EQ(doc.layers.size(), 2u);
    EXPECT_EQ(doc.layers.entries()[0].id, "layer2");
    EXPECT_EQ(doc.layers.entries()[1].id, "layer4");
}

// AC48 (validation): a Particles layer refuses a travelling placement and names the fix; a
// pinned one is fine
TEST(VfxDocument, ParticlesRefuseTravellingPlacement){
    VfxDocument doc;
    doc.paths.set("swing", makeTemplatePath("arc"));
    Layer sparks;
    sparks.id = "s1";
    sparks.name = "Sparks";
    sparks.type = LayerType::Particles;
    sparks.hasDuration = false;
    sparks.effect = "Effects/sparks.particles";
    sparks.hasPlacement = true;
    sparks.placement.path = "swing";
    doc.layers.set("s1", sparks);

    std::vector<Issue> issues;
    EXPECT_FALSE(validate(doc, issues));
    ASSERT_EQ(issues.size(), 1u) << describe(issues);
    EXPECT_EQ(issues[0].code, "particles_travelling");
    EXPECT_TRUE(issues[0].error);
    EXPECT_NE(issues[0].message.find("\"at\""), std::string::npos) << issues[0].message;
    EXPECT_NE(issues[0].message.find("Path shape"), std::string::npos) << issues[0].message;

    ASSERT_TRUE(setPlacementValue(doc.layers.find("s1")->placement, "at", numberValue(1.0f)));
    issues.clear();
    EXPECT_TRUE(validate(doc, issues)) << describe(issues);
    EXPECT_TRUE(issues.empty()) << describe(issues);
}

TEST(VfxDocument, ValidationNamesMissingReferences){
    VfxDocument doc;
    doc.duration = 1.0f;
    Layer ribbon;
    ribbon.id = "r1";
    ribbon.name = "Trail";
    ribbon.type = LayerType::Ribbon;
    ASSERT_TRUE(setValue(ribbon, "gradient", tokenValue("fire")).ok);
    doc.layers.set("r1", ribbon);
    Layer late = screenLayer("h1", 1);
    late.start.seconds = 2.0f;
    late.hasPlacement = true;
    doc.layers.set("h1", late);

    std::vector<Issue> issues;
    EXPECT_TRUE(validate(doc, issues)) << describe(issues);
    std::vector<std::string> codes;
    for (const Issue& i : issues)
        codes.push_back(i.code);
    EXPECT_EQ(codes, (std::vector<std::string>{"ribbon_needs_path", "missing_role", "layer_out_of_range", "screen_placement"}))
        << describe(issues);
    EXPECT_EQ(issues[0].message, "A Ribbon needs a path. Pick one, or use Draw Path.");
}

}
