// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The microphone's buffer, level and permission rules (docs/specs/microphone-capture.md AC1-AC5),
// with a platform layer of the test's: no device is ever opened here.

#include <gtest/gtest.h>

#include "audio/Microphone.h"
#include "audio/MicrophoneBuffer.h"
#include "pool/SoundPool.h"
#include "subsystem/AudioSystem.h"

#ifdef JE_TEST_COUNTS_ALLOCATIONS
#include "support/AllocationCounter.h"
#endif

#include <cmath>
#include <string>
#include <vector>

namespace MicrophoneTest_cpp {

using namespace jasperengine;

std::vector<float> sine(uint32_t frames, double hz, float amplitude, uint32_t rate) {
    std::vector<float> out(frames);
    for (uint32_t i = 0; i < frames; i++) out[i] = amplitude * (float)std::sin(6.283185307179586 * hz * i / rate);
    return out;
}

TEST(MicrophoneBuffer, StopsWhenFullWithoutLoop) {
    MicrophoneBuffer buffer;
    buffer.allocate(100, false);
    std::vector<float> frames(60, 0.25f);
    buffer.write(frames.data(), 60);
    EXPECT_FALSE(buffer.isFull());
    buffer.write(frames.data(), 60);
    EXPECT_TRUE(buffer.isFull());
    EXPECT_EQ(buffer.getWritten(), 100u);
    buffer.write(frames.data(), 60);
    EXPECT_EQ(buffer.getWritten(), 100u);
    uint64_t first = 0, end = 0;
    buffer.getReadable(first, end);
    EXPECT_EQ(first, 0u);
    EXPECT_EQ(end, 100u);
}

TEST(MicrophoneBuffer, LoopKeepsTheLastFramesAndRefusesThoseWrittenOver) {
    MicrophoneBuffer buffer;
    const uint32_t kept = 1000;
    buffer.allocate(kept + MicrophoneBuffer::LOOP_MARGIN, true);
    std::vector<float> ramp(kept * 30);
    for (size_t i = 0; i < ramp.size(); i++) ramp[i] = (float)i;
    // blocks of any size, round the buffer several times
    for (size_t at = 0; at < ramp.size(); at += 777) buffer.write(ramp.data() + at, (uint32_t)std::min<size_t>(777, ramp.size() - at));
    EXPECT_FALSE(buffer.isFull());
    EXPECT_EQ(buffer.getWritten(), ramp.size());
    uint64_t first = 0, end = 0;
    buffer.getReadable(first, end);
    EXPECT_EQ(end, ramp.size());
    EXPECT_EQ(end - first, kept);
    std::vector<float> out(kept);
    ASSERT_TRUE(buffer.copy(first, kept, out.data()));
    for (uint32_t i = 0; i < kept; i++) ASSERT_EQ(out[i], ramp[first + i]) << i;
    EXPECT_FALSE(buffer.copy(first - 1, 10, out.data()));
    EXPECT_FALSE(buffer.copy(end - 5, 10, out.data()));
}

TEST(MicrophoneBuffer, LevelIsTheRmsAndPeakOfTheLastBlock) {
    MicrophoneBuffer buffer;
    buffer.allocate(48000, false);
    EXPECT_EQ(buffer.getLevel(), 0.0f);
    const std::vector<float> tone = sine(4800, 440.0, 0.5f, 48000);
    buffer.write(tone.data(), (uint32_t)tone.size());
    EXPECT_NEAR(buffer.getLevel(), 0.5 / std::sqrt(2.0), 0.002);
    EXPECT_NEAR(buffer.getPeak(), 0.5, 0.001);
    const std::vector<float> silence(480, 0.0f);
    buffer.write(silence.data(), (uint32_t)silence.size());
    EXPECT_EQ(buffer.getLevel(), 0.0f);
    EXPECT_EQ(buffer.getPeak(), 0.0f);
    // a value that is not finite counts as silence
    const float broken[2] = {NAN, INFINITY};
    buffer.write(broken, 2);
    EXPECT_EQ(buffer.getLevel(), 0.0f);
}

// A platform layer whose prompt answers later and which counts what it is asked
class FakeMicrophone : public MicrophoneBackend {
public:
    struct Calls {
        int permission = 0;
        int request = 0;
        int devices = 0;
        int open = 0;
        int close = 0;
    };
    Calls& calls;
    MicrophonePermission permission = MicrophonePermission::Undetermined;
    MicrophonePermission answer = MicrophonePermission::Granted;
    bool asked = false;
    bool real = true;
    bool lost = false;
    MicrophoneBuffer* buffer = nullptr;

    explicit FakeMicrophone(Calls& counter): calls(counter) {}

    MicrophonePermission getPermission() override {
        calls.permission++;
        return permission;
    }
    void requestPermission() override {
        calls.request++;
        asked = true;
    }
    std::vector<std::string> getDevices() override {
        calls.devices++;
        return {"Fake"};
    }
    MicrophoneOpenResult open(const std::string&, uint32_t sampleRate, MicrophoneBuffer& target, uint32_t& openedRate, std::string&) override {
        calls.open++;
        buffer = &target;
        openedRate = sampleRate;
        return MicrophoneOpenResult::Opened;
    }
    bool isLost() override { return lost; }
    void close() override {
        calls.close++;
        buffer = nullptr;
    }
    bool isRealDevice() const override { return real; }
    // the OS answers the prompt
    void answerPrompt() {
        if (asked) permission = answer;
    }
};

#if JASPERENGINE_AUDIO_CAPTURE

class MicrophoneTest : public ::testing::Test {
protected:
    FakeMicrophone::Calls calls;
    FakeMicrophone* fake = nullptr;

    void SetUp() override {
        // a mix that is not the deterministic driver's: a real device may open
        AudioSystem::setBackend(AudioBackend::Null);
        Microphone::shutdown(Microphone::StopReason::Stopped);
        Microphone::setDeclared(false);
        auto backend = std::make_unique<FakeMicrophone>(calls);
        fake = backend.get();
        Microphone::setBackendForTesting(std::move(backend));
    }

    void TearDown() override {
        Microphone::shutdown(Microphone::StopReason::Stopped);
        Microphone::setDeclared(false);
        AudioSystem::setBackend(AudioBackend::Auto);
        SoundPool::clear();
    }

    Microphone::StartOptions options(double seconds = 1.0) {
        Microphone::StartOptions start;
        start.seconds = seconds;
        start.sampleRate = 16000;
        return start;
    }
};

TEST_F(MicrophoneTest, UndeclaredAnswersNotDeclaredWithoutTouchingThePlatform) {
    EXPECT_EQ(Microphone::getPermission(), MicrophonePermission::NotDeclared);
    std::vector<std::string> answers;
    Microphone::requestPermission([&](bool granted, MicrophonePermission permission) {
        EXPECT_FALSE(granted);
        answers.push_back(Microphone::permissionName(permission));
    });
    EXPECT_TRUE(answers.empty()) << "the answer comes on a later frame";
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(answers, std::vector<std::string>({"not_declared"}));
    EXPECT_TRUE(Microphone::getDevices().empty());
    std::string error;
    EXPECT_FALSE(Microphone::start(options(), error));
    EXPECT_NE(error.find("Microphone Usage Description"), std::string::npos) << error;
    EXPECT_EQ(Microphone::createClip("take", -1.0, -1.0, error), "");
    EXPECT_EQ(calls.permission + calls.request + calls.devices + calls.open, 0);
    const Microphone::Status status = Microphone::getStatus();
    EXPECT_FALSE(status.declared);
    EXPECT_EQ(status.permission, MicrophonePermission::NotDeclared);
}

TEST_F(MicrophoneTest, PromptGrantedThenRecords) {
    Microphone::setDeclared(true);
    EXPECT_EQ(Microphone::getPermission(), MicrophonePermission::Undetermined);
    std::string error;
    EXPECT_FALSE(Microphone::start(options(), error));
    EXPECT_NE(error.find("requestPermission"), std::string::npos) << error;

    int answers = 0;
    bool grantedAnswer = false;
    Microphone::requestPermission([&](bool granted, MicrophonePermission) {
        answers++;
        grantedAnswer = granted;
    });
    // a second request while the prompt is up waits for the same answer
    Microphone::requestPermission([&](bool, MicrophonePermission) { answers++; });
    EXPECT_EQ(calls.request, 1);
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(answers, 0) << "no answer while the prompt is up";
    fake->answerPrompt();
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(answers, 2);
    EXPECT_TRUE(grantedAnswer);

    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    EXPECT_TRUE(Microphone::isRecording());
    EXPECT_EQ(Microphone::getSampleRate(), 16000);
    const std::vector<float> tone = sine(1600, 440.0, 0.5f, 16000);
    fake->buffer->write(tone.data(), (uint32_t)tone.size());
    EXPECT_EQ(Microphone::getPosition(), 1600u);
    EXPECT_NEAR(Microphone::getSeconds(), 0.1, 1e-9);
    EXPECT_NEAR(Microphone::getLevel(), 0.3536, 0.002);
    Microphone::stop();
    EXPECT_FALSE(Microphone::isRecording());
    EXPECT_EQ(calls.close, 1);
    EXPECT_EQ(Microphone::getStopReason(), Microphone::StopReason::Stopped);
    EXPECT_EQ(Microphone::getLevel(), 0.0f) << "no level once stopped";

    const std::string clip = Microphone::createClip("take", -1.0, -1.0, error);
    ASSERT_EQ(clip, "microphone:take") << error;
    const SoundLoadResult loaded = SoundPool::loadClip(clip);
    ASSERT_EQ(loaded.state, ResourceLoadState::Finished) << loaded.errorMessage;
    EXPECT_NEAR(SoundPool::getLength(loaded.data.get()), 0.1, 1e-6);
    // a clip of the recording's part
    ASSERT_EQ(Microphone::createClip("part", 0.025, 0.05, error), "microphone:part") << error;
    EXPECT_NEAR(SoundPool::getLength(SoundPool::loadClip("microphone:part").data.get()), 0.05, 1e-6);
    EXPECT_TRUE(Microphone::releaseClip("part"));
    EXPECT_EQ(SoundPool::loadClip("microphone:part").state, ResourceLoadState::Failed);
}

TEST_F(MicrophoneTest, DeniedAnswersFalseAndNothingRecords) {
    Microphone::setDeclared(true);
    fake->answer = MicrophonePermission::Denied;
    std::string answer;
    Microphone::requestPermission([&](bool granted, MicrophonePermission permission) {
        EXPECT_FALSE(granted);
        answer = Microphone::permissionName(permission);
    });
    fake->answerPrompt();
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(answer, "denied");
    // asked again after a denial: no prompt (the OS's rule), the same answer
    Microphone::requestPermission([&](bool, MicrophonePermission permission) { answer = std::string("again ") + Microphone::permissionName(permission); });
    EXPECT_EQ(calls.request, 1);
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(answer, "again denied");
    std::string error;
    EXPECT_FALSE(Microphone::start(options(), error));
    EXPECT_NE(error.find("denied"), std::string::npos) << error;
    EXPECT_EQ(calls.open, 0);
    EXPECT_TRUE(Microphone::getDevices().empty());
}

TEST_F(MicrophoneTest, SecondsAndSampleRateHaveLimits) {
    Microphone::setDeclared(true);
    fake->permission = MicrophonePermission::Granted;
    std::string error;
    EXPECT_FALSE(Microphone::start(options(Microphone::MAX_SECONDS + 1.0), error));
    EXPECT_NE(error.find("at most 60"), std::string::npos) << error;
    EXPECT_FALSE(Microphone::start(options(0.0), error));
    Microphone::StartOptions rate = options();
    rate.sampleRate = 96000;
    EXPECT_FALSE(Microphone::start(rate, error));
    EXPECT_NE(error.find("48000"), std::string::npos) << error;
    EXPECT_EQ(calls.open, 0);
    EXPECT_TRUE(Microphone::start(options(Microphone::MAX_SECONDS), error)) << error;
}

TEST_F(MicrophoneTest, AFullBufferAPauseAndALostDeviceStopItAndSaySo) {
    Microphone::setDeclared(true);
    fake->permission = MicrophonePermission::Granted;
    std::vector<std::string> reasons;
    Microphone::setOnStopped([&](Microphone::StopReason reason) { reasons.push_back(Microphone::stopReasonName(reason)); });
    std::string error;

    ASSERT_TRUE(Microphone::start(options(0.5), error)) << error;
    const std::vector<float> frames(16000, 0.1f);
    fake->buffer->write(frames.data(), (uint32_t)frames.size());
    Microphone::update(1.0 / 60.0);
    EXPECT_FALSE(Microphone::isRecording());
    EXPECT_EQ(Microphone::getStopReason(), Microphone::StopReason::Full);

    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    Microphone::onPause();
    EXPECT_FALSE(Microphone::isRecording());
    Microphone::update(1.0 / 60.0);

    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    fake->lost = true;
    Microphone::update(1.0 / 60.0);
    EXPECT_FALSE(Microphone::isRecording());

    // stop() is the script's own: no callback
    fake->lost = false;
    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    Microphone::stop();
    Microphone::update(1.0 / 60.0);
    EXPECT_EQ(reasons, std::vector<std::string>({"full", "paused", "device_lost"}));
}

TEST_F(MicrophoneTest, ShutdownDropsClipsCallbacksAndThePlatformLayer) {
    Microphone::setDeclared(true);
    fake->permission = MicrophonePermission::Granted;
    std::string error;
    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    const std::vector<float> frames(800, 0.2f);
    fake->buffer->write(frames.data(), (uint32_t)frames.size());
    ASSERT_FALSE(Microphone::createClip("take", -1.0, -1.0, error).empty()) << error;
    bool called = false;
    Microphone::setOnStopped([&](Microphone::StopReason) { called = true; });
    Microphone::shutdown(Microphone::StopReason::PlayStopped);
    fake = nullptr;
    EXPECT_FALSE(Microphone::isRecording());
    EXPECT_FALSE(Microphone::hasOnStopped());
    EXPECT_TRUE(Microphone::getClips().empty());
    EXPECT_EQ(SoundPool::loadClip("microphone:take").state, ResourceLoadState::Failed);
    Microphone::update(1.0 / 60.0);
    EXPECT_FALSE(called);
    EXPECT_EQ(calls.close, 1);
}

TEST_F(MicrophoneTest, ClipNamesAndCountAreChecked) {
    Microphone::setDeclared(true);
    fake->permission = MicrophonePermission::Granted;
    std::string error;
    EXPECT_EQ(Microphone::createClip("take", -1.0, -1.0, error), "");
    EXPECT_NE(error.find("nothing is recorded"), std::string::npos) << error;
    ASSERT_TRUE(Microphone::start(options(), error)) << error;
    const std::vector<float> frames(1600, 0.2f);
    fake->buffer->write(frames.data(), (uint32_t)frames.size());
    EXPECT_EQ(Microphone::createClip("../take", -1.0, -1.0, error), "");
    EXPECT_EQ(Microphone::createClip("take", 1.0, -1.0, error), "");
    EXPECT_NE(error.find("0.1"), std::string::npos) << error;
    for (int i = 0; i < Microphone::MAX_CLIPS; i++) {
        ASSERT_FALSE(Microphone::createClip("take" + std::to_string(i), -1.0, -1.0, error).empty()) << error;
    }
    EXPECT_EQ(Microphone::createClip("one_more", -1.0, -1.0, error), "");
    EXPECT_NE(error.find("releaseClip"), std::string::npos) << error;
    // the same name replaces
    EXPECT_EQ(Microphone::createClip("take0", -1.0, 0.05, error), "microphone:take0") << error;
    EXPECT_EQ((int)Microphone::getClips().size(), Microphone::MAX_CLIPS);
}

#endif

#ifdef JE_TEST_COUNTS_ALLOCATIONS
TEST(MicrophoneIdle, AFrameWithNothingRecordingAllocatesNothing) {
    Microphone::update(1.0 / 60.0);
    uint64_t allocated = 0;
    {
        testsupport::ThreadAllocationCount count;
        for (int frame = 0; frame < 120; frame++) Microphone::update(1.0 / 60.0);
        allocated = count.count();
    }
    EXPECT_EQ(allocated, 0u);
}
#endif

}  // namespace MicrophoneTest_cpp
