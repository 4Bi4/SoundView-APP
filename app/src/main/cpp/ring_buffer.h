#pragma once

#include <atomic>
#include <cstring>
#include <algorithm>
#include <vector>

// Single-producer single-consumer lock-free ring buffer of floats.
// Producer: the audio callback. Consumer: the GL/DSP thread.
// On overflow the newest data is dropped (the consumer drains every vsync,
// so a full buffer means rendering has stalled and fresh data is moot anyway).
class SpscRingBuffer {
public:
    // capacity must be a power of two
    explicit SpscRingBuffer(size_t capacity) : buf_(capacity), mask_(capacity - 1) {}

    size_t write(const float* src, size_t n) {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t tail = tail_.load(std::memory_order_acquire);
        const size_t free = buf_.size() - (head - tail);
        n = std::min(n, free);
        const size_t idx = head & mask_;
        const size_t first = std::min(n, buf_.size() - idx);
        std::memcpy(buf_.data() + idx, src, first * sizeof(float));
        std::memcpy(buf_.data(), src + first, (n - first) * sizeof(float));
        head_.store(head + n, std::memory_order_release);
        return n;
    }

    size_t read(float* dst, size_t maxN) {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t head = head_.load(std::memory_order_acquire);
        maxN = std::min(maxN, head - tail);
        const size_t idx = tail & mask_;
        const size_t first = std::min(maxN, buf_.size() - idx);
        std::memcpy(dst, buf_.data() + idx, first * sizeof(float));
        std::memcpy(dst + first, buf_.data(), (maxN - first) * sizeof(float));
        tail_.store(tail + maxN, std::memory_order_release);
        return maxN;
    }

private:
    std::vector<float> buf_;
    size_t mask_;
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};
