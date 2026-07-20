#pragma once

#include <cmath>
#include <pffft/pffft.h>

// RAII wrapper around a pffft real forward transform of fixed size N.
// Fill input() with N samples, call forward(), then read magnitudes with mag(k)
// for k in [0, N/2].
class RealFft {
public:
    explicit RealFft(int n) : n_(n) {
        setup_ = pffft_new_setup(n, PFFFT_REAL);
        in_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * n));
        out_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * n));
        work_ = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * n));
    }
    ~RealFft() {
        pffft_destroy_setup(setup_);
        pffft_aligned_free(in_);
        pffft_aligned_free(out_);
        pffft_aligned_free(work_);
    }
    RealFft(const RealFft&) = delete;
    RealFft& operator=(const RealFft&) = delete;

    int size() const { return n_; }
    float* input() { return in_; }

    void forward() { pffft_transform_ordered(setup_, in_, out_, work_, PFFFT_FORWARD); }

    // pffft ordered real layout: out[0] = DC, out[1] = Nyquist,
    // out[2k], out[2k+1] = re, im of bin k for 0 < k < N/2.
    float mag(int k) const {
        if (k <= 0) return std::fabs(out_[0]);
        if (k >= n_ / 2) return std::fabs(out_[1]);
        const float re = out_[2 * k];
        const float im = out_[2 * k + 1];
        return std::sqrt(re * re + im * im);
    }

private:
    int n_;
    PFFFT_Setup* setup_;
    float* in_;
    float* out_;
    float* work_;
};
