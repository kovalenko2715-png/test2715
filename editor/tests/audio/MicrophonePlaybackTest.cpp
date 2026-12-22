// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The microphone end to end without a device (docs/specs/microphone-capture.md AC6-AC9): the Lua API,
// the test source recorded on the deterministic driver, its clip through an AudioSource at pitch 1.5,
// and that nothing a real microphone recorded leaves: not in audio_session's result, not in the log,
// not in an audio capture. The "real" device here is a platform layer of the test's.

#include <gtest/gtest.h>

#include "../ScriptDataTestSupport.h"

#include "Scene.h"
#include "audio/AudioCapture.h"
#include "audio/AudioMixer.h"
#include "audio/AudioTap.h"
#include "audio/Microphone.h"
#include "audio/MicrophoneBuffer.h"
#include "audio/MicrophoneReport.h"
#include "object/sound/AudioSource.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"
#include "Log.h"

#include <cmath>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace MicrophonePlaybackTest_cpp {

using namespace jasperengine;
namespace fs = std::filesystem;

namespace {

    // a microphone that is a person's as far as the engine can tell, fed by the test
    class PersonMicrophone : public MicrophoneBackend {
    public:
        MicrophoneBuffer* buffer = nullptr;
        MicrophonePermission getPermission() override { return MicrophonePermission::Granted; }
        void requestPermission() override {}
        std::vector<std::string> getDevices() override { return {"Person"}; }
        MicrophoneOpenResult open(const std::string&, uint32_t rate, MicrophoneBuffer& target, uint32_t& openedRate, std::string&) override {
            buffer = &target;
            openedRate = rate;
            return MicrophoneOpenResult::Opened;
        }
        bool isLost() override { return false; }
        void close() override { buffer = nullptr; }
    };

    // what the person said: values a leak would carry ("0.271828", "0.314159"...)
    std::vector<float> personSamples() {
        const float said[4] = {0.271828f, -0.314159f, 0.161803f, -0.141421f};
        std::vector<float> out(4800);
        for (size_t i = 0; i < out.size(); i++) out[i] = said[i % 4];
        return out;
    }

    bool carriesPersonSamples(const std::string& text) {
        for (const char* value : {"271828", "314159", "161803", "141421", "2718", "3141", "1618", "1414"}) {
            if (text.find(value) != std::string::npos) return true;
        }
        return false;
    }

    class MicrophonePlaybackTest : public scriptdata::ScriptDataTest {
    protected:
        Scene* scene = nullptr;
        bool wasAsync = false;
        std::vector<float> output;
        int tap = 0;

        void SetUp() override {
            ScriptDataTest::SetUp();
            wasAsync = Engine::isAsyncLoading();
            Engine::setAsyncLoading(false);
            AudioSystem::close();
            AudioSystem::setBackend(AudioBackend::Deterministic);
            AudioSystem::configure(AudioConfig());
            AudioMixer::unload();
            SoundPool::clear();
            Microphone::shutdown(Microphone::StopReason::Stopped);
            Microphone::setDeclared(true);
            scene = new Scene();
            Engine::setScene(scene);
            tap = AudioTap::subscribe("test", [this](const float* samples, uint32_t frames, uint64_t) {
                output.insert(output.end(), samples, samples + (size_t)frames * 2);
            });
        }

        void TearDown() override {
            AudioCapture::end();
            AudioTap::unsubscribe(tap);
            Engine::removeScene(scene);
            delete scene;
            scene = nullptr;
            Microphone::shutdown(Microphone::StopReason::Stopped);
            Microphone::setDeclared(false);
            AudioSystem::setBackend(AudioBackend::Auto);
            AudioSystem::close();
            AudioMixer::unload();
            SoundPool::clear();
            Engine::setAsyncLoading(wasAsync);
            ScriptDataTest::TearDown();
        }

        // Engine::runFrame's order: the microphone and the mixer, the scene, the pump
        void frame(double dt = 1.0 / 60.0) {
            Microphone::update(dt);
            AudioMixer::update(dt, dt);
            scene->getSystem<AudioSystem>()->update(dt);
            AudioSystem::pumpDeterministic(dt);
        }
    };

}

TEST_F(MicrophonePlaybackTest, LuaRecordsTheTestSourceAndPlaysItsClipAtPitchOneAndAHalf) {
    Microphone::TestFeed feed;
    feed.frequency = 440.0;
    feed.level = 0.5f;
    Microphone::feedTestSource(feed);
    ASSERT_EQ(run("granted = nil; Microphone.requestPermission(function(ok, permission) granted = permission end)"), "");
    frame();
    ASSERT_EQ(eval("return granted"), "granted");
    ASSERT_EQ(eval("return Microphone.permission"), "granted");
    ASSERT_EQ(eval("local ok, why = Microphone.start({seconds = 2, sampleRate = 48000}); return tostring(ok) .. ' ' .. tostring(why)"), "true nil");
    for (int k = 0; k < 60; k++) frame();
    EXPECT_EQ(eval("return Microphone.isRecording"), "true");
    EXPECT_EQ(eval("return Microphone.position"), "48000.0");
    const double level = std::stod(eval("return Microphone.level"));
    EXPECT_NEAR(level, 0.5 / std::sqrt(2.0), 0.01);
    ASSERT_EQ(run("Microphone.stop(); clip = Microphone.createClip('take')"), "");
    ASSERT_EQ(eval("return clip"), "microphone:take");

    AudioSource voice(scene);
    voice.loadSound("microphone:take");
    voice.setPitch(1.5f);
    output.clear();
    voice.play();
    for (int k = 0; k < 120; k++) frame();
    EXPECT_NEAR(voice.getLength(), 1.0, 1e-6);

    // how long it sounded, and its pitch: zero crossings of the left channel
    size_t first = output.size(), last = 0, crossings = 0;
    for (size_t i = 0; i + 2 < output.size(); i += 2) {
        if (output[i] != 0.0f) {
            first = std::min(first, i / 2);
            last = i / 2;
        }
        if ((output[i] < 0.0f) != (output[i + 2] < 0.0f) && output[i + 2] != 0.0f && output[i] != 0.0f) crossings++;
    }
    ASSERT_LT(first, last);
    const double seconds = (double)(last - first + 1) / 48000.0;
    EXPECT_NEAR(seconds, 2.0 / 3.0, 0.005) << "pitch 1.5 plays a 1 s clip in 2/3 s";
    const double hz = crossings / 2.0 / seconds;
    EXPECT_NEAR(hz, 660.0, 660.0 * 0.01) << "and a fifth higher";
    EXPECT_TRUE(voice.isStopped());
}

TEST_F(MicrophonePlaybackTest, UndeclaredLuaAnswersNotDeclared) {
    Microphone::setDeclared(false);
    EXPECT_EQ(eval("return Microphone.permission"), "not_declared");
    EXPECT_EQ(eval("local ok, why = Microphone.start(); return tostring(ok) .. ': ' .. why"),
              "false: microphone use is not declared: set Project Settings > Player > Microphone Usage Description "
              "(player.microphone_usage_description)");
    EXPECT_EQ(eval("return #Microphone.devices"), "0");
    EXPECT_EQ(eval("local clip, why = Microphone.createClip('take'); return tostring(clip)"), "nil");
}

TEST_F(MicrophonePlaybackTest, NothingARealMicrophoneRecordedLeaves) {
    // every line logged meanwhile, on any thread
    std::vector<std::string> logged;
    std::mutex loggedMutex;
    const LogListenerId listener = Log::addListener([&](const LogEntry& entry) {
        std::lock_guard<std::mutex> lock(loggedMutex);
        logged.push_back(entry.message);
    }, LogDelivery::AnyThread);
    auto person = std::make_unique<PersonMicrophone>();
    PersonMicrophone* device = person.get();
    Microphone::setBackendForTesting(std::move(person));
    Microphone::StartOptions options;
    options.seconds = 1.0;
    options.sampleRate = 48000;
    std::string error;

    // the deterministic driver (and so every audio capture) never opens a real microphone
    ASSERT_TRUE(AudioSystem::init());
    EXPECT_FALSE(Microphone::start(options, error));
    EXPECT_NE(error.find("deterministic"), std::string::npos) << error;
    EXPECT_EQ(device->buffer, nullptr);

    // on a mix of another driver it records
    AudioSystem::close();
    AudioSystem::setBackend(AudioBackend::Null);
    ASSERT_TRUE(Microphone::start(options, error)) << error;
    const std::vector<float> said = personSamples();
    device->buffer->write(said.data(), (uint32_t)said.size());
    ASSERT_EQ(Microphone::createClip("take", -1.0, -1.0, error), "microphone:take") << error;

    // audio_session's microphone result: its fields, none of them samples
    const nlohmann::json report = editor::microphoneReport(Microphone::getStatus());
    const std::set<std::string> fields = {"declared", "permission", "source", "recording", "seconds", "buffer_seconds", "loop",
                                          "position", "sample_rate", "level", "peak", "stop_reason", "clips"};
    std::set<std::string> got;
    for (const auto& [key, value] : report.items()) {
        got.insert(key);
        if (key == "clips") continue;
        EXPECT_FALSE(value.is_array() || value.is_object()) << key;
    }
    EXPECT_EQ(got, fields);
    ASSERT_EQ(report["clips"].size(), 1u);
    for (const auto& [key, value] : report["clips"][0].items()) {
        EXPECT_TRUE(key == "name" || key == "seconds" || key == "source") << key;
        EXPECT_FALSE(value.is_array() || value.is_object()) << key;
    }
    EXPECT_EQ(report["source"], "device");
    EXPECT_EQ(report["clips"][0]["source"], "device");
    nlohmann::json withoutLevels = report;
    withoutLevels.erase("level");
    withoutLevels.erase("peak");
    EXPECT_FALSE(carriesPersonSamples(withoutLevels.dump())) << withoutLevels.dump();
    Microphone::stop();

    // what it recorded is not played while an audio capture writes
    AudioSystem::close();
    AudioSystem::setBackend(AudioBackend::Deterministic);
    AudioCaptureOptions capture;
    capture.root = root / "captures";
    ASSERT_TRUE(AudioCapture::begin(capture, &error)) << error;
    EXPECT_EQ(Microphone::createClip("again", -1.0, -1.0, error), "");
    EXPECT_NE(error.find("captured"), std::string::npos) << error;
    // the test source may: what a capture holds is never a person
    Microphone::TestFeed feed;
    feed.frequency = 1000.0;
    Microphone::feedTestSource(feed);
    ASSERT_TRUE(Microphone::start(options, error)) << error;
    for (int k = 0; k < 6; k++) frame();
    EXPECT_EQ(Microphone::createClip("tone", -1.0, -1.0, error), "microphone:tone") << error;
    EXPECT_EQ(Microphone::getStatus().source, std::string("test"));
    AudioCapture::end();

    // and no log line carries a sample
    Log::removeListener(listener);
    for (const std::string& line : logged) {
        EXPECT_FALSE(carriesPersonSamples(line)) << line;
    }
}

}  // namespace MicrophonePlaybackTest_cpp
