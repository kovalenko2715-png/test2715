// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AudioCookSettings.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

const char* const COOK_COMPRESSION_CHOICES = "original or vorbis";
const char* const COOK_RATE_SETTING_CHOICES = "preserve, optimize or override";

bool cookWholeNumber(const std::string& text, long& out) {
    if (text.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (errno != 0 || end != text.c_str() + text.size() || !(value >= -1e9 && value <= 1e9) || value != (double)(long)value) return false;
    out = (long)value;
    return true;
}

std::string cookSampleRateList() {
    std::string out;
    for (unsigned int rate : audioSampleRates()) out += (out.empty() ? "" : ", ") + std::to_string(rate);
    return out;
}

} // namespace

const char* editor::audioPlatformName(AudioPlatform platform) {
    switch (platform) {
        case AudioPlatform::Mobile: return "mobile";
        case AudioPlatform::Web: return "web";
        default: return "desktop";
    }
}

const char* editor::audioPlatformLabel(AudioPlatform platform) {
    switch (platform) {
        case AudioPlatform::Mobile: return "Mobile";
        case AudioPlatform::Web: return "Web";
        default: return "Desktop";
    }
}

bool editor::audioPlatformFromName(const std::string& name, AudioPlatform& out) {
    for (size_t p = 0; p < kAudioPlatformCount; p++) {
        if (name == audioPlatformName((AudioPlatform)p)) {
            out = (AudioPlatform)p;
            return true;
        }
    }
    return false;
}

const char* editor::audioCompressionName(AudioCompression value) {
    return value == AudioCompression::Vorbis ? "vorbis" : "original";
}

const char* editor::audioCompressionLabel(AudioCompression value) {
    return value == AudioCompression::Vorbis ? "Vorbis" : "Original";
}

const char* editor::sampleRateSettingName(SampleRateSetting value) {
    switch (value) {
        case SampleRateSetting::Optimize: return "optimize";
        case SampleRateSetting::Override: return "override";
        default: return "preserve";
    }
}

const char* editor::sampleRateSettingLabel(SampleRateSetting value) {
    switch (value) {
        case SampleRateSetting::Optimize: return "Optimize Sample Rate";
        case SampleRateSetting::Override: return "Override Sample Rate";
        default: return "Preserve Sample Rate";
    }
}

const std::vector<unsigned int>& editor::audioSampleRates() {
    static const std::vector<unsigned int> rates = {8000, 11025, 22050, 44100, 48000, 96000, 192000};
    return rates;
}

std::string ResolvedAudioCook::canonical() const {
    return std::string(audioCompressionName(compression)) + " q" + std::to_string(quality) + " " + sampleRateSettingName(sampleRateSetting) +
           (sampleRateSetting == SampleRateSetting::Override ? " " + std::to_string(sampleRate) : std::string());
}

ResolvedAudioCook editor::resolveAudioCook(const AudioCookValues& clip, const AudioCookPlatform& platform, const AudioCookValues& projectDefault) {
    ResolvedAudioCook out;
    auto pick = [&](auto member, auto& field) {
        if (platform.override && (platform.values.*member)) field = *(platform.values.*member);
        else if (clip.*member) field = *(clip.*member);
        else if (projectDefault.*member) field = *(projectDefault.*member);
    };
    pick(&AudioCookValues::compression, out.compression);
    pick(&AudioCookValues::quality, out.quality);
    pick(&AudioCookValues::sampleRateSetting, out.sampleRateSetting);
    pick(&AudioCookValues::sampleRate, out.sampleRate);
    return out;
}

const std::vector<std::string>& editor::audioCookKeys() {
    static const std::vector<std::string> keys = {"compression_format", "quality", "sample_rate_setting", "sample_rate"};
    return keys;
}

std::string editor::audioCookCamelKey(const std::string& key) {
    std::string out;
    bool upper = false;
    for (char c : key) {
        if (c == '_') {
            upper = true;
            continue;
        }
        out += upper ? (char)std::toupper((unsigned char)c) : c;
        upper = false;
    }
    return out;
}

bool editor::setAudioCookValue(AudioCookValues& values, const std::string& key, const std::string& text, std::string& error) {
    if (key == "compression_format") {
        if (text == "original") values.compression = AudioCompression::Original;
        else if (text == "vorbis") values.compression = AudioCompression::Vorbis;
        else {
            error = std::string("compression_format must be ") + COOK_COMPRESSION_CHOICES;
            return false;
        }
        return true;
    }
    if (key == "quality") {
        long quality = 0;
        if (!cookWholeNumber(text, quality) || quality < 0 || quality > 100) {
            error = "quality must be a whole number within 0 .. 100 (libvorbis's quality x 100)";
            return false;
        }
        values.quality = (int)quality;
        return true;
    }
    if (key == "sample_rate_setting") {
        if (text == "preserve") values.sampleRateSetting = SampleRateSetting::Preserve;
        else if (text == "optimize") values.sampleRateSetting = SampleRateSetting::Optimize;
        else if (text == "override") values.sampleRateSetting = SampleRateSetting::Override;
        else {
            error = std::string("sample_rate_setting must be ") + COOK_RATE_SETTING_CHOICES;
            return false;
        }
        return true;
    }
    if (key == "sample_rate") {
        long rate = 0;
        const std::vector<unsigned int>& rates = audioSampleRates();
        if (!cookWholeNumber(text, rate) || std::find(rates.begin(), rates.end(), (unsigned int)rate) == rates.end()) {
            error = "sample_rate must be one of " + cookSampleRateList() + " Hz";
            return false;
        }
        values.sampleRate = (unsigned int)rate;
        return true;
    }
    error = "`" + key + "` is not a cook key: compression_format, quality, sample_rate_setting, sample_rate";
    return false;
}

void editor::resetAudioCookValue(AudioCookValues& values, const std::string& key) {
    if (key == "compression_format") values.compression.reset();
    else if (key == "quality") values.quality.reset();
    else if (key == "sample_rate_setting") values.sampleRateSetting.reset();
    else if (key == "sample_rate") values.sampleRate.reset();
}

std::vector<std::pair<std::string, std::string>> editor::audioCookEntries(const AudioCookValues& values) {
    std::vector<std::pair<std::string, std::string>> out;
    if (values.compression) out.push_back({"compression_format", audioCompressionName(*values.compression)});
    if (values.quality) out.push_back({"quality", std::to_string(*values.quality)});
    if (values.sampleRateSetting) out.push_back({"sample_rate_setting", sampleRateSettingName(*values.sampleRateSetting)});
    if (values.sampleRate) out.push_back({"sample_rate", std::to_string(*values.sampleRate)});
    return out;
}
