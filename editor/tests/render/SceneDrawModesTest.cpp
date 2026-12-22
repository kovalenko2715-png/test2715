// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Scene view's Draw Modes by key (spec S54 R11) with the Render Cost mode appended
// (docs/specs/profiler-attribution.md AC9): every mode's key reads back, Render Cost's metric is
// saved in the workspace by key and only when not the default, and an older workspace reads as
// before.

#include <gtest/gtest.h>

#include "Stream.h"
#include "render/SceneDrawModes.h"

#include "yaml-cpp/yaml.h"

#include <set>
#include <string>

namespace SceneDrawModesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(SceneDrawModes, RenderCostKeyRoundTrips){
    std::set<std::string> keys;
    for (int i = 0; i < SCENE_DRAW_MODE_COUNT; i++){
        const ViewDrawMode mode = (ViewDrawMode)i;
        const std::string key = drawModeKey(mode);
        EXPECT_TRUE(keys.insert(key).second) << key;
        ViewDrawMode back = ViewDrawMode::SHADED;
        ASSERT_TRUE(drawModeFromKey(key, back)) << key;
        EXPECT_EQ(back, mode) << key;
    }
    EXPECT_STREQ(drawModeKey(ViewDrawMode::RENDER_COST), "render_cost");
    EXPECT_STREQ(drawModeLabel(ViewDrawMode::RENDER_COST), "Render Cost");

    for (RenderCostMetric metric : {RenderCostMetric::Draws, RenderCostMetric::Triangles, RenderCostMetric::ShadowDraws}){
        RenderCostMetric back = RenderCostMetric::Draws;
        ASSERT_TRUE(renderCostMetricFromKey(renderCostMetricKey(metric), back));
        EXPECT_EQ(back, metric);
    }
    EXPECT_STREQ(renderCostMetricLabel(RenderCostMetric::ShadowDraws), "Shadow Draws");

    // saved by key, the metric only when it is not Draw Calls
    SceneDisplaySettings settings;
    settings.drawMode = ViewDrawMode::RENDER_COST;
    YAML::Node node = Stream::encodeSceneDisplaySettings(settings);
    EXPECT_EQ(node["drawMode"].as<std::string>(), "render_cost");
    EXPECT_FALSE(node["renderCostMetric"]);
    settings.renderCostMetric = RenderCostMetric::Triangles;
    node = Stream::encodeSceneDisplaySettings(settings);
    EXPECT_EQ(node["renderCostMetric"].as<std::string>(), "triangles");
    SceneDisplaySettings read;
    Stream::decodeSceneDisplaySettings(node, read);
    EXPECT_EQ(read.drawMode, ViewDrawMode::RENDER_COST);
    EXPECT_EQ(read.renderCostMetric, RenderCostMetric::Triangles);

    // a workspace from before: no metric (Draw Calls); an unknown mode reads as Shaded
    YAML::Node older;
    older["drawMode"] = "some_later_mode";
    SceneDisplaySettings old;
    old.renderCostMetric = RenderCostMetric::ShadowDraws;
    Stream::decodeSceneDisplaySettings(older, old);
    EXPECT_EQ(old.drawMode, ViewDrawMode::SHADED);
    EXPECT_EQ(old.renderCostMetric, RenderCostMetric::Draws);
}

}
