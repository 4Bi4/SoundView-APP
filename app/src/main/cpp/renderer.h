#pragma once

#include <GLES3/gl3.h>
#include <atomic>
#include <cstdint>
#include <vector>

#include "dsp/processor.h"

// Draws all modules into one GL surface. Each module gets a rectangle
// (fractions of the surface, top-left origin, y down); inside a module,
// local coordinates are x in [0,1] left→right and y in [0,1] bottom→top.
// The layout reflows between portrait and landscape (decision #11) and is
// mirrored by the Compose label overlay in MainActivity.kt — keep in sync.
class Renderer {
public:
    void onSurfaceCreated();
    void onSurfaceChanged(int width, int height);
    void drawFrame(const Processor& p);

    // Loudness module display: mode 0 = mic (dB(A) SPL, calibrated), 1 = phone
    // audio (LUFS/dBFS). splOffsetDb is the mic calibration offset (decision #20).
    void setLoudnessDisplay(int mode, float splOffsetDb) {
        loudnessMode_.store(mode, std::memory_order_relaxed);
        splOffset_.store(splOffsetDb, std::memory_order_relaxed);
    }

    // Display-mode toggles from the config menu (UI thread → GL thread).
    // Heatmap naming follows what the user sees: "vertical" = each column is
    // one solid vertical bar colored by its level; "horizontal" (default) =
    // horizontal color bands stacked by absolute height.
    void setConfig(bool multibandGonio, bool heatmapVertical, bool waveformRgb) {
        cfg_.store((multibandGonio ? kCfgMultiband : 0u) |
                       (heatmapVertical ? kCfgHeatmapVertical : 0u) |
                       (waveformRgb ? kCfgWaveRgb : 0u),
                   std::memory_order_relaxed);
    }

private:
    enum : uint32_t {
        kCfgMultiband = 1u,
        kCfgHeatmapVertical = 2u,
        kCfgWaveRgb = 4u,
    };

    struct Rect {
        float x, y, w, h;
    };
    struct Layout {
        Rect waveform, spectrum, scope, gonio, loudness;
    };

    Layout computeLayout() const;
    void useRect(const Rect& r);
    void scissorRect(const Rect& r);
    void draw(GLenum mode, float red, float green, float blue, float alpha);
    // Draws cverts_ (x, y, r, g, b, a per vertex) with the per-vertex-color
    // program, then restores the flat program/VAO bindings.
    void drawColored(GLenum mode);
    void moduleChrome(const Rect& r);

    void drawWaveform(const Rect& r, const WaveformAnalyzer& a, bool rgb);
    void drawSpectrum(const Rect& r, const SpectrumAnalyzer& a, bool vertical);
    void drawScope(const Rect& r, const ScopeAnalyzer& a);
    void drawGonio(const Rect& r, const StereoAnalyzer& a, bool multiband);
    void drawLoudness(const Rect& r, const LoudnessAnalyzer& a);

    std::atomic<int> loudnessMode_{0};
    std::atomic<float> splOffset_{120.0f};
    std::atomic<uint32_t> cfg_{0};
    GLuint program_ = 0;
    GLint uXform_ = -1;
    GLint uColor_ = -1;
    GLuint vbo_ = 0;
    GLuint vao_ = 0;
    GLuint colorProgram_ = 0;
    GLint uXformC_ = -1;
    GLuint vboC_ = 0;
    GLuint vaoC_ = 0;
    float curXform_[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    int width_ = 1;
    int height_ = 1;
    std::vector<float> verts_;
    std::vector<float> cverts_;
};
