#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

#include "bandsplit.h"

// Scrolling waveform history via min/max peak decimation: each display column
// stores the min and max mono sample over its time slice, which preserves
// peaks at any zoom level without aliasing. Each column also stores the RMS
// amplitude of the bass/mid/high split for the RGB coloring mode, and the
// scroll speed (samples per column) is user-adjustable.
class WaveformAnalyzer {
public:
    static constexpr int kColumnsPerSecond = 500;  // at speed ×1
    static constexpr int kHistoryColumns = 2048;   // ~4 s at speed ×1
    static constexpr float kMinSpeed = 0.25f;
    static constexpr float kMaxSpeed = 4.0f;

    void configure(int sampleRate) {
        sampleRate_ = sampleRate;
        split_.configure(static_cast<float>(sampleRate));
        columns_.assign(kHistoryColumns * 2, 0.0f);  // interleaved (min, max)
        bandCols_.assign(kHistoryColumns * 3, 0.0f);  // (bass, mid, high) RMS
        writeIdx_ = 0;
        resetAccum();
    }

    // Scroll speed multiplier; >1 scrolls faster (each column spans less time).
    // Called from the UI thread; process() runs on the GL thread.
    void setSpeed(float mult) {
        speed_.store(std::clamp(mult, kMinSpeed, kMaxSpeed),
                     std::memory_order_relaxed);
    }

    void process(const float* stereo, size_t frames) {
        const int samplesPerColumn = std::max(
            8, static_cast<int>(sampleRate_ /
                                (kColumnsPerSecond *
                                 speed_.load(std::memory_order_relaxed))));
        for (size_t i = 0; i < frames; ++i) {
            const float mono = 0.5f * (stereo[i * 2] + stereo[i * 2 + 1]);
            curMin_ = std::min(curMin_, mono);
            curMax_ = std::max(curMax_, mono);
            float bass, mid, high;
            split_.process(mono, bass, mid, high);
            sumB_ += bass * bass;
            sumM_ += mid * mid;
            sumH_ += high * high;
            if (++accumCount_ >= samplesPerColumn) {
                columns_[writeIdx_ * 2] = curMin_;
                columns_[writeIdx_ * 2 + 1] = curMax_;
                const float inv = 1.0f / static_cast<float>(accumCount_);
                bandCols_[writeIdx_ * 3] = std::sqrt(static_cast<float>(sumB_ * inv));
                bandCols_[writeIdx_ * 3 + 1] = std::sqrt(static_cast<float>(sumM_ * inv));
                bandCols_[writeIdx_ * 3 + 2] = std::sqrt(static_cast<float>(sumH_ * inv));
                writeIdx_ = (writeIdx_ + 1) % kHistoryColumns;
                resetAccum();
            }
        }
    }

    // Interleaved (min, max) pairs, ring-ordered; writeIdx is the oldest column.
    const float* columns() const { return columns_.data(); }
    // Per-column (bass, mid, high) RMS amplitudes, same ring order.
    const float* bandColumns() const { return bandCols_.data(); }
    int writeIndex() const { return writeIdx_; }

private:
    void resetAccum() {
        curMin_ = 1.0f;
        curMax_ = -1.0f;
        sumB_ = sumM_ = sumH_ = 0.0;
        accumCount_ = 0;
    }

    std::vector<float> columns_;
    std::vector<float> bandCols_;
    BandSplitter split_;
    std::atomic<float> speed_{1.0f};
    int sampleRate_ = 48000;
    int writeIdx_ = 0;
    int accumCount_ = 0;
    float curMin_ = 1.0f;
    float curMax_ = -1.0f;
    double sumB_ = 0.0, sumM_ = 0.0, sumH_ = 0.0;
};
