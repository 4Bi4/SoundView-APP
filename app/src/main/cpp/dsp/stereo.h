#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

#include "bandsplit.h"

// Stereo field analysis: goniometer point cloud (mid/side Lissajous) and
// L/R correlation over a sliding ~340 ms window. Also keeps per-band
// (bass/mid/high) pair rings for the multiband goniometer mode — the split
// runs unconditionally; 8 biquads at audio rate is noise next to the FFTs.
class StereoAnalyzer {
public:
    static constexpr int kPairs = 16384;       // ~340 ms @ 48 kHz, power of two
    static constexpr int kGonioPoints = 1600;  // most recent pairs drawn
    static constexpr int kNumBands = 3;        // bass / mid / high

    void configure(int sampleRate) {
        pairs_.assign(kPairs * 2, 0.0f);
        for (int b = 0; b < kNumBands; ++b) bandPairs_[b].assign(kPairs * 2, 0.0f);
        splitL_.configure(static_cast<float>(sampleRate));
        splitR_.configure(static_cast<float>(sampleRate));
        write_ = 0;
        corrDisplay_ = 0.0f;
    }

    void process(const float* stereo, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            const float l = stereo[i * 2];
            const float r = stereo[i * 2 + 1];
            pairs_[write_ * 2] = l;
            pairs_[write_ * 2 + 1] = r;
            float lb[kNumBands], rb[kNumBands];
            splitL_.process(l, lb[0], lb[1], lb[2]);
            splitR_.process(r, rb[0], rb[1], rb[2]);
            for (int b = 0; b < kNumBands; ++b) {
                bandPairs_[b][write_ * 2] = lb[b];
                bandPairs_[b][write_ * 2 + 1] = rb[b];
            }
            write_ = (write_ + 1) & (kPairs - 1);
        }
    }

    void computeFrame() {
        double sumLR = 0.0, sumLL = 0.0, sumRR = 0.0;
        for (int i = 0; i < kPairs; ++i) {
            const float l = pairs_[i * 2];
            const float r = pairs_[i * 2 + 1];
            sumLR += l * r;
            sumLL += l * l;
            sumRR += r * r;
        }
        const double denom = std::sqrt(sumLL * sumRR);
        const float target = denom > 1e-9 ? static_cast<float>(sumLR / denom) : 0.0f;
        corrDisplay_ += (target - corrDisplay_) * 0.15f;  // slew limiting
        correlation_.store(corrDisplay_, std::memory_order_relaxed);
    }

    // Interleaved (L,R) pairs, ring-ordered; renderer reads the newest
    // kGonioPoints ending at writeIndex().
    const float* pairs() const { return pairs_.data(); }
    // Same ring layout/index, but band-filtered (0 = bass, 1 = mid, 2 = high).
    const float* bandPairs(int band) const { return bandPairs_[band].data(); }
    int writeIndex() const { return write_; }
    float correlation() const { return correlation_.load(std::memory_order_relaxed); }

private:
    std::vector<float> pairs_;
    std::vector<float> bandPairs_[kNumBands];
    BandSplitter splitL_, splitR_;
    int write_ = 0;
    float corrDisplay_ = 0.0f;
    std::atomic<float> correlation_{0.0f};  // also read from the JNI stats poll
};
