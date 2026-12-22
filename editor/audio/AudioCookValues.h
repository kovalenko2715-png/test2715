// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The values of a clip's audio cook (AudioCookSettings.h has what reads and resolves them), apart so
// that Project Settings > Audio (Generator.h's AudioSettings), which every editor unit sees through
// Project.h, holds them without the cook's interface

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace jasperengine::editor {

    // the export platforms the cook tells apart: Android and iOS share Mobile
    enum class AudioPlatform : uint8_t { Desktop, Mobile, Web };
    constexpr size_t kAudioPlatformCount = 3;

    // Original ships the file as it is (a Force To Mono WAV still ships mono); Vorbis re-encodes it
    // as Ogg Vorbis at the same path (SoLoud picks its decoder by the bytes, not the extension)
    enum class AudioCompression : uint8_t { Original, Vorbis };
    // Unity's Sample Rate Setting: Preserve keeps the file's rate; Optimize takes the lowest standard
    // rate that keeps the clip's content (AudioCook); Override takes Sample Rate. Neither raises a rate.
    enum class SampleRateSetting : uint8_t { Preserve, Optimize, Override };

    struct AudioCookValues {
        std::optional<AudioCompression> compression;
        std::optional<int> quality;                         // 0 .. 100
        std::optional<SampleRateSetting> sampleRateSetting;
        std::optional<unsigned int> sampleRate;             // one of audioSampleRates()

        bool empty() const { return !compression && !quality && !sampleRateSetting && !sampleRate; }
        bool operator==(const AudioCookValues&) const = default;
    };

}
