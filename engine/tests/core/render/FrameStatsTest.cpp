// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The frame's draw counters (Engine::FrameStats): a draw of more than one instance counts as an
// instanced draw whoever made it instanced, a VAT crowd or an instanced mesh as much as GPU
// Instancing's batches (#105: the Game view's Stats said "Instanced: 0" for 500 VAT instances).

#include "Engine.h"
#include "render/SystemRender.h"

#include <gtest/gtest.h>

namespace FrameStatsTest_cpp {

using namespace jasperengine;

TEST(FrameStats, InstancedDrawsCountEveryDrawOfSeveralInstances) {
    Engine::beginFrameStats();   // a frame of its own, whatever the earlier tests drew
    Engine::addDrawStats(500, 500 * 12, 500 * 36);   // the crowd: one draw
    Engine::addDrawStats(1, 12, 36);
    Engine::addDrawStats(0, 12, 36);                 // a non-instanced draw
    Engine::addDrawStats(3, 3 * 12, 3 * 36);
    Engine::beginFrameStats();
    const Engine::FrameStats& stats = Engine::getFrameStats();
    EXPECT_EQ(stats.drawCalls, 4u);
    EXPECT_EQ(stats.instancedDraws, 2u);
    EXPECT_EQ(stats.instancedInstances, 503u);
    Engine::beginFrameStats();
}

TEST(FrameStats, PassPreviewMatchesOnlyTheRequestedOutput) {
    PassPreviewRequest wanted;
    wanted.viewTag = 2;
    wanted.label = "ssao cortao resolve";
    wanted.mode = 3;
    PassPreviewResult result;
    result.request = wanted;
    result.serial = 9;
    result.frame = 20;
    EXPECT_FALSE(result.matches(wanted, 8, 20)); // still pending
    result.ready = true;
    EXPECT_TRUE(result.matches(wanted, 8, 20));
    EXPECT_FALSE(result.matches(wanted, 9, 20)); // the previous capture of the same pass
    EXPECT_FALSE(result.matches(wanted, 8, 21));

    auto other = [&](auto field, auto value) {
        result.request = wanted;
        result.request.*field = value;
        EXPECT_FALSE(result.matches(wanted, 8, 20));
    };
    other(&PassPreviewRequest::viewTag, 1u);
    other(&PassPreviewRequest::label, "ssao cortao");
    other(&PassPreviewRequest::occurrence, 1u);
    other(&PassPreviewRequest::attachment, 4);
    other(&PassPreviewRequest::mode, 4);
    other(&PassPreviewRequest::maxSize, 512);
    other(&PassPreviewRequest::nearPlane, 0.1f);
    other(&PassPreviewRequest::farPlane, 100.0f);
    other(&PassPreviewRequest::depthMin, 0.2f);
    other(&PassPreviewRequest::depthMax, 0.8f);

    result.ready = false;
    result.unavailable = true;
    EXPECT_FALSE(result.matches(wanted, 8, 20)); // another caller's refusal
    result.request = wanted;
    EXPECT_TRUE(result.matches(wanted, 8, 20));
}

TEST(FrameStats, CancellingAPreviewLeavesAnotherPendingSelectionAlone) {
    PassPreviewRequest game;
    game.viewTag = 2;
    game.label = "ssao cortao";
    PassPreviewRequest scene = game;
    scene.viewTag = 1;
    SystemRender::requestPassPreview(game);
    SystemRender::requestPassPreview(scene);
    SystemRender::cancelPassPreview(game);
    EXPECT_TRUE(SystemRender::isPassPreviewRequested());
    SystemRender::cancelPassPreview(scene);
    EXPECT_FALSE(SystemRender::isPassPreviewRequested());
}

}  // namespace FrameStatsTest_cpp
