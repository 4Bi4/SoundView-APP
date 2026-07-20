#pragma once

#include <cmath>

// Small fixed-crossover three-way band splitter shared by the multiband
// goniometer and the RGB waveform: bass < 250 Hz, mids 250 Hz–4 kHz,
// highs > 4 kHz, with 2nd-order Butterworth edges (RBJ cookbook biquads).
// Visualization-grade: bands overlap slightly at the crossovers, which is
// fine (and even desirable) for color mixing.

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;

    void lowpass(float fc, float sampleRate) { setup(fc, sampleRate, false); }
    void highpass(float fc, float sampleRate) { setup(fc, sampleRate, true); }

    void setup(float fc, float sampleRate, bool hp) {
        const float w = 2.0f * float(M_PI) * fc / sampleRate;
        const float cw = std::cos(w);
        const float alpha = std::sin(w) / (2.0f * 0.70710678f);  // Q = 1/sqrt(2)
        const float a0 = 1.0f + alpha;
        if (hp) {
            b0 = (1.0f + cw) * 0.5f / a0;
            b1 = -(1.0f + cw) / a0;
        } else {
            b0 = (1.0f - cw) * 0.5f / a0;
            b1 = (1.0f - cw) / a0;
        }
        b2 = b0;
        a1 = -2.0f * cw / a0;
        a2 = (1.0f - alpha) / a0;
        z1 = z2 = 0.0f;
    }

    float process(float x) {  // transposed direct form II
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

class BandSplitter {
public:
    static constexpr float kLoXover = 250.0f;
    static constexpr float kHiXover = 4000.0f;

    void configure(float sampleRate) {
        lo_.lowpass(kLoXover, sampleRate);
        midLp_.lowpass(kHiXover, sampleRate);
        midHp_.highpass(kLoXover, sampleRate);
        hi_.highpass(kHiXover, sampleRate);
    }

    void process(float x, float& bass, float& mid, float& high) {
        bass = lo_.process(x);
        mid = midHp_.process(midLp_.process(x));
        high = hi_.process(x);
    }

private:
    Biquad lo_, midLp_, midHp_, hi_;
};
