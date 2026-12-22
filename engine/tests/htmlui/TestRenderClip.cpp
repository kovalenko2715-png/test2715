// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Clip masks without the stencil (S16 R5, R6, AC7): content clear of a rounded container's
// corners is clipped by the scissor alone (the mask is not drawn), a rounded clip whose content
// reaches the curves is clipped in the shaders, antialiased at one sample too, and a clip the
// shaders cannot do (three nested rounded clips) still draws its masks into the stencil.
// S92: clip-path's inset(), circle() and ellipse() clip in the shaders without a layer (R8, AC8);
// an overflow clip under a scale and translation is a scissor whatever its content holds, and
// culls the text lines outside it (R11, AC12); a turned clip keeps the stencil.

#include "TestRenderCommon.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const int width = 320;
    const int height = 240;

    struct Batching {
        bool previous;
        explicit Batching(bool on): previous(RmlRenderer::isBatching()){
            RmlRenderer::setBatchingForTesting(on);
        }
        ~Batching(){
            RmlRenderer::setBatchingForTesting(previous);
        }
    };

    std::string documentOf(const std::string& css, const std::string& body){
        return "<rml><head><style>body { margin: 0; } div { display: block; } " + css + "</style></head><body>" + body + "</body></rml>";
    }

    // a rounded overflow container with a child inset by its padding: clear of the curves
    const char* const insetCss =
        "#clip { position: absolute; left: 20px; top: 20px; width: 200px; height: 140px; border-radius: 16px; overflow: hidden;"
        " background-color: #303040; padding: 20px; box-sizing: border-box; }"
        "#child { width: 100%; height: 100%; background-color: #e0a020; }";
    // the child fills the container: its corners are clipped by the curves
    const char* const fullCss =
        "#clip { position: absolute; left: 20px; top: 20px; width: 200px; height: 140px; border-radius: 40px; overflow: hidden; }"
        "#child { width: 100%; height: 100%; background-color: #40c0f0; }";

    struct Frame {
        std::vector<uint8_t> screen;
        HtmlUIRenderStats stats;
    };

    bool drawDocument(const std::string& rml, int samples, Frame& frame){
        RenderTestContext test(width, height, 0, 0, samples);
        if (!test.isValid() || !test.loadFromMemory(rml, "render/clip.rml") || !test.renderUntilDrawn())
            return false;
        frame.stats = test.renderer.getStats();
        return test.readScreen(frame.screen);
    }

    // the golden metric's defaults between two images, up to 0.5 % of the pixels apart (edge pixels:
    // a mask layer's multisampled or feathered mesh against the exact coverage, as RenderPrimitive)
    ::testing::AssertionResult similar(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const std::string& label){
        if (a.size() != b.size() || a.empty())
            return ::testing::AssertionFailure() << label << ": sizes differ";
        size_t bad = 0;
        double sum = 0.0;
        const size_t pixels = a.size() / 4;
        for (size_t i = 0; i < pixels; i++){
            int difference = 0;
            for (int c = 0; c < 4; c++)
                difference = std::max(difference, std::abs((int)a[i * 4 + c] - (int)b[i * 4 + c]));
            sum += difference;
            if (difference > CompareOptions().pixelThreshold)
                bad++;
        }
        const double mean = sum / (double)pixels;
        if ((double)bad / (double)pixels <= 0.005 && mean <= CompareOptions().maxMeanDiff)
            return ::testing::AssertionSuccess();
        return ::testing::AssertionFailure() << label << ": " << bad << " bad pixels, mean " << mean;
    }

    // non-background pixels in a rectangle of the screen
    int paintedPixels(const std::vector<uint8_t>& screen, int x0, int y0, int x1, int y1){
        int painted = 0;
        for (int y = y0; y < y1; y++){
            for (int x = x0; x < x1; x++){
                const uint8_t* p = &screen[(size_t(y) * width + x) * 4];
                if (std::abs(p[0] - RenderTestContext::background) > 8 || std::abs(p[1] - RenderTestContext::background) > 8 ||
                    std::abs(p[2] - RenderTestContext::background) > 8)
                    painted++;
            }
        }
        return painted;
    }

    int largestDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        int largest = 0;
        for (size_t i = 0; i < a.size() && i < b.size(); i++)
            largest = std::max(largest, std::abs((int)a[i] - (int)b[i]));
        return a.size() == b.size() ? largest : 255;
    }

}

TEST(RenderClip, ContentClearOfCornersDrawsNoMask){
    JASPER_REQUIRE_GPU();
    const std::string rml = documentOf(insetCss, "<div id=\"clip\"><div id=\"child\"/></div>");
    Frame batched, unbatched;
    {
        Batching on(true);
        ASSERT_TRUE(drawDocument(rml, 4, batched));
    }
    {
        Batching off(false);
        ASSERT_TRUE(drawDocument(rml, 4, unbatched));
    }
    // the stencil is not touched; the image is the masked one
    EXPECT_EQ(batched.stats.stencilDraws, 0u);
    EXPECT_GE(batched.stats.stencilClipsElided, 1u);
    EXPECT_LE(largestDifference(batched.screen, unbatched.screen), 1);
}

TEST(RenderClip, RoundedClipIsAnalyticAndAntialiased){
    JASPER_REQUIRE_GPU();
    // (S16's analytic clip and its goldens: on whatever the run's switches, AC1)
    S16On s16;
    const std::string rml = documentOf(fullCss, "<div id=\"clip\"><div id=\"child\"/></div>");
    for (int samples : {1, 4}){
        Frame frame;
        ASSERT_TRUE(drawDocument(rml, samples, frame));
        EXPECT_EQ(frame.stats.stencilDraws, 0u) << samples << " samples";
        EXPECT_GE(frame.stats.analyticClips, 1u) << samples << " samples";

        // along the top-left curve (centre (60, 60), radius 40): pixels strictly between the
        // background and the child's colour, even at one sample
        PixelProbe probe{frame.screen, width};
        int between = 0;
        for (int i = 0; i < 90; i++){
            const float angle = 3.14159265f * (1.0f + 0.5f * (float)i / 90.0f);
            const int x = (int)(60.0f + 40.0f * std::cos(angle));
            const int y = (int)(60.0f + 40.0f * std::sin(angle));
            const uint8_t* p = &frame.screen[(size_t(y) * width + x) * 4];
            // the blue channel goes from the background's 0x1E to the child's 0xF0
            if (p[2] > RenderTestContext::background + 8 && p[2] < 0xF0 - 8)
                between++;
        }
        EXPECT_GT(between, 20) << samples << " samples";
        // inside and outside
        EXPECT_TRUE(probe.is(120, 90, 0x40, 0xC0, 0xF0, 255, 1));
        EXPECT_TRUE(probe.isBackground(22, 22));

        CompareResult result = compareWithGolden(samples == 1 ? "p1/rounded_clip_1x" : "p1/rounded_clip_4x", frame.screen, width, height);
        EXPECT_TRUE(result.passed) << result.message;
    }
}

namespace {

    // an element's padding box in document px (what its children are clipped to, with the inner curves),
    // for failure messages with the context size
    Rml::Rectanglef paddingBoxOf(Rml::Element* element){
        return Rml::Rectanglef::FromPositionSize(element->GetAbsoluteOffset(Rml::BoxArea::Padding), element->GetBox().GetSize(Rml::BoxArea::Padding));
    }

    std::string describeBox(const char* what, Rml::Rectanglef box, Rml::Vector2i context){
        return std::string(what) + ": padding box left " + std::to_string(box.Left()) + " top " + std::to_string(box.Top()) + " width " +
               std::to_string(box.Width()) + " height " + std::to_string(box.Height()) + ", context " + std::to_string(context.x) + " x " +
               std::to_string(context.y);
    }

    // the context resized (the target stays: a narrower context is drawn stretched), drawn and read back
    bool resizeAndRead(RenderTestContext& test, int contextWidth, std::vector<uint8_t>& screen){
        test.contextSize = Rml::Vector2i(contextWidth, height);
        test.context->SetDimensions(test.contextSize);
        return test.renderUntilDrawn() && test.readScreen(screen);
    }

    // #1079: a rounded overflow box with one child filling it
    const char* const resizedBoxCss =
        "body { width: 100%; }"
        "#box { position: absolute; left: 10px; top: 20px; width: 50%; height: 60px; border-radius: 12px; overflow: hidden;"
        " background-color: #303040; }"
        "#fill { position: absolute; left: 0px; top: 0px; right: 0px; bottom: 0px; background-color: #40c0f0; }";
    const char* const resizedBoxBody = "<div id=\"box\"><div id=\"fill\"/></div>";

}

// #1079: rounded overflow slots of a grid (the report's), grown by a wider context across a media query
// (an Android window widened with the panel open), clip their absolute children at their new right
// edges, not at the shape their clip had when first drawn narrower
TEST(RenderClip, RoundedClipFollowsAResize){
    JASPER_REQUIRE_GPU();
    S16On s16;
    const std::string rml = documentOf(
        // (a document is as wide as its content unless told otherwise)
        "body { width: 100%; }"
        "#grid { display: grid; margin: 20px 10px 0px 10px; gap: 10px; grid-template-columns: repeat(3, 1fr); grid-template-rows: 120px; }"
        ".slot { position: relative; border: 4px solid #082140; border-radius: 22px; overflow: hidden; width: 100%; height: 100%;"
        " min-width: 0px; min-height: 0px; background-color: #303040; }"
        ".caption { position: absolute; left: 0px; right: 0px; bottom: 0px; height: 25%; background-color: #e0a020; }"
        "@media (max-width: 240px) { #grid { gap: 6px; } }",
        "<div id=\"grid\"><div class=\"slot\"><div class=\"caption\"/></div><div class=\"slot\"><div class=\"caption\"/></div>"
        "<div class=\"slot\"><div class=\"caption\"/></div></div>");
    RenderTestContext test(width, height, 200, height, 1);
    ASSERT_TRUE(test.isValid());
    Rml::ElementDocument* document = test.loadFromMemory(rml, "render/clip_resize.rml");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(test.renderUntilDrawn());
    Rml::ElementList slots;
    document->GetElementsByClassName(slots, "slot");
    ASSERT_EQ(slots.size(), 3u);
    for (size_t k = 0; k < slots.size(); k++){
        const Rml::Rectanglef box = paddingBoxOf(slots[k]);
        ASSERT_GT(box.Width(), 30.0f) << describeBox("narrow slot", box, test.contextSize);
    }

    std::vector<uint8_t> wide;
    ASSERT_TRUE(resizeAndRead(test, width, wide));
    PixelProbe probe{wide, width};
    for (size_t k = 0; k < slots.size(); k++){
        const Rml::Rectanglef box = paddingBoxOf(slots[k]);
        const std::string where = describeBox("slot", box, test.contextSize) + ", slot " + std::to_string(k);
        ASSERT_GT(box.Width(), 80.0f) << where;
        ASSERT_GT(box.Height(), 100.0f) << where;
        // inside the caption (the bottom quarter), above the bottom curves (inner radius 18): near the
        // slot's left edge and near its right edge
        const int y = (int)(box.Bottom() - 0.25f * box.Height() + 3.0f);
        EXPECT_TRUE(probe.is((int)(box.Left() + 8.0f), y, 0xE0, 0xA0, 0x20, 255, 2)) << where << ", left";
        EXPECT_TRUE(probe.is((int)(box.Right() - 8.0f), y, 0xE0, 0xA0, 0x20, 255, 2)) << where << ", right";
    }
}

// #1079: a plain rounded overflow box grown with its context: its child shows up to the new right edge
TEST(RenderClip, RoundedClipFollowsAGrownBox){
    JASPER_REQUIRE_GPU();
    S16On s16;
    RenderTestContext test(width, height, 200, height, 1);
    ASSERT_TRUE(test.isValid());
    Rml::ElementDocument* document = test.loadFromMemory(documentOf(resizedBoxCss, resizedBoxBody), "render/clip_grow.rml");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(test.renderUntilDrawn());
    Rml::Element* box = document->GetElementById("box");
    ASSERT_NE(box, nullptr);
    ASSERT_GT(paddingBoxOf(box).Width(), 80.0f) << describeBox("narrow box", paddingBoxOf(box), test.contextSize);

    std::vector<uint8_t> wide;
    ASSERT_TRUE(resizeAndRead(test, width, wide));
    const Rml::Rectanglef grown = paddingBoxOf(box);
    const std::string where = describeBox("box", grown, test.contextSize);
    ASSERT_GT(grown.Width(), 140.0f) << where;
    PixelProbe probe{wide, width};
    // mid-height, clear of the curves (radius 12): near the left and the new right edge
    const int y = (int)(grown.Top() + 0.5f * grown.Height());
    EXPECT_TRUE(probe.is((int)(grown.Left() + 4.0f), y, 0x40, 0xC0, 0xF0, 255, 2)) << where << ", left";
    EXPECT_TRUE(probe.is((int)(grown.Right() - 3.0f), y, 0x40, 0xC0, 0xF0, 255, 2)) << where << ", right";
}

// #1079: a plain rounded overflow box shrunk with its context: its bottom-right corner is the new curve
TEST(RenderClip, RoundedClipFollowsAShrunkBox){
    JASPER_REQUIRE_GPU();
    S16On s16;
    RenderTestContext test(width, height, 0, 0, 1);
    ASSERT_TRUE(test.isValid());
    Rml::ElementDocument* document = test.loadFromMemory(documentOf(resizedBoxCss, resizedBoxBody), "render/clip_shrink.rml");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(test.renderUntilDrawn());
    Rml::Element* box = document->GetElementById("box");
    ASSERT_NE(box, nullptr);
    ASSERT_GT(paddingBoxOf(box).Width(), 140.0f) << describeBox("wide box", paddingBoxOf(box), test.contextSize);

    // the context drawn 1.6 times wider than it is
    std::vector<uint8_t> narrow;
    ASSERT_TRUE(resizeAndRead(test, 200, narrow));
    const Rml::Rectanglef shrunk = paddingBoxOf(box);
    const std::string where = describeBox("box", shrunk, test.contextSize);
    ASSERT_GT(shrunk.Width(), 80.0f) << where;
    ASSERT_LT(shrunk.Width(), 120.0f) << where;
    const float scale = (float)width / 200.0f;
    PixelProbe probe{narrow, width};
    // inside, clear of the curves
    EXPECT_TRUE(probe.is((int)((shrunk.Left() + 0.5f * shrunk.Width()) * scale), (int)(shrunk.Top() + 0.5f * shrunk.Height()), 0x40, 0xC0,
                         0xF0, 255, 2))
        << where << ", inside";
    // 1.5 px inside the bottom-right corner: about 2.8 px outside the curve (radius 12), not the child's colour
    EXPECT_FALSE(probe.is((int)((shrunk.Right() - 1.5f) * scale), (int)(shrunk.Bottom() - 1.5f), 0x40, 0xC0, 0xF0, 255, 40))
        << where << ", corner";
}

TEST(RenderClip, NestedRoundedClipsUseTheStencil){
    JASPER_REQUIRE_GPU();
    // three rounded clips, each one's content reaching the next one's curves: more than the two
    // shapes the shaders take
    const std::string rml = documentOf(
        ".clip { overflow: hidden; border-radius: 30px; padding: 0; }"
        "#a { position: absolute; left: 20px; top: 20px; width: 260px; height: 190px; background-color: #503030; }"
        "#b { margin-left: 30px; width: 200px; height: 170px; background-color: #305030; }"
        "#c { margin-top: 30px; width: 190px; height: 120px; background-color: #303050; }"
        "#fill { width: 100%; height: 100%; background-color: #f0f0a0; }",
        "<div id=\"a\" class=\"clip\"><div id=\"b\" class=\"clip\"><div id=\"c\" class=\"clip\"><div id=\"fill\"/></div></div></div>");
    Frame frame;
    ASSERT_TRUE(drawDocument(rml, 4, frame));
    EXPECT_GT(frame.stats.stencilDraws, 0u);
    CompareResult result = compareWithGolden("p1/rounded_clip_nested", frame.screen, width, height);
    EXPECT_TRUE(result.passed) << result.message;

    // and the same image unbatched (the stencil either way)
    Frame unbatched;
    {
        Batching off(false);
        ASSERT_TRUE(drawDocument(rml, 4, unbatched));
    }
    EXPECT_LE(largestDifference(frame.screen, unbatched.screen), 1);
}

namespace {

    // clip-path basic shapes (as compat writes them: mask-image: html-shape(...)) on elements with
    // a child crossing the shape's edge. `extra` is added to the child's style
    std::string clipPathDocument(const std::string& extra){
        return documentOf(".s { position: absolute; top: 20px; width: 90px; height: 70px; background-color: #e0a020; }"
                          "#inset { left: 10px; mask-image: html-shape(\"inset(8px 6px round 14px)\"); }"
                          "#circle { left: 115px; mask-image: html-shape(\"circle(32px at 50% 50%)\"); }"
                          "#ellipse { left: 220px; mask-image: html-shape(\"ellipse(40px 26px at 45% 55%)\"); }"
                          ".s div { margin-top: 25px; margin-left: -10px; width: 110px; height: 20px; background-color: #3060c0; " + extra + " }",
                          "<div class=\"s\" id=\"inset\"><div/></div><div class=\"s\" id=\"circle\"><div/></div><div class=\"s\" id=\"ellipse\"><div/></div>");
    }

}

TEST(RenderClip, ClipPathBasicShapesAreAnalytic){
    JASPER_REQUIRE_GPU();
    // the layers of the mesh path in the frame compared, not drawn from the layer cache (S92 R9)
    LayerCacheOff cacheOff;
    S16On s16;
    // the same shapes with a text shadow on the child (nothing to draw, but a possible layer
    // inside): the mask layer they took before (S92 R8)
    const std::string analytic = clipPathDocument("");
    const std::string masked = clipPathDocument("text-shadow: 1px 1px 0px #000000;");
    for (int samples : {1, 4}){
        const std::string label = std::to_string(samples) + " samples";
        Frame frame, layered;
        ASSERT_TRUE(drawDocument(analytic, samples, frame)) << label;
        ASSERT_TRUE(drawDocument(masked, samples, layered)) << label;
        EXPECT_EQ(frame.stats.layersPushed, 0u) << label;
        EXPECT_EQ(frame.stats.stencilDraws, 0u) << label;
        EXPECT_GE(frame.stats.analyticClips, 3u) << label;
        EXPECT_EQ(frame.stats.passes, 1u) << label;
        EXPECT_GT(layered.stats.layersPushed, 0u) << label;
        EXPECT_TRUE(similar(frame.screen, layered.screen, label));

        PixelProbe probe{frame.screen, width};
        // inside each shape, the box's colour and the child's; outside, the background
        EXPECT_TRUE(probe.is(55, 32, 0xe0, 0xa0, 0x20)) << label;
        EXPECT_TRUE(probe.is(55, 55, 0x30, 0x60, 0xc0)) << label;
        EXPECT_TRUE(probe.isBackground(12, 22)) << label;          // the inset's corner
        EXPECT_TRUE(probe.is(160, 55, 0x30, 0x60, 0xc0)) << label;
        EXPECT_TRUE(probe.isBackground(117, 22)) << label;         // beyond the circle
        EXPECT_TRUE(probe.isBackground(117, 55)) << label;         // the child beyond the circle
        EXPECT_TRUE(probe.isBackground(222, 22)) << label;         // beyond the ellipse
        // the circle's edge (centre (160, 55), radius 32) above the child antialiased, at one
        // sample too
        int between = 0;
        for (int i = 0; i < 90; i++){
            const float angle = 3.14159265f * (1.0f + 0.5f * (float)i / 90.0f);
            const int x = (int)std::lround(160.0f + 32.0f * std::cos(angle));
            const int y = (int)std::lround(55.0f + 32.0f * std::sin(angle));
            if (y >= 44)
                continue;
            const uint8_t* p = probe.at(x, y);
            if (p[0] > RenderTestContext::background + 8 && p[0] < 0xe0 - 8)
                between++;
        }
        EXPECT_GT(between, 10) << label;
        CompareResult result = compareWithGolden(samples == 1 ? "s92/clip_path_shapes_1x" : "s92/clip_path_shapes_4x", frame.screen, width, height);
        EXPECT_TRUE(result.passed) << result.message;
    }

    // a concave polygon() keeps the mask layer (a convex one is analytic: ConvexPolygonClipPathIsAnalytic)
    Frame polygon;
    ASSERT_TRUE(drawDocument(documentOf("#p { position: absolute; left: 20px; top: 20px; width: 90px; height: 70px; background-color: #e0a020;"
                                        " mask-image: html-shape(\"polygon(0% 0%, 100% 0%, 50% 40%, 100% 100%, 0% 100%)\"); }",
                                        "<div id=\"p\"/>"),
                             4, polygon));
    EXPECT_GT(polygon.stats.layersPushed, 0u);
}

// S92: a convex clip-path polygon() (the port's octagon cards, a diamond) clips in the shaders, without a layer or
// the stencil, antialiased at one sample too; its pixels match the stencil's (the classic replay: its triangle fan)
// but at the edges
TEST(RenderClip, ConvexPolygonClipPathIsAnalytic){
    JASPER_REQUIRE_GPU();
    S16On s16;
    const char* const shapes[] = {
        "polygon(21px 0px, 69px 0px, 90px 21px, 90px 49px, 69px 70px, 21px 70px, 0px 49px, 0px 21px)",
        "polygon(50% 0%, 100% 50%, 50% 100%, 0% 50%)",
        "polygon(evenodd, 0% 100%, 50% 0%, 100% 100%)",
    };
    for (const char* shape : shapes){
        for (int samples : {4, 1}){
            const std::string label = std::string(shape) + ", " + std::to_string(samples) + " samples";
            const std::string css = std::string("#p { position: absolute; left: 20px; top: 20px; width: 90px; height: 70px; background-color: #e0a020;"
                                                " mask-image: html-shape(\"") + shape + "\"); } #c { position: absolute; left: 10px; top: 30px; width: 60px;"
                                                " height: 30px; background-color: #3060c0; }";
            Frame frame;
            ASSERT_TRUE(drawDocument(documentOf(css, "<div id=\"p\"><div id=\"c\"/></div>"), samples, frame)) << label;
            EXPECT_EQ(frame.stats.layersPushed, 0u) << label;
            EXPECT_EQ(frame.stats.stencilDraws, 0u) << label;
            EXPECT_GT(frame.stats.analyticClips, 0u) << label;
            Frame stencil;
            {
                ClassicReplay classic;
                ASSERT_TRUE(drawDocument(documentOf(css, "<div id=\"p\"><div id=\"c\"/></div>"), samples, stencil)) << label;
            }
            EXPECT_GT(stencil.stats.stencilDraws, 0u) << label;
            EXPECT_TRUE(similar(frame.screen, stencil.screen, label));
        }
    }
}

namespace {

    // U27 (the port's lists): a panel scaled and moved (scale and translation only) holds an
    // overflow: hidden scroll viewport of rows with filtered tiles (a colour filter, as the port's
    // ScrollView draws its items: a layer each, which reads nothing beyond its element) and text,
    // scrolled so that rows are cut at both edges and others lie wholly beyond them. `transform` is
    // the panel's
    std::string scaledListDocument(const std::string& transform, bool tiles, const std::string& tileFilter = "brightness(1.2)"){
        std::string rows;
        for (int i = 0; i < 40; i++){
            rows += "<div class=\"row\">";
            if (tiles)
                rows += "<div class=\"tile\"/>";
            rows += "Item " + std::to_string(i) + "</div>";
        }
        return documentOf("#panel { position: absolute; left: 30px; top: 20px; width: 160px; height: 120px; background-color: #283040;"
                          " transform-origin: 0 0; transform: " + transform + "; }"
                          "#view { position: absolute; left: 10px; top: 20px; width: 140px; height: 70px; overflow: hidden; }"
                          ".row { height: 16px; font-size: 12px; color: #f0f0f0; font-family: sans-serif; }"
                          ".tile { float: left; width: 12px; height: 12px; margin-right: 4px; background-color: #e04040;"
                          " filter: " + tileFilter + "; }",
                          "<div id=\"panel\"><div id=\"view\">" + rows + "</div></div>");
    }

    bool drawScrolled(const std::string& rml, int samples, Frame& frame){
        RenderTestContext test(width, height, 0, 0, samples);
        if (!test.isValid())
            return false;
        Rml::ElementDocument* document = test.loadFromMemory(rml, "render/clip.rml");
        if (!document || !test.renderUntilDrawn())
            return false;
        // rows 2 to 6 visible, rows 2 and 6 cut by the viewport's edges
        document->GetElementById("view")->SetScrollTop(40.0f);
        if (!test.renderUntilDrawn())
            return false;
        frame.stats = test.renderer.getStats();
        return test.readScreen(frame.screen);
    }

}

TEST(RenderClip, TextInScaledScrollWithFilterLayers){
    JASPER_REQUIRE_GPU();
    S16On s16;
    // the viewport at scale 1.25 from (34, 20) + (10, 20) * 1.25: (46.5, 45) to (221.5, 132.5)
    Frame frame;
    ASSERT_TRUE(drawScrolled(scaledListDocument("translate(4px, 0px) scale(1.25)", true), 4, frame));
    // a scissor, no stencil mask, whatever the content holds (filter layers, text)
    EXPECT_EQ(frame.stats.stencilDraws, 0u);
    EXPECT_GT(frame.stats.layersPushed, 0u);
    // nothing of the rows beyond the viewport's edges: the panel's colour above and below it
    PixelProbe probe{frame.screen, width};
    EXPECT_TRUE(probe.is(100, 40, 0x28, 0x30, 0x40));
    EXPECT_TRUE(probe.is(100, 137, 0x28, 0x30, 0x40));
    int strays = 0;
    for (int y : {36, 38, 40, 42, 136, 138, 140, 150, 160}){
        for (int x = 50; x < 215; x++){
            const uint8_t* p = probe.at(x, y);
            if (std::abs(p[0] - 0x28) > 4 || std::abs(p[1] - 0x30) > 4 || std::abs(p[2] - 0x40) > 4)
                strays++;
        }
    }
    EXPECT_EQ(strays, 0);
    // the visible rows are drawn
    EXPECT_GT(paintedPixels(frame.screen, 48, 50, 215, 128), 500);
    CompareResult result = compareWithGolden("s92/u27_scaled_scroll", frame.screen, width, height);
    EXPECT_TRUE(result.passed) << result.message;

    // the text lines beyond the viewport are culled as without the transform: as few draws
    // submitted as the unscaled list, far fewer than a turned one (no scissor, nothing culled)
    Frame scaled, plain, turned;
    ASSERT_TRUE(drawScrolled(scaledListDocument("scale(1.25)", false), 4, scaled));
    ASSERT_TRUE(drawScrolled(scaledListDocument("none", false), 4, plain));
    ASSERT_TRUE(drawScrolled(scaledListDocument("rotate(0.5deg)", false), 4, turned));
    EXPECT_LE(scaled.stats.geometrySubmitted, plain.stats.geometrySubmitted + 2);
    EXPECT_GT(turned.stats.geometrySubmitted, scaled.stats.geometrySubmitted + 20);
}

// U27 with tiles whose filter reaches beyond them (a drop shadow): a cut row's filter window crosses
// the viewport's edge, so the composite is clipped by the viewport's rectangle, in the composite's
// shader (S92 B2) instead of a stencil mask of it; nothing of a tile or its shadow beyond the
// edges (a scissor alone let half the samples of the row above it through on llvmpipe at 4
// samples), with the layer cache on (its results drawn clipped) and off
TEST(RenderClip, DropShadowTilesAcrossScaledClip){
    JASPER_REQUIRE_GPU();
    S16On s16;
    for (bool cache : {true, false}){
        for (int samples : {4, 1}){
            const std::string label = std::string(cache ? "cache" : "no cache") + ", " + std::to_string(samples) + " samples";
            const bool before = RmlRenderer::isLayerCache();
            RmlRenderer::setLayerCacheForTesting(cache);
            Frame frame;
            const bool drawn = drawScrolled(scaledListDocument("translate(4px, 0px) scale(1.25)", true, "drop-shadow(#102080 0px 3px 0px)"), samples,
                                            frame);
            RmlRenderer::setLayerCacheForTesting(before);
            ASSERT_TRUE(drawn) << label;
            EXPECT_EQ(frame.stats.stencilDraws, 0u) << label;
            EXPECT_GT(frame.stats.analyticClips, 0u) << label;
            PixelProbe probe{frame.screen, width};
            // the rows TextInScaledScrollWithFilterLayers probes (the viewport's own edges are a
            // rounded scissor's), and below the bottom edge where a cut row's shadow falls
            int strays = 0;
            std::string rows;
            for (int y : {36, 38, 40, 42, 136, 137, 138, 140, 150}){
                int row = 0;
                for (int x = 50; x < 215; x++){
                    const uint8_t* p = probe.at(x, y);
                    if (std::abs(p[0] - 0x28) > 4 || std::abs(p[1] - 0x30) > 4 || std::abs(p[2] - 0x40) > 4)
                        row++;
                }
                if (row > 0)
                    rows += " " + std::to_string(y) + ":" + std::to_string(row);
                strays += row;
            }
            EXPECT_EQ(strays, 0) << label << ", rows" << rows;
            // the tiles and their shadows inside
            EXPECT_GT(paintedPixels(frame.screen, 48, 50, 215, 128), 500) << label;
        }
    }
}

TEST(RenderClip, RotatedClipKeepsStencil){
    JASPER_REQUIRE_GPU();
    S16On s16;
    // the same list turned: its clip cannot be a scissor, and with filter layers inside it is
    // not analytic either
    Frame frame;
    ASSERT_TRUE(drawScrolled(scaledListDocument("rotate(6deg) scale(1.25)", true), 4, frame));
    EXPECT_GT(frame.stats.stencilDraws, 0u);
    CompareResult result = compareWithGolden("s92/u27_rotated_scroll", frame.screen, width, height);
    EXPECT_TRUE(result.passed) << result.message;
}

namespace {

    // #263, #265, #266: overflow clips whose content draws under a transform of its own
    struct TransformedContentCase {
        const char* label;
        const char* css;
        const char* body;
    };

    const TransformedContentCase transformedContentCases[] = {
        // U129: a scaled panel's rounded scroll viewport (a square one is a scissor), its rows (cut at both
        // edges, reaching the curves) moved by an overshoot translate
        {"overshoot translate",
         "#panel { position: absolute; left: 30px; top: 20px; width: 160px; height: 120px; background-color: #283040;"
         " transform-origin: 0 0; transform: translate(4px, 0px) scale(1.25); }"
         "#view { position: absolute; left: 10px; top: 20px; width: 140px; height: 70px; overflow: hidden; border-radius: 10px; }"
         "#rows { transform: translate(0px, -27px); }"
         ".row { height: 16px; margin-bottom: 2px; background-color: #e04040; } .row.b { background-color: #40c060; }",
         "<div id=\"panel\"><div id=\"view\"><div id=\"rows\"><div class=\"row\"/><div class=\"row b\"/><div class=\"row\"/>"
         "<div class=\"row b\"/><div class=\"row\"/><div class=\"row b\"/><div class=\"row\"/></div></div></div>"},
        // U163: a skewed shine moved across a rounded button, reaching its curves
        {"shine in a rounded clip",
         "#btn { position: absolute; left: 20px; top: 40px; width: 220px; height: 90px; border-radius: 36px; overflow: hidden;"
         " background-color: #305080; }"
         "#shine { position: absolute; left: 0px; top: 0px; bottom: 0px; width: 50px; background-color: #f0e0a0;"
         " transform: translateX(-8px) skewX(-20deg); }",
         "<div id=\"btn\"><div id=\"shine\"/></div>"},
        // U163: a rectangular clip inside a swinging (turned) tag, its content moving
        {"rectangle under a turned ancestor",
         "#tag { position: absolute; left: 60px; top: 40px; width: 180px; height: 120px; background-color: #503050;"
         " transform: rotate(8deg); }"
         "#clip { position: absolute; left: 20px; top: 20px; width: 140px; height: 80px; overflow: hidden; }"
         "#shine { width: 60px; height: 100px; margin-top: -10px; background-color: #f0e0a0; transform: translateX(110px); }",
         "<div id=\"tag\"><div id=\"clip\"><div id=\"shine\"/></div></div>"},
        // U164: a turning square inside a rounded frame, reaching its curves
        {"turned content in a rounded clip",
         "#frame { position: absolute; left: 60px; top: 30px; width: 160px; height: 160px; border-radius: 50px; overflow: hidden;"
         " background-color: #284038; }"
         "#spin { position: absolute; left: 10px; top: 10px; width: 140px; height: 140px; background-color: #e0a020;"
         " transform: rotate(30deg); }",
         "<div id=\"frame\"><div id=\"spin\"/></div>"},
    };

}

// #263, #265, #266: an overflow clip whose content has a transform of its own that differs from the
// clip's by a translation, a turn, a skew or a scale stays analytic (the shaders map the fragment
// into the clip's space): no stencil, no layer, the stencil's image but at edges
TEST(RenderClip, TransformedContentKeepsAnalyticClip){
    JASPER_REQUIRE_GPU();
    for (const TransformedContentCase& c : transformedContentCases){
        for (int samples : {4, 1}){
            const std::string label = std::string(c.label) + ", " + std::to_string(samples) + " samples";
            const std::string rml = documentOf(c.css, c.body);
            Frame frame;
            {
                S16On s16;
                ASSERT_TRUE(drawDocument(rml, samples, frame)) << label;
            }
            EXPECT_EQ(frame.stats.stencilDraws, 0u) << label;
            EXPECT_GT(frame.stats.analyticClips, 0u) << label;
            EXPECT_EQ(frame.stats.layersPushed, 0u) << label;
            EXPECT_EQ(frame.stats.passes, 1u) << label;
            if (samples == 1)
                continue;
            Frame stencil;
            {
                ClassicReplay classic;
                ASSERT_TRUE(drawDocument(rml, samples, stencil)) << label;
            }
            EXPECT_GT(stencil.stats.stencilDraws, 0u) << label;
            EXPECT_TRUE(similar(frame.screen, stencil.screen, label));
        }
    }
}

// #266 (U164): a turned image (the port's spinning starburst) inside a rounded overflow clip, clear of
// its curves, is clipped by the scissor: the mask is not drawn, the image is the unclipped one
TEST(RenderClip, TurnedContentInsideAClipIsAScissor){
    JASPER_REQUIRE_GPU();
    S16On s16;
    const char* const spin = "#spin { position: absolute; left: 70px; top: 50px; width: 80px; height: 80px; background-size: 100% 100%;"
                             " background-image: url(../common/checker.png); transform: rotate(30deg); }";
    auto document = [&](const char* clip){
        return documentOf(std::string("#frame { position: absolute; left: 20px; top: 10px; width: 280px; height: 220px; border-radius: 24px; ") +
                              clip + " } " + spin,
                          "<div id=\"frame\"><div id=\"spin\"/></div>");
    };
    for (int samples : {4, 1}){
        const std::string label = std::to_string(samples) + " samples";
        Frame frame, reference;
        ASSERT_TRUE(drawDocument(document("overflow: hidden;"), samples, frame)) << label;
        ASSERT_TRUE(drawDocument(document(""), samples, reference)) << label;
        EXPECT_EQ(frame.stats.stencilDraws, 0u) << label;
        EXPECT_GE(frame.stats.stencilClipsElided, 1u) << label;
        EXPECT_EQ(frame.stats.layersPushed, 0u) << label;
        EXPECT_EQ(frame.stats.passes, 1u) << label;
        EXPECT_LE(largestDifference(frame.screen, reference.screen), 1) << label;
    }
}
