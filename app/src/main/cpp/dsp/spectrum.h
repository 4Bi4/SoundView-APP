#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "fft.h"

// Multi-resolution spectrum analyzer (decision #12): four parallel FFTs over
// the same mono stream (16384 → 512 points) so the log-frequency axis gets
// real bass resolution and fresh treble data at the same time, with per-column
// ballistics equalization so the four bands still display as one uniform field.
class SpectrumAnalyzer {
public:
    static constexpr int kNumBands = 4;
    static constexpr int kNumColumns = 480;
    // Log axis bounds. 10 Hz stands in for "0" (0 Hz is unreachable on a log
    // axis); 24 kHz is Nyquist at the fixed 48 kHz engine rate.
    static constexpr float kMinFreq = 10.0f;
    static constexpr float kMaxFreq = 24000.0f;
    static constexpr float kFloorDb = -90.0f;
    static constexpr float kTiltDbPerOct = 4.5f;  // pink noise reads ~flat
    static constexpr float kMinDecay = 10.0f;     // dB/s
    static constexpr float kMaxDecay = 240.0f;
    static constexpr float kDefaultDecay = 35.0f;

    void configure(int sampleRate) {
        sampleRate_ = sampleRate;
        history_.assign(kHistorySize, 0.0f);
        histWrite_ = 0;

        // Four parallel FFTs (decision #12), largest for the sub-bass. Bin
        // spacing at 48 kHz: 16384→2.93 Hz, 8192→5.86, 2048→23.4, 512→93.75.
        // The 16384 window is ~0.34 s — long, but low frequencies inherently
        // need many cycles to resolve, and only the low columns read it. (Was
        // 32768; halved so the ballistics equalization below can give the
        // whole spectrum a uniform ~0.17 s response instead of 0.34 s.)
        static constexpr int kSizes[kNumBands] = {16384, 8192, 2048, 512};
        for (int f = 0; f < kNumBands; ++f) {
            ffts_[f] = std::make_unique<RealFft>(kSizes[f]);
            windows_[f].resize(kSizes[f]);
            double sum = 0.0;
            for (int i = 0; i < kSizes[f]; ++i) {
                const float w = 0.5f - 0.5f * std::cos(2.0f * float(M_PI) * i / (kSizes[f] - 1));
                windows_[f][i] = w;
                sum += w;
            }
            windowSum_[f] = static_cast<float>(sum);
            binDb_[f].assign(kSizes[f] / 2 + 1, kFloorDb);
        }

        // Precompute the display-column → (fft, bin range) mapping. Around each
        // crossover the two neighboring bands are crossfaded over ±¾ octave
        // (smoothstep in log frequency — a 1.5-octave transition). Wide on
        // purpose: the bands are calibrated for sines, but for noise-like
        // program material coarser bins each collect more energy, so adjacent
        // bands read slightly different levels/textures; a narrow blend shows
        // that as a step at the crossover, a wide one dissolves it into the
        // curve. The crossovers sit 2 octaves apart so the regions don't touch.
        columns_.resize(kNumColumns);
        // Crossovers picked so each band's bins stay finer than the display
        // columns over its range (no undersampling on the log axis).
        static constexpr float kXover[kNumBands - 1] = {160.0f, 640.0f, 3500.0f};
        const float kBlendHalf = std::pow(2.0f, 0.75f);  // ±¾ octave transition
        for (int c = 0; c < kNumColumns; ++c) {
            const float t0 = static_cast<float>(c) / kNumColumns;
            const float t1 = static_cast<float>(c + 1) / kNumColumns;
            const float f0 = kMinFreq * std::pow(kMaxFreq / kMinFreq, t0);
            const float f1 = kMinFreq * std::pow(kMaxFreq / kMinFreq, t1);
            const float fc = std::sqrt(f0 * f1);
            ColumnMap& m = columns_[c];
            int band = 0;
            for (int i = 0; i < kNumBands - 1; ++i) {
                if (fc > kXover[i] * kBlendHalf) band = i + 1;
            }
            m.a = makeRange(band, f0, f1, fc);
            m.b = m.a;
            m.blend = 0.0f;
            if (band < kNumBands - 1) {
                const float lo = kXover[band] / kBlendHalf;
                const float hi = kXover[band] * kBlendHalf;
                if (fc >= lo && fc <= hi) {
                    m.b = makeRange(band + 1, f0, f1, fc);
                    const float t = (std::log(fc) - std::log(lo)) /
                                    (std::log(hi) - std::log(lo));
                    m.blend = t * t * (3.0f - 2.0f * t);  // smoothstep
                }
            }
            m.centerFreq = fc;
        }

        // Ballistics equalization: the four windows integrate over very
        // different times (0.34 s … 10.7 ms), so raw column targets rise and
        // flicker at four visibly different speeds — the display reads as
        // four regions instead of one field. Give every column the same
        // effective rise as the slowest band by adding the *missing*
        // smoothing to the faster ones: an attack time constant sized to
        // (slowestWindow - ownWindow)/2, blended across crossovers. Release
        // is the constant dB/s fall alone (a matching post-peak hold was
        // tried and rejected — the visible hang before falling looked wrong).
        float winSec[kNumBands];
        for (int f = 0; f < kNumBands; ++f) {
            winSec[f] = static_cast<float>(ffts_[f]->size()) / sampleRate_;
        }
        attack_.resize(kNumColumns);
        for (int c = 0; c < kNumColumns; ++c) {
            const ColumnMap& m = columns_[c];
            const float tw = winSec[m.a.fft] * (1.0f - m.blend) +
                             winSec[m.b.fft] * m.blend;
            const float deficit = (winSec[0] - tw) * 0.5f;  // seconds
            attack_[c] = deficit < 1e-3f
                             ? 1.0f
                             : 1.0f - std::exp(-1.0f / (60.0f * deficit));
        }

        targets_.assign(kNumColumns, 0.0f);
        smoothed_.assign(kNumColumns, 0.0f);
        peaks_.assign(kNumColumns, 0.0f);
    }

    void process(const float* stereo, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            history_[histWrite_] = 0.5f * (stereo[i * 2] + stereo[i * 2 + 1]);
            histWrite_ = (histWrite_ + 1) & (kHistorySize - 1);
        }
    }

    // Runs once per render frame on the GL thread.
    void computeFrame() {
        for (int f = 0; f < kNumBands; ++f) {
            RealFft& fft = *ffts_[f];
            const int n = fft.size();
            // Unwrap the latest n samples from the history ring, windowed.
            int idx = (histWrite_ - n) & (kHistorySize - 1);
            float* in = fft.input();
            for (int i = 0; i < n; ++i) {
                in[i] = history_[idx] * windows_[f][i];
                idx = (idx + 1) & (kHistorySize - 1);
            }
            fft.forward();
            // Amplitude of a full-scale sine == 1.0 → 0 dBFS.
            const float scale = 2.0f / windowSum_[f];
            for (int k = 0; k <= n / 2; ++k) {
                const float amp = fft.mag(k) * scale;
                binDb_[f][k] = 20.0f * std::log10(amp + 1e-12f);
            }
        }

        for (int c = 0; c < kNumColumns; ++c) {
            const ColumnMap& m = columns_[c];
            float db = rangeDb(m.a);
            if (m.blend > 0.0f) db += (rangeDb(m.b) - db) * m.blend;
            db += kTiltDbPerOct * std::log2(m.centerFreq / 1000.0f);
            targets_[c] = std::clamp((db - kFloorDb) / -kFloorDb, 0.0f, 1.0f);
        }

        // Constant-rate release: a fixed dB/s fall (user-set) instead of an
        // exponential coefficient. Because the rate is uniform and slower than
        // any band's inherent window hold, all frequencies visibly decay at
        // the same speed — the four FFT window lengths (0.68 s lows … 10.7 ms
        // highs) otherwise make the lows linger and the highs snap back, with
        // visible seams at the band crossovers. Normalized units: full scale
        // is -kFloorDb dB; assume ~60 fps (same as the peak-hold below).
        const float fall = decayDbPerSec_.load(std::memory_order_relaxed) /
                           (-kFloorDb) / 60.0f;
        for (int c = 0; c < kNumColumns; ++c) {
            // Very light spatial pass to take the edge off the multi-bin
            // maxima up top. Kept gentle (0.1/0.8/0.1) on purpose: a stronger
            // kernel visibly shaves narrow tone peaks (up to several dB),
            // and the Catmull-Rom interpolation + temporal smoothing already
            // provide the spatial/temporal continuity elsewhere.
            const float left = targets_[std::max(c - 1, 0)];
            const float right = targets_[std::min(c + 1, kNumColumns - 1)];
            const float target = 0.1f * (left + right) + 0.8f * targets_[c];

            float& v = smoothed_[c];
            if (target > v) {
                v += (target - v) * attack_[c];
            } else {
                v = std::max(target, v - fall);
            }

            float& p = peaks_[c];
            p = std::max(p - 0.0022f, v);  // ~12 dB/s peak-hold fall at 60 fps
        }
    }

    // Display release rate in dB/s; UI thread → GL thread.
    void setDecay(float dbPerSec) {
        decayDbPerSec_.store(std::clamp(dbPerSec, kMinDecay, kMaxDecay),
                             std::memory_order_relaxed);
    }

    // Column heights in [0,1], left = 20 Hz, right = 20 kHz.
    const float* columnHeights() const { return smoothed_.data(); }
    const float* peakHeights() const { return peaks_.data(); }

private:
    static constexpr int kHistorySize = 65536;  // power of two, >= largest FFT (32768)

    // One band's bin coverage for a display column.
    struct BinRange {
        int fft;
        int bin0, bin1;
        float fracBin;
        bool interp;  // narrow column: interpolate instead of max-over-bins
    };
    // Up to two contributing bands, crossfaded by `blend` (weight of b).
    struct ColumnMap {
        BinRange a, b;
        float blend;
        float centerFreq;
    };

    BinRange makeRange(int band, float f0, float f1, float fc) const {
        BinRange r;
        r.fft = band;
        const int n = ffts_[band]->size();
        const float binHz = static_cast<float>(sampleRate_) / n;
        r.fracBin = fc / binHz;
        r.bin0 = std::max(1, static_cast<int>(std::floor(f0 / binHz)));
        r.bin1 = std::min(n / 2, static_cast<int>(std::ceil(f1 / binHz)));
        // Decide the estimator from the column's actual width, which grows
        // smoothly with frequency — NOT from bin0/bin1, whose floor/ceil
        // alignment flips between 1 and 2 bins from column to column and
        // made neighboring columns alternate estimators (ragged sawtooth on
        // steep bass slopes).
        r.interp = (f1 - f0) <= 2.0f * binHz;
        return r;
    }

    float rangeDb(const BinRange& r) const {
        const std::vector<float>& bins = binDb_[r.fft];
        if (!r.interp) {
            // Column genuinely spans multiple bins: take the loudest.
            // Start well below any real level: flooring here (before the
            // tilt applied by the caller) would let the tilt lift silent
            // columns back above the display floor and paint a phantom
            // high-frequency ramp.
            float db = -400.0f;
            for (int b = r.bin0; b < r.bin1; ++b) db = std::max(db, bins[b]);
            return db;
        }
        // Narrow column (≲ 2 bins wide): monotone cubic (Fritsch–Carlson
        // slopes) through the four surrounding bins. Reading whole bins here
        // draws flat stairs where many columns share a bin (the whole
        // sub-bass). Plain Catmull-Rom rounded them but overshoots on the
        // very steep dB slopes at a bass peak's flanks (tens of dB over a
        // few bins), painting phantom ripples around 20-40 Hz; the monotone
        // variant stays smooth and rounded at peaks without inventing bumps.
        const int sz = static_cast<int>(bins.size());
        const int b = std::clamp(static_cast<int>(r.fracBin), 1, sz - 3);
        const float t = std::clamp(r.fracBin - static_cast<float>(b), 0.0f, 1.0f);
        const float d1 = bins[b] - bins[b - 1];
        const float d2 = bins[b + 1] - bins[b];
        const float d3 = bins[b + 2] - bins[b + 1];
        const auto slope = [](float a, float bb) {
            return a * bb > 0.0f ? 2.0f * a * bb / (a + bb) : 0.0f;
        };
        const float m1 = slope(d1, d2);
        const float m2 = slope(d2, d3);
        const float p1 = bins[b];
        return p1 + m1 * t + (3.0f * d2 - 2.0f * m1 - m2) * t * t +
               (m1 + m2 - 2.0f * d2) * t * t * t;
    }

    int sampleRate_ = 48000;
    std::vector<float> history_;
    int histWrite_ = 0;
    std::unique_ptr<RealFft> ffts_[kNumBands];
    std::vector<float> windows_[kNumBands];
    float windowSum_[kNumBands] = {};
    std::vector<float> binDb_[kNumBands];
    std::vector<ColumnMap> columns_;
    std::vector<float> targets_;
    std::vector<float> smoothed_;
    std::vector<float> peaks_;
    std::vector<float> attack_;
    std::atomic<float> decayDbPerSec_{kDefaultDecay};
};
