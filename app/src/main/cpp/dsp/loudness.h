#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstddef>

// Two loudness measures from one input:
//
//  - LUFS (ITU-R BS.1770-4 K-weighting): a digital, full-scale-referenced
//    program-loudness unit. Used for the PHONE AUDIO source (analyzing a
//    digital stream, where LUFS is the correct unit).
//  - dB(A) SPL (A-weighting): the real-world sound-level-meter measure. Used
//    for the MIC source. The analyzer produces an A-weighted level referenced
//    to full scale (a 1 kHz full-scale sine reads 0 dBFS(A)); the UI adds a
//    user calibration offset to turn it into absolute dB(A) SPL, because a
//    phone mic is not a calibrated measurement mic (see decision #20).
//
// K-weighting biquads are the BS.1770 48 kHz reference constants. The
// A-weighting biquads are derived by bilinear transform in configure().
// Integrated (gated) loudness and true peak are deferred to milestone M6.
class LoudnessAnalyzer {
public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kBlockSamples = kSampleRate / 10;  // 100 ms
    static constexpr int kNumBlocks = 30;                   // 3 s of history
    static constexpr float kSilenceLufs = -100.0f;
    static constexpr float kSilenceDba = -120.0f;

    void configure(int sampleRate) {
        for (auto& s : state_) s = {};
        for (auto& b : blocks_) b = 0.0f;
        for (auto& b : aBlocks_) b = 0.0f;
        blockWrite_ = 0;
        blockFill_ = 0;
        sumSq_ = 0.0;
        aSumSq_ = 0.0;
        blockCount_ = 0;
        peakHold_[0] = peakHold_[1] = 0.0f;
        peakAge_[0] = peakAge_[1] = 0;
        buildAWeighting(sampleRate > 0 ? sampleRate : kSampleRate);
    }

    void process(const float* stereo, size_t frames) {
        float chunkPeak[2] = {0.0f, 0.0f};
        for (size_t i = 0; i < frames; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                const float x = stereo[i * 2 + ch];
                chunkPeak[ch] = std::max(chunkPeak[ch], std::fabs(x));
                const float k = kWeight(x, state_[ch]);
                sumSq_ += static_cast<double>(k) * k;
                const float a = aWeight(x, ch);
                aSumSq_ += static_cast<double>(a) * a;
            }
            if (++blockCount_ >= kBlockSamples) {
                // Mean square summed over both channels (BS.1770 G = 1.0 for L/R).
                blocks_[blockWrite_] = static_cast<float>(sumSq_ / kBlockSamples);
                // A-weighted MS averaged over both channels (SPL meters are
                // single-channel; mono mic duplicates to L=R so avg == mono).
                aBlocks_[blockWrite_] = static_cast<float>(aSumSq_ / (kBlockSamples * 2));
                blockWrite_ = (blockWrite_ + 1) % kNumBlocks;
                blockFill_ = std::min(blockFill_ + 1, kNumBlocks);
                sumSq_ = 0.0;
                aSumSq_ = 0.0;
                blockCount_ = 0;
                momentary_.store(lufsOverBlocks(4), std::memory_order_relaxed);
                shortTerm_.store(lufsOverBlocks(kNumBlocks), std::memory_order_relaxed);
                momentaryDba_.store(dbaOverBlocks(4), std::memory_order_relaxed);
                shortTermDba_.store(dbaOverBlocks(kNumBlocks), std::memory_order_relaxed);
            }
        }
        updatePeaks(chunkPeak);
    }

    float momentaryLufs() const { return momentary_.load(std::memory_order_relaxed); }
    float shortTermLufs() const { return shortTerm_.load(std::memory_order_relaxed); }
    float peakDb(int ch) const { return peakDb_[ch].load(std::memory_order_relaxed); }
    // A-weighted level referenced to full scale (1 kHz FS sine == 0 dBFS(A)).
    // Add the UI calibration offset to get absolute dB(A) SPL.
    float momentaryDbaFs() const { return momentaryDba_.load(std::memory_order_relaxed); }
    float shortTermDbaFs() const { return shortTermDba_.load(std::memory_order_relaxed); }

private:
    struct BiquadState {
        float z1a = 0, z2a = 0, z1b = 0, z2b = 0;
    };

    // Direct Form II transposed biquad: shared coefficients, per-instance state.
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    };

    // BS.1770-4 pre-filter (high shelf) then RLB high-pass, 48 kHz constants.
    static float kWeight(float x, BiquadState& s) {
        // Stage 1: shelf
        float y = 1.53512485958697f * x + s.z1a;
        s.z1a = -2.69169618940638f * x + 1.69065929318241f * y + s.z2a;
        s.z2a = 1.19839281085285f * x - 0.73248077421585f * y;
        // Stage 2: high-pass
        float out = y + s.z1b;
        s.z1b = -2.0f * y + 1.99004745483398f * out + s.z2b;
        s.z2b = y - 0.99007225036621f * out;
        return out;
    }

    float lufsOverBlocks(int n) const {
        n = std::min(n, blockFill_);
        if (n == 0) return kSilenceLufs;
        double sum = 0.0;
        for (int i = 0; i < n; ++i) {
            sum += blocks_[(blockWrite_ - 1 - i + kNumBlocks) % kNumBlocks];
        }
        const double mean = sum / n;
        if (mean < 1e-10) return kSilenceLufs;
        return static_cast<float>(-0.691 + 10.0 * std::log10(mean));
    }

    float dbaOverBlocks(int n) const {
        n = std::min(n, blockFill_);
        if (n == 0) return kSilenceDba;
        double sum = 0.0;
        for (int i = 0; i < n; ++i) {
            sum += aBlocks_[(blockWrite_ - 1 - i + kNumBlocks) % kNumBlocks];
        }
        const double mean = sum / n;
        if (mean < 1e-14) return kSilenceDba;
        // +3.0103 references a 1 kHz full-scale sine (mean square 0.5) to 0 dBFS(A).
        return static_cast<float>(10.0 * std::log10(mean) + 3.0102999566);
    }

    // Run one sample of channel ch through the 3-section A-weighting cascade.
    float aWeight(float x, int ch) {
        float y = x;
        for (int s = 0; s < 3; ++s) {
            AState& st = aState_[ch][s];
            const Biquad& q = aCoef_[s];
            const float out = q.b0 * y + st.z1;
            st.z1 = q.b1 * y - q.a1 * out + st.z2;
            st.z2 = q.b2 * y - q.a2 * out;
            y = out;
        }
        return y;
    }

    // Build the IEC 61672 A-weighting cascade by bilinear-transforming the
    // standard analog poles/zeros, then normalize to 0 dB at 1 kHz.
    void buildAWeighting(int fs) {
        for (auto& ch : aState_)
            for (auto& s : ch) s = {};

        const double f1 = 20.598997, f2 = 107.65265, f3 = 737.86223, f4 = 12194.217;
        const double w1 = 2 * M_PI * f1, w2 = 2 * M_PI * f2, w3 = 2 * M_PI * f3,
                     w4 = 2 * M_PI * f4;
        // Section 0: s^2 / (s+w1)^2 ; Section 1: s^2 / (s+w2)(s+w3) ;
        // Section 2: 1 / (s+w4)^2.
        aCoef_[0] = bilinear(1, 0, 0, 1, 2 * w1, w1 * w1, fs);
        aCoef_[1] = bilinear(1, 0, 0, 1, w2 + w3, w2 * w3, fs);
        aCoef_[2] = bilinear(0, 0, 1, 1, 2 * w4, w4 * w4, fs);

        // Normalize: fold 1/|H(1kHz)| into the first section's numerator.
        const double g = cascadeMag(2 * M_PI * 1000.0 / fs);
        aCoef_[0].b0 /= static_cast<float>(g);
        aCoef_[0].b1 /= static_cast<float>(g);
        aCoef_[0].b2 /= static_cast<float>(g);
    }

    // Bilinear transform of an analog biquad (coeffs highest power first).
    static Biquad bilinear(double b2a, double b1a, double b0a,
                           double a2a, double a1a, double a0a, double fs) {
        const double K = 2.0 * fs, K2 = K * K;
        const double b0 = b2a * K2 + b1a * K + b0a;
        const double b1 = 2.0 * (b0a - b2a * K2);
        const double b2 = b2a * K2 - b1a * K + b0a;
        const double a0 = a2a * K2 + a1a * K + a0a;
        const double a1 = 2.0 * (a0a - a2a * K2);
        const double a2 = a2a * K2 - a1a * K + a0a;
        return Biquad{static_cast<float>(b0 / a0), static_cast<float>(b1 / a0),
                      static_cast<float>(b2 / a0), static_cast<float>(a1 / a0),
                      static_cast<float>(a2 / a0)};
    }

    // Magnitude of the 3-section cascade at digital frequency w (rad/sample).
    double cascadeMag(double w) const {
        const std::complex<double> z1 = std::exp(std::complex<double>(0, -w));
        const std::complex<double> z2 = z1 * z1;
        double mag = 1.0;
        for (const Biquad& q : aCoef_) {
            const std::complex<double> num =
                double(q.b0) + double(q.b1) * z1 + double(q.b2) * z2;
            const std::complex<double> den =
                1.0 + double(q.a1) * z1 + double(q.a2) * z2;
            mag *= std::abs(num / den);
        }
        return mag;
    }

    void updatePeaks(const float chunkPeak[2]) {
        for (int ch = 0; ch < 2; ++ch) {
            if (chunkPeak[ch] >= peakHold_[ch]) {
                peakHold_[ch] = chunkPeak[ch];
                peakAge_[ch] = 0;
            } else if (++peakAge_[ch] > 60) {   // ~1 s hold at 60 fps
                peakHold_[ch] *= 0.955f;        // then ~24 dB/s decay
            }
            peakDb_[ch].store(20.0f * std::log10(peakHold_[ch] + 1e-9f),
                              std::memory_order_relaxed);
        }
    }

    struct AState {
        float z1 = 0, z2 = 0;
    };

    BiquadState state_[2];
    Biquad aCoef_[3];          // shared A-weighting coefficients
    AState aState_[2][3];      // per-channel, per-section filter state
    float blocks_[kNumBlocks] = {};
    float aBlocks_[kNumBlocks] = {};
    int blockWrite_ = 0;
    int blockFill_ = 0;
    double sumSq_ = 0.0;
    double aSumSq_ = 0.0;
    int blockCount_ = 0;
    float peakHold_[2];
    int peakAge_[2];
    // Outputs are atomics: written on the GL thread, polled from the UI thread.
    std::atomic<float> momentary_{kSilenceLufs};
    std::atomic<float> shortTerm_{kSilenceLufs};
    std::atomic<float> momentaryDba_{kSilenceDba};
    std::atomic<float> shortTermDba_{kSilenceDba};
    std::atomic<float> peakDb_[2] = {{-100.0f}, {-100.0f}};
};
