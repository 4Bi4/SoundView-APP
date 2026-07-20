#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

// Triggered oscilloscope: shows the most recent window that starts at a
// rising zero-crossing (with hysteresis), so periodic signals draw a stable
// trace instead of scrolling. Free-runs when no trigger is found (noise,
// silence).
class ScopeAnalyzer {
public:
    static constexpr int kWindow = 1024;   // ~21 ms @ 48 kHz
    static constexpr int kSearch = 3072;   // trigger search span before the window
    static constexpr float kHysteresis = 0.01f;

    void configure(int /*sampleRate*/) {
        history_.assign(kHistorySize, 0.0f);
        histWrite_ = 0;
        display_.assign(kWindow, 0.0f);
        scratch_.assign(kSearch + kWindow, 0.0f);
    }

    void process(const float* stereo, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            history_[histWrite_] = 0.5f * (stereo[i * 2] + stereo[i * 2 + 1]);
            histWrite_ = (histWrite_ + 1) & (kHistorySize - 1);
        }
    }

    void computeFrame() {
        // Unwrap the last kSearch + kWindow samples.
        const int total = kSearch + kWindow;
        int idx = (histWrite_ - total) & (kHistorySize - 1);
        for (int i = 0; i < total; ++i) {
            scratch_[i] = history_[idx];
            idx = (idx + 1) & (kHistorySize - 1);
        }

        // Find the first rising zero-crossing after the signal dipped below
        // -hysteresis (avoids re-triggering on noise around zero).
        int trigger = -1;
        bool armed = false;
        for (int i = 0; i < kSearch; ++i) {
            if (scratch_[i] < -kHysteresis) armed = true;
            else if (armed && scratch_[i] >= 0.0f) {
                trigger = i;
                break;
            }
        }
        const int start = trigger >= 0 ? trigger : kSearch;  // free-run fallback
        std::copy(scratch_.begin() + start, scratch_.begin() + start + kWindow,
                  display_.begin());
    }

    const float* display() const { return display_.data(); }

private:
    static constexpr int kHistorySize = 8192;  // power of two, >= search + window

    std::vector<float> history_;
    int histWrite_ = 0;
    std::vector<float> display_;
    std::vector<float> scratch_;
};
