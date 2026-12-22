// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Pixel and behaviour guards of HTML UI reports filed against older builds (#67, #68, #69, #226,
// #257, #267, #269, #573), each written from the CSS its issue gives: a document in the full path
// (UIDocumentSystem, the offscreen pass, the composite) at 1280x720, read back and probed. A
// report that does not reproduce keeps its test so the behaviour cannot come back.

#include "InspectorTestCommon.h"
#include "TestGoldenCommon.h"

#include "HtmlUIClock.h"
#include "LuaBinding.h"
#include "object/ui/UIDocument.h"
#include "object/ui/UIElement.h"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>

#include "lua.hpp"
#include "LuaBridge.h"

#include <cctype>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // the UI clock pinned for the scope (CSS animations sampled at chosen times)
    struct ReportedPinnedClock {
        explicit ReportedPinnedClock(double seconds){ HtmlUIClock::setFixedTime(seconds); }
        ~ReportedPinnedClock(){ HtmlUIClock::setFixedTime(std::nullopt); }
    };

    class ReportedPixelsTest : public InspectorTestBase {
    protected:
        std::unique_ptr<SceneFixture> fixture;
        std::unique_ptr<UIDocument> document;

        void TearDown() override{
            runLua("doc = nil; collectgarbage()");
            document.reset();
            fixture.reset();
            InspectorTestBase::TearDown();
        }

        void load(const std::string& name, const std::string& css, const std::string& body){
            page(name, css, body);
            fixture.reset(new SceneFixture());
            document.reset(new UIDocument(fixture->addDocument("ui/" + name + ".html")));
            ASSERT_TRUE(fixture->waitUntilLoaded());
        }

        // a fixture image of the browser-parity suite copied beside the documents
        void copyImage(const std::string& name){
            const std::filesystem::path source = std::filesystem::path(JASPER_HTMLUI_TEST_SOURCE_DIR) / "fixtures" / "p3" / "paint" / "img" / name;
            std::error_code error;
            std::filesystem::copy_file(source, dir / "ui" / name, std::filesystem::copy_options::overwrite_existing, error);
            ASSERT_FALSE(error) << source << ": " << error.message();
        }

        static ::testing::AssertionResult capture(Screen& screen, int frames = 2){
            GpuEnvironment::drawFrames(frames);
            if (!screen.read())
                return ::testing::AssertionFailure() << "readback of the target failed";
            return ::testing::AssertionSuccess();
        }

        static std::string runLua(const std::string& code){
            lua_State* L = LuaBinding::getLuaState();
            if (luaL_loadstring(L, code.c_str()) != LUA_OK || LuaBinding::pcallWithTraceback(L, 0, 0) != LUA_OK){
                std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
                lua_pop(L, 1);
                return "error: " + error;
            }
            return std::string();
        }

        void documentToLua(){
            lua_State* L = LuaBinding::getLuaState();
            if (!luabridge::push(L, *document))
                lua_pushnil(L);
            lua_setglobal(L, "doc");
        }
    };

    // a computed colour as getStyle writes it (rgb()/rgba() with any spacing, or #rrggbb[aa])
    bool sameColor(const std::string& value, int r, int g, int b){
        std::vector<int> numbers;
        if (!value.empty() && value[0] == '#' && value.size() >= 7){
            for (size_t i = 1; i < 7; i += 2)
                numbers.push_back(std::stoi(value.substr(i, 2), nullptr, 16));
        }else{
            for (size_t i = 0; i < value.size();){
                if (std::isdigit(static_cast<unsigned char>(value[i]))){
                    size_t used = 0;
                    numbers.push_back(std::stoi(value.substr(i), &used));
                    i += used;
                }else{
                    i++;
                }
            }
        }
        return numbers.size() >= 3 && numbers[0] == r && numbers[1] == g && numbers[2] == b;
    }

    int channelDelta(const uint8_t* p, int r, int g, int b){
        return std::max(std::abs(p[0] - r), std::max(std::abs(p[1] - g), std::abs(p[2] - b)));
    }

}

// #69: a soft band of positioned stops and 16 evenly spaced stops, each the background of a
// 600x300 div, drawn as a browser draws them (premultiplied interpolation over #1E1E1E)
TEST_F(ReportedPixelsTest, GradientStopPositionsAndSixteenStops){
    JASPER_REQUIRE_GPU();
    std::string sixteenWhite = "linear-gradient(to right";
    std::string sixteenAlpha = "linear-gradient(to right";
    for (int i = 0; i < 16; i++){
        sixteenWhite += ", rgba(255,255,255,1)";
        sixteenAlpha += ", rgba(255,255,255," + std::to_string(i / 15.0) + ")";
    }
    sixteenWhite += ")";
    sixteenAlpha += ")";
    load("gradients", "* { margin: 0; }\n"
         ".g { position: absolute; left: 0; width: 600px; height: 300px; }\n"
         "#band { top: 0; background: linear-gradient(to right, rgba(255,255,255,0) 21%, rgba(255,255,255,.9) 30%, rgba(255,255,255,0) 39%); }\n"
         "#white { left: 640px; top: 0; background: " + sixteenWhite + "; }\n"
         "#alpha { top: 340px; background: " + sixteenAlpha + "; }\n",
         "<div class=\"g\" id=\"band\"></div><div class=\"g\" id=\"white\"></div><div class=\"g\" id=\"alpha\"></div>");
    Screen screen;
    ASSERT_TRUE(capture(screen));
    const auto over = [](double alpha){ return int(std::lround(goldenBackground + (255 - goldenBackground) * alpha)); };
    // the band: transparent up to 21 %, 0.9 white at 30 %, transparent again from 39 %
    EXPECT_TRUE(screen.is(60, 150, goldenBackground, goldenBackground, goldenBackground, 4));
    EXPECT_TRUE(screen.is(153, 150, over(0.45), over(0.45), over(0.45), 12)) << "half way up the soft edge";
    EXPECT_TRUE(screen.is(180, 150, over(0.9), over(0.9), over(0.9), 8)) << "the band's peak";
    EXPECT_TRUE(screen.is(207, 150, over(0.45), over(0.45), over(0.45), 12)) << "half way down the soft edge";
    EXPECT_TRUE(screen.is(300, 150, goldenBackground, goldenBackground, goldenBackground, 4));
    // sixteen white stops: white everywhere
    for (int x : {645, 800, 940, 1235})
        EXPECT_TRUE(screen.is(x, 150, 255, 255, 255, 3)) << "x " << x;
    // sixteen stops of rising alpha: the alpha follows x
    for (double f : {0.1, 0.5, 0.9}){
        const int x = int(f * 600.0);
        EXPECT_TRUE(screen.is(x, 490, over(f), over(f), over(f), 10)) << "at " << f;
    }
}

// #68: an absolute 46x314 bar with filter: blur(14px) and skewX(-16deg), in a scaled card in a
// grid scaled by 0.6, draws a blurred bar where its box is
TEST_F(ReportedPixelsTest, BlurInsideScaledAncestors){
    JASPER_REQUIRE_GPU();
    load("blur-transformed", "* { margin: 0; }\n"
         ".grid { position: absolute; left: 100px; top: 100px; width: 1000px; height: 900px; transform-origin: 0 0; transform: scale(0.6); }\n"
         ".card { position: absolute; left: 50px; top: 50px; width: 500px; height: 600px; transform-origin: 0 0; transform: scale(1.2); }\n"
         ".shine { position: absolute; left: 100px; top: 50px; width: 46px; height: 314px; background: rgba(255,255,255,.55);"
         " filter: blur(14px); transform: skewX(-16deg); }\n"
         ".plain { position: absolute; left: 300px; top: 50px; width: 46px; height: 314px; background: rgba(255,255,255,.55);"
         " transform: skewX(-16deg); }\n",
         "<div class=\"grid\"><div class=\"card\"><div class=\"shine\"></div><div class=\"plain\"></div></div></div>");
    Screen screen;
    ASSERT_TRUE(capture(screen));
    // card origin (130, 130), scale 0.72: the blurred bar's box centre is at (218.6, 279.0), the
    // plain one's at (362.6, 279.0)
    const InkBox plain = screen.inkOnBackground({305, 120, 440, 440}, 20);
    ASSERT_FALSE(plain.empty()) << "the plain bar is drawn";
    const InkBox blurred = screen.inkOnBackground({120, 100, 304, 460}, 20);
    EXPECT_FALSE(blurred.empty()) << "the blurred bar is drawn";
    EXPECT_GT(screen.at(218, 279)[0], goldenBackground + 40) << "its centre is lit";
    EXPECT_GT(blurred.width(), plain.width()) << "and spread wider than the sharp one";
}

// #67: 128 px text with an outline and a glow, shrinking (scale 1 -> 0.85) and fading out: every
// frame draws the glyphs smaller and fainter, never a box over them (the gap the letter spacing
// leaves between I and L stays the background)
TEST_F(ReportedPixelsTest, LargeEffectTextShrinksAndFades){
    JASPER_REQUIRE_GPU();
    ReportedPinnedClock clock(0.0);
    load("effect-fade", "* { margin: 0; }\n"
         "@keyframes out { from { transform: scale(1); opacity: 1; } to { transform: scale(0.85); opacity: 0; } }\n"
         "#title { position: absolute; left: 100px; top: 100px; width: 900px; font-size: 128px; line-height: 160px; color: #ffe0e0;"
         " letter-spacing: 120px; font-effect: outline(8px #ff0000), glow(3px 22px #ff0000); animation: out 1s linear forwards; }\n",
         "<div id=\"title\">IL</div>");
    const PixelRect region{0, 0, 1280, 720};
    Screen screen;
    ASSERT_TRUE(capture(screen, 3));
    const auto keep = [&](double t){
        std::filesystem::create_directories(getOutputDirectory());
        const std::string path = getOutputDirectory() + "/reported-effect-fade-" + std::to_string(int(t * 100)) + ".png";
        writePng(path, screen.rgba, screen.width, screen.height);
        return path;
    };
    keep(0.0);
    const InkBox first = screen.inkOnBackground(region, 40);
    ASSERT_GT(first.count, 2000u) << "the outlined, glowing glyphs are drawn";
    ASSERT_GT(first.width(), 150);
    size_t previous = first.count;
    for (double t : {0.1, 0.25, 0.4, 0.55, 0.7, 0.85}){
        HtmlUIClock::setFixedTime(t);
        ASSERT_TRUE(capture(screen, 2));
        const std::string kept = keep(t);
        const InkBox ink = screen.inkOnBackground(region, 40);
        EXPECT_LE(ink.count, previous + previous / 50) << kept << ": at " << t << " s more is drawn (" << previous << " -> " << ink.count << ")";
        EXPECT_LE(ink.width(), first.width() + 2) << kept;
        EXPECT_LE(ink.height(), first.height() + 2) << kept;
        if (!ink.empty()){
            const int x = int(ink.centerX()), y = (ink.y0 + ink.y1) / 2;
            EXPECT_LE(channelDelta(screen.at(x, y), goldenBackground, goldenBackground, goldenBackground), 30)
                << kept << ": the gap between the letters at (" << x << ", " << y << ") is filled";
        }
        previous = ink.count;
    }
}

// #226: CSS filter on an element whose paint is a 9-slice border-image changes its pixels
TEST_F(ReportedPixelsTest, FilterOnABorderImage){
    JASPER_REQUIRE_GPU();
    copyImage("nine-slice.png");
    load("filter-nine-slice", "* { margin: 0; }\n"
         ".b { position: absolute; top: 10px; width: 120px; height: 80px; box-sizing: border-box; border: 20px solid transparent;"
         " border-image: url(nine-slice.png) 10 fill / 20px; image-rendering: pixelated; }\n"
         "#plain { left: 10px; }\n"
         "#gray { left: 150px; filter: grayscale(1); }\n"
         "#dark { left: 290px; filter: brightness(0.5); }\n",
         "<div class=\"b\" id=\"plain\"></div><div class=\"b\" id=\"gray\"></div><div class=\"b\" id=\"dark\"></div>");
    Screen screen;
    ASSERT_TRUE(capture(screen));
    // the top-left corner slice is red, the fill white
    ASSERT_TRUE(screen.is(15, 15, 255, 0, 0, 3));
    ASSERT_TRUE(screen.is(70, 50, 255, 255, 255, 3));
    const uint8_t* gray = screen.at(155, 15);
    EXPECT_LE(std::abs(gray[0] - gray[1]), 3) << "grayscale(1) takes the red away: (" << int(gray[0]) << ", " << int(gray[1]) << ", " << int(gray[2]) << ")";
    EXPECT_TRUE(screen.is(295, 15, 128, 0, 0, 6)) << "brightness(0.5) halves the corner";
    EXPECT_TRUE(screen.is(350, 50, 128, 128, 128, 6)) << "and the fill";
}

// #257: an <img> whose src a Lua script changes with setAttribute draws the new picture, and an
// <img> given its first src from Lua draws it too
TEST_F(ReportedPixelsTest, ImageSourceChangedFromLua){
    JASPER_REQUIRE_GPU();
    copyImage("tile.png");
    copyImage("nine-slice.png");
    load("img-src", "* { margin: 0; }\n"
         "img { position: absolute; top: 20px; width: 34px; height: 34px; display: inline-block; }\n"
         "#marker { left: 20px; }\n"
         "#late { left: 80px; }\n",
         "<img id=\"marker\" src=\"tile.png\"><img id=\"late\">");
    Screen screen;
    // tile.png's top-left quadrant is red (204, 51, 51)
    ASSERT_TRUE(capture(screen));
    ASSERT_TRUE(screen.is(30, 30, 204, 51, 51, 12)) << "the first picture is drawn";
    documentToLua();
    ASSERT_EQ(runLua("doc:getElementById('marker'):setAttribute('src', 'nine-slice.png')\n"
                     "doc:getElementById('late'):setAttribute('src', 'nine-slice.png')"), "");
    // nine-slice.png's centre is white
    ASSERT_TRUE(capture(screen));
    const bool drawn = screen.is(37, 37, 255, 255, 255, 12) && screen.is(97, 37, 255, 255, 255, 12);
    EXPECT_TRUE(drawn) << "the changed pictures are drawn: marker (" << int(screen.at(37, 37)[0]) << ", " << int(screen.at(37, 37)[1]) << ", "
                       << int(screen.at(37, 37)[2]) << "), late (" << int(screen.at(97, 37)[0]) << ", " << int(screen.at(97, 37)[1]) << ", "
                       << int(screen.at(97, 37)[2]) << ")";
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN, "[HTML UI]"), 0u) << logText(D_LOG_WARN);
}

// #267: font-effect with !important in a stylesheet beats the one Lua writes inline, as color
// does, and an inline value written with !important is taken as color's is
TEST_F(ReportedPixelsTest, FontEffectImportant){
    JASPER_REQUIRE_GPU();
    load("effect-important", "* { margin: 0; }\n"
         ".count { position: absolute; left: 20px; top: 20px; font-size: 32px; }\n"
         ".th .count-text { color: #ffffff !important; font-effect: outline(3px #000000) !important; }\n",
         "<div class=\"th\"><div class=\"count\"><span class=\"count-text\" id=\"t\">12</span></div>"
         "<span id=\"inline\" style=\"position: absolute; left: 20px; top: 100px\">34</span></div>");
    TestSystem::get().clearLogs();
    UIElement text = document->getElementById("t");
    ASSERT_TRUE(text.isValid());
    // what UIKit.styleText writes
    text.setStyle("font-effect", "glow(2px 4px #ff0000)");
    text.setStyle("color", "#00ff00");
    GpuEnvironment::drawFrames(2);
    EXPECT_TRUE(sameColor(text.getStyle("color"), 255, 255, 255)) << text.getStyle("color");
    EXPECT_NE(text.getStyle("font-effect").find("outline"), std::string::npos) << "the stylesheet's !important wins: " << text.getStyle("font-effect");
    EXPECT_EQ(text.getStyle("font-effect").find("glow"), std::string::npos) << text.getStyle("font-effect");

    UIElement other = document->getElementById("inline");
    ASSERT_TRUE(other.isValid());
    other.setStyle("color", "#00ff00 !important");
    other.setStyle("font-effect", "outline(3px #000000) !important");
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN, "is not supported (dropped)"), 0u) << logText(D_LOG_WARN);
    EXPECT_TRUE(sameColor(other.getStyle("color"), 0, 255, 0)) << other.getStyle("color");
    EXPECT_NE(other.getStyle("font-effect").find("outline"), std::string::npos) << other.getStyle("font-effect");
}

// #269: a stylesheet @imports another (document-relative and from the assets root): its rules and
// its @keyframes apply
TEST_F(ReportedPixelsTest, StylesheetImportsAnother){
    JASPER_REQUIRE_GPU();
    ReportedPinnedClock clock(0.0);
    write("ui/shared/widgets.css", ".chip { background-color: #00ff00; }\n");
    write("titles/titles.css", "@keyframes title-slide { from { left: 0px; } to { left: 200px; } }\n");
    load("imports", "@import url(\"shared/widgets.css\");\n@import \"/titles/titles.css\";\n"
         "* { margin: 0; }\n"
         ".chip { position: absolute; left: 20px; top: 20px; width: 60px; height: 40px; }\n"
         "#title { position: absolute; top: 100px; width: 40px; height: 40px; background-color: #0000ff;"
         " animation: title-slide 1s linear forwards; }\n",
         "<div class=\"chip\"></div><div id=\"title\"></div>");
    HtmlUIClock::setFixedTime(0.5);
    Screen screen;
    ASSERT_TRUE(capture(screen));
    EXPECT_TRUE(screen.is(50, 40, 0, 255, 0, 3)) << "the imported rule paints the chip";
    EXPECT_TRUE(screen.is(120, 120, 0, 0, 255, 3)) << "the imported keyframes move the title to 100px";
    EXPECT_TRUE(screen.isBackground(60, 120));
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN, "[HTML UI]"), 0u) << logText(D_LOG_WARN);
}

// #573: an inset 1px ring in a box-shadow list with a blurred outer shadow (the splash HUD's
// .noise-core, hud.css:49) draws as bright as the ring alone; also on a square box and under a
// background image
TEST_F(ReportedPixelsTest, InsetRingWithBlurredOuterShadow){
    JASPER_REQUIRE_GPU();
    const std::string ring = "inset 0 0 0 1px rgba(143, 191, 143, 0.55)";
    load("inset-ring", "* { margin: 0; }\n"
         ".core { position: absolute; top: 40px; width: 42px; height: 42px; background: rgba(10, 14, 12, 0.95); }\n"
         ".round { border-radius: 50%; }\n"
         ".image { background: linear-gradient(rgba(143, 191, 143, 0.05), rgba(143, 191, 143, 0.05)), rgba(6, 8, 7, 0.82); }\n"
         "#alone { left: 40px; box-shadow: " + ring + "; }\n"
         "#glow { left: 140px; box-shadow: " + ring + ", 0 0 10px rgba(143, 191, 143, 0.2); }\n"
         "#alone-round { left: 240px; box-shadow: " + ring + "; }\n"
         "#glow-round { left: 340px; box-shadow: " + ring + ", 0 0 10px rgba(143, 191, 143, 0.2); }\n"
         "#alone-image { left: 440px; box-shadow: " + ring + "; }\n"
         "#glow-image { left: 540px; box-shadow: " + ring + ", 0 4px 0 rgba(0, 0, 0, 0.6), 0 0 18px rgba(210, 68, 47, 0.8); }\n",
         "<div class=\"core\" id=\"alone\"></div><div class=\"core\" id=\"glow\"></div>"
         "<div class=\"core round\" id=\"alone-round\"></div><div class=\"core round\" id=\"glow-round\"></div>"
         "<div class=\"core image\" id=\"alone-image\"></div><div class=\"core image\" id=\"glow-image\"></div>");
    Screen screen;
    ASSERT_TRUE(capture(screen));
    // the ring is the box's outermost pixel column and row: inside the border box, where no outer
    // shadow paints
    for (int offset : {0, 200, 400}){
        for (const auto& point : {std::pair<int, int>{40, 61}, std::pair<int, int>{61, 40}, std::pair<int, int>{81, 61}}){
            const int x = point.first + offset, y = point.second;
            const uint8_t* alone = screen.at(x, y);
            const uint8_t* glow = screen.at(x + 100, y);
            EXPECT_LE(channelDelta(glow, alone[0], alone[1], alone[2]), 6)
                << "ring at (" << x << ", " << y << ") alone (" << int(alone[0]) << ", " << int(alone[1]) << ", " << int(alone[2])
                << ") vs with the outer shadows (" << int(glow[0]) << ", " << int(glow[1]) << ", " << int(glow[2]) << ")";
        }
    }
    // the ring is visible at all: brighter than the box's inside
    EXPECT_GT(screen.at(40, 61)[1], screen.at(61, 61)[1] + 40);
    EXPECT_GT(screen.at(140, 61)[1], screen.at(161, 61)[1] + 40);
    // the round ones: the brightest pixel of the ring along the middle row
    auto brightest = [&](int x0, int x1){
        int best = 0;
        for (int x = x0; x < x1; x++)
            best = std::max(best, int(screen.at(x, 61)[1]));
        return best;
    };
    EXPECT_NEAR(brightest(340, 346), brightest(240, 246), 6) << "the round ring's left edge";
}
