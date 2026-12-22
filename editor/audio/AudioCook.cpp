// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AudioCook.h"
#include "AudioResampler.h"

#include "audio/AudioFileCheck.h"
#include "htmlui/compat/Hash.h"
#include "io/AtomicFile.h"
#include "jobs/JobSystem.h"
#include "model/ModelCookCache.h"

#include "json.hpp"
#include "soloud.h"
#include "soloud_fft.h"
#include "soloud_wavstream.h"
#include "vorbis/vorbisenc.h"

#include <algorithm>
#include <cstddef>
#include <atomic>
#include <cmath>
#include <fstream>
#include <locale>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

constexpr double cookPi = 3.14159265358979323846;
// frames decoded, converted and handed to the encoder at a time
constexpr size_t COOK_BLOCK_FRAMES = 4096;
// Optimize's spectral frames (Hann, no overlap: the loudest moment of each band is what counts)
constexpr size_t OPTIMIZE_FFT_SIZE = 2048;
// the share of a new rate its converter keeps (AudioResampler's passband edge)
constexpr double OPTIMIZE_PASS_SHARE = 0.45;

std::atomic<uint64_t> cookEncodes{0};

// A clip decoded block by block by SoLoud's WavStream, as a streaming voice decodes it, to the
// length every SoLoud loader gives it (a decoder that ends early leaves silence, as Wav does)
class CookDecoder {
public:
    bool open(const std::string& source, std::string& error) {
        data = source;
        unsigned char* bytes = reinterpret_cast<unsigned char*>(data.data());
        AudioFileCheck::clampWavSizes(bytes, data.size());
        AudioFileFormat format;
        if (!AudioFileCheck::check(bytes, data.size(), AudioDecode::Stream, format, error)) return false;
        if (stream.loadMem(bytes, (unsigned int)data.size(), false, false) != SoLoud::SO_NO_ERROR || stream.mSampleCount == 0) {
            error = "can't decode this " + format.codec + " file";
            return false;
        }
        channels = stream.mChannels;
        rate = (unsigned int)std::lround(stream.mBaseSamplerate);
        frames = stream.mSampleCount;
        instance.reset(stream.createInstance());
        instance->init(stream, 0);
        return true;
    }

    // the next frames (up to `block`), channel c's at planar[c * returned + i]; 0 at the end
    size_t next(std::vector<float>& planar, size_t block) {
        const size_t count = (size_t)std::min<uint64_t>(block, frames - read);
        if (count == 0) return 0;
        planar.assign((size_t)channels * count, 0.0f);
        const unsigned int got = instance->getAudio(planar.data(), (unsigned int)count, (unsigned int)count);
        if (got < count) {
            for (unsigned int c = 0; c < channels; c++) std::fill(planar.begin() + (std::ptrdiff_t)(c * count + got), planar.begin() + (std::ptrdiff_t)((c + 1) * count), 0.0f);
        }
        for (float& v : planar) {
            if (!std::isfinite(v)) v = 0.0f;
        }
        read += count;
        return count;
    }

    unsigned int channels = 0, rate = 0;
    uint64_t frames = 0;

private:
    std::string data;
    SoLoud::WavStream stream;
    std::unique_ptr<SoLoud::AudioSourceInstance> instance;
    uint64_t read = 0;
};

// libvorbis in an Ogg stream, the pages appended to `out`
class CookEncoder {
public:
    ~CookEncoder() {
        if (!started) return;
        ogg_stream_clear(&os);
        vorbis_block_clear(&vb);
        vorbis_dsp_clear(&vd);
        vorbis_comment_clear(&vc);
        vorbis_info_clear(&vi);
    }

    bool start(unsigned int channels, unsigned int rate, int quality, std::string& error) {
        vorbis_info_init(&vi);
        if (vorbis_encode_init_vbr(&vi, (long)channels, (long)rate, (float)quality / 100.0f) != 0) {
            vorbis_info_clear(&vi);
            error = "the Vorbis encoder takes no " + std::to_string(channels) + " channel(s) at " + std::to_string(rate) + " Hz";
            return false;
        }
        vorbis_comment_init(&vc);
        vorbis_analysis_init(&vd, &vi);
        vorbis_block_init(&vd, &vb);
        ogg_stream_init(&os, (int)AudioCook::OGG_SERIAL);
        started = true;
        ogg_packet header, comments, codebooks;
        vorbis_analysis_headerout(&vd, &vc, &header, &comments, &codebooks);
        ogg_stream_packetin(&os, &header);
        ogg_stream_packetin(&os, &comments);
        ogg_stream_packetin(&os, &codebooks);
        // the audio starts on a page of its own, as the specification asks
        while (ogg_stream_flush(&os, &og) != 0) append();
        return true;
    }

    // channel c's frame i at planar[c][i]
    void write(const std::vector<std::vector<float>>& planar, size_t frames) {
        size_t done = 0;
        while (done < frames) {
            const size_t count = std::min(frames - done, COOK_BLOCK_FRAMES);
            float** buffer = vorbis_analysis_buffer(&vd, (int)count);
            for (size_t c = 0; c < planar.size(); c++) std::copy(planar[c].begin() + (std::ptrdiff_t)done, planar[c].begin() + (std::ptrdiff_t)(done + count), buffer[c]);
            vorbis_analysis_wrote(&vd, (int)count);
            drain();
            done += count;
        }
    }

    void finish() {
        vorbis_analysis_wrote(&vd, 0);
        drain();
        while (ogg_stream_flush(&os, &og) != 0) append();
    }

    std::string out;

private:
    void append() {
        out.append(reinterpret_cast<const char*>(og.header), (size_t)og.header_len);
        out.append(reinterpret_cast<const char*>(og.body), (size_t)og.body_len);
    }

    void drain() {
        while (vorbis_analysis_blockout(&vd, &vb) == 1) {
            vorbis_analysis(&vb, nullptr);
            vorbis_bitrate_addblock(&vb);
            ogg_packet packet;
            while (vorbis_bitrate_flushpacket(&vd, &packet) != 0) {
                ogg_stream_packetin(&os, &packet);
                while (ogg_stream_pageout(&os, &og) != 0) append();
            }
        }
    }

    bool started = false;
    vorbis_info vi{};
    vorbis_comment vc{};
    vorbis_dsp_state vd{};
    vorbis_block vb{};
    ogg_stream_state os{};
    ogg_page og{};
};

// the frames the encoder takes: folded to one channel when the clip plays mono
void foldToMono(std::vector<std::vector<float>>& planar) {
    if (planar.size() <= 1) return;
    const size_t frames = planar[0].size();
    const float scale = 1.0f / (float)planar.size();
    for (size_t i = 0; i < frames; i++) {
        float sum = 0.0f;
        for (const std::vector<float>& channel : planar) sum += channel[i];
        planar[0][i] = sum * scale;
    }
    planar.resize(1);
}

std::string cookReadFile(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

nlohmann::json cookRecordJson(const std::string& key, const AudioCook::Result& r) {
    return {{"key", key},        {"version", kAudioCookVersion}, {"cooked", r.cooked},          {"kept", r.kept},
            {"note", r.note},    {"bytes", r.bytes.size()},       {"source_rate", r.sourceRate}, {"rate", r.rate},
            {"source_channels", r.sourceChannels}, {"channels", r.channels}, {"source_frames", r.sourceFrames}, {"frames", r.frames}};
}

bool cookRecordRead(const nlohmann::json& json, const std::string& key, AudioCook::Result& r) {
    if (!json.is_object() || json.value("key", std::string()) != key || json.value("version", 0) != kAudioCookVersion) return false;
    r.cooked = json.value("cooked", false);
    r.kept = json.value("kept", std::string());
    r.note = json.value("note", std::string());
    r.sourceRate = json.value("source_rate", 0u);
    r.rate = json.value("rate", 0u);
    r.sourceChannels = json.value("source_channels", 0u);
    r.channels = json.value("channels", 0u);
    r.sourceFrames = json.value("source_frames", (uint64_t)0);
    r.frames = json.value("frames", (uint64_t)0);
    return true;
}

} // namespace

const char* AudioCook::encoderVersion() {
    return vorbis_version_string();
}

// ---- Optimize Sample Rate

AudioCook::OptimizeMeter::OptimizeMeter(unsigned int clipRate, unsigned int clipChannels)
    : rate(clipRate), channels(std::max(1u, clipChannels)), pending(std::max(1u, clipChannels)), window(OPTIMIZE_FFT_SIZE) {
    for (size_t j = 0; j < OPTIMIZE_FFT_SIZE; j++) window[j] = (float)(0.5 - 0.5 * std::cos(2.0 * cookPi * (double)j / (double)OPTIMIZE_FFT_SIZE));
    for (unsigned int candidate : audioSampleRates()) {
        if (candidate < rate) candidates.push_back(candidate);
    }
    above.assign(candidates.size(), 0.0);
}

void AudioCook::OptimizeMeter::add(const float* planar, size_t frames, size_t stride) {
    for (unsigned int c = 0; c < channels; c++) pending[c].insert(pending[c].end(), planar + (size_t)c * stride, planar + (size_t)c * stride + frames);
    while (pending[0].size() >= OPTIMIZE_FFT_SIZE) frame(OPTIMIZE_FFT_SIZE);
}

void AudioCook::OptimizeMeter::frame(size_t count) {
    const size_t bins = OPTIMIZE_FFT_SIZE / 2;
    const double binHz = (double)rate / (double)OPTIMIZE_FFT_SIZE;
    // the power of each bin, summed over the channels (a side-only sound counts)
    std::vector<double> power(bins + 1, 0.0);
    std::vector<float> buffer(2 * OPTIMIZE_FFT_SIZE);
    for (unsigned int c = 0; c < channels; c++) {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        // a last, shorter frame gets a Hann window of its own length: cut off by the full one, its edge
        // would spread over the whole spectrum and read as high content the clip does not have
        for (size_t j = 0; j < count; j++) {
            const float w = count == OPTIMIZE_FFT_SIZE ? window[j] : (float)(0.5 - 0.5 * std::cos(2.0 * cookPi * (double)j / (double)count));
            buffer[2 * j] = pending[c][j] * w;
        }
        SoLoud::FFT::fft(buffer.data(), (unsigned int)(2 * OPTIMIZE_FFT_SIZE));
        for (size_t k = 0; k <= bins; k++) power[k] += (double)buffer[2 * k] * buffer[2 * k] + (double)buffer[2 * k + 1] * buffer[2 * k + 1];
        pending[c].erase(pending[c].begin(), pending[c].begin() + (std::ptrdiff_t)count);
    }
    // third-octave bands from 20 Hz up: the strongest at this moment
    for (double centre = 1000.0 * std::pow(2.0, -17.0 / 3.0); centre / std::pow(2.0, 1.0 / 6.0) < rate / 2.0; centre *= std::pow(2.0, 1.0 / 3.0)) {
        const double low = centre / std::pow(2.0, 1.0 / 6.0), high = centre * std::pow(2.0, 1.0 / 6.0);
        double band = 0.0;
        for (size_t k = 0; k <= bins; k++) {
            const double hz = (double)k * binHz;
            if (hz >= low && hz < high) band += power[k];
        }
        strongest = std::max(strongest, band);
    }
    // what each lower rate would lose at this moment
    for (size_t r = 0; r < candidates.size(); r++) {
        const double edge = OPTIMIZE_PASS_SHARE * (double)candidates[r];
        double lost = 0.0;
        for (size_t k = 0; k <= bins; k++) {
            if ((double)k * binHz >= edge) lost += power[k];
        }
        above[r] = std::max(above[r], lost);
    }
}

unsigned int AudioCook::OptimizeMeter::pick(bool music) {
    if (!pending[0].empty()) frame(pending[0].size());
    // a silent clip: nothing tells what it holds, so it keeps its rate
    if (!(strongest > 0.0)) return rate;
    const double limit = strongest * std::pow(10.0, -OPTIMIZE_HEADROOM_DB / 10.0);
    for (size_t r = 0; r < candidates.size(); r++) {
        if (music && candidates[r] < OPTIMIZE_MUSIC_MIN_RATE) continue;
        if (above[r] <= limit) return candidates[r];
    }
    return rate;
}

// ---- one clip

AudioCook::Result AudioCook::cook(const std::string& source, const Options& options, const std::function<bool()>& cancelled) {
    Result result;
    auto isCancelled = [&cancelled]() { return cancelled && cancelled(); };
    CookDecoder decoder;
    std::string error;
    if (!decoder.open(source, error)) {
        result.kept = "does not decode: " + error;
        return result;
    }
    result.sourceRate = decoder.rate;
    result.sourceChannels = decoder.channels;
    result.sourceFrames = decoder.frames;
    if (decoder.channels > 2 && !options.forceMono) {
        result.kept = std::to_string(decoder.channels) + " channels: only mono and stereo clips are cooked (Force To Mono folds more)";
        return result;
    }
    const unsigned int channels = options.forceMono ? 1u : decoder.channels;

    // the rate: the setting's, never above the file's, and only one the clip's timing fits
    unsigned int rate = decoder.rate;
    if (options.settings.sampleRateSetting == SampleRateSetting::Override) {
        rate = std::min(options.settings.sampleRate, decoder.rate);
    } else if (options.settings.sampleRateSetting == SampleRateSetting::Optimize) {
        OptimizeMeter meter(decoder.rate, decoder.channels);
        CookDecoder pass;
        std::vector<float> block;
        pass.open(source, error);
        for (size_t got; (got = pass.next(block, COOK_BLOCK_FRAMES)) > 0;) {
            if (isCancelled()) {
                result.cancelled = true;
                return result;
            }
            meter.add(block.data(), got, got);
        }
        rate = meter.pick(options.music);
    }
    if (rate != decoder.rate && options.fitsRate && !options.fitsRate(rate, AudioResampler::outputFrames(decoder.frames, decoder.rate, rate))) {
        result.note = "kept " + std::to_string(decoder.rate) + " Hz: the trims or the loop region do not fit at " + std::to_string(rate) + " Hz";
        rate = decoder.rate;
    }

    CookEncoder encoder;
    if (!encoder.start(channels, rate, options.settings.quality, error)) {
        result.kept = error;
        return result;
    }
    AudioResampler resampler(decoder.rate, rate, channels);
    std::vector<float> block;
    std::vector<std::vector<float>> planar, converted;
    uint64_t written = 0;
    for (size_t got; (got = decoder.next(block, COOK_BLOCK_FRAMES)) > 0;) {
        if (isCancelled()) {
            result.cancelled = true;
            return result;
        }
        planar.assign(decoder.channels, std::vector<float>());
        for (unsigned int c = 0; c < decoder.channels; c++) planar[c].assign(block.begin() + (std::ptrdiff_t)(c * got), block.begin() + (std::ptrdiff_t)((c + 1) * got));
        if (options.forceMono) foldToMono(planar);
        std::vector<float> flat;
        for (const std::vector<float>& channel : planar) flat.insert(flat.end(), channel.begin(), channel.end());
        resampler.push(flat.data(), got, got);
        converted.assign(channels, std::vector<float>());
        resampler.pull(converted, false);
        encoder.write(converted, converted[0].size());
        written += converted[0].size();
    }
    converted.assign(channels, std::vector<float>());
    resampler.pull(converted, true);
    encoder.write(converted, converted[0].size());
    written += converted[0].size();
    encoder.finish();
    cookEncodes++;

    result.rate = rate;
    result.channels = channels;
    result.frames = written;
    if (options.baselineBytes > 0 && encoder.out.size() >= options.baselineBytes) {
        result.kept = "not smaller (" + std::to_string(encoder.out.size()) + " bytes against " + std::to_string(options.baselineBytes) + ")";
        result.rate = decoder.rate;
        result.channels = decoder.channels;
        result.frames = decoder.frames;
        return result;
    }
    result.cooked = true;
    result.bytes = std::move(encoder.out);
    return result;
}

// ---- a batch, through the cache

uint64_t AudioCookBatch::encodeCount() {
    return cookEncodes.load();
}

std::string AudioCookBatch::key(const std::string& sourceSha256, const AudioCookItem& item) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << "jasperengine-audio-cook\n"
         << "version " << kAudioCookVersion << "\n"
         << "encoder " << AudioCook::encoderVersion() << "\n"
         << "source " << sourceSha256 << "\n"
         << "settings " << item.options.settings.canonical() << "\n"
         << "mono " << (item.options.forceMono ? 1 : 0) << "\n"
         << "music " << (item.options.music ? 1 : 0) << "\n"
         << "baseline " << item.options.baselineBytes << "\n"
         << "timing " << item.timingKey << "\n";
    return htmlui::compat::sha256Hex(text.str());
}

void AudioCookBatch::run(ModelCookCache& cache, std::vector<AudioCookItem>& items, int threads,
                         const std::function<void(int, int, const std::string&)>& progress, const std::function<bool()>& cancelled) {
    if (items.empty()) return;
    if (threads <= 0) threads = std::max(1, jobs::hasSystem() ? jobs::system().getWorkerCount() : (int)std::thread::hardware_concurrency());
    threads = std::min<int>(threads, (int)items.size());
    std::mutex batchMutex;
    size_t next = 0;
    int done = 0;
    auto isCancelled = [&]() { return cancelled && cancelled(); };
    auto worker = [&]() {
        while (true) {
            size_t index;
            {
                std::lock_guard<std::mutex> lock(batchMutex);
                if (next >= items.size()) return;
                index = next++;
            }
            AudioCookItem& item = items[index];
            if (isCancelled()) {
                item.result.cancelled = true;
            } else {
                std::string sha;
                const bool hashed = cache.isOpen() && cache.sourceHash(item.source, {}, sha);
                const std::string key = hashed ? AudioCookBatch::key(sha, item) : std::string();
                nlohmann::json record;
                if (hashed && cache.loadRecord(key, ".json", record) && cookRecordRead(record, key, item.result)) {
                    if (!item.result.cooked) {
                        item.cacheHit = true;
                    } else {
                        item.result.bytes = cookReadFile(cache.artifactPath(key, ".ogg"));
                        item.cacheHit = item.result.bytes.size() == record.value("bytes", (size_t)0) && !item.result.bytes.empty();
                    }
                }
                if (!item.cacheHit) {
                    item.result = AudioCook::cook(cookReadFile(item.source), item.options, cancelled);
                    if (hashed && !item.result.cancelled) {
                        io::AtomicWriteOptions options;
                        options.durability = io::Durability::Cache;
                        // the file first, the record last: a record means a complete artifact
                        io::WriteResult written;
                        if (item.result.cooked) written = io::writeFileAtomic(cache.artifactPath(key, ".ogg"), item.result.bytes, options);
                        if (written.ok()) cache.storeRecord(key, ".json", cookRecordJson(key, item.result), item.error);
                        else item.error = written.message;
                    }
                }
            }
            std::lock_guard<std::mutex> lock(batchMutex);
            done++;
            if (progress) progress(done, (int)items.size(), item.clip);
        }
    };
    std::vector<std::thread> pool;
    for (int t = 1; t < threads; t++) pool.emplace_back(worker);
    worker();
    for (std::thread& thread : pool) thread.join();
    cache.saveSources();
    cache.sweep();
}
