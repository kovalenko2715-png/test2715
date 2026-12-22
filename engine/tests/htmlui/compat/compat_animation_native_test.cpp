// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// ForkFeature::TimingFunctions, AnimationLonghands and IndividualTransforms (phase 3 p3-animation,
// docs/html-ui/FORK.md P3-A1..P3-A5). With them compat writes transitions, animations, a keyframe's
// own easing, @starting-style and translate / rotate / scale as declared (normalized), and RmlUi
// reads its output to the same computed lists; forced absent, phase 2's rewrites are still there
// (merged shorthands, nearest tweens, mirrored keyframes, -html-animation-fill, merged transform).

#include "htmlui/compat/DiagnosticCodes.h"
#include "htmlui/compat/Diagnostics.h"
#include "htmlui/compat/ForkFeatures.h"
#include "htmlui/compat/SourceFiles.h"
#include "htmlui/compat/css/CssRewriter.h"

#include "harness/RecordingRenderInterface.h"
#include "HtmlUI.h"
#include "HtmlUIClock.h"
#include "RmlSystem.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Animation.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::htmlui::compat;

namespace {

    struct Rewritten {
        std::string rcss;
        std::vector<Diagnostic> diagnostics;

        bool has(const std::string& text) const { return rcss.find(text) != std::string::npos; }
        bool reported(DiagCode code) const {
            for (const Diagnostic& d : diagnostics){
                if (d.code == code)
                    return true;
            }
            return false;
        }
        size_t warnings() const {
            size_t count = 0;
            for (const Diagnostic& d : diagnostics){
                if (d.severity != Severity::Info)
                    count++;
            }
            return count;
        }
    };

    Rewritten rewrite(const std::string& css, const ForkFeatures& fork){
        SourceFiles files;
        const uint32_t file = files.add("ui/animation.css", css);
        DiagnosticSink sink(files);
        CompatOptions options;
        options.fork = fork;
        RewriteContext context;
        context.files.read = [](const std::string&, std::string&){ return false; };
        context.files.exists = [](const std::string&){ return true; };
        CssRewriter rewriter(options, files, sink, context);
        StylesheetInput input;
        input.file = file;
        input.text = files.text(file);
        const RewriteResult result = rewriter.rewrite(Span<const StylesheetInput>(&input, 1));
        Rewritten out;
        for (const StylesheetOutput& sheet : result.sheets)
            out.rcss += sheet.rcss;
        out.diagnostics = sink.diagnostics();
        return out;
    }

    ForkFeatures without(ForkFeature feature){
        return ForkFeatures::present().with(feature, false);
    }

    const char* kSheet =
        ".btn { transition: background 0.2s ease-in-out, outline-color 150ms steps(3, jump-start) 50ms, scale .2s cubic-bezier(0.2, 0, 0, 1.4), "
        "display 1s allow-discrete; }\n"
        ".btn:hover { transition-duration: 0s; }\n"
        ".spin { animation: turn 1.5s linear infinite alternate-reverse both paused, fade 300ms 2.5 forwards; }\n"
        ".item:nth-child(2) { animation-delay: 100ms; animation-play-state: running; animation-composition: add; }\n"
        ".card { translate: 10px 20%; rotate: x 45deg; scale: 150% 2; transform: skewX(10deg); }\n"
        "@keyframes turn { from { rotate: 0deg; animation-timing-function: ease-in; } 50% { rotate: 90deg; } to { rotate: 180deg; } }\n"
        "@keyframes fade { from { opacity: 0; } }\n"
        "@starting-style { .panel.open { opacity: 0; } }\n"
        ".panel { transition: opacity 0.3s; @starting-style { translate: 0 20px; } }\n";

}

TEST(CompatAnimationNative, WrittenAsDeclared){
    const ForkFeatures present = ForkFeatures::present();
    ASSERT_TRUE(present.has(ForkFeature::TimingFunctions));
    ASSERT_TRUE(present.has(ForkFeature::AnimationLonghands));
    ASSERT_TRUE(present.has(ForkFeature::IndividualTransforms));
    const Rewritten out = rewrite(kSheet, present);

    // transitions: CSS easings and allow-discrete kept; names compat writes as another property mapped
    // (background and outline-color are the fork's own with BackgroundLayers and Outline)
    EXPECT_TRUE(out.has("transition: background 0.2s ease-in-out, outline-color 0.15s steps(3, jump-start) 0.05s, "
                        "scale 0.2s cubic-bezier(0.2, 0, 0, 1.4), display 1s allow-discrete;")) << out.rcss;
    // a longhand alone is itself (phase 2 merged it with a base rule)
    EXPECT_TRUE(out.has("transition-duration: 0s;")) << out.rcss;
    // animations: every component written, the keyframes name last; no mirrored keyframes, no fill emulation
    EXPECT_TRUE(out.has("animation: 1.5s linear 0s infinite alternate-reverse both paused turn, 0.3s ease 0s 2.5 normal forwards running fade;")) << out.rcss;
    EXPECT_TRUE(out.has("animation-delay: 0.1s;")) << out.rcss;
    EXPECT_TRUE(out.has("animation-play-state: running;")) << out.rcss;
    EXPECT_TRUE(out.has("animation-composition: add;")) << out.rcss;
    EXPECT_FALSE(out.has("turn-rev")) << out.rcss;
    EXPECT_FALSE(out.has("-html-animation-fill")) << out.rcss;
    // a keyframe's own easing
    EXPECT_TRUE(out.has("animation-timing-function: ease-in;")) << out.rcss;
    // translate / rotate / scale next to transform
    EXPECT_TRUE(out.has("translate: 10px 20%;")) << out.rcss;
    EXPECT_TRUE(out.has("rotate: x 45deg;")) << out.rcss;
    EXPECT_TRUE(out.has("scale: 150% 2;")) << out.rcss;
    EXPECT_TRUE(out.has("transform: skewX(10deg);")) << out.rcss;
    // @starting-style: top level and nested
    EXPECT_TRUE(out.has("@starting-style {\n#htmlui-root .panel.open {\nopacity: 0;\n}\n}")) << out.rcss;
    EXPECT_TRUE(out.has("@starting-style {\n#htmlui-root .panel {\ntranslate: 0 20px;\n}\n}")) << out.rcss;

    // the only note: animation-composition: add composites as replace
    EXPECT_EQ(out.warnings(), 0u) << out.rcss;
    size_t notes = 0;
    for (const Diagnostic& d : out.diagnostics){
        if (d.code == codes::NestingFlattened)
            continue;
        notes++;
        EXPECT_EQ(d.code, codes::AnimationApproximated) << toText(d);
    }
    EXPECT_EQ(notes, 1u);
}

TEST(CompatAnimationNative, RmlUiReadsTheOutput){
    ASSERT_TRUE(HtmlUI::acquire());
    const Rewritten out = rewrite(kSheet, ForkFeatures::present());
    const unsigned warningsBefore = HtmlUI::getSystemInterface().getWarningCount();
    Rml::SharedPtr<Rml::StyleSheetContainer> sheet = Rml::Factory::InstanceStyleSheetString(out.rcss);
    ASSERT_NE(sheet, nullptr);
    EXPECT_EQ(HtmlUI::getSystemInterface().getWarningCount(), warningsBefore) << out.rcss;
    HtmlUI::release();
}

TEST(CompatAnimationNative, TimingFunctionsPassThroughWithoutApproximation){
    ASSERT_TRUE(HtmlUI::acquire());
    const char* values[] = {
        "linear", "ease", "ease-in", "ease-out", "ease-in-out", "step-start", "step-end",
        "cubic-bezier(0.16, 1, 0.3, 1)", "cubic-bezier(0.68, -0.55, 0.265, 1.55)",
        "steps(4, jump-start)", "steps(4, jump-end)", "steps(4, jump-none)", "steps(4, jump-both)",
        "linear(0, 0.25 25% 75%, 1)", "linear(0 0%, 0.5 0%, 1)", "linear(0.4)"
    };
    for (const char* value : values){
        SCOPED_TRACE(value);
        const Rewritten out = rewrite(std::string(".box { transition: translate 1s ") + value +
                                      "; animation-timing-function: " + value + "; }", ForkFeatures::present());
        EXPECT_FALSE(out.reported(codes::EasingApproximated));
        EXPECT_FALSE(out.reported(codes::StepsApproximated));
        EXPECT_EQ(out.warnings(), 0u) << out.rcss;
        EXPECT_TRUE(out.has(std::string("animation-timing-function: ") + value + ";")) << out.rcss;
        const unsigned warningsBefore = HtmlUI::getSystemInterface().getWarningCount();
        EXPECT_NE(Rml::Factory::InstanceStyleSheetString(out.rcss), nullptr) << out.rcss;
        EXPECT_EQ(HtmlUI::getSystemInterface().getWarningCount(), warningsBefore) << out.rcss;
    }
    HtmlUI::release();
}

// A property declared as a CSS-wide keyword ('font: inherit' on a button) transitions from and to what the
// keyword stands for (FORK.md P3-A3 fix): the after-change values were the keyword itself, which the font size
// computed as 0 px (RMLUI_ERROR in a debug RmlUi), so the parent's change never transitioned.
TEST(CompatAnimationNative, InheritKeywordTransitionsTheInheritedValue){
    ASSERT_TRUE(HtmlUI::acquire());
    std::vector<std::string> errors;
    HtmlUI::getSystemInterface().setLogListener([&errors](Rml::Log::Type type, const std::string& message){
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
            errors.push_back(message);
    });
    HtmlUIClock::setFixedTime(0.0);
    test::RecordingRenderInterface recording;
    Rml::Context* context = Rml::CreateContext("animation-native-inherit", Rml::Vector2i(400, 300), &recording);
    ASSERT_NE(context, nullptr);
    Rml::ElementDocument* document = context->LoadDocumentFromMemory(
        "<rml><head><style>"
        "body { font-size: 10px; } body.big { font-size: 20px; }"
        "#child { font-size: inherit; transition: font-size 1s linear; }"
        "</style></head><body><div id='child'/></body></rml>");
    ASSERT_NE(document, nullptr);
    document->Show();
    context->Update();
    Rml::Element* child = document->GetElementById("child");
    ASSERT_NE(child, nullptr);
    EXPECT_FLOAT_EQ(child->GetComputedValues().font_size(), 10.0f);

    document->SetClass("big", true);
    context->Update();
    HtmlUIClock::setFixedTime(0.5);
    context->Update();
    EXPECT_NEAR(child->GetComputedValues().font_size(), 15.0f, 0.01f) << "half way from the parent's old size to its new one";
    HtmlUIClock::setFixedTime(1.1);
    context->Update();
    EXPECT_FLOAT_EQ(child->GetComputedValues().font_size(), 20.0f);
    EXPECT_TRUE(errors.empty()) << errors.front();

    document->Close();
    context->Update();
    Rml::RemoveContext("animation-native-inherit");
    Rml::ReleaseTextures(&recording);
    Rml::ReleaseRenderManagers();
    HtmlUIClock::reset();
    HtmlUI::getSystemInterface().setLogListener(nullptr);
    HtmlUI::release();
}

TEST(CompatAnimationNative, PhaseTwoRewritesWithoutTheFeatures){
    // AnimationLonghands absent: merged shorthands, mirrored keyframes, the fill emulation, dropped keyframe easing
    const Rewritten merged = rewrite(kSheet, without(ForkFeature::AnimationLonghands));
    EXPECT_TRUE(merged.has("turn-rev")) << merged.rcss;
    EXPECT_TRUE(merged.has("@keyframes turn-rev")) << merged.rcss;
    EXPECT_TRUE(merged.has("-html-animation-fill: forwards;")) << merged.rcss;
    EXPECT_FALSE(merged.has("animation-delay:")) << merged.rcss;
    EXPECT_FALSE(merged.has("transition-duration:")) << merged.rcss;
    EXPECT_FALSE(merged.has("@starting-style")) << merged.rcss;
    EXPECT_FALSE(merged.has("animation-timing-function")) << merged.rcss;
    EXPECT_TRUE(merged.reported(codes::AnimationApproximated));
    EXPECT_TRUE(merged.reported(codes::UnsupportedAtRule));

    // TimingFunctions absent: the nearest RmlUi tween, with its diagnostics
    const Rewritten tweens = rewrite(kSheet, without(ForkFeature::TimingFunctions));
    EXPECT_FALSE(tweens.has("cubic-bezier")) << tweens.rcss;
    EXPECT_FALSE(tweens.has("steps(")) << tweens.rcss;
    EXPECT_TRUE(tweens.has("quadratic-in-out")) << tweens.rcss;
    EXPECT_TRUE(tweens.reported(codes::EasingApproximated));
    EXPECT_TRUE(tweens.reported(codes::StepsApproximated));

    // IndividualTransforms absent: merged into transform, and transitioned as transform
    const Rewritten transform = rewrite(kSheet, without(ForkFeature::IndividualTransforms));
    EXPECT_TRUE(transform.has("transform: translate(10px, 20%) rotateX(45deg) scale(1.5, 2) skewX(10deg);")) << transform.rcss;
    EXPECT_FALSE(transform.has("\nscale:")) << transform.rcss;
    EXPECT_TRUE(transform.has("transform 0.2s cubic-bezier(0.2, 0, 0, 1.4)")) << transform.rcss;

    // BackgroundLayers absent: background transitions as the colour and the decorator; Outline absent: outline-color as
    // box-shadow (phase 3, p3-paint)
    const Rewritten layers = rewrite(kSheet, without(ForkFeature::BackgroundLayers));
    EXPECT_TRUE(layers.has("background-color 0.2s ease-in-out, decorator 0.2s ease-in-out")) << layers.rcss;
    EXPECT_TRUE(layers.has("outline-color 0.15s")) << layers.rcss;
    const Rewritten outline = rewrite(kSheet, without(ForkFeature::Outline));
    EXPECT_TRUE(outline.has("box-shadow 0.15s steps(3, jump-start) 0.05s")) << outline.rcss;
    EXPECT_TRUE(outline.has("transition: background 0.2s")) << outline.rcss;
}

namespace {

    // the engine's renderer culls, so RmlUi keeps the transform states it computed until something dirties them (FORK.md
    // S16-F6): with the recording interface alone it computed them again every frame and hid stale ones
    class CullingRecording : public test::RecordingRenderInterface {
    public:
        bool CullsOffscreenPaint() override{ return true; }
    };

    // a context of the fork alone, on HtmlUIClock's fixed time, drawn into a culling recording
    class ForkAnimationScope {
    public:
        explicit ForkAnimationScope(const char* name): name(name){
            HtmlUIClock::setFixedTime(0.0);
            context = Rml::CreateContext(name, Rml::Vector2i(400, 300), &recording);
        }
        ~ForkAnimationScope(){
            if (document)
                document->Close();
            if (context){
                context->Update();
                Rml::RemoveContext(name);
            }
            Rml::ReleaseTextures(&recording);
            Rml::ReleaseRenderManagers();
            HtmlUIClock::reset();
        }
        bool load(const std::string& rml){
            document = context ? context->LoadDocumentFromMemory(rml) : nullptr;
            if (document)
                document->Show();
            return document != nullptr;
        }
        // an update and a drawn frame at `seconds` (transform states are made when drawn)
        void frame(double seconds){
            HtmlUIClock::setFixedTime(seconds);
            context->Update();
            recording.beginFrame();
            context->Render();
        }
        Rml::Element* byId(const char* id){ return document->GetElementById(id); }
        Rml::Element* hit(float x, float y){ return context->GetElementAtPoint(Rml::Vector2f(x, y)); }

        CullingRecording recording;
        Rml::Context* context = nullptr;
        Rml::ElementDocument* document = nullptr;
        std::string name;
    };

}

// #270 (#271, #279): a transform animation that ends in 'none' takes its element out of being a stacking context; the
// children it had there combine their transforms with another stacking parent from then on. They kept the last sampled
// pose (drawn there and hit there) until a layout, when the end came in one frame: a stepped drop-in left a panel's title
// 90 px up, a pop-in left a card's content at 112%.
TEST(CompatAnimationNative, ChildrenFollowWhenATransformAnimationEnds){
    ASSERT_TRUE(HtmlUI::acquire());
    {
        ForkAnimationScope scope("animation-native-stale-children");
        ASSERT_NE(scope.context, nullptr);
        ASSERT_TRUE(scope.load(
            "<rml><head><style>"
            "body { display: block; width: 400px; height: 300px; margin: 0; }"
            "div { display: block; }"
            "#panel { position: absolute; left: 0; top: 100px; width: 100px; height: 100px; animation: drop 1s steps(8); }"
            "#card { position: absolute; left: 200px; top: 100px; width: 100px; height: 100px; animation: pop 0.3s; }"
            "#title, #face { width: 100px; height: 50px; }"
            "@keyframes drop { from { transform: translateY(-90px); } to { transform: translateY(0px); } }"
            "@keyframes pop { from { transform: scale(0.5); } 80% { transform: scale(1.5); } to { transform: scale(1); } }"
            "</style></head><body><div id='panel'><div id='title'/></div><div id='card'><div id='face'/></div></body></rml>"));
        Rml::Element* title = scope.byId("title");
        Rml::Element* face = scope.byId("face");
        ASSERT_TRUE(title && face);

        scope.frame(0.0);
        scope.frame(0.24);
        // the card at its 80% keyframe: its face scaled 1.5 about the card's centre (250, 150), x 175..325, y 75..150
        EXPECT_EQ(scope.hit(180.f, 90.f), face);
        scope.frame(0.5);
        // half way (steps(8)): the title rides its panel 45 px up, y 55..105
        EXPECT_EQ(scope.hit(50.f, 60.f), title) << "the title is drawn and hit where its panel is";
        EXPECT_NE(scope.hit(50.f, 125.f), title);

        // one slow frame past both ends: no transform is left anywhere
        scope.frame(1.5);
        EXPECT_EQ(title->GetTransformState(), nullptr) << "the title kept its panel's last pose";
        EXPECT_EQ(face->GetTransformState(), nullptr) << "the face kept its card's last scale";
        EXPECT_EQ(scope.hit(50.f, 125.f), title) << "the title is hit at rest, y 100..150";
        EXPECT_NE(scope.hit(50.f, 60.f), title);
        EXPECT_NE(scope.hit(180.f, 90.f), face) << "the face is hit at rest, x 200..300";
        EXPECT_EQ(scope.hit(250.f, 125.f), face);
    }
    HtmlUI::release();
}

// #274 (#278): a translation in % inside @keyframes is a percentage of the element's box at each sample. It was resolved
// once, when the animation started: in the update that creates it the element is not laid out yet (0 px wide), so a
// title's slide and a shine's sweep never moved (computed 'translateX(0px)'). With a skew after it (the shine) too.
TEST(CompatAnimationNative, KeyframePercentTranslationsFollowTheBox){
    ASSERT_TRUE(HtmlUI::acquire());
    {
        ForkAnimationScope scope("animation-native-percent-translate");
        ASSERT_NE(scope.context, nullptr);
        ASSERT_TRUE(scope.load(
            "<rml><head><style>"
            "body { display: block; width: 400px; height: 300px; margin: 0; }"
            "div { display: block; position: absolute; left: 0; height: 50px; }"
            "#slide { top: 0; width: 200px; animation: slide 1s linear; }"
            "#shine { top: 100px; width: 50px; animation: sweep 1s linear; }"
            "@keyframes slide { from { transform: translateX(0%); } to { transform: translateX(100%); } }"
            "@keyframes sweep { from { transform: translateX(0%) skewX(-20deg); } to { transform: translateX(440%) skewX(-20deg); } }"
            "</style></head><body><div id='slide'/><div id='shine'/></body></rml>"));
        Rml::Element* slide = scope.byId("slide");
        Rml::Element* shine = scope.byId("shine");
        ASSERT_TRUE(slide && shine);

        scope.frame(0.0);
        scope.frame(0.5);
        // half of 100% of 200 px; the box at rest is x 0..200
        EXPECT_EQ(scope.hit(250.f, 25.f), slide) << "the slide moved 100 px";
        EXPECT_NE(scope.hit(50.f, 25.f), slide);
        // half of 440% of 50 px: the skew turns about the centre (25, 125), which moves 110 px
        EXPECT_EQ(scope.hit(135.f, 125.f), shine) << "the shine swept 110 px";
        EXPECT_NE(scope.hit(25.f, 125.f), shine);

        // a box that changes size changes what the percentages are (from the frame after its layout: an update samples
        // the animations before it lays the document out)
        slide->SetProperty("width", "100px");
        scope.frame(0.75);
        scope.frame(0.75);
        EXPECT_EQ(scope.hit(160.f, 25.f), slide) << "75% of the new 100 px: x 75..175";
        EXPECT_NE(scope.hit(185.f, 25.f), slide);
    }
    HtmlUI::release();
}

// #276: keyframe selectors merge only when they name the same time. Within 0.01% they merged, so a hard switch written as
// "hold to 39.99%, jump at 40%" became one keyframe at 39.99% and a fade over the whole first segment.
TEST(CompatAnimationNative, NearbyKeyframesStayApart){
    const Rewritten out = rewrite(".f { animation: frame 1s linear; }\n@keyframes frame { 0%, 39.99% { opacity: 1; } 40%, 100% { opacity: 0; } }",
                                  ForkFeatures::present());
    EXPECT_TRUE(out.has("39.99%")) << out.rcss;
    EXPECT_TRUE(out.has("40%")) << out.rcss;

    ASSERT_TRUE(HtmlUI::acquire());
    {
        ForkAnimationScope scope("animation-native-nearby-keyframes");
        ASSERT_NE(scope.context, nullptr);
        ASSERT_TRUE(scope.load(
            "<rml><head><style>"
            "body { display: block; width: 400px; height: 300px; margin: 0; }"
            "#frame { display: block; width: 50px; height: 50px; animation: frame 1s linear; }"
            "@keyframes frame { 0%, 39.99% { opacity: 1; } 40%, 100% { opacity: 0; } }"
            "</style></head><body><div id='frame'/></body></rml>"));
        Rml::Element* frame = scope.byId("frame");
        ASSERT_NE(frame, nullptr);
        scope.frame(0.0);
        scope.frame(0.3);
        EXPECT_FLOAT_EQ(frame->GetComputedValues().opacity(), 1.0f) << "held until 39.99%";
        scope.frame(0.5);
        EXPECT_FLOAT_EQ(frame->GetComputedValues().opacity(), 0.0f) << "switched at 40%";
    }
    HtmlUI::release();
}
