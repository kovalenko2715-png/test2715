// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The export's audio cook: a clip whose Compression Format resolves to Vorbis ships as Ogg Vorbis
// (libvorbis, libs/vorbis) at the same path, whatever it was (WAV, FLAC, MP3, Ogg: the engine's
// decoders pick by the bytes). The clip is decoded with SoLoud's WavStream, the runtime's own
// decoder, so the cooked file holds exactly the frames a game plays; Force To Mono folds it to one
// channel first, and the Sample Rate Setting may lower its rate (AudioResampler). It never ships
// bigger: when the result is not smaller than what would ship without it, those bytes ship and the
// reason is reported. The same input gives the same bytes on every Linux editor (a fixed Ogg
// serial, no comments, one thread per file, compiled without contraction); identity across
// operating systems is not guaranteed (libm). Sources are never written: the cooked bytes go to the
// export tree and the cook cache.

#pragma once

#include "audio/AudioCookSettings.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class ModelCookCache;

    // bumped when the cook writes other bytes for the same inputs: every cached cook is made again
    constexpr int kAudioCookVersion = 1;

    namespace AudioCook {

        // the Ogg stream serial of every cooked file (no random serial: the same bytes each time)
        constexpr uint32_t OGG_SERIAL = 0x4A414331u;
        // Optimize Sample Rate: the content a rate would lose (above 0.45 of it, the converter's
        // passband) must stay this far below the clip's strongest third-octave band, at its loudest
        // moment, for that rate to be taken
        constexpr double OPTIMIZE_HEADROOM_DB = 60.0;
        // and a music clip never goes below this rate
        constexpr unsigned int OPTIMIZE_MUSIC_MIN_RATE = 22050;

        struct Options {
            ResolvedAudioCook settings;
            bool forceMono = false;             // the clip plays in mono (AudioImportSettings::playsMono)
            bool music = false;                 // its type is music
            uint64_t baselineBytes = 0;         // what ships without the cook; 0: no limit
            // whether the clip's trims, fades and loop fit at a rate (its frames there); unset: they do
            std::function<bool(unsigned int rate, uint64_t frames)> fitsRate;
        };

        struct Result {
            bool cooked = false;                // bytes is the Ogg Vorbis file to ship
            bool cancelled = false;
            std::string bytes;
            std::string kept;                   // why the baseline ships ("not smaller"...), when not cooked
            std::string note;                   // a rate the cook could not take, and why
            unsigned int sourceRate = 0, rate = 0;
            unsigned int sourceChannels = 0, channels = 0;
            uint64_t sourceFrames = 0, frames = 0;
        };

        // the vendor string libvorbis writes in every file (part of the cache key)
        const char* encoderVersion();

        Result cook(const std::string& source, const Options& options, const std::function<bool()>& cancelled = {});

        // Optimize Sample Rate's meter: fed a clip's frames, it gives the lowest of audioSampleRates()
        // below the clip's rate whose lost content stays OPTIMIZE_HEADROOM_DB under the strongest band
        class OptimizeMeter {
        public:
            OptimizeMeter(unsigned int rate, unsigned int channels);
            // channel c's frame i at planar[c * stride + i]
            void add(const float* planar, size_t frames, size_t stride);
            // the rate to take: the clip's own when no lower one keeps it
            unsigned int pick(bool music);

        private:
            unsigned int rate = 0, channels = 0;
            std::vector<std::vector<float>> pending;
            std::vector<float> window;
            double strongest = 0.0;
            std::vector<unsigned int> candidates;
            std::vector<double> above;
            void frame(size_t count);
        };
    }

    // One clip of an export's audio cook, and what became of it
    struct AudioCookItem {
        std::string clip;                       // asset-relative
        std::filesystem::path source;           // the source file
        std::string baseline;                   // the bytes that would ship without the cook
        AudioCook::Options options;
        std::string timingKey;                  // what options.fitsRate reads (the cache key holds it)
        // out
        AudioCook::Result result;
        bool cacheHit = false;
        std::string error;                      // the cache could not be written (the cook still counts)
    };

    namespace AudioCookBatch {
        // Cooks the items on `threads` threads (0: the job system's workers), each from the cache when
        // it holds the same source bytes, settings and encoder; progress(done, total, clip) after
        // each. A cancel leaves the items not yet cooked with result.cancelled.
        void run(ModelCookCache& cache, std::vector<AudioCookItem>& items, int threads,
                 const std::function<void(int, int, const std::string&)>& progress, const std::function<bool()>& cancelled);
        // the cache key of an item (its source's SHA-256 from the cache's table)
        std::string key(const std::string& sourceSha256, const AudioCookItem& item);
        // encodes done since the process started (a cache hit encodes nothing)
        uint64_t encodeCount();
    }

}
