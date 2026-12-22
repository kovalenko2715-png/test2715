// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S93 R37 / AC43: native Text alignment and Auto Size. The line x offsets of Left, Center, Right
// and Justified, the vertical offsets, and the auto-size fit against a brute-force one over the
// built-in fonts' real layout (STBText::measure); the measure against createText's layout in each
// unit, raster scale and atlas kind (#1135).

#include "buffer/InterleavedBuffer.h"
#include "util/FontFace.h"
#include "util/FontRegistry.h"
#include "util/STBText.h"
#include "util/StringUtils.h"
#include "util/TextAlignment.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace ui_TextLayoutTest_cpp {

using namespace jasperengine;

namespace {

    // glyphs of 10-px advances laid out from x = 0 on each line, as STBText does
    struct LaidOut {
        std::vector<TextGlyphInfo> glyphs;
        std::vector<uint32_t> codepoints;
    };

    // lines: the characters of each line in logical order; breaks: true where the line ends a
    // paragraph with a newline (else it is a wrap that swallowed a space)
    LaidOut layOut(const std::vector<std::string>& lines, const std::vector<bool>& newlineAfter){
        LaidOut out;
        for (size_t l = 0; l < lines.size(); l++){
            float pen = 0.0f;
            for (char c : lines[l]){
                TextGlyphInfo glyph;
                glyph.cluster = (uint32_t)out.codepoints.size();
                glyph.line = (uint32_t)l;
                glyph.penLeft = pen;
                glyph.penRight = pen + 10.0f;
                glyph.space = c == ' ';
                pen += 10.0f;
                out.glyphs.push_back(glyph);
                out.codepoints.push_back((uint32_t)(unsigned char)c);
            }
            if (l + 1 < lines.size())
                out.codepoints.push_back(newlineAfter[l] ? 10u : 32u);
        }
        return out;
    }

    // the offset of each line's first glyph
    std::vector<float> firstOffsets(const LaidOut& text, const std::vector<float>& offsets){
        std::vector<float> first;
        for (size_t i = 0; i < text.glyphs.size(); i++){
            if (text.glyphs[i].line >= first.size())
                first.push_back(offsets[i]);
        }
        return first;
    }

}

TEST(TextLayout, HorizontalAlignmentPerLine){
    // "abcd" (40 px) wraps before "ab" (20 px) and "a b c" (50 px, its last paragraph line),
    // in a box 100 px wide; the first line has a trailing space that does not count
    const LaidOut text = layOut({"abcd ", "ab", "a b c"}, {false, true});

    const std::vector<float> left = TextAlignment::horizontalOffsets(text.glyphs, text.codepoints, 100.0f, TextHorizontalAlignment::LEFT);
    for (float offset : left)
        EXPECT_EQ(offset, 0.0f);

    const std::vector<float> center = firstOffsets(text, TextAlignment::horizontalOffsets(text.glyphs, text.codepoints, 100.0f,
                                                                                        TextHorizontalAlignment::CENTER));
    ASSERT_EQ(center.size(), 3u);
    EXPECT_FLOAT_EQ(center[0], 30.0f);   // (100 - 40) / 2
    EXPECT_FLOAT_EQ(center[1], 40.0f);   // (100 - 20) / 2
    EXPECT_FLOAT_EQ(center[2], 25.0f);   // (100 - 50) / 2

    const std::vector<float> right = firstOffsets(text, TextAlignment::horizontalOffsets(text.glyphs, text.codepoints, 100.0f,
                                                                                       TextHorizontalAlignment::RIGHT));
    EXPECT_FLOAT_EQ(right[0], 60.0f);
    EXPECT_FLOAT_EQ(right[1], 80.0f);
    EXPECT_FLOAT_EQ(right[2], 50.0f);
}

TEST(TextLayout, JustifiedSpreadsWrappedLinesAtTheirSpaces){
    // "aa bb cc" (80 px, two inner spaces) wraps; "dd" ends the paragraph; "ee ff" ends the text
    const LaidOut text = layOut({"aa bb cc", "dd", "ee ff"}, {false, true});
    const std::vector<float> offsets = TextAlignment::horizontalOffsets(text.glyphs, text.codepoints, 120.0f,
                                                                        TextHorizontalAlignment::JUSTIFIED);
    // the 40 px left over go to the two gaps: the second word 20 px on, the third 40
    EXPECT_FLOAT_EQ(offsets[0], 0.0f);    // a
    EXPECT_FLOAT_EQ(offsets[2], 0.0f);    // the first space keeps its place
    EXPECT_FLOAT_EQ(offsets[3], 20.0f);   // b
    EXPECT_FLOAT_EQ(offsets[5], 20.0f);   // the second space
    EXPECT_FLOAT_EQ(offsets[6], 40.0f);   // c
    EXPECT_FLOAT_EQ(offsets[7], 40.0f);   // the line's last glyph ends on the box's right edge
    EXPECT_FLOAT_EQ(text.glyphs[7].penRight + offsets[7], 120.0f);
    // a paragraph's last line and the text's last line stay left
    for (size_t i = 8; i < offsets.size(); i++)
        EXPECT_EQ(offsets[i], 0.0f) << "glyph " << i;
}

TEST(TextLayout, VerticalAlignmentInTheBox){
    // two lines of 20 px, the baseline 15 px below a line's top, in a box 100 px high
    EXPECT_FLOAT_EQ(TextAlignment::verticalOffset(2, 20.0f, 15.0f, 100.0f, TextVerticalAlignment::TOP), 0.0f);
    EXPECT_FLOAT_EQ(TextAlignment::verticalOffset(2, 20.0f, 15.0f, 100.0f, TextVerticalAlignment::MIDDLE), 30.0f);
    EXPECT_FLOAT_EQ(TextAlignment::verticalOffset(2, 20.0f, 15.0f, 100.0f, TextVerticalAlignment::BOTTOM), 60.0f);
    // the first baseline on the middle: 50 - 15
    EXPECT_FLOAT_EQ(TextAlignment::verticalOffset(2, 20.0f, 15.0f, 100.0f, TextVerticalAlignment::BASELINE), 35.0f);
}

TEST(TextLayout, AutoSizeFitsFixedBox){
    STBText font;
    ASSERT_NE(font.load("", {}, 20), nullptr) << "the built-in fonts";

    struct Case { std::string text; unsigned int width, height; bool multiline; };
    const std::vector<Case> cases = {
        {"GAME OVER", 200, 40, false},
        {"Press any key to continue the adventure", 160, 90, true},
        {"A", 300, 300, true},
        {"Supercalifragilistic", 50, 100, true},
    };
    for (const Case& c : cases){
        auto fits = [&](unsigned int size){
            float width = 0.0f, height = 0.0f;
            font.measure(c.text, size, c.width, true, c.multiline, width, height);
            return width <= (float)c.width && height <= (float)c.height;
        };
        // brute force: the largest whole size that fits, else the minimum
        unsigned int expected = 10;
        for (unsigned int size = 10; size <= 72; size++){
            if (fits(size))
                expected = size;
        }
        EXPECT_EQ(TextAlignment::fitSize(10, 72, fits), expected) << c.text;
        // the result does fit (unless nothing does), the next size does not
        const unsigned int fitted = TextAlignment::fitSize(10, 72, fits);
        if (fitted < 72){
            EXPECT_FALSE(fits(fitted + 1)) << c.text;
        }
    }

    // the measure follows the size: twice the size, about twice the width
    float small = 0.0f, large = 0.0f, h = 0.0f;
    font.measure("HELLO", 20, 0, false, false, small, h);
    font.measure("HELLO", 40, 0, false, false, large, h);
    EXPECT_NEAR(large, 2.0f * small, 2.0f);
    EXPECT_GT(small, 0.0f);
}

// #1135: Auto Size fits by STBText::measure, so the measure is the layout createText makes at that
// size: the widest line's advances and the lines' height, in the font size's unit (an em size is
// the em square: the built-in Roboto's (ascender - descender) / unitsPerEm = 1.17 times a pixel
// height's), at any raster scale and with a signed-distance atlas. It used to scale an em size as
// a pixel height and found em texts that fit (1.17 x) wider than they draw.
TEST(TextLayout, AutoSizeMeasureIsTheLayout){
    const std::shared_ptr<FontFace> face = FontRegistry::getBuiltInLatin();
    const float emOverPixel = (float)(face->getAscender() - face->getDescender()) / (float)face->getUnitsPerEm();
    std::printf("[measure] built-in Latin face: (ascender - descender) / unitsPerEm = %.4f\n", emOverPixel);
    ASSERT_GT(emOverPixel, 1.05f) << "the case needs a font whose em differs from its pixel height";

    struct Case { std::string text; unsigned int width; bool fixedWidth, multiline; };
    const std::vector<Case> cases = {
        {"LAUTI BARBER", 648, true, false},                       // #1135's title: one line, no wrap
        {"LAUTI BARBER", 0, false, false},                        // no fixed width
        {"AFEITALE EL CABELLO A LAUTI ANTES DE QUE ACABE EL TIEMPO!", 400, true, true},   // wrapped lines
        {"Supercalifragilistic", 90, true, true},                 // one word wider than the box
        {"two\nlines", 300, true, true},                          // a newline
        {"", 300, true, true},                                    // empty
    };
    const unsigned int size = 61;
    for (bool em : {false, true}){
        for (float rasterScale : {1.0f, 2.0f}){
            for (int sdfPadding : {0, 8}){
                STBTextOptions options;
                options.emSize = em;
                options.rasterScale = rasterScale;
                options.sdfPadding = sdfPadding;
                STBText font;
                font.setOptions(options);
                ASSERT_NE(font.load("", {}, size), nullptr);
                for (const Case& c : cases){
                    SCOPED_TRACE(c.text + (em ? " em" : " pixel height") + " raster x" + std::to_string(rasterScale) +
                                 " sdf " + std::to_string(sdfPadding));
                    InterleavedBuffer buffer;
                    buffer.addAttribute(AttributeType::POSITION, 3);
                    buffer.addAttribute(AttributeType::TEXCOORD1, 2);
                    std::vector<uint16_t> indices;
                    std::vector<Vector2> positions;
                    std::vector<CharExtent> extents;
                    std::vector<TextGlyphInfo> glyphs;
                    unsigned int width = c.width, height = 0;
                    font.createText(c.text, &buffer, indices, positions, extents, width, height, c.fixedWidth, false, c.multiline, false, &glyphs);
                    float laidOut = 0.0f;
                    for (const TextGlyphInfo& glyph : glyphs)
                        laidOut = std::max(laidOut, glyph.penRight);

                    float measuredWidth = 0.0f, measuredHeight = 0.0f;
                    font.measure(c.text, size, c.width, c.fixedWidth, c.multiline, measuredWidth, measuredHeight);
                    if (measuredWidth > 0.0f && rasterScale == 1.0f && sdfPadding == 0)
                        std::printf("[measure] %s, %s: laid out %.2f, measured %.2f, ratio %.4f\n", c.text.c_str(),
                                    em ? "em" : "pixel height", laidOut, measuredWidth, laidOut / measuredWidth);
                    // (the layout runs in raster pixels: its line height rounds there, up to a pixel a line)
                    const float lines = std::max(1.0f, std::round((float)height / (float)font.getLineHeight()));
                    EXPECT_NEAR(measuredWidth, laidOut, 1.0f);
                    EXPECT_NEAR(measuredHeight, (float)height, lines);
                }
            }
        }
    }
}

// #1135, TMP Auto Size: a word wider than the box is broken between its letters only when nothing
// smaller fits, so the measure says when the wrap broke one; a break on a space or a newline is not one
TEST(TextLayout, AutoSizeMeasureReportsABrokenWord){
    STBText font;
    ASSERT_NE(font.load("", {}, 40), nullptr);
    struct Case { std::string text; unsigned int width; bool multiline; bool broken; };
    const std::vector<Case> cases = {
        {"Supercalifragilistic", 90, true, true},
        {"Supercalifragilistic", 90, false, false},    // no wrap: one line, overflowing (its width says it)
        {"Super califragi listic", 300, true, false},  // breaks on spaces
        {"Hi there\nfriend", 400, true, false},
        {"aa Supercalifragilistic bb", 90, true, true},
        {"", 90, true, false},
        {"W", 0, true, false},                         // a zero width: one glyph a line, nothing broken between letters
        {"WW", 0, true, true},
    };
    for (const Case& c : cases){
        float width = 0.0f, height = 0.0f;
        bool broken = !c.broken;
        font.measure(c.text, 40, c.width, true, c.multiline, width, height, &broken);
        EXPECT_EQ(broken, c.broken) << c.text << " in " << c.width;
    }
}

// the fit's cost: a binary search, at most floor(log2(max - min + 1)) + 1 measures whether the text
// fits at the maximum, nothing or something between
TEST(TextLayout, AutoSizeFitMeasuresLogarithmically){
    for (unsigned int answer : {50u, 51u, 86u, 121u, 122u}){
        unsigned int calls = 0;
        const unsigned int fitted = TextAlignment::fitSize(50, 122, [&](unsigned int size){ calls++; return size <= answer; });
        EXPECT_EQ(fitted, answer);
        EXPECT_LE(calls, 7u) << answer;   // 73 sizes
    }
    unsigned int calls = 0;
    EXPECT_EQ(TextAlignment::fitSize(50, 122, [&](unsigned int){ calls++; return false; }), 50u) << "nothing fits: Min";
    EXPECT_LE(calls, 7u);
}

// #1139: measureBox is the box createText gives at another raster scale and SDF padding, whatever
// scale the font was loaded at: what a save writes for a Text sized to its content does not depend
// on the scale the view draws it at
TEST(TextLayout, MeasureBoxIsCreateTextsBoxAtThatScale){
    const unsigned int fontSize = 70;
    STBText loaded;
    ASSERT_NE(loaded.load("", {}, fontSize), nullptr) << "the built-in fonts";
    for (const std::string& text : {std::string("MAPA DEL MUNDO"), std::string("Wj, ay!"), std::string()}){
        for (float raster : {1.0f, 27.0f / 70.0f, 48.0f / 70.0f}){
            for (int sdf : {0, 8}){
                SCOPED_TRACE(text + " raster " + std::to_string(raster) + " sdf " + std::to_string(sdf));
                STBText drawn;
                STBTextOptions options;
                options.rasterScale = raster;
                options.sdfPadding = sdf;
                drawn.setOptions(options);
                ASSERT_NE(drawn.load("", {}, fontSize), nullptr);
                InterleavedBuffer buffer;
                buffer.addAttribute(AttributeType::POSITION, 3);
                buffer.addAttribute(AttributeType::TEXCOORD1, 2);
                std::vector<uint16_t> indices;
                std::vector<Vector2> positions;
                std::vector<CharExtent> extents;
                unsigned int width = 0, height = 0;
                drawn.createText(text, &buffer, indices, positions, extents, width, height, false, false, false, false);

                unsigned int measuredWidth = 1, measuredHeight = 1;
                loaded.measureBox(text, fontSize, raster, sdf, measuredWidth, measuredHeight, false, false, false);
                EXPECT_EQ(measuredWidth, width);
                EXPECT_EQ(measuredHeight, height);
                // a fixed size stays
                unsigned int fixedWidth = 123, fixedHeight = 45;
                loaded.measureBox(text, fontSize, raster, sdf, fixedWidth, fixedHeight, true, true, false);
                EXPECT_EQ(fixedWidth, 123u);
                EXPECT_EQ(fixedHeight, 45u);
            }
        }
    }
}

}  // namespace ui_TextLayoutTest_cpp
