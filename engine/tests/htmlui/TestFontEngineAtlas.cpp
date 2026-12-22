// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The glyph atlas on the GPU (S16 R12, R13, AC12): base pages are R8 (1 MiB each) with a white
// block that untextured geometry batched with them samples; the atlas stays within its budget:
// with 2 MiB and four pages' worth of glyphs cycled across documents, the least recently used
// page is cleared, every drawn frame still has all its glyphs, only the handles that used the
// cleared page get a new version, and the "budget too small" diagnostic is logged once.

#include "TestRenderCommon.h"

#include "HtmlUITexture.h"
#include "RmlFontEngine.h"
#include "util/FontFace.h"
#include "util/FontRegistry.h"

#include <RmlUi/Core/ElementDocument.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const int width = 640;
    const int height = 360;

    struct AtlasBudget {
        explicit AtlasBudget(size_t baseMiB, size_t distanceMiB){
            RmlFontEngine::setAtlasBudget(baseMiB, distanceMiB);
        }
        ~AtlasBudget(){
            RmlFontEngine::setAtlasBudget(0, 0);
        }
    };

    // 62 ASCII letters and digits and the 64 letters of Latin-1 (U+00C0-U+00FF)
    std::string glyphSet(){
        std::string text = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        for (unsigned int c = 0xC0; c <= 0xFF; c++){
            text += (char)(0xC0 | (c >> 6));
            text += (char)(0x80 | (c & 0x3F));
        }
        return text;
    }

    std::string documentOf(int fontSize){
        return "<rml><head><style>body { margin: 0; font-family: sans-serif; color: #ffffff; } p { font-size: " + std::to_string(fontSize) +
               "px; line-height: 1; margin: 0; }</style></head><body><p>" + glyphSet() + "</p></body></rml>";
    }

    int largestDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        int largest = 0;
        for (size_t i = 0; i < a.size() && i < b.size(); i++)
            largest = std::max(largest, std::abs((int)a[i] - (int)b[i]));
        return a.size() == b.size() ? largest : 255;
    }

    // bitmap sizes (under the 128 device px that draw from distance glyphs), about a page each
    const int sizes[4] = {96, 104, 112, 120};

}

TEST(TestFontEngine, AtlasBudgetPagesAreR8){
    JASPER_REQUIRE_GPU();
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    RenderTestContext test(width, height);
    ASSERT_TRUE(test.isValid());
    fonts.ReleaseFontResources();
    ASSERT_NE(test.loadFromMemory(documentOf(24), "render/atlas.rml"), nullptr);
    ASSERT_TRUE(test.renderUntilDrawn());
    // one R8 page: 1 MiB, where RGBA8 was 4
    EXPECT_EQ(fonts.getPageCount(), 1u);
    EXPECT_EQ(fonts.getAtlasBytes(), fonts.getPageCount() * 1024u * 1024u);
    EXPECT_EQ(test.renderer.getStats().atlasBytes, fonts.getAtlasBytes());

    // the page's texture: R8 coverage with its white block
    const std::vector<const HtmlUITexture*> textures = test.renderer.getAtlasTextures();
    ASSERT_EQ(textures.size(), 1u);
    EXPECT_EQ(textures[0]->sample, HtmlUITexture::Sample::COVERAGE);
    EXPECT_TRUE(textures[0]->hasWhiteTexel);
    EXPECT_EQ(textures[0]->uploadedGeneration, *textures[0]->atlasGeneration);
}

TEST(TestFontEngine, AtlasBudgetEvictsLeastRecentlyUsed){
    JASPER_REQUIRE_GPU();
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    // each document drawn alone with room for everything: what its frames must show
    std::vector<std::vector<uint8_t>> references(4);
    {
        AtlasBudget roomy(64, 8);
        for (int i = 0; i < 4; i++){
            RenderTestContext reference(width, height);
            ASSERT_TRUE(reference.isValid());
            ASSERT_NE(reference.loadFromMemory(documentOf(sizes[i]), "render/atlas.rml"), nullptr);
            ASSERT_TRUE(reference.renderUntilDrawn());
            ASSERT_TRUE(reference.readScreen(references[(size_t)i]));
        }
    }

    AtlasBudget tight(2, 4);
    RenderTestContext test(width, height);
    ASSERT_TRUE(test.isValid());
    fonts.ReleaseFontResources();
    TestSystem::get().clearLogs();
    std::vector<Rml::ElementDocument*> documents;
    for (int i = 0; i < 4; i++){
        Rml::ElementDocument* document = test.loadFromMemory(documentOf(sizes[i]), "render/atlas.rml");
        ASSERT_NE(document, nullptr);
        document->Hide();
        documents.push_back(document);
    }
    // a handle that never draws: no page has it as a user, its version stays
    const Rml::FontFaceHandle unused = fonts.GetFontFaceHandle("sans-serif", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, 50);
    const int unusedVersion = fonts.GetVersion(unused);
    auto handleOf = [&](int i){
        return fonts.GetFontFaceHandle("sans-serif", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, sizes[i]);
    };
    const uint64_t evictionsBefore = fonts.getEvictionCount();
    int versions[4] = {0, 0, 0, 0};

    // the documents one after the other, three frames each, three times: a document's glyphs that
    // find no room wait a frame for the page of the one shown before to be unused
    for (int round = 0; round < 3; round++){
        for (int i = 0; i < 4; i++){
            for (Rml::ElementDocument* document : documents)
                document->Hide();
            documents[(size_t)i]->Show();
            for (int frame = 0; frame < 3; frame++){
                ASSERT_TRUE(test.renderFrame());
                EXPECT_LE(fonts.getAtlasBytes(), RmlFontEngine::getBaseBudgetBytes() + RmlFontEngine::getDistanceBudgetBytes());
            }
            std::vector<uint8_t> screen;
            ASSERT_TRUE(test.readScreen(screen));
            EXPECT_LE(largestDifference(screen, references[(size_t)i]), 1) << "document " << i << " in round " << round;
            if (round == 0)
                versions[i] = fonts.GetVersion(handleOf(i));
        }
    }
    EXPECT_GT(fonts.getEvictionCount(), evictionsBefore);
    EXPECT_LE(fonts.getPageCount(), 2u);
    // the documents' pages were cleared (their handles have new versions), only theirs
    int bumped = 0;
    for (int i = 0; i < 4; i++)
        bumped += fonts.GetVersion(handleOf(i)) > versions[i] ? 1 : 0;
    EXPECT_GE(bumped, 1);
    EXPECT_EQ(fonts.GetVersion(unused), unusedVersion);

    // more than four evictions within 120 frames: once per context
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN, "HTMLUI-GEN-0007"), 1u);
}

TEST(TestFontEngine, GlyphsDrawTheSameWhereverTheyArePacked){
    // (S16, transform-aware text) text at a fractional offset and scale filters a texel past each
    // glyph's edges. Drawn from glyphs at the top of a fresh page, and again from the same glyphs
    // packed below another document's: the same pixels (a glyph at the page's top or left edge
    // once read its own edge row there, clamped: the same text drew otherwise once its page was
    // cleared and refilled, a play run after the first, test_html_ui_examples main_menu)
    JASPER_REQUIRE_GPU();
    S16On s16;
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    const std::string moved = "<rml><head><style>body { margin: 0; font-family: sans-serif; color: #ffffff; } "
                              "p { font-size: 24px; line-height: 1; margin: 0; transform: translate(0.4px, 0.45px) scale(1.01); "
                              "transform-origin: 0 0; }</style></head><body><p>" + glyphSet() + "</p></body></rml>";

    std::vector<uint8_t> first;
    {
        RenderTestContext test(width, height);
        ASSERT_TRUE(test.isValid());
        fonts.ReleaseFontResources();
        ASSERT_NE(test.loadFromMemory(moved, "render/atlas-moved.rml"), nullptr);
        ASSERT_TRUE(test.renderUntilDrawn());
        for (int frame = 0; frame < 8; frame++)
            test.renderFrame();
        ASSERT_TRUE(test.readScreen(first));
    }

    std::vector<uint8_t> second;
    {
        RenderTestContext test(width, height);
        ASSERT_TRUE(test.isValid());
        fonts.ReleaseFontResources();
        // another size's glyphs take the page's first shelves
        Rml::ElementDocument* other = test.loadFromMemory(documentOf(40), "render/atlas.rml");
        ASSERT_NE(other, nullptr);
        ASSERT_TRUE(test.renderUntilDrawn());
        other->Hide();
        ASSERT_NE(test.loadFromMemory(moved, "render/atlas-moved.rml"), nullptr);
        ASSERT_TRUE(test.renderUntilDrawn());
        for (int frame = 0; frame < 8; frame++)
            test.renderFrame();
        ASSERT_TRUE(test.readScreen(second));
    }
    fonts.ReleaseFontResources();
    EXPECT_LE(largestDifference(first, second), 1);
}

namespace {

    // the glyphs of the built-in Roboto in ASCII and Latin-1/Extended-A letters, no spaces: some 250 distance glyphs, under
    // the about 350 that one 1024 x 1024 page holds at 140 px, so two such sets do not fit beside each other
    std::string distanceGlyphSet(){
        const std::shared_ptr<FontFace> roboto = FontRegistry::getBuiltInLatin();
        std::string text;
        for (const std::pair<uint32_t, uint32_t>& range : std::vector<std::pair<uint32_t, uint32_t>>{
                 {0x21, 0x7E}, {0xC0, 0x15F}}){
            for (uint32_t c = range.first; c <= range.second; c++){
                if (c == 0xA0 || c == 0xAD || !roboto->hasCodepoint(c))
                    continue;
                if (c < 0x80){
                    text += (char)c;
                }else if (c < 0x800){
                    text += (char)(0xC0 | (c >> 6));
                    text += (char)(0x80 | (c & 0x3F));
                }else{
                    text += (char)(0xE0 | (c >> 12));
                    text += (char)(0x80 | ((c >> 6) & 0x3F));
                    text += (char)(0x80 | (c & 0x3F));
                }
            }
        }
        return text;
    }

}

// #543: text drawn in every frame (a HUD) holds glyphs on every distance page, beside the glyphs of
// a scene that is gone. A new scene's glyphs that find no room are not dropped for good: the next
// frame clears the least recently used page, the HUD's glyphs go back from what was kept aside
// (not made again), and the new text's glyphs take the room the old scene's left
TEST(TestFontEngine, AtlasDistancePagesMakeRoomBesideTextDrawnEveryFrame){
    JASPER_REQUIRE_GPU();
    S16On s16;
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    // (the harness makes distance glyphs at once: S16Switch)
    RenderTestContext test(width, height);
    ASSERT_TRUE(test.isValid());
    Rml::RenderManager& renderManager = test.context->GetRenderManager();
    const Rml::String language;
    const std::string scene = distanceGlyphSet();
    const std::string hud = "\xd9\x85";   // U+0645 of the built-in Noto Sans Arabic: a face of its own
    auto handleOf = [&](Rml::Style::FontWeight weight){
        return fonts.GetFontFaceHandle("sans-serif", Rml::Style::FontStyle::Normal, weight, 140);
    };
    // one frame drawing the texts from distance glyphs: the quads of each
    auto frame = [&](const std::vector<std::pair<Rml::FontFaceHandle, std::string>>& texts){
        fonts.beginContextFrame(renderManager);
        std::vector<size_t> quads;
        for (const auto& text : texts){
            Rml::TextShapingContext shaping{language};
            shaping.distance_field = true;
            Rml::TexturedMeshList meshes;
            fonts.GenerateString(renderManager, text.first, 0, text.second, Rml::Vector2f(0.0f, 200.0f), Rml::ColourbPremultiplied(255, 255, 255, 255),
                                 1.0f, shaping, meshes);
            size_t count = 0;
            for (const Rml::TexturedMesh& mesh : meshes)
                count += mesh.mesh.indices.size() / 6;
            quads.push_back(count);
        }
        fonts.takeContextFrame(renderManager);
        SystemRender::commit();
        return quads;
    };

    // each scene's glyph count with room for everything
    size_t sceneQuads = 0, boldQuads = 0;
    {
        AtlasBudget roomy(8, 64);
        fonts.ReleaseFontResources();
        const std::vector<size_t> quads = frame({{handleOf(Rml::Style::FontWeight::Normal), scene}, {handleOf(Rml::Style::FontWeight::Bold), scene}});
        sceneQuads = quads[0];
        boldQuads = quads[1];
    }
    ASSERT_GT(sceneQuads, 200u);
    ASSERT_GT(boldQuads, 200u);

    // one distance page (4 MiB): the first scene with the HUD
    AtlasBudget onePage(8, 4);
    fonts.ReleaseFontResources();
    TestSystem::get().clearLogs();
    const Rml::FontFaceHandle regular = handleOf(Rml::Style::FontWeight::Normal);
    const Rml::FontFaceHandle bold = handleOf(Rml::Style::FontWeight::Bold);   // synthetic bold: glyphs of their own
    std::vector<size_t> quads;
    for (int i = 0; i < 3; i++)
        quads = frame({{regular, scene}, {regular, hud}});
    ASSERT_EQ(quads[0], sceneQuads) << "the first scene fits the page";
    ASSERT_EQ(quads[1], 1u);
    ASSERT_EQ(fonts.getDistancePageCount(), 1u);
    const uint64_t evictionsBefore = fonts.getEvictionCount();

    // the next scene (synthetic bold: as many glyphs again, which do not fit beside the first's) with the same HUD
    for (int i = 0; i < 10; i++)
        quads = frame({{bold, scene}, {regular, hud}});
    EXPECT_EQ(quads[0], boldQuads) << "every glyph of the new scene is drawn";
    EXPECT_EQ(quads[1], 1u) << "and the HUD's";
    EXPECT_GT(fonts.getEvictionCount(), evictionsBefore) << "the page was cleared to make room";
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR, "does not fit in the font atlas"), 0u);
    EXPECT_LE(fonts.getAtlasBytes(), RmlFontEngine::getBaseBudgetBytes() + RmlFontEngine::getDistanceBudgetBytes());

    fonts.ReleaseFontResources();
}

TEST(FontEngineAtlas, EffectBitmapSharedAcrossColourAndOffset){
    // S93 R12 (AC16): CPU effect bitmaps are keyed by their shape, not their colour or offset: an outline and a glow
    // without blur of the same width, in two colours and the glow moved, draw from one bitmap per glyph. (Red on base:
    // two, keyed by each effect's fingerprint.)
    JASPER_REQUIRE_GPU();
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    const bool gpuEffects = RmlFontEngine::isGpuTextEffects();
    RmlFontEngine::setGpuTextEffectsForTesting(false);   // the CPU path: effect glyphs in RGBA8 pages
    {
        RenderTestContext test(width, height);
        ASSERT_TRUE(test.isValid());
        fonts.ReleaseFontResources();
        const std::string rml = "<rml><head><style>body { margin: 0; font-family: sans-serif; color: #ffffff; font-size: 48px; } "
                                "#a { position: absolute; left: 20px; top: 20px; font-effect: outline(4px #ff0000); } "
                                "#b { position: absolute; left: 200px; top: 20px; font-effect: glow(4px 0px 3px 2px #0000ff); }"
                                "</style></head><body><p id=\"a\">A</p><p id=\"b\">A</p></body></rml>";
        ASSERT_NE(test.loadFromMemory(rml, "render/effect-share.rml"), nullptr);
        ASSERT_TRUE(test.renderUntilDrawn());
        EXPECT_EQ(fonts.getEffectGlyphCount(), 1u);
        EXPECT_EQ(fonts.getEffectPageCount(), 1u);
    }
    fonts.ReleaseFontResources();
    RmlFontEngine::setGpuTextEffectsForTesting(gpuEffects);
}
