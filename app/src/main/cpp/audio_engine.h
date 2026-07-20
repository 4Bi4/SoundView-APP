#pragma once

#include <oboe/Oboe.h>
#include <atomic>
#include <memory>
#include <mutex>

#include "ring_buffer.h"

// Captures audio via Oboe and pushes interleaved stereo float frames into a
// lock-free ring buffer. The callback does nothing else: no allocation, no
// locks, no logging, no JNI.
//
// The stream is opened at a fixed 48 kHz (Oboe resamples if the device runs
// at another rate) so all downstream DSP can assume one sample rate.
class AudioEngine : public oboe::AudioStreamDataCallback,
                    public oboe::AudioStreamErrorCallback {
public:
    static constexpr int32_t kSampleRate = 48000;
    static constexpr size_t kRingFrames = 1 << 15;  // ~0.68 s of stereo @ 48 kHz

    bool start();
    void stop();
    // Phone-audio mode: samples arrive from the Java capture service via
    // JNI writes into `ring` instead of from an Oboe stream.
    void setExternalActive(bool active) {
        externalActive_.store(active, std::memory_order_release);
    }
    bool running() const {
        return running_.load(std::memory_order_acquire) ||
               externalActive_.load(std::memory_order_acquire);
    }
    int32_t xrunCount() const { return xruns_.load(std::memory_order_relaxed); }

    // Interleaved stereo (L,R) frames. Mono input is duplicated to both channels.
    SpscRingBuffer ring{kRingFrames * 2};

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream* stream,
                                          void* audioData,
                                          int32_t numFrames) override;
    void onErrorAfterClose(oboe::AudioStream* stream, oboe::Result error) override;

private:
    std::shared_ptr<oboe::AudioStream> stream_;
    std::mutex startStopLock_;  // guards start/stop only, never touched by the callback
    std::atomic<bool> running_{false};
    std::atomic<bool> externalActive_{false};
    std::atomic<int32_t> xruns_{0};
    float interleaveScratch_[8192];
};
