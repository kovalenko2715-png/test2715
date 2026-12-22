// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A clip's import settings (spec S36 R7): the `import.audioImporter` section of its S04 meta
// sidecar, Unity's AudioImporter in our names. What the bytes cannot say about how a clip plays:
// its type, gain, trims, click-safe fades, loop region, Force To Mono (build-size-tools R15), music
// tempo (S39 R3), how it is held in memory (its Load Type, S97 REQ-16) and how an export cooks it
// (AudioCookSettings.h: Compression Format, Quality, Sample Rate Setting, with a block per
// platform that overrides them). Keys are written only when they differ from their default, in
// this order; unknown keys survive a round trip after them.
//
//   import:
//     audioImporter:
//       version: 1
//       type: footstep
//       gain_db: -3
//       trim_head_ms: auto
//       fade_out_ms: 20
//       loop_start_ms: 1250.5
//       force_to_mono: auto
//       music:
//         bpm: 120
//         beats_per_bar: 4
//         first_beat_ms: 12.4
//       load_type: streaming
//       compression_format: vorbis
//       quality: 40
//       sample_rate_setting: override
//       sample_rate: 22050
//       platforms:
//         mobile: {override: true, quality: 25}

#pragma once

#include "audio/AudioImport.h"
#include "audio/AudioCookSettings.h"

#include "json.hpp"
#include "util/YamlValue.h"
#include "yaml-cpp/yaml.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class AudioImportSettings {
    public:
        using Json = nlohmann::json;

        static constexpr const char* metaKey = "import.audioImporter";
        static constexpr int currentVersion = 1;

        static constexpr double GAIN_MIN_DB = -60.0;
        static constexpr double GAIN_MAX_DB = 24.0;
        static constexpr double FADE_MAX_MS = (double)CLIP_FADE_MAX_MS;
        // the shortest loop region a voice can wrap on without a burr, frames
        static constexpr int64_t LOOP_MIN_FRAMES = 32;

        // A trim: a length in milliseconds, or "auto": to the first (last) sample above -60 dBFS
        struct Trim {
            bool automatic = false;
            double ms = 0.0;

            bool isDefault() const { return !automatic && ms == 0.0; }
            bool operator==(const Trim& other) const { return automatic == other.automatic && ms == other.ms; }
        };

        static constexpr double BPM_MIN = 20.0;
        static constexpr double BPM_MAX = 400.0;
        static constexpr int BEATS_PER_BAR_MAX = 16;

        // A music clip's beat grid: beat 1 at firstBeatMs from the file's start (before trims), a
        // beat every 60 / bpm s, a bar every beatsPerBar beats. bpm 0: no tempo, the block unwritten.
        // It never changes the samples.
        struct Music {
            double bpm = 0.0;
            int beatsPerBar = 4;
            double firstBeatMs = 0.0;

            bool isDefault() const { return bpm == 0.0; }
            bool operator==(const Music& other) const {
                return bpm == other.bpm && beatsPerBar == other.beatsPerBar && firstBeatMs == other.firstBeatMs;
            }
            // {bpm, beats_per_bar, first_beat_ms}
            nlohmann::json toJson() const;
        };

        // Force To Mono (Unity's AudioImporter.forceToMono, three-way): a stereo file plays as the mean of
        // its channels, which pans whole as a positional sound; Auto decides from its stereo width
        enum class ForceToMono { Off, On, Auto };
        static const char* forceToMonoName(ForceToMono value);   // "off", "on", "auto"
        static bool forceToMonoFromName(const std::string& name, ForceToMono& out);

        // A file's channels and stereo width as Force To Mono reads them (its analysis' format.channels
        // and stereo)
        struct Channels {
            unsigned int channels = 0;
            std::optional<double> sideMidDb;     // null: mono, silent or not measured
            std::optional<double> correlation;
            // Auto plays it in mono: side_mid_db at or below SoundTypes::MONO_SIDE_MID_DB, and a
            // correlation not below SoundTypes::PHASE_CORRELATION_MIN
            bool autoPicksMono() const;
            // from an analysis item: analyzeFile's, or analyzeClip's (the file's numbers under `source`)
            static Channels fromAnalysis(const nlohmann::json& item);
            // what Auto picks, in words: "-> Mono (width -24.3 dB)", "-> Stereo (width -9.1 dB: a wide
            // image)", "-> Stereo (correlation -0.52: cancels in mono)"; "" for a mono or unmeasured file
            std::string autoHint() const;
        };

        std::string type;           // SoundTypes.h vocabulary; empty: none
        double gainDb = 0.0;
        Trim trimHead;
        Trim trimTail;
        double fadeInMs = 0.0;
        double fadeOutMs = 0.0;
        double loopStartMs = -1.0;  // -1: the trimmed start
        double loopEndMs = -1.0;    // -1: the trimmed end
        ForceToMono forceToMono = ForceToMono::Off;
        Music music;
        // auto (the value-initialised one) or a SoundPool::loadTypeName; never changes the samples
        AudioLoadType loadType{};
        // how exports cook the clip: its own values, and each platform's block (never the sound in Play)
        AudioCookValues cook;
        std::array<AudioCookPlatform, kAudioPlatformCount> platforms{};
        // the keys this version does not read (a later version's), in file order
        YamlValue unknown;

        // no key but `version` would be written
        bool isDefault() const;
        bool operator==(const AudioImportSettings& other) const;
        // the section differs in how the clip sounds in Play (not its type, its tempo, its load type, how
        // exports cook it or an unknown key)
        bool sameSound(const AudioImportSettings& other) const;

        // The one validation of the values (Inspector, MCP, export); false with the reason
        bool validate(std::string& error) const;

        // Reads a section (an absent or empty node is the defaults); a known key of the wrong shape
        // or a value validate refuses fails with the reason
        static bool parse(const YAML::Node& section, AudioImportSettings& out, std::string& error);
        // The section of an asset's .meta. True with the defaults when there is none.
        static bool load(const std::filesystem::path& asset, AudioImportSettings& out, std::string& error);
        // The section's value, keys in order; a null node when isDefault(), which removes the section
        YAML::Node toYaml() const;
        // The keys as written (no `version`)
        Json toJson() const;
        // set_audio_import_settings' `settings`: each key set, null resetting one; an unknown name
        // or a wrong shape fails with the reason and names the keys
        bool apply(const Json& keys, std::string& error);
        // The R7 key names, in order
        static const std::vector<std::string>& keyNames();
        // What an export for `platform` cooks the clip with, given the project's default for it
        ResolvedAudioCook resolveCook(AudioPlatform platform, const AudioCookValues& projectDefault) const;
        // The cook keys of a platform block or of the clip as set_audio_import_settings reads them; the
        // block's `override` is read by apply itself
        static bool applyCookKeys(const Json& keys, AudioCookValues& values, const std::string& where, std::string& error);

        // To frames at the file's rate, round(ms x rate / 1000), `auto` trims from the file's head and
        // tail silence (AudioAnalysis::silence, in ms), the loop points checked against the trimmed
        // region. False with the reason when they do not fit the file. resolved, when given, gets
        // {gain_db, trim_head_frames, trim_tail_frames, fade_in_frames, fade_out_frames,
        // loop_start_frame, loop_end_frame, sample_rate, frames}, and {bpm, beats_per_bar,
        // first_beat_frame} with a tempo.
        bool resolve(uint64_t fileFrames, unsigned int sampleRate, double headSilenceMs, double tailSilenceMs, ClipImportSettings& out,
                     std::string& error, Json* resolved = nullptr) const;
        // Whether a file plays in mono under these settings (On, or Auto when the width says so; never a
        // mono file)
        bool playsMono(const Channels& file) const;
        // After resolve: out.forceMono from playsMono, and resolved (when given) gets force_mono and
        // channels (as the clip plays)
        void resolveChannels(const Channels& file, ClipImportSettings& out, Json* resolved = nullptr) const;
        // How a game holds a shipped file of `bytes` (SoundPool::resolveLoadType without a source's own
        // choice and outside a pack): the clip's Load Type, else Auto's choice by the file's size
        static std::string shippedLoadType(const ClipImportSettings& played, uint64_t bytes);
        // A number as the section writes it: at most 4 decimals, no trailing zeros, no locale
        static std::string numberText(double value);
    };

}
