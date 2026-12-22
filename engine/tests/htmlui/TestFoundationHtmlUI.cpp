// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "harness/RecordingRenderInterface.h"

#include "HtmlUI.h"
#include "Log.h"
#include "RmlSystem.h"

#include <RmlUi/Core.h>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {
    const char* emptyDocument = "<rml><head></head><body style=\"display: block; width: 100px; height: 50px;\"></body></rml>";

    // a context on the CPU-only renderer proves RmlUi is usable
    bool loadDocumentInContext(RecordingRenderInterface& recording, const char* name){
        Rml::Context* context = Rml::CreateContext(name, Rml::Vector2i(320, 200), &recording);
        if (!context)
            return false;
        Rml::ElementDocument* document = context->LoadDocumentFromMemory(emptyDocument, name);
        const bool loaded = document != nullptr;
        if (document){
            document->Show();
            context->Update();
            context->Render();
        }
        Rml::RemoveContext(name);
        return loaded;
    }
}


TEST(HtmlUILifecycleTest, ReinitialiseAfterRelease){
    RecordingRenderInterface recording;

    ASSERT_TRUE(HtmlUI::acquire());
    EXPECT_TRUE(loadDocumentInContext(recording, "first"));
    HtmlUI::release();
    ASSERT_FALSE(HtmlUI::isInitialized());

    HtmlUI::getSystemInterface().resetCounters();
    ASSERT_TRUE(HtmlUI::acquire());
    EXPECT_TRUE(loadDocumentInContext(recording, "second"));
    EXPECT_EQ(HtmlUI::getSystemInterface().getErrorCount(), 0u);
    HtmlUI::release();
    ASSERT_FALSE(HtmlUI::isInitialized());

    EXPECT_EQ(recording.getLiveGeometryCount(), 0u);
    EXPECT_EQ(recording.getLiveTextureCount(), 0u);
}

// A build without the video module (docs/specs/S34-player-size.md R1) makes <video> a plain element
// that draws nothing and says so once per document, naming the module and the remedy. Registered
// here over the full build's own instancer, which the next acquire() puts back.
TEST(HtmlUIVideoStubTest, LogsOncePerDocument){
    RecordingRenderInterface recording;
    ASSERT_TRUE(HtmlUI::acquire());
    HtmlUI::registerVideoStubInstancer();
    std::vector<std::string> warnings;
    const LogListenerId listener = Log::addListener([&](const LogEntry& entry) {
        if (entry.level == LogLevel::Warn && entry.message.find("video module is not compiled") != std::string::npos) warnings.push_back(entry.message);
    });
    const char* twoVideos = "<rml><head></head><body><video src=\"a.webm\"></video><div><video src=\"b.webm\"></video></div></body></rml>";
    Rml::Context* context = Rml::CreateContext("video-stub", Rml::Vector2i(320, 200), &recording);
    EXPECT_NE(context, nullptr);
    if (context) {
        Rml::ElementDocument* menu = context->LoadDocumentFromMemory(twoVideos, "menu.rml");
        Rml::ElementDocument* hud = context->LoadDocumentFromMemory(twoVideos, "hud.rml");
        EXPECT_NE(menu, nullptr);
        EXPECT_NE(hud, nullptr);
        EXPECT_EQ(warnings.size(), 2u) << "one per document, whatever its <video> count";
        // a script's createElement: no document yet, said once for all of them
        if (menu) {
            Rml::ElementPtr made = menu->CreateElement("video");
            EXPECT_TRUE(made != nullptr);
        }
        if (hud) {
            Rml::ElementPtr made = hud->CreateElement("VIDEO");
            EXPECT_TRUE(made != nullptr);
        }
        context->Update();
        Rml::RemoveContext("video-stub");
    }
    Log::removeListener(listener);
    HtmlUI::release();
    ASSERT_EQ(warnings.size(), 3u);
    EXPECT_NE(warnings[0].find("menu.rml"), std::string::npos) << warnings[0];
    EXPECT_NE(warnings[1].find("hud.rml"), std::string::npos) << warnings[1];
    EXPECT_NE(warnings[2].find("a script created"), std::string::npos) << warnings[2];
    for (const std::string& warning : warnings) {
        EXPECT_NE(warning.find("JASPERENGINE_VIDEO"), std::string::npos) << warning;
        EXPECT_NE(warning.find("draws nothing"), std::string::npos) << warning;
        EXPECT_NE(warning.find("Always Include Modules > Video"), std::string::npos) << warning;
        EXPECT_NE(warning.find("Strip Engine Code"), std::string::npos) << warning;
    }
}
