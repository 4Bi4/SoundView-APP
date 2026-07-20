#include "audio_engine.h"

#include <android/log.h>
#include <thread>

#define LOG_TAG "SoundViewAudio"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

bool AudioEngine::start() {
    std::lock_guard<std::mutex> guard(startStopLock_);
    if (stream_) {
        stream_->stop();
        stream_->close();
        stream_.reset();
    }

    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Input)
            ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
            ->setSharingMode(oboe::SharingMode::Exclusive)
            ->setFormat(oboe::AudioFormat::Float)
            ->setFormatConversionAllowed(true)
            ->setChannelCount(2)
            ->setChannelConversionAllowed(true)
            ->setSampleRate(kSampleRate)
            ->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
            ->setInputPreset(oboe::InputPreset::Unprocessed)
            ->setDataCallback(this)
            ->setErrorCallback(this);

    oboe::Result result = builder.openStream(stream_);
    if (result != oboe::Result::OK) {
        // Exclusive mode is often unavailable; retry shared.
        builder.setSharingMode(oboe::SharingMode::Shared);
        result = builder.openStream(stream_);
    }
    if (result != oboe::Result::OK) {
        LOGE("Failed to open input stream: %s", oboe::convertToText(result));
        return false;
    }

    result = stream_->requestStart();
    if (result != oboe::Result::OK) {
        LOGE("Failed to start input stream: %s", oboe::convertToText(result));
        stream_->close();
        stream_.reset();
        return false;
    }

    running_.store(true, std::memory_order_release);
    LOGI("Input stream started: %d Hz, %d ch, burst %d, %s/%s",
         stream_->getSampleRate(), stream_->getChannelCount(),
         stream_->getFramesPerBurst(),
         stream_->getSharingMode() == oboe::SharingMode::Exclusive ? "exclusive" : "shared",
         stream_->getPerformanceMode() == oboe::PerformanceMode::LowLatency ? "low-latency" : "other");
    return true;
}

void AudioEngine::stop() {
    std::lock_guard<std::mutex> guard(startStopLock_);
    running_.store(false, std::memory_order_release);
    if (stream_) {
        stream_->stop();
        stream_->close();
        stream_.reset();
    }
}

oboe::DataCallbackResult AudioEngine::onAudioReady(oboe::AudioStream* stream,
                                                   void* audioData,
                                                   int32_t numFrames) {
    const auto* in = static_cast<const float*>(audioData);
    const int32_t channels = stream->getChannelCount();

    if (channels == 2) {
        const size_t want = static_cast<size_t>(numFrames) * 2;
        if (ring.write(in, want) < want) {
            xruns_.fetch_add(1, std::memory_order_relaxed);
        }
    } else {
        // Mono (or anything else): duplicate channel 0 into L and R.
        int32_t done = 0;
        while (done < numFrames) {
            const int32_t chunk = std::min<int32_t>(numFrames - done, 4096);
            for (int32_t i = 0; i < chunk; ++i) {
                const float s = in[(done + i) * channels];
                interleaveScratch_[i * 2] = s;
                interleaveScratch_[i * 2 + 1] = s;
            }
            const size_t want = static_cast<size_t>(chunk) * 2;
            if (ring.write(interleaveScratch_, want) < want) {
                xruns_.fetch_add(1, std::memory_order_relaxed);
            }
            done += chunk;
        }
    }
    return oboe::DataCallbackResult::Continue;
}

void AudioEngine::onErrorAfterClose(oboe::AudioStream*, oboe::Result error) {
    LOGE("Stream error (%s), restarting", oboe::convertToText(error));
    if (running_.load(std::memory_order_acquire)) {
        // Device change (e.g. headset plugged). Restart on a fresh thread —
        // Oboe forbids restarting from its own callback thread.
        std::thread([this] { start(); }).detach();
    }
}
