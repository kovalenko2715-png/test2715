// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Render Cost per GameObject (docs/specs/profiler-attribution.md AC6): a view's pass and draw lists
// rolled up per GameObject, with the unattributed row, adding up to the executed passes.

#include "render/RenderCost.h"
#include "render/RenderStats.h"

#include <gtest/gtest.h>

#include <cstring>

namespace RenderCostTest_cpp {

using namespace jasperengine;

namespace {

    int sceneA = 0;
    int sceneB = 0;

    PassRecord pass(PassList& list, const char* label, uint64_t triangles){
        PassRecord record;
        std::strncpy(record.label, label, RENDER_STATS_LABEL_LEN - 1);
        record.index = (uint32_t)list.passes.size();
        record.firstDraw = (uint32_t)list.draws.size();
        record.triangles = triangles;
        return record;
    }

    void draw(PassList& list, PassRecord& record, const void* scene, Entity entity, uint32_t triangles, uint16_t batchItems = 0){
        DrawRecord entry;
        entry.scene = scene;
        entry.entity = entity;
        entry.triangles = triangles;
        entry.batchItems = batchItems;
        list.draws.push_back(entry);
        record.numDraws++;
        record.draws++;
    }

    const RenderCostRow* find(const RenderCostFrame& frame, const void* scene, Entity entity){
        for (const RenderCostRow& row : frame.rows){
            if (row.scene == scene && row.entity == entity)
                return &row;
        }
        return nullptr;
    }

    // a frame: a shadow pass (two casters), the camera (three objects, one a batch, and the sky),
    // a post pass (unattributed) and a skipped pass
    PassList makeFrame(){
        PassList list;
        PassRecord shadow = pass(list, "shadow", 0);
        draw(list, shadow, &sceneA, 1, 12);
        draw(list, shadow, &sceneA, 2, 100);
        shadow.triangles = 112;
        list.passes.push_back(shadow);
        PassRecord camera = pass(list, "camera", 0);
        draw(list, camera, &sceneA, 1, 12);
        draw(list, camera, &sceneA, 1, 12);           // a second submesh
        draw(list, camera, &sceneA, 2, 100);
        draw(list, camera, &sceneB, 1, 40, 4);        // the same id in another scene, a batch of 4
        draw(list, camera, nullptr, NULL_ENTITY, 2);  // the sky
        camera.triangles = 166;
        list.passes.push_back(camera);
        PassRecord post = pass(list, "bloom", 0);
        post.draws = 3;                                // drawn before the list was on: not listed
        post.triangles = 3;
        list.passes.push_back(post);
        PassRecord skipped = pass(list, "camera", 0);
        draw(list, skipped, &sceneA, 1, 12);
        skipped.triangles = 12;
        skipped.executed = false;
        list.passes.push_back(skipped);
        return list;
    }

}

TEST(RenderCost, RowsAddUpToThePassTotals){
    const RenderCostFrame frame = RenderCost::build(makeFrame());
    EXPECT_TRUE(frame.drawList);
    EXPECT_EQ(frame.draws, 2u + 5u + 3u);         // the skipped pass is not counted
    EXPECT_EQ(frame.triangles, 112u + 166u + 3u);
    ASSERT_EQ(frame.rows.size(), 3u);
    uint32_t draws = frame.unattributed.allDraws();
    uint64_t triangles = frame.unattributed.triangles;
    for (const RenderCostRow& row : frame.rows){
        draws += row.allDraws();
        triangles += row.triangles;
    }
    EXPECT_EQ(draws, frame.draws);
    EXPECT_EQ(triangles, frame.triangles);
    // the sky and the unlisted post draws
    EXPECT_EQ(frame.unattributed.draws, 4u);
    EXPECT_EQ(frame.unattributed.triangles, 5u);
    // the same entity id in two scenes is two rows
    EXPECT_TRUE(find(frame, &sceneA, 1) && find(frame, &sceneB, 1));
}

TEST(RenderCost, ShadowAndBatchedDrawsAreCounted){
    const RenderCostFrame frame = RenderCost::build(makeFrame());
    const RenderCostRow* first = find(frame, &sceneA, 1);
    const RenderCostRow* second = find(frame, &sceneA, 2);
    const RenderCostRow* batch = find(frame, &sceneB, 1);
    ASSERT_TRUE(first && second && batch);
    EXPECT_EQ(first->draws, 2u);
    EXPECT_EQ(first->shadowDraws, 1u);
    EXPECT_EQ(first->triangles, 36u);
    EXPECT_EQ(second->shadowDraws, 1u);
    EXPECT_EQ(second->triangles, 200u);
    EXPECT_EQ(batch->batchedDraws, 1u);
    EXPECT_EQ(first->batchedDraws, 0u);

    std::vector<RenderCostRow> rows = frame.rows;
    RenderCost::sort(rows, RenderCostMetric::Triangles);
    EXPECT_EQ(rows.front().entity, 2u);
    RenderCost::sort(rows, RenderCostMetric::Draws);
    EXPECT_EQ(rows.front().scene, (const void*)&sceneA);
    EXPECT_EQ(rows.front().entity, 1u);
    RenderCostMetric metric = RenderCostMetric::Draws;
    EXPECT_TRUE(renderCostMetricFromKey("shadow_draws", metric));
    EXPECT_EQ(metric, RenderCostMetric::ShadowDraws);
    EXPECT_FALSE(renderCostMetricFromKey("bogus", metric));
    EXPECT_EQ(renderPassKind("point shadow static"), RenderPassKind::Shadow);
    EXPECT_EQ(renderPassKind("gbuffer"), RenderPassKind::Depth);
}

// review finding 4: a draw that merged 50 objects is a batch row of 50 headed by its first, apart from
// that object's own draws, and the rows still add up; Draw Calls leave the shadow draws out
TEST(RenderCost, AMergedDrawIsABatchRowOfItsObjects){
    PassList list;
    PassRecord shadow = pass(list, "shadow", 0);
    draw(list, shadow, &sceneA, 7, 9);
    draw(list, shadow, &sceneA, 7, 9);
    draw(list, shadow, &sceneA, 7, 9);
    shadow.triangles = 27;
    list.passes.push_back(shadow);
    PassRecord camera = pass(list, "camera", 0);
    draw(list, camera, &sceneA, 3, 600, 50);     // a crowd of 50, the first is entity 3
    draw(list, camera, &sceneA, 3, 12);          // entity 3's own draw
    draw(list, camera, &sceneA, 8, 12);
    draw(list, camera, &sceneA, 8, 12);
    draw(list, camera, &sceneA, 9, 240);         // automatic GPU instancing of 20, the first is entity 9
    list.draws.back().instanceItems = 20;
    camera.triangles = 876;
    list.passes.push_back(camera);
    const RenderCostFrame frame = RenderCost::build(list);
    const RenderCostRow* crowd = nullptr;
    const RenderCostRow* own = nullptr;
    for (const RenderCostRow& row : frame.rows){
        if (row.entity == 3 && row.batch) crowd = &row;
        if (row.entity == 3 && !row.batch) own = &row;
    }
    ASSERT_TRUE(crowd && own);
    EXPECT_EQ(crowd->objects, 50u);
    EXPECT_EQ(crowd->triangles, 600u);
    EXPECT_EQ(own->objects, 1u);
    EXPECT_EQ(own->triangles, 12u);
    const RenderCostRow* instanced = nullptr;
    for (const RenderCostRow& row : frame.rows){
        if (row.entity == 9)
            instanced = &row;
    }
    ASSERT_TRUE(instanced);
    EXPECT_TRUE(instanced->batch);
    EXPECT_EQ(instanced->objects, 20u);
    uint32_t draws = frame.unattributed.allDraws();
    uint64_t triangles = frame.unattributed.triangles;
    for (const RenderCostRow& row : frame.rows){
        draws += row.allDraws();
        triangles += row.triangles;
    }
    EXPECT_EQ(draws, frame.draws);
    EXPECT_EQ(triangles, frame.triangles);
    // Draw Calls: entity 8 (2 draws) over entity 7 (3 shadow draws, no draw)
    std::vector<RenderCostRow> rows = frame.rows;
    RenderCost::sort(rows, RenderCostMetric::Draws);
    EXPECT_EQ(rows.front().entity, 8u);
    EXPECT_EQ(renderCostValue(rows.back(), RenderCostMetric::Draws), 0.0);
}

}
