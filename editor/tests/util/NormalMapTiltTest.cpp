// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// util/NormalMapTilt: the measured tilt of real normal maps, and its cache never making a
// lookup wait for a decode (the Inspector and Terrain window call request() every frame on
// the UI thread): not when the file changed while its old version is still being measured,
// nor while measure() (check, check_shader) decodes another file.

#include <gtest/gtest.h>

#include "support/JobsTestUtil.h"
#include "util/NormalMapTilt.h"

#include "stb_image_write.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace NormalMapTiltTest_cpp {

using namespace jasperengine;
using editor::NormalMapTilt;
using editor::NormalMapTiltResult;
namespace fs = std::filesystem;

namespace {

    // Keep the lookup and any background receipt inside the same guard. If
    // the new decode waits on the old one, open the gate before joining.
    template <typename Function>
    bool returnsWhileHeld(Function lookup, const std::function<void()>& release) {
        jobs::Event done;
        std::thread worker([&]() {
            lookup();
            done.set();
        });
        const bool returned = done.waitFor(2000.0);
        if (!returned) release();
        worker.join();
        return returned;
    }

    // A measure function for the cache tests: the file holds "<degrees>" or "slow <degrees>";
    // a slow one waits at the gate until it opens. Its state is shared with the function, so a
    // measure thread outliving the test still finds it.
    class SlowMeasure {
    public:
        SlowMeasure(): state(std::make_shared<State>()) {
            NormalMapTilt::clearCache();
            std::shared_ptr<State> shared = state;
            NormalMapTilt::setMeasureFunction([shared](const fs::path& file, float& degrees) { return shared->run(file, degrees); });
        }

        ~SlowMeasure() {
            finish();
            // On an early assertion failure the UI can still have a decode queued.
            testsupport::SingleBackgroundSlot{}.drain();
            NormalMapTilt::setMeasureFunction(nullptr);
            NormalMapTilt::clearCache();
        }

        void start(std::function<void()> work) {
            workers.emplace_back(std::move(work));
        }

        void finish() {
            open();
            for (auto& worker : workers)
                worker.join();
            workers.clear();
        }

        void open() { state->released.set(); }

        bool waitForSlow() { return state->held.waitFor(5000.0); }

        int calls() { return state->started.load(); }

    private:
        struct State {
            jobs::Event held, released;
            std::atomic<int> started{0};

            bool run(const fs::path& file, float& degrees) {
                std::ifstream in(file);
                std::string word;
                in >> word;
                const bool slow = word == "slow";
                if (slow) in >> word;
                in.close();
                started++;
                if (slow) {
                    held.set();
                    released.wait();
                }
                try {
                    degrees = std::stof(word);
                    return true;
                } catch (...) {
                    return false;
                }
            }
        };
        std::shared_ptr<State> state;
        std::vector<std::thread> workers;
    };

    class TempDir {
    public:
        TempDir() {
            std::random_device random;
            path = fs::temp_directory_path() / ("jasper-normalmaptilt-" + std::to_string(random()));
            fs::create_directories(path);
        }
        ~TempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
        fs::path path;
    };

    // writes the file, with a modification time apart from the one it had
    void writeFile(const fs::path& file, const std::string& content, int secondsLater = 0) {
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << content;
        }
        if (secondsLater) {
            fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(secondsLater));
        }
    }

    // measure() waits for the job request() started. Read the result through
    // request() again, as the Inspector does on its next frame.
    NormalMapTiltResult requestUntilReady(const fs::path& file) {
        const NormalMapTiltResult result = NormalMapTilt::request(file);
        if (result.ready) return result;
        NormalMapTilt::measure(file);
        return NormalMapTilt::request(file);
    }

    // a normal map whose every texel is the normal (x, y, z) (unit length), as 8-bit rgb
    void writeNormalMap(const fs::path& file, int width, int height, double x, double y, double z) {
        std::vector<unsigned char> pixels((size_t)width * height * 3);
        const double n[3] = {x, y, z};
        for (size_t i = 0; i < pixels.size(); i += 3)
            for (int c = 0; c < 3; c++)
                pixels[i + c] = (unsigned char)std::lround((n[c] * 0.5 + 0.5) * 255.0);
        ASSERT_NE(stbi_write_png(file.string().c_str(), width, height, 3, pixels.data(), width * 3), 0);
    }

}

// ---- the measure itself

TEST(NormalMapTilt, MeasuresRealImages) {
    TempDir dir;
    const fs::path flat = dir.path / "flat.png";
    const fs::path tilted = dir.path / "tilted.png";
    const fs::path large = dir.path / "large.png";
    const fs::path text = dir.path / "not_an_image.png";
    writeNormalMap(flat, 16, 16, 0.0, 0.0, 1.0);
    const double angle = 9.0 * 3.14159265358979323846 / 180.0;
    writeNormalMap(tilted, 32, 8, std::sin(angle), 0.0, std::cos(angle));
    // sampled on a grid of at most 512 x 512
    writeNormalMap(large, 1500, 700, 0.0, std::sin(angle * 2.0), std::cos(angle * 2.0));
    writeFile(text, "this is not a png");

    float degrees = -1.0f;
    ASSERT_TRUE(NormalMapTilt::measureFile(flat, degrees));
    EXPECT_NEAR(degrees, 0.0f, 0.5f);
    ASSERT_TRUE(NormalMapTilt::measureFile(tilted, degrees));
    EXPECT_NEAR(degrees, 9.0f, 0.5f);
    std::string error;
    EXPECT_FALSE(NormalMapTilt::measureFile(text, degrees, &error));
    EXPECT_NE(error.find("not an image"), std::string::npos) << error;
    EXPECT_FALSE(NormalMapTilt::measureFile(dir.path / "missing.png", degrees, &error));

    // through the cache, both ways in
    NormalMapTilt::clearCache();
    NormalMapTiltResult result = NormalMapTilt::measure(tilted);
    EXPECT_TRUE(result.ready && result.valid);
    EXPECT_NEAR(result.degrees, 9.0f, 0.5f);
    EXPECT_GE(result.degrees, NormalMapTilt::WARNING_DEGREES);
    result = requestUntilReady(large);
    EXPECT_TRUE(result.ready && result.valid);
    EXPECT_NEAR(result.degrees, 18.0f, 0.5f);
    result = requestUntilReady(flat);
    EXPECT_TRUE(result.ready && result.valid);
    EXPECT_LT(result.degrees, NormalMapTilt::WARNING_DEGREES);
    result = NormalMapTilt::measure(text);
    EXPECT_TRUE(result.ready);
    EXPECT_FALSE(result.valid);
    result = NormalMapTilt::request(dir.path / "missing.png");
    EXPECT_TRUE(result.ready);
    EXPECT_FALSE(result.valid);

    // a file replaced by another image is measured again (same path, new contents)
    writeNormalMap(tilted, 32, 9, 0.0, 0.0, 1.0);
    fs::last_write_time(tilted, fs::last_write_time(tilted) + std::chrono::seconds(3));
    result = NormalMapTilt::measure(tilted);
    EXPECT_TRUE(result.valid);
    EXPECT_NEAR(result.degrees, 0.0f, 0.5f);
    NormalMapTilt::clearCache();
}

// ---- the cache

TEST(NormalMapTiltCache, MeasuredOncePerVersion) {
    TempDir dir;
    SlowMeasure slow;
    const fs::path file = dir.path / "a_normal.png";
    writeFile(file, "7");
    EXPECT_NEAR(NormalMapTilt::measure(file).degrees, 7.0f, 1e-4f);
    EXPECT_NEAR(requestUntilReady(file).degrees, 7.0f, 1e-4f);
    EXPECT_NEAR(NormalMapTilt::measure(file).degrees, 7.0f, 1e-4f);
    EXPECT_EQ(slow.calls(), 1);

    // the same modification time but another size is another version
    const fs::file_time_type modified = fs::last_write_time(file);
    writeFile(file, "11.5");
    fs::last_write_time(file, modified);
    EXPECT_NEAR(NormalMapTilt::measure(file).degrees, 11.5f, 1e-4f);
    EXPECT_EQ(slow.calls(), 2);

    // an unreadable value: ready and not valid
    writeFile(file, "x", 2);
    const NormalMapTiltResult bad = requestUntilReady(file);
    EXPECT_TRUE(bad.ready);
    EXPECT_FALSE(bad.valid);
}

TEST(NormalMapTiltCache, ChangedFileDoesNotWaitForTheOldMeasure) {
    TempDir dir;
    SlowMeasure slow;
    const fs::path file = dir.path / "rock_normal.png";
    writeFile(file, "slow 20");

    // the old version is being measured (held at the gate), on a thread of its own: on the
    // Background lane it could hold the lane's only slot (a machine of few cores), and the new
    // version's measure would wait for it
    slow.start([file]() { NormalMapTilt::measure(file); });
    ASSERT_TRUE(slow.waitForSlow());
    ASSERT_TRUE(returnsWhileHeld([&]() { EXPECT_FALSE(NormalMapTilt::request(file).ready); }, [&]() { slow.open(); }));

    // the file changes: the next lookups return at once, and measure the new version
    writeFile(file, "4.25", 2);
    testsupport::SingleBackgroundSlot background;
    NormalMapTiltResult result;
    ASSERT_TRUE(returnsWhileHeld([&]() {
        NormalMapTilt::request(file);
        background.drain();
        result = NormalMapTilt::request(file);
    }, [&]() { slow.open(); })) << "the changed file waited for its old version";
    ASSERT_TRUE(result.ready && result.valid);
    EXPECT_NEAR(result.degrees, 4.25f, 1e-4f);

    // the old measure finishing later does not overwrite it
    slow.finish();
    EXPECT_NEAR(NormalMapTilt::request(file).degrees, 4.25f, 1e-4f);
    EXPECT_NEAR(NormalMapTilt::measure(file).degrees, 4.25f, 1e-4f);
}

TEST(NormalMapTiltCache, MeasureDoesNotHoldTheCacheWhileItDecodes) {
    TempDir dir;
    NormalMapTiltResult measured, second;
    SlowMeasure slow;
    const fs::path big = dir.path / "big_normal.png";
    const fs::path other = dir.path / "other_normal.png";
    writeFile(big, "slow 30");
    writeFile(other, "5");

    // check's measure() decoding one file on its own thread...
    slow.start([&]() { measured = NormalMapTilt::measure(big); });
    ASSERT_TRUE(slow.waitForSlow());

    // ...while the UI asks for others, and for the same one
    testsupport::SingleBackgroundSlot background;
    NormalMapTiltResult result;
    ASSERT_TRUE(returnsWhileHeld([&]() {
        NormalMapTilt::request(other);
        EXPECT_FALSE(NormalMapTilt::request(big).ready);
        background.drain();
        result = NormalMapTilt::request(other);
    }, [&]() { slow.open(); })) << "the other file waited for the ongoing decode";
    EXPECT_TRUE(result.ready && result.valid);
    EXPECT_NEAR(result.degrees, 5.0f, 1e-4f);

    // a second measure of the decoding file waits for that one's result, not another decode
    slow.start([&]() { second = NormalMapTilt::measure(big); });
    slow.finish();
    EXPECT_TRUE(measured.ready && measured.valid);
    EXPECT_NEAR(measured.degrees, 30.0f, 1e-4f);
    EXPECT_NEAR(second.degrees, 30.0f, 1e-4f);
    EXPECT_EQ(slow.calls(), 2);
}

TEST(NormalMapTiltCache, ConcurrentLookupsAgree) {
    TempDir dir;
    SlowMeasure slow;
    slow.open();
    std::vector<fs::path> files;
    for (int i = 0; i < 8; i++) {
        files.push_back(dir.path / ("n" + std::to_string(i) + ".png"));
        writeFile(files.back(), std::to_string(i * 2));
    }
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; t++) {
        threads.emplace_back([&, t]() {
            for (int round = 0; round < 20; round++) {
                for (size_t i = 0; i < files.size(); i++) {
                    const NormalMapTiltResult r = (t + round) % 2 ? NormalMapTilt::measure(files[i]) : requestUntilReady(files[i]);
                    if (!r.ready || !r.valid || std::fabs(r.degrees - (float)(i * 2)) > 1e-4f)
                        wrong++;
                }
            }
        });
    }
    for (std::thread& thread : threads)
        thread.join();
    EXPECT_EQ(wrong.load(), 0);
    // each file measured once
    EXPECT_EQ(slow.calls(), (int)files.size());
}

}  // namespace NormalMapTiltTest_cpp
