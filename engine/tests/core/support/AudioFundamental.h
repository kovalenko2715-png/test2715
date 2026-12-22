// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace jasperengine::test {

    // Find the first peak within 10 % of the best normalised autocorrelation of channel 0.
    inline double fundamentalHz(const std::vector<float>& interleaved, unsigned int channels, size_t first,
                                size_t frames, double rate) {
        const int minLag = (int)(rate / 1000.0);
        const int maxLag = (int)(rate / 50.0);
        std::vector<double> score((size_t)maxLag + 2, 0.0);
        double e0 = 0.0;
        for (size_t i = 0; i < frames; i++) {
            const double a = interleaved[(first + i) * channels];
            e0 += a * a;
        }
        double best = 0.0, previousPeak = 0.0;
        for (int lag = minLag - 1; lag <= maxLag + 1; lag++) {
            double dot = 0.0, e1 = 0.0;
            for (size_t i = 0; i < frames; i++) {
                const double a = interleaved[(first + i) * channels];
                const double b = interleaved[(first + i + (size_t)lag) * channels];
                dot += a * b;
                e1 += b * b;
            }
            score[(size_t)lag] = dot / std::sqrt(e0 * e1 + 1e-30);
            if (lag >= minLag && lag <= maxLag) best = std::max(best, score[(size_t)lag]);
            // Correlation is at most 1. Once a peak clears 0.9 and every earlier one is
            // already below the threshold, no later score can change the selected peak.
            if (lag > minLag && score[(size_t)lag] <= score[(size_t)lag - 1]) {
                const double peak = score[(size_t)lag - 1];
                if (peak > 0.900001 && previousPeak < 0.9 * peak) break;
                previousPeak = std::max(previousPeak, peak);
            }
        }
        int lag = minLag;
        while (lag < maxLag && score[(size_t)lag] < 0.9 * best) lag++;
        while (lag < maxLag && score[(size_t)lag + 1] > score[(size_t)lag]) lag++;
        const double left = score[(size_t)lag - 1], middle = score[(size_t)lag], right = score[(size_t)lag + 1];
        const double denominator = left - 2.0 * middle + right;
        const double offset = denominator != 0.0 ? 0.5 * (left - right) / denominator : 0.0;
        return rate / ((double)lag + offset);
    }

}
