// Host-side verification of SoundView's DSP analyzers with known signals.
#include <cmath>
#include <cstdio>
#include <vector>

#include "dsp/loudness.h"
#include "dsp/scope.h"
#include "dsp/spectrum.h"
#include "dsp/stereo.h"
#include "dsp/waveform.h"

static int failures = 0;

void check(bool ok, const char* what, double got, double want, double tol) {
    printf("%-52s got %10.4f  want %10.4f (±%.3f)  %s\n", what, got, want, tol,
           ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
}

std::vector<float> stereoSine(double freq, double amp, double seconds,
                              bool invertRight = false) {
    const int n = static_cast<int>(48000 * seconds);
    std::vector<float> buf(n * 2);
    for (int i = 0; i < n; ++i) {
        const float s = static_cast<float>(amp * std::sin(2.0 * M_PI * freq * i / 48000.0));
        buf[i * 2] = s;
        buf[i * 2 + 1] = invertRight ? -s : s;
    }
    return buf;
}

template <typename A>
void feed(A& a, const std::vector<float>& buf) {
    const size_t frames = buf.size() / 2;
    for (size_t off = 0; off < frames; off += 4096) {
        const size_t chunk = std::min<size_t>(4096, frames - off);
        a.process(buf.data() + off * 2, chunk);
    }
}

// Expected display column for a frequency on the spectrum's log axis.
static double specCol(double freq) {
    return std::log(freq / SpectrumAnalyzer::kMinFreq) /
           std::log(SpectrumAnalyzer::kMaxFreq / SpectrumAnalyzer::kMinFreq) *
           (double)SpectrumAnalyzer::kNumColumns;
}

int main() {
    // --- Spectrum: 1 kHz sine must peak at the right log-axis column ---
    {
        SpectrumAnalyzer sp;
        sp.configure(48000);
        auto sig = stereoSine(1000.0, 0.5, 2.0);
        feed(sp, sig);
        for (int i = 0; i < 90; ++i) sp.computeFrame();  // let smoothing settle
        int maxCol = 0;
        for (int c = 1; c < SpectrumAnalyzer::kNumColumns; ++c)
            if (sp.columnHeights()[c] > sp.columnHeights()[maxCol]) maxCol = c;
        const double expected = specCol(1000.0);
        check(std::abs(maxCol - expected) <= 6.0, "spectrum peak column @1kHz",
              maxCol, expected, 6.0);
        // Height: -6 dBFS sine + 0 tilt at 1 kHz → (90-6)/90 = 0.933
        check(std::abs(sp.columnHeights()[maxCol] - 0.933) < 0.03,
              "spectrum peak height @-6dBFS", sp.columnHeights()[maxCol], 0.933, 0.03);
    }

    // --- Spectrum: digital silence must draw nothing (no phantom tilt ramp) ---
    {
        SpectrumAnalyzer sp;
        sp.configure(48000);
        std::vector<float> silence(48000 * 2 * 2, 0.0f);
        feed(sp, silence);
        for (int i = 0; i < 90; ++i) sp.computeFrame();
        float maxH = 0.0f;
        for (int c = 0; c < SpectrumAnalyzer::kNumColumns; ++c)
            maxH = std::max(maxH, sp.columnHeights()[c]);
        check(maxH < 0.001, "spectrum silent on digital zeros", maxH, 0.0, 0.001);
    }

    // --- Spectrum: 60 Hz (low band, 8192 FFT) and 10 kHz (high band, 512 FFT) ---
    for (double f : {60.0, 10000.0}) {
        SpectrumAnalyzer sp;
        sp.configure(48000);
        auto sig = stereoSine(f, 0.5, 2.0);
        feed(sp, sig);
        for (int i = 0; i < 90; ++i) sp.computeFrame();
        int maxCol = 0;
        for (int c = 1; c < SpectrumAnalyzer::kNumColumns; ++c)
            if (sp.columnHeights()[c] > sp.columnHeights()[maxCol]) maxCol = c;
        const double expected = specCol(f);
        char label[64];
        snprintf(label, sizeof label, "spectrum peak column @%.0fHz", f);
        check(std::abs(maxCol - expected) <= 6.0, label, maxCol, expected, 6.0);
    }

    // --- Spectrum: sines at the band crossovers (160/640/3500 Hz) must keep
    // full height through the crossfade region (no seam dip or bump) ---
    for (double f : {160.0, 640.0, 3500.0}) {
        SpectrumAnalyzer sp;
        sp.configure(48000);
        auto sig = stereoSine(f, 0.5, 2.0);
        feed(sp, sig);
        for (int i = 0; i < 90; ++i) sp.computeFrame();
        float maxH = 0.0f;
        for (int c = 0; c < SpectrumAnalyzer::kNumColumns; ++c)
            maxH = std::max(maxH, sp.columnHeights()[c]);
        // -6 dBFS sine + 4.5 dB/oct tilt referenced to 1 kHz.
        const double tilt = 4.5 * std::log2(f / 1000.0);
        const double want = (90.0 - 6.0 + tilt) / 90.0;
        char label[64];
        snprintf(label, sizeof label, "spectrum height across %.0fHz crossover", f);
        check(std::abs(maxH - want) < 0.05, label, maxH, want, 0.05);
    }

    // --- Spectrum: two close bass tones must resolve as separate peaks ---
    // 43.65 Hz (F1) + 51.91 Hz (G#1), 8.3 Hz apart. The old 8192 low band
    // (5.86 Hz bins) would smear these together; the 16384 band (2.93 Hz)
    // still separates them (32768 did so more crisply, but was halved for
    // uniform display ballistics). Require a dip between the two peaks.
    {
        SpectrumAnalyzer sp;
        sp.configure(48000);
        auto a = stereoSine(43.65, 0.4, 3.0);
        auto b = stereoSine(51.91, 0.4, 3.0);
        for (size_t i = 0; i < a.size(); ++i) a[i] += b[i];
        feed(sp, a);
        for (int i = 0; i < 90; ++i) sp.computeFrame();
        const int c1 = (int)std::lround(specCol(43.65));
        const int c2 = (int)std::lround(specCol(51.91));
        const int cmid = (c1 + c2) / 2;
        const float* h = sp.columnHeights();
        const float dip = std::min(h[c1], h[c2]) - h[cmid];
        check(h[c1] > 0.1f && h[c2] > 0.1f && dip > 0.03f,
              "spectrum resolves 43.65+51.91 Hz", dip, 0.1, 0.03);
    }

    // --- Loudness: A-weighting curve matches IEC 61672 (for dB(A) SPL, mic mode) ---
    // Full-scale sine at each freq → momentary dBFS(A) == the A-weighting gain
    // (since a 1 kHz FS sine is referenced to 0 dBFS(A)). Mid-band tolerance is
    // tight; the top octave is looser because the bilinear transform warps the
    // 12.2 kHz pole downward — within IEC's wide HF limits and acoustically moot.
    {
        struct Ref { double f, gain, tol; };
        const Ref refs[] = {
            {63, -26.2, 1.0}, {125, -16.1, 1.0}, {250, -8.6, 1.0}, {500, -3.2, 1.0},
            {1000, 0.0, 0.2}, {2000, 1.2, 1.0}, {4000, 1.0, 1.0}, {8000, -1.1, 1.5},
            {16000, -6.6, 8.0},
        };
        for (const Ref& r : refs) {
            LoudnessAnalyzer lu;
            lu.configure(48000);
            feed(lu, stereoSine(r.f, 1.0, 2.0));
            char label[48];
            snprintf(label, sizeof label, "A-weighting @%.0fHz", r.f);
            check(std::abs(lu.momentaryDbaFs() - r.gain) < r.tol, label,
                  lu.momentaryDbaFs(), r.gain, r.tol);
        }
    }

    // --- Loudness: EBU R128 test case — 997 Hz sine @ -23 dBFS both channels ---
    {
        LoudnessAnalyzer lu;
        lu.configure(48000);
        auto sig = stereoSine(997.0, std::pow(10.0, -23.0 / 20.0), 5.0);
        feed(lu, sig);
        check(std::abs(lu.momentaryLufs() + 23.0) < 0.3, "momentary LUFS (997Hz -23dBFS)",
              lu.momentaryLufs(), -23.0, 0.3);
        check(std::abs(lu.shortTermLufs() + 23.0) < 0.3, "short-term LUFS",
              lu.shortTermLufs(), -23.0, 0.3);
        check(std::abs(lu.peakDb(0) + 23.0) < 0.1, "sample peak dBFS",
              lu.peakDb(0), -23.0, 0.1);
    }

    // --- Correlation: identical → +1, inverted → -1 ---
    {
        StereoAnalyzer st;
        st.configure(48000);
        feed(st, stereoSine(440.0, 0.5, 1.0));
        for (int i = 0; i < 60; ++i) st.computeFrame();
        check(st.correlation() > 0.98, "correlation, identical channels",
              st.correlation(), 1.0, 0.02);

        st.configure(48000);
        feed(st, stereoSine(440.0, 0.5, 1.0, /*invertRight=*/true));
        for (int i = 0; i < 60; ++i) st.computeFrame();
        check(st.correlation() < -0.98, "correlation, inverted right channel",
              st.correlation(), -1.0, 0.02);
    }

    // --- Scope: trigger must start the window at a rising zero-crossing ---
    {
        ScopeAnalyzer sc;
        sc.configure(48000);
        feed(sc, stereoSine(440.0, 0.5, 1.0));
        sc.computeFrame();
        const float first = sc.display()[0];
        const float slope = sc.display()[8] - sc.display()[0];
        check(std::abs(first) < 0.03 && slope > 0.0, "scope trigger at rising zero-cross",
              first, 0.0, 0.03);
    }

    // --- Waveform: min/max columns of a 0.5-amplitude sine ---
    // 1 kHz so every column (96 samples at the default ×1 speed = 500 cols/s)
    // spans at least one full period and must hit both extremes.
    {
        WaveformAnalyzer wf;
        wf.configure(48000);
        feed(wf, stereoSine(1000.0, 0.5, 2.0));
        // Inspect a recently written column (a few behind write index).
        const int idx = (wf.writeIndex() - 4 + WaveformAnalyzer::kHistoryColumns) %
                        WaveformAnalyzer::kHistoryColumns;
        check(std::abs(wf.columns()[idx * 2] + 0.5) < 0.02, "waveform column min",
              wf.columns()[idx * 2], -0.5, 0.02);
        check(std::abs(wf.columns()[idx * 2 + 1] - 0.5) < 0.02, "waveform column max",
              wf.columns()[idx * 2 + 1], 0.5, 0.02);
    }

    printf("\n%s (%d failure%s)\n", failures ? "TESTS FAILED" : "ALL TESTS PASSED",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
