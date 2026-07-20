#pragma once

#include <atomic>

#include "../ring_buffer.h"
#include "loudness.h"
#include "scope.h"
#include "spectrum.h"
#include "stereo.h"
#include "waveform.h"

// Owns all analyzers and feeds them from the audio ring buffer. Runs on the
// GL thread once per render frame (prototype simplification, decision #15 —
// analysis cadence is vsync, which is exactly the display update rate anyway).
class Processor {
public:
    void configure(int sampleRate) {
        waveform.configure(sampleRate);
        spectrum.configure(sampleRate);
        scope.configure(sampleRate);
        stereo.configure(sampleRate);
        loudness.configure(sampleRate);
        configured_ = true;
    }

    bool configured() const { return configured_; }

    // Undoes the system output-balance attenuation on captured phone audio
    // (Settings master_balance) so the stereo display reflects the source
    // material, not the user's hardware compensation. 1.0/1.0 = no-op.
    void setBalanceComp(float gainL, float gainR) {
        gainL_.store(gainL, std::memory_order_relaxed);
        gainR_.store(gainR, std::memory_order_relaxed);
    }

    void drainAndProcess(SpscRingBuffer& ring) {
        if (!configured_) return;
        const float gl = gainL_.load(std::memory_order_relaxed);
        const float gr = gainR_.load(std::memory_order_relaxed);
        for (;;) {
            const size_t n = ring.read(chunk_, kChunkFloats);
            if (n == 0) break;
            const size_t frames = n / 2;
            if (gl != 1.0f || gr != 1.0f) {
                for (size_t i = 0; i < frames; ++i) {
                    chunk_[i * 2] *= gl;
                    chunk_[i * 2 + 1] *= gr;
                }
            }
            waveform.process(chunk_, frames);
            spectrum.process(chunk_, frames);
            scope.process(chunk_, frames);
            stereo.process(chunk_, frames);
            loudness.process(chunk_, frames);
        }
        spectrum.computeFrame();
        scope.computeFrame();
        stereo.computeFrame();
    }

    WaveformAnalyzer waveform;
    SpectrumAnalyzer spectrum;
    ScopeAnalyzer scope;
    StereoAnalyzer stereo;
    LoudnessAnalyzer loudness;

private:
    static constexpr size_t kChunkFloats = 8192;  // 4096 stereo frames per read
    float chunk_[kChunkFloats];
    std::atomic<float> gainL_{1.0f};
    std::atomic<float> gainR_{1.0f};
    bool configured_ = false;
};
