// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// SoLoud's loaders, streams and mixer as the engine uses them (the local patches listed in
// engine/libs/soloud/CMakeLists.txt), each on a SoLoud of its own on the null driver: mono, 44.1
// kHz, no clipping, mixed here in calls of the sizes a game's frames give. A voice at pan 0 reaches
// a mono output at cos(pi / 4), so an output sample is the clip's sample x that gain.
//
// Fixtures (engine/tests/core/fixtures/audio): spaceEngineLow_003.ogg is Kenney's "Sci-Fi Sounds"
// 1.0 (CC0, License-kenney.txt), 5 s of 44.1 kHz mono whose last page counts 220,500 frames and
// which stb_vorbis decodes past; sweep.flac and sweep.mp3 are FFmpeg's encodes (flac s16, libmp3lame
// 128k) of 1 s of a 44.1 kHz mono sweep, aevalsrc=0.5*sin(2*PI*(200*t+1900*t*t)).

#include <gtest/gtest.h>

#include "TempDir.h"
#include "audio/SoloudEngineFile.h"
#include "audio/SourceEffects.h"
#include "component/AudioSourceComponent.h"
#include "jobs/Primitives.h"
#include "support/AllocationCounter.h"

#include "soloud.h"
#include "soloud_biquadresonantfilter.h"
#include "soloud_bus.h"
#include "soloud_echofilter.h"
#include "soloud_wav.h"
#include "soloud_wavstream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace SoloudPatchesTest_cpp {

namespace {

    namespace fs = std::filesystem;

    constexpr unsigned int kPatchRate = 44100;

    std::string patchFixture(const char* name) {
        return std::string(JASPER_TEST_REPO_DIR) + "/engine/tests/core/fixtures/audio/" + name;
    }

    std::vector<unsigned char> patchReadBytes(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<unsigned char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // a 16-bit PCM WAV of `channels` x `frames`, sample(frame, channel) in -1..1
    std::vector<unsigned char> patchWavBytes(unsigned int channels, unsigned int frames, const std::function<float(unsigned int, unsigned int)>& sample) {
        std::vector<unsigned char> out;
        auto u32 = [&out](uint32_t v) { for (int i = 0; i < 4; i++) out.push_back((unsigned char)(v >> (8 * i))); };
        auto u16 = [&out](uint16_t v) { out.push_back((unsigned char)v); out.push_back((unsigned char)(v >> 8)); };
        const uint32_t data = frames * channels * 2;
        out.insert(out.end(), {'R', 'I', 'F', 'F'});
        u32(36 + data);
        out.insert(out.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
        u32(16);
        u16(1);
        u16((uint16_t)channels);
        u32(kPatchRate);
        u32(kPatchRate * channels * 2);
        u16((uint16_t)(channels * 2));
        u16(16);
        out.insert(out.end(), {'d', 'a', 't', 'a'});
        u32(data);
        for (unsigned int f = 0; f < frames; f++) {
            for (unsigned int c = 0; c < channels; c++) {
                u16((uint16_t)(int16_t)std::lround(std::clamp(sample(f, c), -1.0f, 1.0f) * 32767.0f));
            }
        }
        return out;
    }

    // the sweep of the FLAC and MP3 fixtures, as a WAV
    float sweep(unsigned int frame) {
        const double t = (double)frame / kPatchRate;
        return (float)(0.5 * std::sin(2.0 * M_PI * (200.0 * t + 1900.0 * t * t)));
    }

    // one name per test: a death test's child runs the test again up to its statement
    fs::path patchWriteTemp(const std::string& name, const std::vector<unsigned char>& bytes) {
        static const jasperengine::test::TempDir files;
        return files.write(name, std::string(bytes.begin(), bytes.end()));
    }

    // a SoLoud of its own on the null driver: mono, no clipping, mixed by the test. A source keeps
    // the SoLoud it last played on and stops itself there when it goes: the ones played here forget
    // it before it goes.
    struct NullSoloud {
        SoLoud::Soloud soloud;
        std::vector<SoLoud::AudioSource*> played;
        NullSoloud() {
            EXPECT_EQ(soloud.init(0, SoLoud::Soloud::NULLDRIVER, kPatchRate, 512, 1), SoLoud::SO_NO_ERROR);
        }
        ~NullSoloud() {
            for (SoLoud::AudioSource* source : played) {
                source->stop();
                source->mSoloud = nullptr;
            }
            soloud.deinit();
        }
        SoLoud::handle play(SoLoud::AudioSource& source) {
            track(source);
            return soloud.play(source);
        }
        // a source played through a bus of this SoLoud
        void track(SoLoud::AudioSource& source) { played.push_back(&source); }

        // `frames` of the mix, in calls of `call` frames
        std::vector<float> mix(unsigned int frames, unsigned int call = 735) {
            std::vector<float> out(frames, 0.0f);
            for (unsigned int at = 0; at < frames; at += call) {
                soloud.mix(out.data() + at, std::min(call, frames - at));
            }
            return out;
        }
    };

    // the first frame louder than `threshold`, -1 when none
    int onset(const std::vector<float>& out, float threshold = 0.05f) {
        for (size_t i = 0; i < out.size(); i++) {
            if (std::fabs(out[i]) > threshold) return (int)i;
        }
        return -1;
    }

    // the largest difference of out[from + k] and ref[refFrom + k] over `count` frames
    float worstDifference(const std::vector<float>& out, size_t from, const std::vector<float>& ref, size_t refFrom, size_t count) {
        float worst = 0.0f;
        for (size_t k = 0; k < count; k++) {
            worst = std::max(worst, std::fabs(out[from + k] - ref[refFrom + k]));
        }
        return worst;
    }

    // A looping stream with its loop point wraps to it: after the clip's end the stream plays what
    // a whole decode of the clip plays from the loop point on (both through the same mixer, so any
    // latency of it is the same in both)
    void expectLoopWrapsToItsPoint(SoLoud::WavStream& stream, SoLoud::Wav& whole, double loopPoint, float tolerance) {
        NullSoloud reference;
        reference.play(whole);
        const unsigned int length = whole.mSampleCount;
        const std::vector<float> ref = reference.mix(length + 4096);

        NullSoloud looping;
        const SoLoud::handle voice = looping.play(stream);
        looping.soloud.setLooping(voice, true);
        looping.soloud.setLoopPoint(voice, loopPoint);
        const std::vector<float> out = looping.mix(length + 8192);

        ASSERT_EQ(stream.mSampleCount, length) << "the stream's length is the whole decode's";
        const size_t point = (size_t)std::floor(loopPoint * kPatchRate);
        EXPECT_LT(worstDifference(out, 16, ref, 16, length - 32), tolerance) << "the first pass plays the clip";
        // where the stream went on from: the reference's frame that matches best
        int lag = 0;
        float best = 1e9f;
        for (int shift = -3000; shift <= 3000; shift++) {
            if ((long)point + 16 + shift < 0) continue;
            const float diff = worstDifference(out, length + 16, ref, point + 16 + shift, 1024);
            if (diff < best) {
                best = diff;
                lag = shift;
            }
        }
        EXPECT_LT(worstDifference(out, length + 16, ref, point + 16, 4096), tolerance)
            << "after the wrap the stream plays from its loop point (frame " << point << "); it plays from "
            << (long)point + lag << " (" << best << ")";
    }

}

// ---- S-1: an Ogg Vorbis stream reads through SoLoud's File ---------------------------------------

TEST(SoloudOggStream, StreamsFromAFileAndFromMemory) {
    // WavStream hands stb_vorbis a SoLoud File*; the stock stb_vorbis took it for a FILE* (glibc
    // aborts: invalid stdio handle). In a child first: on that build it dies.
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const std::string path = patchFixture("spaceEngineLow_003.ogg");
    ASSERT_EXIT({
        jasperengine::EngineWavStream stream;
        const bool opened = stream.open(path);
        std::exit(opened ? 0 : 1);
    }, ::testing::ExitedWithCode(0), "");

    jasperengine::EngineWavStream fromFile;
    ASSERT_TRUE(fromFile.open(path));
    EXPECT_NEAR(fromFile.getLength(), 5.0, 1e-6) << "the last page's 220,500 frames";

    const std::vector<unsigned char> bytes = patchReadBytes(path);
    SoLoud::WavStream fromMemory;
    ASSERT_EQ(fromMemory.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    EXPECT_EQ(fromMemory.mSampleCount, 220500u);

    // both play what a whole decode does
    SoLoud::Wav whole;
    ASSERT_EQ(whole.load(path.c_str()), SoLoud::SO_NO_ERROR);
    NullSoloud reference;
    reference.play(whole);
    const std::vector<float> ref = reference.mix(kPatchRate);
    for (SoLoud::WavStream* stream : std::vector<SoLoud::WavStream*>{&fromFile, &fromMemory}) {
        NullSoloud streamed;
        streamed.play(*stream);
        const std::vector<float> out = streamed.mix(kPatchRate);
        EXPECT_LT(worstDifference(out, 0, ref, 0, kPatchRate), 1e-6f);
        EXPECT_GT(*std::max_element(out.begin(), out.end()), 0.05f) << "not silence";
    }
}

// ---- stb_vorbis: codebooks with no entries (Ogg Vorbis that OptiVorbis 0.3.2 writes) -------------

namespace {

    // Vorbis's bit order: the least significant bit of each byte first
    struct OggBitReader {
        const std::vector<unsigned char>& bytes;
        size_t pos = 0;
        uint32_t read(int n) {
            uint32_t v = 0;
            for (int i = 0; i < n; i++, pos++) v |= (uint32_t)((bytes[pos >> 3] >> (pos & 7)) & 1u) << i;
            return v;
        }
    };

    struct OggBitWriter {
        std::vector<unsigned char> out;
        size_t pos = 0;
        void write(uint32_t v, int n) {
            for (int i = 0; i < n; i++, pos++) {
                if ((pos & 7) == 0) out.push_back(0);
                out.back() |= (unsigned char)(((v >> i) & 1u) << (pos & 7));
            }
        }
    };

    int oggIlog(uint32_t v) {
        int n = 0;
        for (; v; v >>= 1) n++;
        return n;
    }

    // the largest r with r^dims <= entries (Vorbis I 9.2.3, lookup1_values)
    uint32_t oggLookup1(uint32_t entries, uint32_t dims) {
        uint32_t r = 0;
        for (;;) {
            uint64_t p = 1;
            for (uint32_t d = 0; d < dims && p <= entries; d++) p *= r + 1;
            if (p > entries) return r;
            r++;
        }
    }

    // reads past one codebook of a setup header (Vorbis I 3.2.1)
    void oggSkipCodebook(OggBitReader& r) {
        r.read(24);
        const uint32_t dims = r.read(16), entries = r.read(24);
        if (!r.read(1)) {
            const bool sparse = r.read(1);
            for (uint32_t e = 0; e < entries; e++)
                if (!sparse || r.read(1)) r.read(5);
        } else {
            r.read(5);
            for (uint32_t e = 0; e < entries;) e += r.read(oggIlog(entries - e));
        }
        const uint32_t lookup = r.read(4);
        if (lookup == 1 || lookup == 2) {
            r.read(32);
            r.read(32);
            const int bits = (int)r.read(4) + 1;
            r.read(1);
            const uint32_t values = lookup == 1 ? oggLookup1(entries, dims) : entries * dims;
            for (uint32_t v = 0; v < values; v++) r.read(bits);
        }
    }

    // an Ogg page's CRC (polynomial 0x04c11db7, no reflection), its own CRC field read as zero
    uint32_t oggCrc(const unsigned char* page, size_t size) {
        uint32_t crc = 0;
        for (size_t at = 0; at < size; at++) {
            const unsigned char byte = at >= 22 && at < 26 ? 0 : page[at];
            crc ^= (uint32_t)byte << 24;
            for (int i = 0; i < 8; i++) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
        }
        return crc;
    }

    // An Ogg Vorbis file whose comment and setup headers fill its second page, with its setup's codebooks
    // rewritten: `codebook(i, dims, writer)` writes book i's replacement (false keeps the original), and
    // `appended` writes books after the last. Floors and residues keep their book numbers.
    std::vector<unsigned char> oggWithCodebooks(const std::vector<unsigned char>& file,
                                                const std::function<bool(uint32_t, uint32_t, OggBitWriter&)>& codebook, int appendedCount,
                                                const std::function<void(OggBitWriter&)>& appended) {
        auto pageEnd = [&file](size_t at) {
            size_t body = 0;
            for (unsigned i = 0; i < file[at + 26]; i++) body += file[at + 27 + i];
            return at + 27 + file[at + 26] + body;
        };
        const size_t second = pageEnd(0), third = pageEnd(second);
        std::vector<std::vector<unsigned char>> packets(1);
        size_t at = second + 27 + file[second + 26];
        for (unsigned i = 0; i < file[second + 26]; i++) {
            const unsigned lace = file[second + 27 + i];
            packets.back().insert(packets.back().end(), file.begin() + (std::ptrdiff_t)at, file.begin() + (std::ptrdiff_t)(at + lace));
            at += lace;
            if (lace < 255) packets.emplace_back();
        }
        packets.pop_back();
        EXPECT_EQ(packets.size(), 2u) << "the fixture's second page holds the comment and setup headers";
        const std::vector<unsigned char> setupBody(packets[1].begin() + 7, packets[1].end());
        OggBitReader r{setupBody};
        OggBitWriter w;
        const uint32_t count = r.read(8) + 1;
        w.write(count + (uint32_t)appendedCount - 1, 8);
        for (uint32_t i = 0; i < count; i++) {
            const size_t from = r.pos;
            OggBitReader peek{setupBody, from + 24};
            const uint32_t dims = peek.read(16);
            oggSkipCodebook(r);
            if (codebook(i, dims, w)) continue;
            OggBitReader copy{setupBody, from};
            for (size_t bit = from; bit < r.pos; bit++) w.write(copy.read(1), 1);
        }
        appended(w);
        for (size_t bit = r.pos; bit < setupBody.size() * 8; bit++) w.write(r.read(1), 1);
        std::vector<unsigned char> setup(packets[1].begin(), packets[1].begin() + 7);
        setup.insert(setup.end(), w.out.begin(), w.out.end());

        std::vector<unsigned char> lacing;
        for (const std::vector<unsigned char>* packet : {&packets[0], &setup}) {
            for (size_t left = packet->size(); ; left -= 255) {
                lacing.push_back((unsigned char)std::min<size_t>(left, 255));
                if (left < 255) break;
            }
        }
        EXPECT_LE(lacing.size(), 255u);
        std::vector<unsigned char> page(file.begin() + (std::ptrdiff_t)second, file.begin() + (std::ptrdiff_t)second + 26);
        page.push_back((unsigned char)lacing.size());
        page.insert(page.end(), lacing.begin(), lacing.end());
        page.insert(page.end(), packets[0].begin(), packets[0].end());
        page.insert(page.end(), setup.begin(), setup.end());
        const uint32_t crc = oggCrc(page.data(), page.size());
        for (int i = 0; i < 4; i++) page[22 + (size_t)i] = (unsigned char)(crc >> (8 * i));

        std::vector<unsigned char> out(file.begin(), file.begin() + (std::ptrdiff_t)second);
        out.insert(out.end(), page.begin(), page.end());
        out.insert(out.end(), file.begin() + (std::ptrdiff_t)third, file.end());
        return out;
    }

    // a codebook of `entries` (0 or 1) and no lookup: ordered writes the lengths as runs (one entry: a 1-bit word)
    void oggWriteSmallCodebook(OggBitWriter& w, uint32_t dims, uint32_t entries, bool ordered) {
        w.write(0x564342, 24);
        w.write(dims, 16);
        w.write(entries, 24);
        w.write(ordered ? 1 : 0, 1);
        if (ordered) {
            w.write(0, 5);                                      // the first length is 1
            if (entries) w.write(entries, oggIlog(entries));    // that many entries of it
        } else {
            w.write(0, 1);                                      // not sparse: a 5-bit length per entry (none)
        }
        w.write(0, 4);                                          // no lookup
    }

}

TEST(SoloudOggCodebooks, BooksWithNoEntriesDecodeAsTheFileWithout) {
    // OptiVorbis 0.3.2 trims every codebook to its last used entry, so a book nothing uses has none:
    // setup_malloc(0) is NULL, which start_decoder read as out of memory, and the whole file was refused
    // ("only Ogg Vorbis is supported"). Here the fixture's setup gains a zero-entry book of each layout
    // and a one-entry ordered book, none of them used: the file decodes bit for bit as before.
    const std::vector<unsigned char> original = patchReadBytes(patchFixture("spaceEngineLow_003.ogg"));
    const std::vector<unsigned char> withBooks = oggWithCodebooks(
        original, [](uint32_t, uint32_t, OggBitWriter&) { return false; }, 3, [](OggBitWriter& w) {
            oggWriteSmallCodebook(w, 1, 0, false);
            oggWriteSmallCodebook(w, 1, 0, true);
            oggWriteSmallCodebook(w, 1, 1, true);
        });
    ASSERT_NE(withBooks, original);

    SoLoud::Wav reference, rebuilt;
    ASSERT_EQ(reference.loadMem(original.data(), (unsigned int)original.size(), true, false), SoLoud::SO_NO_ERROR);
    ASSERT_EQ(rebuilt.loadMem(withBooks.data(), (unsigned int)withBooks.size(), true, false), SoLoud::SO_NO_ERROR)
        << "a setup header with books of no entries opens";
    ASSERT_EQ(rebuilt.mSampleCount, reference.mSampleCount);
    ASSERT_EQ(rebuilt.mChannels, reference.mChannels);
    EXPECT_EQ(std::memcmp(rebuilt.mData, reference.mData, sizeof(float) * reference.mSampleCount * reference.mChannels), 0)
        << "the same samples as the file without the unused books";

    SoLoud::WavStream stream;
    ASSERT_EQ(stream.loadMem(withBooks.data(), (unsigned int)withBooks.size(), true, false), SoLoud::SO_NO_ERROR);
    NullSoloud streamed, whole;
    streamed.play(stream);
    whole.play(reference);
    EXPECT_LT(worstDifference(streamed.mix(kPatchRate), 0, whole.mix(kPatchRate), 0, kPatchRate), 1e-6f) << "streamed too";
}

TEST(SoloudOggCodebooks, AStreamThatDecodesWithABookOfNoEntriesStillFails) {
    // A book of no entries is valid only while nothing decodes a value with it. Every book of the fixture
    // emptied: the floors and residues decode with them, which must fail cleanly (no read through the
    // missing codewords), not play as if it were a valid file.
    const std::vector<unsigned char> original = patchReadBytes(patchFixture("spaceEngineLow_003.ogg"));
    const std::vector<unsigned char> emptied = oggWithCodebooks(
        original, [](uint32_t, uint32_t dims, OggBitWriter& w) {
            oggWriteSmallCodebook(w, dims, 0, false);
            return true;
        }, 0, [](OggBitWriter&) {});
    ASSERT_FALSE(emptied.empty());
    SoLoud::Wav wav;
    if (wav.loadMem(emptied.data(), (unsigned int)emptied.size(), true, false) != SoLoud::SO_NO_ERROR) {
        EXPECT_EQ(wav.mSampleCount, 0u);
        return;
    }
    ASSERT_GT(wav.mSampleCount, 0u);
    ASSERT_GT(wav.mChannels, 0u);
    ASSERT_NE(wav.mData, nullptr);
    EXPECT_TRUE(std::all_of(wav.mData, wav.mData + wav.mSampleCount * wav.mChannels,
                            [](float sample) { return sample == 0.0f; })) << "no packet decodes: the clip must be silent";
}

// ---- stb_vorbis: FFmpeg's page granules do not cut a clip's end ------------------------------------

namespace {

    struct OggRepage {
        std::vector<std::vector<unsigned char>> packets;    // headers first, continued packets joined
        unsigned char serial[4] = {};
        uint64_t lastGranule = 0;
        std::vector<int> blocksizes;                         // of each audio packet
    };

    OggRepage oggReadPackets(const std::vector<unsigned char>& file) {
        OggRepage out;
        std::vector<unsigned char> current;
        for (size_t at = 0; at + 27 <= file.size() && std::memcmp(&file[at], "OggS", 4) == 0;) {
            std::memcpy(out.serial, &file[at + 14], 4);
            uint64_t granule = 0;
            for (int i = 7; i >= 0; i--) granule = (granule << 8) | file[at + 6 + (size_t)i];
            if (granule != ~0ull) out.lastGranule = granule;
            const unsigned segments = file[at + 26];
            size_t body = at + 27 + segments;
            for (unsigned i = 0; i < segments; i++) {
                const unsigned lace = file[at + 27 + i];
                current.insert(current.end(), file.begin() + (std::ptrdiff_t)body, file.begin() + (std::ptrdiff_t)(body + lace));
                body += lace;
                if (lace < 255) {
                    out.packets.push_back(current);
                    current.clear();
                }
            }
            at = body;
        }
        // the modes' block flags, read back from the setup header's end (its framing bit): n modes of 41 bits
        // after a 6-bit count, each with a window and a transform type of 0
        const std::vector<unsigned char>& setup = out.packets[2];
        auto bit = [&setup](size_t i) { return (setup[i >> 3] >> (i & 7)) & 1u; };
        auto value = [&bit](size_t from, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= bit(from + (size_t)i) << i; return v; };
        size_t framing = setup.size() * 8 - 1;
        while (!bit(framing)) framing--;
        std::vector<int> flags;
        for (uint32_t n = 64; n >= 1 && flags.empty(); n--) {
            if (framing < n * 41 + 6) continue;
            const size_t from = framing - n * 41;
            bool fits = value(from - 6, 6) == n - 1;
            for (uint32_t k = 0; k < n && fits; k++) fits = value(from + k * 41 + 1, 32) == 0;
            if (fits)
                for (uint32_t k = 0; k < n; k++) flags.push_back((int)bit(from + k * 41));
        }
        EXPECT_FALSE(flags.empty()) << "the setup header's modes";
        const int shortBlock = 1 << (out.packets[0][28] & 15), longBlock = 1 << (out.packets[0][28] >> 4);
        for (size_t p = 3; p < out.packets.size(); p++) {
            const std::vector<unsigned char>& packet = out.packets[p];
            const int bits = oggIlog((uint32_t)flags.size() - 1);
            const uint32_t mode = (packet[0] >> 1) & ((1u << bits) - 1);
            out.blocksizes.push_back(flags[mode] ? longBlock : shortBlock);
        }
        return out;
    }

    void oggAppendPage(std::vector<unsigned char>& out, const OggRepage& file, size_t from, size_t to, unsigned char flags, uint64_t granule,
                       uint32_t sequence) {
        std::vector<unsigned char> page = {'O', 'g', 'g', 'S', 0, flags};
        for (int i = 0; i < 8; i++) page.push_back((unsigned char)(granule >> (8 * i)));
        page.insert(page.end(), file.serial, file.serial + 4);
        for (int i = 0; i < 4; i++) page.push_back((unsigned char)(sequence >> (8 * i)));
        for (int i = 0; i < 4; i++) page.push_back(0);
        std::vector<unsigned char> lacing, body;
        for (size_t p = from; p < to; p++) {
            for (size_t left = file.packets[p].size(); ; left -= 255) {
                lacing.push_back((unsigned char)std::min<size_t>(left, 255));
                if (left < 255) break;
            }
            body.insert(body.end(), file.packets[p].begin(), file.packets[p].end());
        }
        EXPECT_LE(lacing.size(), 255u);
        page.push_back((unsigned char)lacing.size());
        page.insert(page.end(), lacing.begin(), lacing.end());
        page.insert(page.end(), body.begin(), body.end());
        const uint32_t crc = oggCrc(page.data(), page.size());
        for (int i = 0; i < 4; i++) page[22 + (size_t)i] = (unsigned char)(crc >> (8 * i));
        out.insert(out.end(), page.begin(), page.end());
    }

    // The Vorbis count (centre to centre) after each audio packet
    std::vector<uint64_t> oggCounts(const OggRepage& file) {
        std::vector<uint64_t> count(file.blocksizes.size(), 0);
        for (size_t k = 1; k < count.size(); k++) count[k] = count[k - 1] + (uint64_t)(file.blocksizes[k - 1] / 4 + file.blocksizes[k] / 4);
        return count;
    }

    // The file's audio packets up to `end` on new pages of about 12 packets, one page ending right after
    // `boundary`, the packets after it on the last page, whose granule is the count at `end` less `trim`. Each
    // other page's granule is the Vorbis count, plus `ahead` on the page that ends at `boundary`.
    std::vector<unsigned char> oggRepaged(const OggRepage& file, size_t boundary, size_t end, uint64_t trim, uint64_t ahead) {
        std::vector<unsigned char> out;
        uint32_t sequence = 0;
        oggAppendPage(out, file, 0, 1, 2, 0, sequence++);
        oggAppendPage(out, file, 1, 3, 0, 0, sequence++);
        const std::vector<uint64_t> count = oggCounts(file);
        const size_t audio = end + 1;
        for (size_t first = 0; first < audio;) {
            size_t last = std::min(first + 12, audio);
            if (first <= boundary && last > boundary + 1) last = boundary + 1;
            if (first > boundary) last = audio;
            const bool lastPage = last == audio;
            const uint64_t granule = lastPage ? count[end] - trim : count[last - 1] + (last - 1 == boundary ? ahead : 0);
            oggAppendPage(out, file, first + 3, last + 3, lastPage ? 4 : 0, granule, sequence++);
            first = last;
        }
        return out;
    }

    // FFmpeg's shape: the clip ends on two long blocks (its last packet keeps most of its frames), and the page
    // before the last ends inside a run of short blocks
    struct OggFfmpegShape {
        size_t boundary = 0, end = 0;
    };

    OggFfmpegShape oggFfmpegShape(const OggRepage& file) {
        const int longBlock = *std::max_element(file.blocksizes.begin(), file.blocksizes.end());
        const int shortBlock = *std::min_element(file.blocksizes.begin(), file.blocksizes.end());
        OggFfmpegShape shape;
        for (size_t k = 1; k < file.blocksizes.size(); k++)
            if (file.blocksizes[k] == longBlock && file.blocksizes[k - 1] == longBlock) shape.end = k;
        for (size_t k = 0; k + 4 <= shape.end; k++)
            if (file.blocksizes[k] == shortBlock) shape.boundary = k;
        return shape;
    }

    // `frames` of a stream from where it stands: channel 0 of each block, appended
    unsigned int oggPlayOn(SoLoud::AudioSourceInstance& voice, unsigned int channels, std::vector<float>* out = nullptr) {
        std::vector<float> block(4096 * channels);
        unsigned int frames = 0;
        for (;;) {
            const unsigned int got = voice.getAudio(block.data(), 4096, 4096);
            frames += got;
            if (out) out->insert(out->end(), block.begin(), block.begin() + got);
            if (got < 4096 || voice.hasEnded()) break;
        }
        return frames;
    }

}

TEST(SoloudOggGranules, FfmpegsPageGranuleBeforeTheLastPageKeepsTheClipsEnd) {
    // FFmpeg's Ogg muxer writes some pages' granule positions 448 frames ((blocksize_1 - blocksize_0) / 4) past
    // the Vorbis count: a page that ends in a run of short blocks. stb_vorbis took every page's granule for its
    // position, so with such a page just before the last, its end trim cut 448 of the clip's last frames (a
    // streamed voice ended early, a decoded one played silence there). The fixture's packets, ended and paged
    // that way: once with the Vorbis count, once 448 past it, as FFmpeg writes it. Both must play every frame
    // and the same samples.
    const OggRepage file = oggReadPackets(patchReadBytes(patchFixture("spaceEngineLow_003.ogg")));
    const OggFfmpegShape shape = oggFfmpegShape(file);
    ASSERT_GT(shape.end, 0u);
    ASSERT_GT(shape.boundary, 0u);
    const int longBlock = *std::max_element(file.blocksizes.begin(), file.blocksizes.end());
    const int shortBlock = *std::min_element(file.blocksizes.begin(), file.blocksizes.end());
    const uint64_t ahead = (uint64_t)(longBlock - shortBlock) / 4;
    const uint64_t declared = oggCounts(file)[shape.end] - 96;
    const std::vector<unsigned char> vorbis = oggRepaged(file, shape.boundary, shape.end, 96, 0);
    const std::vector<unsigned char> ffmpeg = oggRepaged(file, shape.boundary, shape.end, 96, ahead);

    SoLoud::Wav reference, whole;
    ASSERT_EQ(reference.loadMem(vorbis.data(), (unsigned int)vorbis.size(), true, false), SoLoud::SO_NO_ERROR);
    ASSERT_EQ(whole.loadMem(ffmpeg.data(), (unsigned int)ffmpeg.size(), true, false), SoLoud::SO_NO_ERROR);
    ASSERT_EQ(reference.mSampleCount, declared);
    ASSERT_EQ(whole.mSampleCount, declared);
    EXPECT_GT(std::fabs(reference.mData[declared - 1]) + std::fabs(reference.mData[declared - 200]), 0.0f) << "the reference ends on sound";
    EXPECT_EQ(std::memcmp(whole.mData, reference.mData, sizeof(float) * declared), 0)
        << "the decoded clip is the same to its last frame (no silent tail)";
    for (const std::vector<unsigned char>* bytes : {&vorbis, &ffmpeg}) {
        SoLoud::WavStream stream;
        ASSERT_EQ(stream.loadMem(bytes->data(), (unsigned int)bytes->size(), true, false), SoLoud::SO_NO_ERROR);
        std::unique_ptr<SoLoud::AudioSourceInstance> voice(stream.createInstance());
        voice->init(stream, 0);
        std::vector<float> played;
        EXPECT_EQ(oggPlayOn(*voice, 1, &played), declared) << "a streamed voice plays every frame";
        EXPECT_EQ(std::memcmp(played.data(), reference.mData, sizeof(float) * std::min<size_t>(played.size(), declared)), 0) << "the same samples";
    }
}

TEST(SoloudOggGranules, SeeksAndLoopsPlayToTheEnd) {
    // A seek to the middle plays the rest; a loop plays the whole clip each lap (a wrap seeks to 0)
    const OggRepage file = oggReadPackets(patchReadBytes(patchFixture("spaceEngineLow_003.ogg")));
    const OggFfmpegShape shape = oggFfmpegShape(file);
    const int longBlock = *std::max_element(file.blocksizes.begin(), file.blocksizes.end());
    const int shortBlock = *std::min_element(file.blocksizes.begin(), file.blocksizes.end());
    const uint64_t declared = oggCounts(file)[shape.end] - 96;
    std::vector<float> scratch(SAMPLE_GRANULARITY * 16);
    for (uint64_t ahead : {(uint64_t)0, (uint64_t)(longBlock - shortBlock) / 4}) {
        SCOPED_TRACE("the page granule " + std::to_string(ahead) + " frames past the Vorbis count");
        const std::vector<unsigned char> bytes = oggRepaged(file, shape.boundary, shape.end, 96, ahead);
        SoLoud::WavStream stream;
        ASSERT_EQ(stream.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
        std::unique_ptr<SoLoud::AudioSourceInstance> voice(stream.createInstance());
        voice->init(stream, 0);
        const uint64_t middle = declared / 2;
        ASSERT_EQ(voice->seek((double)middle / kPatchRate, scratch.data(), (unsigned int)scratch.size()), SoLoud::SO_NO_ERROR);
        EXPECT_EQ(oggPlayOn(*voice, 1), declared - middle) << "from the middle to the end";
        for (int lap = 0; lap < 3; lap++) {
            ASSERT_EQ(voice->seek(0.0, scratch.data(), (unsigned int)scratch.size()), SoLoud::SO_NO_ERROR);
            EXPECT_EQ(oggPlayOn(*voice, 1), declared) << "lap " << lap;
        }
    }
    // a seek just past the page whose granule runs ahead plays the rest of the clip (within the frame a seek in
    // seconds rounds to)
    {
        const uint64_t ahead = (uint64_t)(longBlock - shortBlock) / 4;
        const std::vector<unsigned char> bytes = oggRepaged(file, shape.boundary, shape.end, 96, ahead);
        SoLoud::WavStream stream;
        ASSERT_EQ(stream.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
        std::unique_ptr<SoLoud::AudioSourceInstance> voice(stream.createInstance());
        voice->init(stream, 0);
        const uint64_t target = oggCounts(file)[shape.boundary] + ahead + 64;
        ASSERT_EQ(voice->seek((double)target / kPatchRate, scratch.data(), (unsigned int)scratch.size()), SoLoud::SO_NO_ERROR);
        const unsigned int rest = oggPlayOn(*voice, 1);
        EXPECT_NEAR((double)rest, (double)(declared - target), 1.0) << "from just past the page 448 ahead to the end";
    }
    // the two pagings, for a reference decoder outside the tests
    std::error_code made;
    fs::create_directories(JASPER_TEST_OUTPUT_DIR, made);
    for (uint64_t ahead : {(uint64_t)0, (uint64_t)(longBlock - shortBlock) / 4}) {
        const std::vector<unsigned char> bytes = oggRepaged(file, shape.boundary, shape.end, 96, ahead);
        std::ofstream(std::string(JASPER_TEST_OUTPUT_DIR) + (ahead ? "/ogg-ffmpeg-paging.ogg" : "/ogg-vorbis-paging.ogg"), std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
    }
}

TEST(SoloudOggGranules, AMissingPageEndsOrSkipsWithoutReadingPastTheClip) {
    // A page lost from the middle: the decode goes on after the gap or ends there, never past the clip's length
    const std::vector<unsigned char> original = patchReadBytes(patchFixture("spaceEngineLow_003.ogg"));
    std::vector<size_t> pages;
    for (size_t at = 0; at + 27 <= original.size() && std::memcmp(&original[at], "OggS", 4) == 0;) {
        pages.push_back(at);
        size_t body = 0;
        for (unsigned i = 0; i < original[at + 26]; i++) body += original[at + 27 + i];
        at += 27 + original[at + 26] + body;
    }
    pages.push_back(original.size());
    ASSERT_GE(pages.size(), 12u);
    const size_t dropped = pages.size() / 2;
    std::vector<unsigned char> holed(original.begin(), original.begin() + (std::ptrdiff_t)pages[dropped]);
    holed.insert(holed.end(), original.begin() + (std::ptrdiff_t)pages[dropped + 1], original.end());
    SoLoud::Wav whole;
    ASSERT_EQ(whole.loadMem(holed.data(), (unsigned int)holed.size(), true, false), SoLoud::SO_NO_ERROR);
    EXPECT_EQ(whole.mSampleCount, 220500u);
    SoLoud::WavStream stream;
    ASSERT_EQ(stream.loadMem(holed.data(), (unsigned int)holed.size(), true, false), SoLoud::SO_NO_ERROR);
    std::unique_ptr<SoLoud::AudioSourceInstance> voice(stream.createInstance());
    voice->init(stream, 0);
    const unsigned int played = oggPlayOn(*voice, 1);
    EXPECT_LE(played, 220500u);
    std::printf("SoloudOggGranules: a page missing from the middle: %u of 220500 frames streamed\n", played);
}

// ---- S-2: a stream's seek (every loop wrap) lands on its frame ----------------------------------

TEST(SoloudStreamSeek, WavFlacAndMp3LoopsWrapToTheirLoopPoint) {
    // The seek tested the decoder union's Ogg member, which is set for every format, and handed
    // WAV, FLAC and MP3 decoders to stb_vorbis_seek: on that build the first wrap corrupts memory
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const fs::path wav = patchWriteTemp("sweep.wav", patchWavBytes(1, kPatchRate, [](unsigned int f, unsigned int) { return sweep(f); }));
    const std::vector<std::string> files = {wav.string(), patchFixture("sweep.flac"), patchFixture("sweep.mp3")};
    for (const std::string& file : files) {
        SCOPED_TRACE(file);
        ASSERT_EXIT({
            jasperengine::EngineWavStream stream;
            if (!stream.open(file)) std::exit(1);
            NullSoloud looping;
            const SoLoud::handle voice = looping.play(stream);
            looping.soloud.setLooping(voice, true);
            looping.soloud.setLoopPoint(voice, 0.25);
            looping.mix(3 * kPatchRate);
            std::exit(0);
        }, ::testing::ExitedWithCode(0), "");

        jasperengine::EngineWavStream stream;
        ASSERT_TRUE(stream.open(file));
        SoLoud::Wav whole;
        ASSERT_EQ(whole.load(file.c_str()), SoLoud::SO_NO_ERROR);
        expectLoopWrapsToItsPoint(stream, whole, 0.25, 1e-5f);
    }
}

TEST(SoloudStreamSeek, AnOggLoopWrapsToItsLoopPoint) {
    // The Ogg seek decoded the frame it sought for stb_vorbis_get_samples (which WavStream does
    // not use), so the next getAudio dropped it, and kept the frame it had before the seek: the
    // loop went on from the wrong place
    const std::string path = patchFixture("spaceEngineLow_003.ogg");
    jasperengine::EngineWavStream stream;
    ASSERT_TRUE(stream.open(path));
    SoLoud::Wav whole;
    ASSERT_EQ(whole.load(path.c_str()), SoLoud::SO_NO_ERROR);
    for (double point : {0.25, 1.0, 3.3}) {
        SCOPED_TRACE(point);
        expectLoopWrapsToItsPoint(stream, whole, point, 1e-4f);
    }
}

// ---- S-3: the whole-clip loaders stay within the clip -------------------------------------------

TEST(SoloudWavLoader, AnOggThatDecodesPastItsLastGranuleLoadsAtItsLength) {
    // stb_vorbis decodes this file a few hundred frames past its last page's granule, the length
    // Wav::loadogg allocates: the copy wrote them past mData (AddressSanitizer: heap overflow)
    SoLoud::Wav whole;
    ASSERT_EQ(whole.load(patchFixture("spaceEngineLow_003.ogg").c_str()), SoLoud::SO_NO_ERROR);
    EXPECT_EQ(whole.mSampleCount, 220500u);
    EXPECT_EQ(whole.mChannels, 1u);
}

TEST(SoloudWavLoader, FramesAShortReadLeavesAreSilent) {
    // a WAV whose data chunk says 2,048 frames and holds 1,000 (a cut file): dr_wav reads 1,000 and
    // loadwav copied every block whole, the frames after the read from the block before
    std::vector<unsigned char> bytes = patchWavBytes(1, 2048, [](unsigned int, unsigned int) { return 0.5f; });
    bytes.resize(44 + 1000 * 2);
    SoLoud::Wav cut;
    ASSERT_EQ(cut.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    ASSERT_EQ(cut.mSampleCount, 2048u);
    EXPECT_NEAR(cut.mData[999], 0.5f, 1e-4f);
    for (unsigned int i = 1000; i < cut.mSampleCount; i++) {
        ASSERT_EQ(cut.mData[i], 0.0f) << "frame " << i << " was never decoded";
    }

    // a FLAC cut to two thirds of its bytes: STREAMINFO still counts the whole second
    std::vector<unsigned char> flac = patchReadBytes(patchFixture("sweep.flac"));
    flac.resize(flac.size() * 2 / 3);
    SoLoud::Wav cutFlac;
    ASSERT_EQ(cutFlac.loadMem(flac.data(), (unsigned int)flac.size(), true, false), SoLoud::SO_NO_ERROR);
    ASSERT_EQ(cutFlac.mSampleCount, kPatchRate);
    for (unsigned int i = kPatchRate - 4096; i < kPatchRate; i++) {
        ASSERT_EQ(cutFlac.mData[i], 0.0f) << "frame " << i << " is past what the cut file holds";
    }
}
// ---- #969: an MP3 whose ID3v2 tag holds a large cover picture --------------------------------------

namespace {

    // The MP3 fixture's frames behind one ID3v2.4 tag holding one APIC frame: a PNG signature and
    // `coverBytes` incompressible bytes, the size of a 1280 x 720 PNG cover (dr_mp3 0.6 has no ID3
    // parser: it searches the tag for a frame sync, and the stream reads it in 16 KB chunks)
    std::vector<unsigned char> patchMp3WithCover(size_t coverBytes) {
        std::vector<unsigned char> mp3 = patchReadBytes(patchFixture("sweep.mp3"));
        // the fixture's own tag goes: one tag, as an encoder writes it
        if (mp3.size() > 10 && std::memcmp(mp3.data(), "ID3", 3) == 0) {
            const size_t tag = 10 + ((size_t)(mp3[6] & 0x7F) << 21 | (size_t)(mp3[7] & 0x7F) << 14 | (size_t)(mp3[8] & 0x7F) << 7 |
                                     (size_t)(mp3[9] & 0x7F)) + ((mp3[5] & 0x10) != 0 ? 10 : 0);
            mp3.erase(mp3.begin(), mp3.begin() + (std::ptrdiff_t)std::min(tag, mp3.size()));
        }
        auto synchsafe = [](std::vector<unsigned char>& out, size_t value) {
            for (int shift = 21; shift >= 0; shift -= 7) out.push_back((unsigned char)((value >> shift) & 0x7F));
        };
        // text encoding, MIME type, picture type 3 (front cover), empty description, the picture
        std::vector<unsigned char> body = {0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0, 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        uint32_t state = 969;
        for (size_t i = 0; i < coverBytes; i++) {
            state = state * 1664525u + 1013904223u;
            body.push_back((unsigned char)(state >> 24));
        }
        std::vector<unsigned char> frame = {'A', 'P', 'I', 'C'};
        synchsafe(frame, body.size());
        frame.insert(frame.end(), {0, 0});
        frame.insert(frame.end(), body.begin(), body.end());
        std::vector<unsigned char> out = {'I', 'D', '3', 4, 0, 0};
        synchsafe(out, frame.size());
        out.insert(out.end(), frame.begin(), frame.end());
        out.insert(out.end(), mp3.begin(), mp3.end());
        return out;
    }

}

TEST(SoloudMp3Loader, ALargeId3CoverIsSkippedByTheWholeAndTheStreamedDecode) {
    const std::vector<unsigned char> bytes = patchMp3WithCover(300 * 1024);
    const fs::path path = patchWriteTemp("cover.mp3", bytes);
    SoLoud::Wav plain;
    ASSERT_EQ(plain.load(patchFixture("sweep.mp3").c_str()), SoLoud::SO_NO_ERROR);
    SoLoud::Wav whole;
    ASSERT_EQ(whole.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    EXPECT_EQ(whole.mSampleCount, plain.mSampleCount) << "no frame decoded out of the cover";
    jasperengine::EngineWavStream stream;
    ASSERT_TRUE(stream.open(path.string()));
    EXPECT_EQ(stream.mSampleCount, plain.mSampleCount);
    // what plays is the sweep from its first frame
    NullSoloud reference;
    reference.play(plain);
    const std::vector<float> ref = reference.mix(kPatchRate);
    for (SoLoud::AudioSource* source : std::vector<SoLoud::AudioSource*>{&whole, &stream}) {
        NullSoloud played;
        played.play(*source);
        EXPECT_LT(worstDifference(played.mix(kPatchRate), 0, ref, 0, kPatchRate), 1e-6f);
    }
}


// ---- S-5: a voice plays its last block to the end -----------------------------------------------

TEST(SoloudMix, AVoicePlaysItsLastBlockToTheEnd) {
    // 1,000 frames: the second 512-frame block holds the last 488. With 300-frame mix calls that
    // block is read in the call that ends at frame 600, and SoLoud stopped the voice there
    std::vector<unsigned char> bytes = patchWavBytes(1, 1000, [](unsigned int, unsigned int) { return 0.5f; });
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    for (unsigned int call : {300u, 441u, 480u, 735u, 1024u}) {
        SCOPED_TRACE(call);
        NullSoloud mixer;
        const SoLoud::handle voice = mixer.play(clip);
        const std::vector<float> out = mixer.mix(4096, call);
        int heard = 0;
        for (float v : out) heard += std::fabs(v) > 0.1f;
        EXPECT_EQ(heard, 1000) << "every frame of the clip";
        EXPECT_FALSE(mixer.soloud.isValidVoiceHandle(voice)) << "and then it ends";
    }
}

// ---- a mix flushes denormals only while it runs -------------------------------------------------

// A thread that mixed (the main thread, on the null and deterministic drivers) computes denormals
// afterwards, as the noise kernels' determinism needs (T2 N2); a caller that flushes keeps flushing.
// Red before the patch: the first mix of the process left flush-to-zero on in its thread for good.
TEST(SoloudMix, LeavesTheCallersDenormalModes) {
    NullSoloud mixer;
    mixer.mix(2048);
    volatile float tiny = 1e-40f;
    volatile float half = 0.5f;
    EXPECT_NE(tiny * half, 0.0f) << "denormals are flushed in the thread that mixed";
#if defined(__SSE2__) || defined(_M_X64)
    const unsigned int modes = _mm_getcsr();
    _mm_setcsr(modes | 0x8040u);
    mixer.mix(2048);
    EXPECT_EQ(_mm_getcsr() & 0x8040u, 0x8040u) << "the caller's own flush-to-zero and denormals-are-zero";
    _mm_setcsr(modes);
#endif
}

// ---- the mix holds the audio mutex --------------------------------------------------------------

// The mixer holds the audio mutex for the whole mix, and setGlobalVolume and setPostClipScaler take
// it: changing them while the nosound backend mixes on its own thread, as AudioSystem does on a
// machine without a device, is no data race (it was one under TSan: PersistenceTest).
// The relaxed requests leave it to the audio mutex to order each write with the next mix.
TEST(SoloudMix, GlobalSettersShareTheAudioMutexWithTheMixerThread) {
    struct MixReceipt : SoLoud::Filter {
        std::atomic<int> requested{0};
        jasperengine::jobs::Event mixed[2];
        struct Instance : SoLoud::FilterInstance {
            MixReceipt& receipt;
            int sent = 0;
            explicit Instance(MixReceipt& owner) : receipt(owner) {}
            void filter(float*, unsigned int, unsigned int, unsigned int, float, SoLoud::time) override {
                if (sent < receipt.requested.load(std::memory_order_relaxed)) receipt.mixed[sent++].set();
            }
        };
        SoLoud::FilterInstance* createInstance() override { return new Instance(*this); }
    } receipt;
    SoLoud::Soloud soloud;
    ASSERT_EQ(soloud.init(SoLoud::Soloud::CLIP_ROUNDOFF, SoLoud::Soloud::NOSOUND, kPatchRate, 512, 2), SoLoud::SO_NO_ERROR);
    soloud.setGlobalFilter(0, &receipt);
    soloud.setGlobalVolume(0.5f);
    receipt.requested.store(1, std::memory_order_relaxed);
    receipt.mixed[0].wait();
    soloud.setPostClipScaler(1.0f);
    receipt.requested.store(2, std::memory_order_relaxed);
    receipt.mixed[1].wait();
    soloud.deinit();
    EXPECT_FLOAT_EQ(soloud.getGlobalVolume(), 0.5f);
    EXPECT_FLOAT_EQ(soloud.getPostClipScaler(), 1.0f);
}

// ---- S-6: a bus never reads ahead of its voices -------------------------------------------------

TEST(SoloudBus, AVoiceQueuedIntoABusIsMixedInTheNextCall) {
    // A bus reads its children's mix in 512-frame blocks and keeps what a call does not take: a
    // voice queued after a 300-frame call was first heard 212 frames later than one queued at a
    // block's start (SoLoud's linear resampler itself puts a frame between a block and its output)
    std::vector<unsigned char> bytes = patchWavBytes(1, kPatchRate, [](unsigned int, unsigned int) { return 0.5f; });
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    // the onset of the clip queued into a bus after a first mix call of `first` frames
    auto onsetAfter = [&clip](unsigned int first) {
        NullSoloud mixer;
        SoLoud::Bus bus;
        // the engine's buses (AudioMixer): never stopped by their end
        bus.setAutoStop(false);
        // (the bus goes first: its own destructor stops its voices)
        const SoLoud::handle busVoice = mixer.soloud.play(bus);
        mixer.soloud.setPanAbsolute(busVoice, 1.0f, 1.0f);
        mixer.mix(first, first);
        mixer.track(clip);
        bus.play(clip);
        return onset(mixer.mix(2048, 735));
    };
    const int atABlock = onsetAfter(512);
    ASSERT_GE(atABlock, 0);
    EXPECT_LE(atABlock, 2);
    for (unsigned int first : {300u, 735u, 1000u}) {
        EXPECT_EQ(onsetAfter(first), atABlock) << "after a first call of " << first << " frames";
    }
}

// ---- virtual voices: a voice the mix does not read keeps its time ------------------------------

namespace {

    // a 16-bit mono WAV of `frames` at `level`
    std::vector<unsigned char> heldLevelBytes(unsigned int frames, float level) {
        return patchWavBytes(1, frames, [level](unsigned int, unsigned int) { return level; });
    }

    // 2 s of a rising ramp: its frame f is 0.9 x f / its length, so a sample says where it is
    constexpr unsigned int kHeldRampFrames = 2 * kPatchRate;
    float heldRamp(unsigned int frame) { return 0.9f * (float)frame / (float)kHeldRampFrames; }

    // A long ramp at a low volume for 1 s, held behind one loud looping voice (one voice mixed at
    // once) when `held`, then the loud one stops: out[100] of the second mix call after that (the
    // first ramps the channel volume in). Without `held` it is the ramp heard all along, the reference.
    float heldRampSample(SoLoud::AudioSource& ramp, bool held) {
        std::vector<unsigned char> loudBytes = heldLevelBytes(kPatchRate, 0.5f);
        SoLoud::Wav loud;
        EXPECT_EQ(loud.loadMem(loudBytes.data(), (unsigned int)loudBytes.size(), true, false), SoLoud::SO_NO_ERROR);
        NullSoloud mixer;
        mixer.soloud.setMaxActiveVoiceCount(held ? 1 : 2);
        const SoLoud::handle blocker = mixer.play(loud);
        mixer.soloud.setLooping(blocker, true);
        mixer.soloud.setVolume(blocker, held ? 1.0f : 0.0f);
        const SoLoud::handle voice = mixer.play(ramp);
        mixer.soloud.setVolume(voice, 0.5f);
        mixer.mix(kPatchRate);
        mixer.soloud.stop(blocker);
        mixer.mix(735);
        const std::vector<float> out = mixer.mix(735);
        EXPECT_TRUE(mixer.soloud.isValidVoiceHandle(voice));
        return out[100];
    }

    // how many of the ramp's frames the held voice is behind the reference (negative: ahead)
    long heldRampFramesBehind(SoLoud::AudioSource& ramp) {
        const float reference = heldRampSample(ramp, false);
        const float held = heldRampSample(ramp, true);
        // the reference is at frame 1 s + 735 + 100 now, and the ramp is proportional to its frame
        const double now = (double)kPatchRate + 735.0 + 100.0;
        return reference > 0.0f ? (long)std::lround((reference - held) / reference * now) : 1000000;
    }

}

// Past the voices mixed at once a one-shot is silent and ends on time; upstream held it still and
// played it when a voice freed (red: two of the six were still waiting at 0.15 s)
TEST(SoloudVirtualVoices, AOneShotPastTheMixedVoicesEndsOnTime) {
    std::vector<unsigned char> bytes = heldLevelBytes(kPatchRate / 10, 0.1f);
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    NullSoloud mixer;
    mixer.soloud.setMaxActiveVoiceCount(4);
    std::vector<SoLoud::handle> voices;
    for (int i = 0; i < 6; i++) voices.push_back(mixer.play(clip));
    mixer.mix(kPatchRate * 15 / 100);
    int playing = 0;
    for (SoLoud::handle voice : voices) playing += mixer.soloud.isValidVoiceHandle(voice) ? 1 : 0;
    EXPECT_EQ(playing, 0) << "0.1 s one-shots, 0.15 s later";
}

// Promoted, a held voice is heard from where it would be; upstream went on from where it was held
// (red: from its start). A Wav moves its offset, a WavStream seeks when it is mixed again
TEST(SoloudVirtualVoices, AHeldVoiceIsHeardFromWhereItWouldBe) {
    std::vector<unsigned char> bytes = patchWavBytes(1, kHeldRampFrames, [](unsigned int f, unsigned int) { return heldRamp(f); });
    SoLoud::Wav wav;
    ASSERT_EQ(wav.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    EXPECT_NEAR(heldRampFramesBehind(wav), 0, 8) << "in memory";
    SoLoud::WavStream stream;
    ASSERT_EQ(stream.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    EXPECT_NEAR(heldRampFramesBehind(stream), 0, 8) << "streamed";
}

// The start delay counts down while held, and a held voice under a paused bus stands still with it
TEST(SoloudVirtualVoices, AHeldVoiceWaitsItsDelayAndItsPausedBus) {
    std::vector<unsigned char> bytes = heldLevelBytes(kPatchRate / 10, 0.1f);
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    std::vector<unsigned char> loudBytes = heldLevelBytes(kPatchRate, 0.5f);
    SoLoud::Wav loud;
    ASSERT_EQ(loud.loadMem(loudBytes.data(), (unsigned int)loudBytes.size(), true, false), SoLoud::SO_NO_ERROR);
    {
        NullSoloud mixer;
        mixer.soloud.setMaxActiveVoiceCount(1);
        const SoLoud::handle blocker = mixer.play(loud);
        mixer.soloud.setLooping(blocker, true);
        const SoLoud::handle held = mixer.soloud.play(clip, 0.2f, 0.0f, true);
        mixer.track(clip);
        mixer.soloud.setDelaySamples(held, kPatchRate / 5);
        mixer.soloud.setPause(held, false);
        mixer.mix(kPatchRate / 4);
        EXPECT_TRUE(mixer.soloud.isValidVoiceHandle(held)) << "0.2 s of delay and 0.1 s of sound: at 0.25 s it plays";
        mixer.mix(kPatchRate / 10);
        EXPECT_FALSE(mixer.soloud.isValidVoiceHandle(held)) << "and at 0.35 s it has ended";
    }
    {
        NullSoloud mixer;
        // the bus and the loud voice are mixed; the clip into the paused bus is held
        mixer.soloud.setMaxActiveVoiceCount(2);
        SoLoud::Bus bus;
        bus.setAutoStop(false);
        const SoLoud::handle busVoice = mixer.soloud.play(bus);
        mixer.soloud.setPause(busVoice, true);
        const SoLoud::handle blocker = mixer.play(loud);
        mixer.soloud.setLooping(blocker, true);
        mixer.track(clip);
        const SoLoud::handle held = bus.play(clip, 0.2f);
        mixer.mix(kPatchRate / 2);
        EXPECT_TRUE(mixer.soloud.isValidVoiceHandle(held)) << "its bus is paused";
        mixer.soloud.setPause(busVoice, false);
        mixer.mix(kPatchRate / 5);
        EXPECT_FALSE(mixer.soloud.isValidVoiceHandle(held)) << "its bus plays: it ends on time";
        mixer.soloud.stop(busVoice);
    }
}

// What the voices the mix does not read cost a mix call (512 frames), and that it allocates nothing.
// Printed, never asserted against time
TEST(SoloudVirtualVoicesBench, MixWithHeldVoices) {
    std::vector<unsigned char> bytes = heldLevelBytes(kPatchRate * 10, 0.1f);
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    for (int held : {0, 500, 1000}) {
        NullSoloud mixer;
        mixer.soloud.setMaxActiveVoiceCount(16);
        for (int i = 0; i < 16 + held; i++) mixer.play(clip);
        std::vector<float> out(512);
        mixer.soloud.mix(out.data(), 512);
        std::vector<double> times;
        times.reserve(200);
        uint64_t allocations = 0;
        for (int call = 0; call < 200; call++) {
            const testsupport::ThreadAllocationCount counted;
            const auto t0 = std::chrono::steady_clock::now();
            mixer.soloud.mix(out.data(), 512);
            times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
            allocations += counted.count();
        }
        std::sort(times.begin(), times.end());
        std::printf("[bench] soloud mix of 512 frames, 16 mixed + %4d held voices: %8.1f us (median), allocations %llu\n", held,
                    times[times.size() / 2], (unsigned long long)allocations);
        std::fflush(stdout);
        if (testsupport::countsAllocations()) {
            EXPECT_EQ(allocations, 0u);
        }
    }
}


// ---- effect tails (S97 REQ-47) ------------------------------------------------------------------

namespace {

    // 0.1 s of a steady 0.5: through an echo of 0.1 s, its repeats are steady too
    constexpr unsigned int kTailDryFrames = kPatchRate / 10;

    std::vector<unsigned char> tailDryBytes() {
        return patchWavBytes(1, kTailDryFrames, [](unsigned int, unsigned int) { return 0.5f; });
    }

    // the mean level of out over [from, to) seconds
    float tailLevel(const std::vector<float>& out, double from, double to) {
        const size_t a = (size_t)(from * kPatchRate), b = std::min(out.size(), (size_t)(to * kPatchRate));
        double sum = 0.0;
        for (size_t i = a; i < b; i++) sum += std::fabs(out[i]);
        return b > a ? (float)(sum / (double)(b - a)) : 0.0f;
    }

    // One voice of `clip` mixed in 735-frame calls for `frames`: the output, and after each call
    // whether its handle is valid and how many voices SoLoud has
    struct TailTrace {
        std::vector<float> out;
        std::vector<int> valid;
        std::vector<unsigned int> voices;
        // the frame at the end of the call after which the handle was no longer valid (-1: never)
        int endedAt = -1;
        SoLoud::handle tail = 0;
        int tailEndedAt = -1;
        unsigned int tailsWhileRinging = 0;
    };

    TailTrace traceTail(SoLoud::Wav& clip, unsigned int frames, bool setTail, float tailSeconds) {
        TailTrace trace;
        NullSoloud mixer;
        const SoLoud::handle voice = mixer.play(clip);
        if (setTail) mixer.soloud.setVoiceTail(voice, tailSeconds);
        trace.out.assign(frames, 0.0f);
        for (unsigned int at = 0; at < frames; at += 735) {
            const unsigned int n = std::min(735u, frames - at);
            mixer.soloud.mix(trace.out.data() + at, n);
            const bool valid = mixer.soloud.isValidVoiceHandle(voice);
            trace.valid.push_back(valid ? 1 : 0);
            trace.voices.push_back(mixer.soloud.getVoiceCount());
            if (!valid && trace.endedAt < 0) {
                trace.endedAt = (int)(at + n);
                trace.tail = mixer.soloud.getVoiceTail(voice);
                if (trace.tail) trace.tailsWhileRinging = mixer.soloud.getTailVoiceCount();
            }
            if (trace.tail && trace.tailEndedAt < 0 && !mixer.soloud.isValidVoiceHandle(trace.tail)) trace.tailEndedAt = (int)(at + n);
        }
        return trace;
    }

}

// After its natural end a voice with a tail plays its echo to the end under a new handle; the one the
// game held ends at the dry end, as it does without a tail. Red before the patch: no setVoiceTail
// (the echo was deleted with the voice at the dry end)
TEST(SoloudEffectTails, AnEchoRingsOutUnderANewHandle) {
    std::vector<unsigned char> bytes = tailDryBytes();
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    SoLoud::EchoFilter echo;
    echo.setParams(0.1f, 0.5f, 0.0f);
    clip.setFilter(0, &echo);
    const TailTrace trace = traceTail(clip, kPatchRate * 13 / 10, true, 1.0f);

    // the dry sound's last block is written in the call that ends at 5145 (SoloudMix.AVoicePlaysItsLastBlockToTheEnd)
    EXPECT_EQ(trace.endedAt, 5145) << "the handle the game holds ends where the dry sound does";
    ASSERT_NE(trace.tail, 0u) << "its tail plays on under a new handle";
    EXPECT_EQ(trace.tailsWhileRinging, 1u);
    const float dry = tailLevel(trace.out, 0.02, 0.08);
    ASSERT_GT(dry, 0.1f);
    for (int k = 1; k <= 6; k++) {
        const float expected = dry * std::pow(0.5f, (float)k);
        EXPECT_NEAR(tailLevel(trace.out, 0.1 * k + 0.02, 0.1 * k + 0.08), expected, expected * 0.05f) << "repeat " << k << " at " << 0.1 * k << " s";
    }
    // 1 s after the dry sound's last block (4608): its last tenth fades, then it stops
    EXPECT_GE(trace.tailEndedAt, 4608 + (int)kPatchRate) << "the tail lasts its 1 s";
    EXPECT_LE(trace.tailEndedAt, 4608 + (int)kPatchRate + 512 + 735) << "and ends then";
    float after = 0.0f;
    for (size_t i = (size_t)std::max(0, trace.tailEndedAt); i < trace.out.size(); i++) after = std::max(after, std::fabs(trace.out[i]));
    EXPECT_EQ(after, 0.0f) << "silence after the tail";
    EXPECT_LT(tailLevel(trace.out, 1.09, 1.1), dry * 0.002f) << "the fade's end is under -54 dB";
}

// A voice without a tail ends at the same call, with the same voices over time and the same output,
// as without the patch: unset, set to 0, or through a filter that has no tail
TEST(SoloudEffectTails, AVoiceWithoutATailEndsWhereItDid) {
    std::vector<unsigned char> bytes = tailDryBytes();
    SoLoud::Wav plain;
    ASSERT_EQ(plain.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    const TailTrace unset = traceTail(plain, kPatchRate / 4, false, 0.0f);
    const TailTrace zero = traceTail(plain, kPatchRate / 4, true, 0.0f);
    SoLoud::Wav filtered;
    ASSERT_EQ(filtered.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    SoLoud::BiquadResonantFilter lowpass;
    lowpass.setParams(SoLoud::BiquadResonantFilter::LOWPASS, 2000.0f, 1.0f);
    filtered.setFilter(0, &lowpass);
    const TailTrace filter = traceTail(filtered, kPatchRate / 4, false, 0.0f);

    // its last block (frames 4096..4607) is written in the call ending at 5145, and it stops there
    EXPECT_EQ(unset.endedAt, 5145);
    EXPECT_EQ(unset.tail, 0u);
    EXPECT_EQ(zero.valid, unset.valid);
    EXPECT_EQ(zero.voices, unset.voices);
    EXPECT_EQ(zero.out, unset.out) << "a tail of 0 changes nothing";
    EXPECT_EQ(filter.valid, unset.valid);
    EXPECT_EQ(filter.voices, unset.voices);
    EXPECT_EQ(filter.tail, 0u);
}

// A tail is the cheapest voice: past the voices mixed at once it is the one held, and a held tail
// ends; with every voice taken, a new play takes the tail's voice, not the oldest one
TEST(SoloudEffectTails, ATailIsTheVoiceHeldAndTheVoiceTaken) {
    std::vector<unsigned char> bytes = tailDryBytes();
    SoLoud::Wav clip;
    ASSERT_EQ(clip.loadMem(bytes.data(), (unsigned int)bytes.size(), true, false), SoLoud::SO_NO_ERROR);
    SoLoud::EchoFilter echo;
    echo.setParams(0.1f, 0.5f, 0.0f);
    clip.setFilter(0, &echo);
    std::vector<unsigned char> loopBytes = heldLevelBytes(kPatchRate, 0.5f);
    SoLoud::Wav loop;
    ASSERT_EQ(loop.loadMem(loopBytes.data(), (unsigned int)loopBytes.size(), true, false), SoLoud::SO_NO_ERROR);
    {
        NullSoloud mixer;
        mixer.soloud.setMaxActiveVoiceCount(2);
        const SoLoud::handle loud = mixer.play(loop);
        mixer.soloud.setLooping(loud, true);
        const SoLoud::handle voice = mixer.play(clip);
        mixer.soloud.setVoiceTail(voice, 1.0f);
        mixer.mix(kPatchRate * 15 / 100);
        const SoLoud::handle tail = mixer.soloud.getVoiceTail(voice);
        ASSERT_NE(tail, 0u) << "at 0.15 s the echo rings";
        // a quiet voice comes: by volume the tail (1) would be mixed and it (0.1) held
        const SoLoud::handle quiet = mixer.play(loop);
        mixer.soloud.setLooping(quiet, true);
        mixer.soloud.setVolume(quiet, 0.1f);
        mixer.mix(735);
        EXPECT_FALSE(mixer.soloud.isValidVoiceHandle(tail)) << "the tail is the voice left out, and it ends";
        EXPECT_TRUE(mixer.soloud.isValidVoiceHandle(quiet));
        EXPECT_EQ(mixer.soloud.getTailVoiceCount(), 0u);
    }
    {
        NullSoloud mixer;
        std::vector<SoLoud::handle> loops;
        auto playLoop = [&]() {
            const SoLoud::handle handle = mixer.soloud.play(loop, 0.01f);
            mixer.soloud.setLooping(handle, true);
            loops.push_back(handle);
        };
        mixer.track(loop);
        for (int i = 0; i < 8; i++) playLoop();
        const SoLoud::handle voice = mixer.play(clip);
        mixer.soloud.setVoiceTail(voice, 1.0f);
        while (mixer.soloud.getVoiceCount() < VOICE_COUNT) playLoop();
        mixer.mix(kPatchRate * 15 / 100);
        const SoLoud::handle tail = mixer.soloud.getVoiceTail(voice);
        ASSERT_NE(tail, 0u);
        const SoLoud::handle newest = mixer.soloud.play(loop, 0.01f);
        EXPECT_NE(newest, 0u);
        EXPECT_FALSE(mixer.soloud.isValidVoiceHandle(tail)) << "the new voice takes the tail's";
        EXPECT_TRUE(mixer.soloud.isValidVoiceHandle(loops.front())) << "not the oldest's";
    }
}

// How long a source's effects ring out (SourceEffects::tailSeconds): an echo and a reverb to -60 dB,
// a flanger its delay, in series added, at most 10 s; nothing for an effect that is off or a filter
TEST(SoloudEffectTails, TailLengthsFollowTheEffects) {
    using jasperengine::AudioSourceComponent;
    using jasperengine::AudioSourceEffectDef;
    using jasperengine::SourceEffects;
    auto tail = [](std::vector<AudioSourceEffectDef> effects) {
        AudioSourceComponent audio;
        audio.effects = std::move(effects);
        return SourceEffects::tailSeconds(audio, 48000.0f);
    };
    auto effect = [](const char* type, std::map<std::string, float> params, bool bypass = false, float wet = 1.0f) {
        AudioSourceEffectDef def;
        def.type = type;
        def.params = std::move(params);
        def.bypass = bypass;
        def.wet = wet;
        return def;
    };
    // decay 0.5: 6 dB a repeat, -60 dB after 10 repeats
    EXPECT_NEAR(tail({effect("echo", {{"delay", 0.1f}, {"decay", 0.5f}})}), 1.0f, 1e-5f);
    // decay 0.2: 7 dB a repeat, 5 repeats
    EXPECT_NEAR(tail({effect("echo", {{"delay", 0.25f}, {"decay", 0.2f}})}), 1.25f, 1e-5f);
    EXPECT_EQ(tail({effect("echo", {{"delay", 0.1f}, {"decay", 0.0f}})}), 0.0f);
    EXPECT_EQ(tail({effect("echo", {{"delay", 0.1f}}, true)}), 0.0f) << "bypassed";
    EXPECT_EQ(tail({effect("echo", {{"delay", 0.1f}}, false, 0.0f)}), 0.0f) << "wet 0";
    EXPECT_EQ(tail({effect("echo", {{"delay", 0.1f}, {"decay", 1.0f}})}), SourceEffects::maxTailSeconds) << "a decay of 1 never dies";
    EXPECT_EQ(tail({effect("echo", {{"delay", 2.0f}, {"decay", 0.9f}})}), SourceEffects::maxTailSeconds) << "131 s, capped";
    const float room = (float)((3.0 * 1640.0 / -std::log10(0.84) + 10.0 * 1655.0) / 48000.0);
    EXPECT_NEAR(tail({effect("reverb", {})}), room, 1e-4f) << "room size 0.5";
    EXPECT_EQ(tail({effect("reverb", {{"freeze", 1.0f}})}), SourceEffects::maxTailSeconds);
    EXPECT_NEAR(tail({effect("flanger", {{"delay", 0.005f}})}), 0.005f, 1e-6f);
    EXPECT_EQ(tail({effect("lowpass", {{"cutoff", 500.0f}}), effect("highpass", {}), effect("distortion", {}), effect("bassboost", {})}), 0.0f);
    EXPECT_NEAR(tail({effect("lowpass", {}), effect("echo", {{"delay", 0.1f}, {"decay", 0.5f}}), effect("reverb", {})}), 1.0f + room, 1e-4f)
        << "in series they add up";
}

}  // namespace SoloudPatchesTest_cpp
