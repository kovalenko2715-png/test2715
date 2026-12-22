// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// What SoundPool lets SoLoud decode (AudioFileCheck): files whose headers SoLoud trusts without a
// bound. Each load that could take a process down (a stack overflow, an allocation of gigabytes, a
// crash in stb_vorbis's cleanup) runs in a death test's child, with its address space limited
// where that is possible (Linux, no sanitizer), so a regression fails the test and not the machine.

#include <gtest/gtest.h>

#include "TempDir.h"
#include "audio/AudioFileCheck.h"
#include "pool/SoundPool.h"

#include "soloud.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#if defined(__linux__)
#include <sys/resource.h>
#endif

namespace AudioFileCheckTest_cpp {

using namespace jasperengine;

namespace {

    namespace fs = std::filesystem;

    constexpr unsigned int kRate = 44100;

    std::string audioFileCheckFixture(const char* name) {
        return std::string(JASPER_TEST_REPO_DIR) + "/engine/tests/core/fixtures/audio/" + name;
    }

    std::vector<unsigned char> readBytes(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<unsigned char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    void audioFileCheckPutU32(std::vector<unsigned char>& bytes, size_t at, uint32_t value) {
        for (int i = 0; i < 4; i++) bytes[at + i] = (unsigned char)(value >> (8 * i));
    }

    // a 16-bit PCM WAV of `channels` x `frames` at 0.25
    std::vector<unsigned char> audioFileCheckWavBytes(unsigned int channels, unsigned int frames) {
        std::vector<unsigned char> out(44 + (size_t)frames * channels * 2, 0);
        std::memcpy(&out[0], "RIFF", 4);
        audioFileCheckPutU32(out, 4, (uint32_t)(out.size() - 8));
        std::memcpy(&out[8], "WAVEfmt ", 8);
        audioFileCheckPutU32(out, 16, 16);
        out[20] = 1;
        out[22] = (unsigned char)channels;
        audioFileCheckPutU32(out, 24, kRate);
        audioFileCheckPutU32(out, 28, kRate * channels * 2);
        out[32] = (unsigned char)(channels * 2);
        out[34] = 16;
        std::memcpy(&out[36], "data", 4);
        audioFileCheckPutU32(out, 40, frames * channels * 2);
        for (size_t i = 44; i + 1 < out.size(); i += 2) {
            const int16_t v = 8192;
            out[i] = (unsigned char)(v & 0xFF);
            out[i + 1] = (unsigned char)(v >> 8);
        }
        return out;
    }

    // Ogg's page CRC (polynomial 0x04C11DB7, not reflected, from 0), over the page with its CRC field zero
    uint32_t oggCrc(const unsigned char* data, size_t size) {
        uint32_t crc = 0;
        for (size_t i = 0; i < size; i++) {
            crc ^= (uint32_t)data[i] << 24;
            for (int bit = 0; bit < 8; bit++) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
        }
        return crc;
    }

    // the Kenney Ogg with its comment header counting `comments` comments, the page CRC rewritten
    std::vector<unsigned char> oggWithCommentCount(uint32_t comments) {
        std::vector<unsigned char> bytes = readBytes(audioFileCheckFixture("spaceEngineLow_003.ogg"));
        // the second page holds the comment header ("\x03vorbis", vendor length and text, count)
        const size_t second = 27 + bytes[26] + bytes[27];
        EXPECT_EQ(std::memcmp(&bytes[second], "OggS", 4), 0);
        const size_t segments = bytes[second + 26];
        size_t pageSize = 27 + segments;
        for (size_t s = 0; s < segments; s++) pageSize += bytes[second + 27 + s];
        const size_t packet = second + 27 + segments;
        EXPECT_EQ(std::memcmp(&bytes[packet], "\x03vorbis", 7), 0);
        const uint32_t vendor = (uint32_t)bytes[packet + 7] | ((uint32_t)bytes[packet + 8] << 8) |
                                ((uint32_t)bytes[packet + 9] << 16) | ((uint32_t)bytes[packet + 10] << 24);
        audioFileCheckPutU32(bytes, packet + 11 + vendor, comments);
        audioFileCheckPutU32(bytes, second + 22, 0);
        audioFileCheckPutU32(bytes, second + 22, oggCrc(&bytes[second], pageSize));
        return bytes;
    }

    fs::path writeTemp(const std::string& name, const std::vector<unsigned char>& bytes) {
        static const jasperengine::test::TempDir files;
        return files.write(name, std::string(bytes.begin(), bytes.end()));
    }

    // a death test's child: an address space of what it uses plus 1 GiB (the allocations of a
    // bad header fail instead of taking the machine's memory). Not under a sanitizer, which
    // reserves its shadow memory up front.
    void limitMemory() {
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
        std::ifstream statm("/proc/self/statm");
        unsigned long long pages = 0;
        statm >> pages;
        rlimit limit;
        limit.rlim_cur = limit.rlim_max = (rlim_t)(pages * 4096ull + (1ull << 30));
        setrlimit(RLIMIT_AS, &limit);
#endif
    }

    // The child's exit code: 0 when the pool refused the file (threw), 2 when it loaded it, and
    // when `played` the load was then mixed for a second on a SoLoud of its own
    int loadInChild(const std::string& id, const std::string& path, bool play) {
        limitMemory();
        std::shared_ptr<SoLoud::AudioSource> sound;
        try {
            sound = SoundPool::decode(id, path);
        } catch (const std::exception&) {
            return 0;
        }
        if (play && sound) {
            SoLoud::Soloud soloud;
            soloud.init(0, SoLoud::Soloud::NULLDRIVER, kRate, 512, 2);
            soloud.play(*sound);
            std::vector<float> out(1024 * 2);
            for (unsigned int i = 0; i < kRate / 1024; i++) soloud.mix(out.data(), 1024);
            // the sound outlives this SoLoud: it forgets it first
            sound->stop();
            sound->mSoloud = nullptr;
            soloud.deinit();
        }
        return 2;
    }

    const char* const kLoadTypes[] = {"decompress_on_load", "compressed_in_memory", "streaming"};

}

// ---- S-4: more channels than SoLoud's buffers hold -----------------------------------------------

TEST(AudioFileLoads, AWavOfMoreThanEightChannelsIsRefused) {
    // Wav::loadwav and WavStream decode 512 frames at a time into float[512 * 8]: 12 channels
    // overflow that stack buffer
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const fs::path path = writeTemp("twelve.wav", audioFileCheckWavBytes(12, 4096));
    for (const char* type : kLoadTypes) {
        SCOPED_TRACE(type);
        const std::string id = path.string() + "#" + type;
        EXPECT_EXIT(std::exit(loadInChild(id, path.string(), true)), ::testing::ExitedWithCode(0), "");
    }
}

// ---- a WAV written to a pipe: its sizes say 0xFFFFFFFF -------------------------------------------

TEST(AudioFileLoads, APipeWrittenWavLoadsAtTheFramesItHolds) {
    // ffmpeg and sox write a WAV to a pipe with RIFF and data sizes of 0xFFFFFFFF: SoLoud took the
    // data size as the length (12 hours of 16-bit stereo, 8 GB decoded) of a 1 s file
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    std::vector<unsigned char> bytes = audioFileCheckWavBytes(1, kRate);
    audioFileCheckPutU32(bytes, 4, 0xFFFFFFFFu);
    audioFileCheckPutU32(bytes, 40, 0xFFFFFFFFu);
    const fs::path path = writeTemp("pipe.wav", bytes);
    for (const char* type : kLoadTypes) {
        SCOPED_TRACE(type);
        const std::string id = path.string() + "#" + type;
        // its length, in the child: 0 when it is the second the file holds
        EXPECT_EXIT({
            limitMemory();
            try {
                std::shared_ptr<SoLoud::AudioSource> sound = SoundPool::decode(id, path.string());
                const double length = SoundPool::getLength(sound.get());
                std::exit(std::fabs(length - 1.0) < 1e-6 ? 0 : 3);
            } catch (const std::exception&) {
                std::exit(4);
            }
        }, ::testing::ExitedWithCode(0), "");
    }
}

// ---- an Ogg comment header that asks for gigabytes ------------------------------------------------

TEST(AudioFileLoads, AnOggCommentHeaderBeyondItsPacketIsRefused) {
    // stb_vorbis allocates the comment list at the count the header states before it reads it
    // (2^31 - 1 comments: 16 GB), and its cleanup after that allocation fails reads the null list
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const fs::path path = writeTemp("comments.ogg", oggWithCommentCount(0x7FFFFFFFu));
    for (const char* type : kLoadTypes) {
        SCOPED_TRACE(type);
        const std::string id = path.string() + "#" + type;
        EXPECT_EXIT(std::exit(loadInChild(id, path.string(), false)), ::testing::ExitedWithCode(0), "");
    }
}

// ---- AudioFileCheck itself -------------------------------------------------------------------------

TEST(AudioFileCheck, ReadsWhatSoLoudWillDecode) {
    const std::vector<unsigned char> bytes = readBytes(audioFileCheckFixture("spaceEngineLow_003.ogg"));
    AudioFileFormat format;
    std::string error;
    ASSERT_TRUE(AudioFileCheck::check(bytes.data(), bytes.size(), AudioDecode::Whole, format, error)) << error;
    EXPECT_EQ(format.codec, "ogg");
    EXPECT_EQ(format.channels, 1u);
    EXPECT_EQ(format.sampleRate, kRate);
    EXPECT_EQ(format.frames, 220500u) << "the last page's granule (stb_vorbis decodes past it)";

    for (const char* name : {"sweep.flac", "sweep.mp3"}) {
        const std::vector<unsigned char> file = readBytes(audioFileCheckFixture(name));
        ASSERT_TRUE(AudioFileCheck::check(file.data(), file.size(), AudioDecode::Stream, format, error)) << name << ": " << error;
        EXPECT_EQ(format.channels, 1u);
        EXPECT_EQ(format.sampleRate, kRate);
    }
    std::vector<unsigned char> wav = audioFileCheckWavBytes(2, 1000);
    ASSERT_TRUE(AudioFileCheck::check(wav.data(), wav.size(), AudioDecode::Whole, format, error)) << error;
    EXPECT_EQ(format.codec, "wav");
    EXPECT_EQ(format.frames, 1000u);
    EXPECT_FALSE(AudioFileCheck::wavSizesNeedClamping(wav.data(), wav.size())) << "a WAV already right is left alone";
}

TEST(AudioFileCheck, RefusesWithAReason) {
    AudioFileFormat format;
    std::string error;
    std::vector<unsigned char> twelve = audioFileCheckWavBytes(12, 64);
    EXPECT_FALSE(AudioFileCheck::check(twelve.data(), twelve.size(), AudioDecode::Stream, format, error));
    EXPECT_EQ(error, "12 channels (1-8 are supported)");

    std::vector<unsigned char> comments = oggWithCommentCount(0x7FFFFFFFu);
    EXPECT_FALSE(AudioFileCheck::check(comments.data(), comments.size(), AudioDecode::Whole, format, error));
    EXPECT_NE(error.find("comment header is damaged"), std::string::npos) << error;

    const unsigned char empty = 0;
    EXPECT_FALSE(AudioFileCheck::check(&empty, 0, AudioDecode::Whole, format, error));
    EXPECT_EQ(error, "the file is empty");
}

TEST(AudioFileCheck, AWavsSizesBecomeTheBytesItHolds) {
    std::vector<unsigned char> bytes = audioFileCheckWavBytes(1, 1000);
    audioFileCheckPutU32(bytes, 4, 0xFFFFFFFFu);
    audioFileCheckPutU32(bytes, 40, 0xFFFFFFFFu);
    ASSERT_TRUE(AudioFileCheck::wavSizesNeedClamping(bytes.data(), bytes.size()));
    AudioFileFormat format;
    std::string error;
    ASSERT_TRUE(AudioFileCheck::prepare(bytes.data(), bytes.size(), AudioDecode::Whole, format, error)) << error;
    EXPECT_EQ(format.frames, 1000u);
    EXPECT_EQ(bytes[40] | (bytes[41] << 8) | (bytes[42] << 16) | ((uint32_t)bytes[43] << 24), 2000u) << "the data chunk";
    EXPECT_EQ(bytes[4] | (bytes[5] << 8) | (bytes[6] << 16) | ((uint32_t)bytes[7] << 24), (uint32_t)bytes.size() - 8) << "the RIFF size";
}

}  // namespace AudioFileCheckTest_cpp
