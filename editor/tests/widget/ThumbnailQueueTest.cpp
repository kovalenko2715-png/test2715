// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The thumbnail grid's render queue (docs/specs/VFX-visual-effects.md R79, D13): its budget,
// priorities, LRU memory cap, stale-kept images and cancellation, with a fake clock and renderer

#include "widget/ThumbnailQueue.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace ThumbnailQueueTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // a renderer whose every step takes `stepMs` of the fake clock; a key in `slow` needs `slowSteps`
    // steps; textures are numbered from 1 in the order they finish
    struct ThumbnailQueueFake {
        double now = 0.0;
        double stepMs = 3.0;
        std::vector<std::string> calls;             // "key@version" per step
        std::map<std::string, int> slow;            // key -> steps it still needs
        std::vector<uint64_t> released;
        std::vector<std::string> cancelled;
        uint64_t nextTexture = 1;

        ThumbnailRenderer renderer() {
            ThumbnailRenderer r;
            r.render = [this](const std::string& key, const std::string& version, double) {
                calls.push_back(key + "@" + version);
                now += stepMs;
                ThumbnailStep step;
                auto it = slow.find(key);
                if (it != slow.end() && --it->second > 0) {
                    step.state = ThumbnailStepState::Pending;
                    return step;
                }
                step.state = ThumbnailStepState::Done;
                step.image.texture = nextTexture++;
                step.image.width = 16;
                step.image.height = 16;
                return step;
            };
            r.release = [this](const ThumbnailImage& image) { released.push_back(image.texture); };
            r.cancel = [this](const std::string& key, const std::string& version) { cancelled.push_back(key + "@" + version); };
            return r;
        }

        std::function<double()> clock() {
            return [this] { return now; };
        }
    };

    constexpr size_t kThumbnailQueueTile = 16u * 16u * 4u;

}

TEST(ThumbnailQueue, StaysWithinTheFrameBudget) {
    ThumbnailQueueFake fake;
    ThumbnailQueue queue(fake.renderer(), fake.clock());
    for (const char* key : {"a", "b", "c", "d", "e"}) queue.request(key, "1", ThumbnailPriority::Visible);
    // 3 ms steps in 8 ms: the first always runs, the second fits, the third (3 ms in the 2 left) waits
    queue.runFrame(8.0);
    EXPECT_EQ(fake.calls.size(), 2u);
    EXPECT_EQ(queue.stats().waiting, 3u);
    EXPECT_EQ(queue.stats().ready, 2u);
    EXPECT_DOUBLE_EQ(queue.stats().lastFrameMs, 6.0);
    // a step dearer than the whole budget still runs, alone
    fake.stepMs = 20.0;
    for (const char* key : {"a", "b", "c", "d", "e"}) queue.request(key, "1", ThumbnailPriority::Visible);
    queue.runFrame(8.0);
    EXPECT_EQ(fake.calls.size(), 3u);
    for (const char* key : {"a", "b", "c", "d", "e"}) queue.request(key, "1", ThumbnailPriority::Visible);
    queue.runFrame(1000.0);
    EXPECT_EQ(fake.calls.size(), 5u);
    EXPECT_EQ(queue.stats().waiting, 0u);
    // done: nothing renders again
    for (const char* key : {"a", "b", "c", "d", "e"}) {
        const ThumbnailLookup look = queue.request(key, "1", ThumbnailPriority::Visible);
        ASSERT_NE(look.image, nullptr);
        EXPECT_FALSE(look.pending);
        EXPECT_FALSE(look.stale);
    }
    queue.runFrame(8.0);
    EXPECT_EQ(fake.calls.size(), 5u);
}

TEST(ThumbnailQueue, RendersHoveredThenVisibleThenPrefetchOldestFirst) {
    ThumbnailQueueFake fake;
    ThumbnailQueue queue(fake.renderer(), fake.clock());
    queue.request("p", "1", ThumbnailPriority::Prefetch);
    queue.request("v1", "1", ThumbnailPriority::Visible);
    queue.request("v2", "1", ThumbnailPriority::Visible);
    queue.request("h", "1", ThumbnailPriority::Hovered);
    // asked again in the frame with a higher priority: the higher one holds
    queue.request("p", "1", ThumbnailPriority::Visible);
    queue.request("v1", "1", ThumbnailPriority::Prefetch);
    queue.runFrame(1000.0);
    EXPECT_EQ(fake.calls, (std::vector<std::string>{"h@1", "p@1", "v1@1", "v2@1"}));
}

TEST(ThumbnailQueue, EvictsTheLeastRecentlyRequestedOverTheCap) {
    ThumbnailQueueFake fake;
    ThumbnailQueue queue(fake.renderer(), fake.clock());
    queue.setMemoryCap(2 * kThumbnailQueueTile);
    queue.request("a", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    queue.request("b", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    EXPECT_EQ(queue.stats().ready, 2u);
    EXPECT_EQ(queue.stats().bytes, 2 * kThumbnailQueueTile);
    // a third over the cap: a, requested longest ago, goes; b (last frame) and c (this one) stay
    queue.request("c", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    EXPECT_EQ(queue.stats().ready, 2u);
    EXPECT_EQ(queue.stats().evictions, 1u);
    // released a frame later, after the frame that may still draw it
    EXPECT_TRUE(fake.released.empty());
    queue.runFrame(100.0);
    EXPECT_EQ(fake.released, std::vector<uint64_t>{1});
    // a comes back: rendered again, and b is now the oldest
    const ThumbnailLookup look = queue.request("a", "1", ThumbnailPriority::Visible);
    EXPECT_EQ(look.image, nullptr);
    EXPECT_TRUE(look.pending);
    queue.request("c", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    queue.runFrame(100.0);
    EXPECT_EQ(fake.released, (std::vector<uint64_t>{1, 2}));
    EXPECT_EQ(queue.stats().bytes, 2 * kThumbnailQueueTile);
    // images on screen are never evicted, even over the cap
    queue.setMemoryCap(0);
    queue.request("a", "1", ThumbnailPriority::Visible);
    queue.request("c", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    EXPECT_EQ(queue.stats().ready, 2u);
}

TEST(ThumbnailQueue, KeepsTheStaleImageWhileTheNewVersionRenders) {
    ThumbnailQueueFake fake;
    ThumbnailQueue queue(fake.renderer(), fake.clock());
    queue.request("a", "v1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    ThumbnailLookup look = queue.request("a", "v1", ThumbnailPriority::Visible);
    ASSERT_NE(look.image, nullptr);
    EXPECT_EQ(look.image->texture, 1u);
    // a new version: the old image, marked stale, until the new one is done
    fake.slow["a"] = 2;
    look = queue.request("a", "v2", ThumbnailPriority::Visible);
    ASSERT_NE(look.image, nullptr);
    EXPECT_EQ(look.image->texture, 1u);
    EXPECT_TRUE(look.stale);
    EXPECT_TRUE(look.pending);
    queue.runFrame(100.0);
    look = queue.request("a", "v2", ThumbnailPriority::Visible);
    ASSERT_NE(look.image, nullptr);
    EXPECT_EQ(look.image->texture, 1u);
    EXPECT_TRUE(look.stale);
    queue.runFrame(100.0);
    look = queue.request("a", "v2", ThumbnailPriority::Visible);
    ASSERT_NE(look.image, nullptr);
    EXPECT_EQ(look.image->texture, 2u);
    EXPECT_FALSE(look.stale);
    EXPECT_FALSE(look.pending);
    // the stale one goes after the frame that last drew it
    EXPECT_TRUE(fake.released.empty());
    queue.runFrame(100.0);
    EXPECT_EQ(fake.released, std::vector<uint64_t>{1});
    EXPECT_EQ(fake.calls, (std::vector<std::string>{"a@v1", "a@v2", "a@v2"}));
}

TEST(ThumbnailQueue, CancelsRendersWhoseKeyLeftTheView) {
    ThumbnailQueueFake fake;
    ThumbnailQueue queue(fake.renderer(), fake.clock());
    fake.slow["a"] = 5;
    queue.request("a", "1", ThumbnailPriority::Visible);
    queue.request("b", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    EXPECT_EQ(fake.calls, (std::vector<std::string>{"a@1", "b@1"}));
    // not requested for a whole frame: a's render is dropped and its host told
    queue.runFrame(100.0);
    EXPECT_EQ(fake.calls.size(), 3u);
    queue.runFrame(100.0);
    EXPECT_EQ(fake.cancelled, std::vector<std::string>{"a@1"});
    EXPECT_EQ(queue.stats().waiting, 0u);
    EXPECT_EQ(fake.calls.size(), 3u);
    // b's finished image stays
    EXPECT_EQ(queue.stats().ready, 1u);
    // a render asked for and cancelled before it started is dropped silently
    queue.request("c", "1", ThumbnailPriority::Visible);
    queue.cancel("c");
    EXPECT_EQ(queue.stats().waiting, 0u);
    EXPECT_EQ(fake.cancelled.size(), 1u);
}

TEST(ThumbnailQueue, UploadsPixelsAndReportsFailures) {
    ThumbnailQueueFake fake;
    ThumbnailRenderer renderer = fake.renderer();
    renderer.render = [](const std::string& key, const std::string&, double) {
        ThumbnailStep step;
        if (key == "bad") {
            step.state = ThumbnailStepState::Failed;
            step.error = "no recipe";
            return step;
        }
        step.image.width = 2;
        step.image.height = 2;
        step.image.rgba.assign(16, 255);
        return step;
    };
    std::vector<size_t> uploaded;
    renderer.upload = [&uploaded](const std::vector<uint8_t>& rgba, int, int) {
        uploaded.push_back(rgba.size());
        return (uint64_t)77;
    };
    ThumbnailQueue queue(renderer, fake.clock());
    queue.request("good", "1", ThumbnailPriority::Visible);
    queue.request("bad", "1", ThumbnailPriority::Visible);
    queue.runFrame(100.0);
    ThumbnailLookup look = queue.request("good", "1", ThumbnailPriority::Visible);
    ASSERT_NE(look.image, nullptr);
    EXPECT_EQ(look.image->texture, 77u);
    EXPECT_TRUE(look.image->rgba.empty());
    EXPECT_EQ(uploaded, std::vector<size_t>{16});
    EXPECT_EQ(queue.stats().bytes, 16u);
    // a failure is reported and not retried for that version
    look = queue.request("bad", "1", ThumbnailPriority::Visible);
    EXPECT_TRUE(look.failed);
    EXPECT_FALSE(look.pending);
    EXPECT_EQ(look.error, "no recipe");
    queue.runFrame(100.0);
    EXPECT_TRUE(queue.request("bad", "1", ThumbnailPriority::Visible).failed);
    // a new version tries again
    EXPECT_TRUE(queue.request("bad", "2", ThumbnailPriority::Visible).pending);
}

}
