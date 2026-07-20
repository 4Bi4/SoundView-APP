#include "renderer.h"

#include <android/log.h>
#include <algorithm>
#include <cmath>

#define LOG_TAG "SoundViewGL"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

const char* kVertexSrc = R"(#version 300 es
layout(location = 0) in vec2 aPos;
uniform vec4 uXform;  // ndc offset.xy, ndc scale.xy
void main() {
    gl_Position = vec4(uXform.x + aPos.x * uXform.z,
                       uXform.y + aPos.y * uXform.w, 0.0, 1.0);
    gl_PointSize = 3.0;
}
)";

const char* kFragmentSrc = R"(#version 300 es
precision mediump float;
uniform vec4 uColor;
out vec4 fragColor;
void main() { fragColor = uColor; }
)";

const char* kColorVertexSrc = R"(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec4 aColor;
uniform vec4 uXform;
out vec4 vColor;
void main() {
    gl_Position = vec4(uXform.x + aPos.x * uXform.z,
                       uXform.y + aPos.y * uXform.w, 0.0, 1.0);
    gl_PointSize = 3.0;
    vColor = aColor;
}
)";

const char* kColorFragmentSrc = R"(#version 300 es
precision mediump float;
in vec4 vColor;
out vec4 fragColor;
void main() { fragColor = vColor; }
)";

GLuint compile(GLenum type, const char* src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        LOGE("Shader compile failed: %s", log);
    }
    return shader;
}

GLuint linkProgram(const char* vsSrc, const char* fsSrc) {
    GLuint vs = compile(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = compile(GL_FRAGMENT_SHADER, fsSrc);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

// Module trace colors (dark theme)
constexpr float kGrid[4] = {1.0f, 1.0f, 1.0f, 0.07f};
constexpr float kBorder[4] = {1.0f, 1.0f, 1.0f, 0.16f};
// Border inset in module-local units; content is scissored to the same box.
constexpr float kModuleInset = 0.004f;

// Multiband goniometer band colors: bass red, mids green, highs blue.
constexpr float kBandColors[3][3] = {{1.00f, 0.28f, 0.22f},
                                     {0.30f, 0.95f, 0.40f},
                                     {0.35f, 0.55f, 1.00f}};

// Heatmap colormap (MiniMeters "cloudnone"-style): black → dark blue →
// purple → orange as level rises.
void heatColor(float t, float* rgb) {
    struct Stop { float t, r, g, b; };
    static constexpr Stop stops[] = {
        {0.00f, 0.00f, 0.00f, 0.00f},   // black (no sound)
        {0.35f, 0.05f, 0.08f, 0.40f},   // dark blue
        {0.65f, 0.48f, 0.16f, 0.60f},   // purple
        {0.90f, 1.00f, 0.58f, 0.16f},   // orange
        {1.00f, 1.00f, 0.74f, 0.32f},   // hot orange
    };
    t = std::clamp(t, 0.0f, 1.0f);
    for (size_t i = 1; i < sizeof(stops) / sizeof(stops[0]); ++i) {
        if (t <= stops[i].t) {
            const float u = (t - stops[i - 1].t) / (stops[i].t - stops[i - 1].t);
            rgb[0] = stops[i - 1].r + (stops[i].r - stops[i - 1].r) * u;
            rgb[1] = stops[i - 1].g + (stops[i].g - stops[i - 1].g) * u;
            rgb[2] = stops[i - 1].b + (stops[i].b - stops[i - 1].b) * u;
            return;
        }
    }
    rgb[0] = stops[4].r;
    rgb[1] = stops[4].g;
    rgb[2] = stops[4].b;
}

}  // namespace

void Renderer::onSurfaceCreated() {
    program_ = linkProgram(kVertexSrc, kFragmentSrc);
    uXform_ = glGetUniformLocation(program_, "uXform");
    uColor_ = glGetUniformLocation(program_, "uColor");

    colorProgram_ = linkProgram(kColorVertexSrc, kColorFragmentSrc);
    uXformC_ = glGetUniformLocation(colorProgram_, "uXform");

    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

    glGenVertexArrays(1, &vaoC_);
    glBindVertexArray(vaoC_);
    glGenBuffers(1, &vboC_);
    glBindBuffer(GL_ARRAY_BUFFER, vboC_);
    constexpr GLsizei stride = 6 * sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride,
                          reinterpret_cast<void*>(2 * sizeof(float)));

    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);

    verts_.reserve(16384);
    cverts_.reserve(32768);
}

void Renderer::onSurfaceChanged(int width, int height) {
    width_ = std::max(width, 1);
    height_ = std::max(height, 1);
    glViewport(0, 0, width_, height_);
}

Renderer::Layout Renderer::computeLayout() const {
    // Fractions of the surface, top-left origin. Mirrored in MainActivity.kt.
    Layout l;
    if (height_ >= width_) {  // portrait
        l.waveform = {0.00f, 0.00f, 1.00f, 0.20f};
        l.spectrum = {0.00f, 0.20f, 1.00f, 0.28f};
        l.scope = {0.00f, 0.48f, 1.00f, 0.20f};
        l.gonio = {0.00f, 0.68f, 0.62f, 0.30f};
        l.loudness = {0.62f, 0.68f, 0.38f, 0.30f};
    } else {  // landscape / wide split-screen
        l.waveform = {0.00f, 0.00f, 0.60f, 0.34f};
        l.spectrum = {0.00f, 0.34f, 0.60f, 0.33f};
        l.scope = {0.00f, 0.67f, 0.60f, 0.33f};
        l.gonio = {0.60f, 0.00f, 0.40f, 0.65f};
        l.loudness = {0.60f, 0.65f, 0.40f, 0.35f};
    }
    return l;
}

// Clips subsequent draws to the module's *border* box (the border is drawn
// kModuleInset inside the module rect; GL scissor origin is bottom-left) so
// content can never poke past the visible frame on any edge.
void Renderer::scissorRect(const Rect& r) {
    const float ix = kModuleInset * r.w;
    const float iy = kModuleInset * r.h;
    const int x = static_cast<int>(std::lround((r.x + ix) * width_));
    const int y = static_cast<int>(std::lround((1.0f - r.y - r.h + iy) * height_));
    const int w = static_cast<int>(std::lround((r.w - 2.0f * ix) * width_));
    const int h = static_cast<int>(std::lround((r.h - 2.0f * iy) * height_));
    glScissor(x, y, std::max(w, 0), std::max(h, 0));
}

void Renderer::useRect(const Rect& r) {
    // Map module-local (x right, y up, both [0,1]) to NDC.
    curXform_[0] = -1.0f + 2.0f * r.x;
    curXform_[1] = 1.0f - 2.0f * (r.y + r.h);
    curXform_[2] = 2.0f * r.w;
    curXform_[3] = 2.0f * r.h;
    glUniform4f(uXform_, curXform_[0], curXform_[1], curXform_[2], curXform_[3]);
}

void Renderer::draw(GLenum mode, float red, float green, float blue, float alpha) {
    if (verts_.empty()) return;
    glUniform4f(uColor_, red, green, blue, alpha);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(verts_.size() * sizeof(float)),
                 verts_.data(), GL_DYNAMIC_DRAW);
    glDrawArrays(mode, 0, static_cast<GLsizei>(verts_.size() / 2));
    verts_.clear();
}

void Renderer::drawColored(GLenum mode) {
    if (cverts_.empty()) return;
    glUseProgram(colorProgram_);
    glUniform4f(uXformC_, curXform_[0], curXform_[1], curXform_[2], curXform_[3]);
    glBindVertexArray(vaoC_);
    glBindBuffer(GL_ARRAY_BUFFER, vboC_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(cverts_.size() * sizeof(float)),
                 cverts_.data(), GL_DYNAMIC_DRAW);
    glDrawArrays(mode, 0, static_cast<GLsizei>(cverts_.size() / 6));
    cverts_.clear();
    glUseProgram(program_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
}

void Renderer::moduleChrome(const Rect& r) {
    useRect(r);
    verts_ = {kModuleInset, kModuleInset, 1.0f - kModuleInset, kModuleInset,
              1.0f - kModuleInset, 1.0f - kModuleInset, kModuleInset, 1.0f - kModuleInset};
    draw(GL_LINE_LOOP, kBorder[0], kBorder[1], kBorder[2], kBorder[3]);
}

void Renderer::drawFrame(const Processor& p) {
    glClearColor(0.039f, 0.039f, 0.059f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!program_) return;

    glUseProgram(program_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);

    const Layout l = computeLayout();
    moduleChrome(l.waveform);
    moduleChrome(l.spectrum);
    moduleChrome(l.scope);
    moduleChrome(l.gonio);
    moduleChrome(l.loudness);

    if (!p.configured()) return;
    const uint32_t cfg = cfg_.load(std::memory_order_relaxed);
    glEnable(GL_SCISSOR_TEST);
    scissorRect(l.waveform);
    drawWaveform(l.waveform, p.waveform, cfg & kCfgWaveRgb);
    scissorRect(l.spectrum);
    drawSpectrum(l.spectrum, p.spectrum, cfg & kCfgHeatmapVertical);
    scissorRect(l.scope);
    drawScope(l.scope, p.scope);
    scissorRect(l.gonio);
    drawGonio(l.gonio, p.stereo, cfg & kCfgMultiband);
    scissorRect(l.loudness);
    drawLoudness(l.loudness, p.loudness);
    glDisable(GL_SCISSOR_TEST);
}

void Renderer::drawWaveform(const Rect& r, const WaveformAnalyzer& a, bool rgb) {
    useRect(r);
    // Center line
    verts_ = {0.0f, 0.5f, 1.0f, 0.5f};
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3] * 2.0f);

    constexpr int n = WaveformAnalyzer::kHistoryColumns;
    const float* cols = a.columns();
    const float* bands = a.bandColumns();
    const int newest = a.writeIndex();  // oldest column in ring order
    verts_.clear();
    for (int i = 0; i < n; ++i) {
        const int idx = (newest + i) % n;  // oldest → newest, left → right
        const float x = static_cast<float>(i) / (n - 1);
        const float mn = std::clamp(cols[idx * 2], -1.0f, 1.0f);
        const float mx = std::clamp(cols[idx * 2 + 1], -1.0f, 1.0f);
        if (mn > mx) continue;  // unfilled column
        const float y0 = 0.5f + mn * 0.485f;
        const float y1 = 0.5f + mx * 0.485f;
        if (rgb) {
            // Column color from the bass/mid/high balance of its time slice.
            const float eb = bands[idx * 3];
            const float em = bands[idx * 3 + 1];
            const float eh = bands[idx * 3 + 2];
            const float m = std::max(eb, std::max(em, eh));
            float cr = 0.45f, cg = 0.45f, cb = 0.45f;
            if (m > 1e-6f) {
                // pow < 1 keeps mixed content colorful instead of near-white
                // only when one band barely dominates.
                cr = 0.08f + 0.92f * std::pow(eb / m, 0.75f);
                cg = 0.08f + 0.92f * std::pow(em / m, 0.75f);
                cb = 0.08f + 0.92f * std::pow(eh / m, 0.75f);
            }
            cverts_.insert(cverts_.end(), {x, y0, cr, cg, cb, 0.95f,
                                           x, y1, cr, cg, cb, 0.95f});
        } else {
            verts_.push_back(x);
            verts_.push_back(y0);
            verts_.push_back(x);
            verts_.push_back(y1);
        }
    }
    if (rgb) {
        drawColored(GL_LINES);
    } else {
        draw(GL_LINES, 0.30f, 0.88f, 0.70f, 0.95f);
    }
}

void Renderer::drawSpectrum(const Rect& r, const SpectrumAnalyzer& a, bool vertical) {
    useRect(r);
    // Horizontal grid every quarter (~22.5 dB) and octave-ish vertical lines.
    verts_.clear();
    for (int i = 1; i < 4; ++i) {
        const float y = static_cast<float>(i) / 4;
        verts_.insert(verts_.end(), {0.0f, y, 1.0f, y});
    }
    const float logMin = std::log10(SpectrumAnalyzer::kMinFreq);
    const float logMax = std::log10(SpectrumAnalyzer::kMaxFreq);
    for (float f : {20.f, 50.f, 200.f, 500.f, 2000.f, 5000.f, 20000.f}) {
        const float x = (std::log10(f) - logMin) / (logMax - logMin);
        verts_.insert(verts_.end(), {x, 0.0f, x, 1.0f});
    }
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3]);
    // Labeled decade marks (100 Hz / 1 kHz / 10 kHz) drawn brighter; the text
    // labels live in the Compose overlay (MainActivity SpectrumAxisLabels).
    for (float f : {100.f, 1000.f, 10000.f}) {
        const float x = (std::log10(f) - logMin) / (logMax - logMin);
        verts_.insert(verts_.end(), {x, 0.0f, x, 1.0f});
    }
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3] * 3.0f);

    constexpr int n = SpectrumAnalyzer::kNumColumns;
    const float* h = a.columnHeights();
    constexpr float kRamp = 1.18f;  // orange arrives slightly below full scale
    if (vertical) {
        // Each column is one solid vertical bar colored by its own level:
        // the louder a frequency, the brighter/hotter its column.
        for (int c = 0; c < n; ++c) {
            const float x = static_cast<float>(c) / (n - 1);
            const float v = h[c];
            float col[3];
            heatColor(v * kRamp, col);
            cverts_.insert(cverts_.end(), {x, 0.0f, col[0], col[1], col[2], 0.85f,
                                           x, v, col[0], col[1], col[2], 0.85f});
        }
        drawColored(GL_TRIANGLE_STRIP);
    } else {
        // Horizontal (default): fill under the curve as a stack of horizontal
        // ribbons whose colors walk the heat colormap with absolute height, so
        // a loud column ramps black → dark blue → purple → orange from the
        // baseline up to the EQ line, and quiet columns only reach the cool part.
        constexpr int kRibbons = 8;
        for (int row = 0; row < kRibbons; ++row) {
            const float lo = static_cast<float>(row) / kRibbons;
            const float hi = static_cast<float>(row + 1) / kRibbons;
            for (int c = 0; c < n; ++c) {
                const float x = static_cast<float>(c) / (n - 1);
                const float v = h[c];
                const float y0 = std::min(v, lo);
                const float y1 = std::min(v, hi);
                float c0[3], c1[3];
                heatColor(y0 * kRamp, c0);
                heatColor(y1 * kRamp, c1);
                cverts_.insert(cverts_.end(), {x, y0, c0[0], c0[1], c0[2], 0.85f,
                                               x, y1, c1[0], c1[1], c1[2], 0.85f});
            }
            drawColored(GL_TRIANGLE_STRIP);
        }
    }
    // Bright outline on top, drawn as segments only where there is signal so
    // the trace vanishes at the floor instead of resting on the module bottom.
    // Line width tapers along the axis — chunky in the lows, fine in the
    // highs — batched into 0.5 px width buckets (glLineWidth is per-draw).
    constexpr float kVisible = 0.004f;
    {
        const float pxScale =
            std::max(0.75f, static_cast<float>(std::min(width_, height_)) / 1080.0f);
        float curW = -1.0f;
        verts_.clear();
        auto flush = [&]() {
            if (verts_.empty()) return;
            glLineWidth(curW);
            draw(GL_LINES, 0.35f, 0.75f, 1.0f, 1.0f);
        };
        for (int c = 0; c + 1 < n; ++c) {
            if (h[c] <= kVisible && h[c + 1] <= kVisible) continue;
            const float t = static_cast<float>(c) / (n - 1);
            const float raw = (1.2f + 2.6f * std::pow(1.0f - t, 1.6f)) * pxScale;
            const float w = std::round(raw * 2.0f) * 0.5f;
            if (w != curW) {
                flush();
                curW = w;
            }
            verts_.insert(verts_.end(),
                          {t, h[c], static_cast<float>(c + 1) / (n - 1), h[c + 1]});
        }
        flush();
        glLineWidth(1.0f);
    }
    // Peak-hold trace.
    verts_.clear();
    for (int c = 0; c + 1 < n; ++c) {
        const float* pk = a.peakHeights();
        if (pk[c] > kVisible || pk[c + 1] > kVisible) {
            verts_.insert(verts_.end(),
                          {static_cast<float>(c) / (n - 1), pk[c],
                           static_cast<float>(c + 1) / (n - 1), pk[c + 1]});
        }
    }
    draw(GL_LINES, 0.55f, 0.60f, 0.75f, 0.45f);
}

void Renderer::drawScope(const Rect& r, const ScopeAnalyzer& a) {
    useRect(r);
    verts_ = {0.0f, 0.5f, 1.0f, 0.5f};
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3] * 2.0f);

    constexpr int n = ScopeAnalyzer::kWindow;
    const float* s = a.display();
    verts_.clear();
    for (int i = 0; i < n; ++i) {
        verts_.push_back(static_cast<float>(i) / (n - 1));
        verts_.push_back(0.5f + std::clamp(s[i], -1.0f, 1.0f) * 0.485f);
    }
    draw(GL_LINE_STRIP, 1.0f, 0.72f, 0.30f, 0.95f);
}

void Renderer::drawGonio(const Rect& r, const StereoAnalyzer& a, bool multiband) {
    // Fit a centered square inside the module rect (in pixels) so the
    // Lissajous figure keeps its aspect ratio.
    const float pxW = r.w * width_;
    const float pxH = r.h * height_;
    const float side = std::min(pxW, pxH);
    Rect sq = {r.x + (pxW - side) * 0.5f / width_,
               r.y + (pxH - side) * 0.5f / height_,
               side / width_, side / height_};
    useRect(sq);

    // Diagonal L/R axes.
    verts_ = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f};
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3] * 2.0f);

    constexpr int n = StereoAnalyzer::kGonioPoints;
    constexpr int total = StereoAnalyzer::kPairs;
    const int end = a.writeIndex();
    auto pushCloud = [&](const float* pairs) {
        verts_.clear();
        for (int i = 0; i < n; ++i) {
            const int idx = (end - n + i + total) & (total - 1);
            const float lch = pairs[idx * 2];
            const float rch = pairs[idx * 2 + 1];
            // Rotate 45°: x = side, y = mid.
            const float x = std::clamp((lch - rch) * 0.70710678f, -1.0f, 1.0f);
            const float y = std::clamp((lch + rch) * 0.70710678f, -1.0f, 1.0f);
            verts_.push_back(0.5f + x * 0.5f);
            verts_.push_back(0.5f + y * 0.5f);
        }
    };

    if (multiband) {
        // Three stacked point clouds — the stereo field of each band drawn as
        // its own goniometer in the same square: bass red, mids green, highs
        // blue. Normal (non-additive) blending with near-opaque points keeps
        // each band's color pure — no piling up to white where clouds are
        // dense or overlap, so the bands stay tellable apart at any loudness.
        for (int b = 0; b < StereoAnalyzer::kNumBands; ++b) {
            pushCloud(a.bandPairs(b));
            draw(GL_POINTS, kBandColors[b][0], kBandColors[b][1],
                 kBandColors[b][2], 0.9f);
        }
    } else {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);  // additive glow
        pushCloud(a.pairs());
        draw(GL_POINTS, 0.80f, 0.42f, 1.0f, 0.35f);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    // Correlation bar along the bottom of the (original) module rect.
    Rect bar = {r.x + r.w * 0.08f, r.y + r.h * 0.92f, r.w * 0.84f, r.h * 0.05f};
    useRect(bar);
    verts_ = {0.0f, 0.5f, 1.0f, 0.5f, 0.5f, 0.0f, 0.5f, 1.0f};
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3] * 3.0f);
    const float corr = std::clamp(a.correlation(), -1.0f, 1.0f);
    const float cx = 0.5f + corr * 0.5f;
    verts_ = {0.5f, 0.15f, cx, 0.15f, cx, 0.85f, 0.5f, 0.85f};
    // Green when correlated, red when out of phase.
    const float t = (corr + 1.0f) * 0.5f;
    draw(GL_TRIANGLE_FAN, 0.9f - 0.7f * t, 0.25f + 0.65f * t, 0.30f, 0.9f);
}

void Renderer::drawLoudness(const Rect& r, const LoudnessAnalyzer& a) {
    useRect(r);
    // Scale grid: a line every 10 units from -60..0 (bottom→top).
    verts_.clear();
    for (int i = 1; i < 6; ++i) {
        const float y = static_cast<float>(i) / 6;
        verts_.insert(verts_.end(), {0.05f, y, 0.95f, y});
    }
    draw(GL_LINES, kGrid[0], kGrid[1], kGrid[2], kGrid[3]);

    // Four bars: momentary, short-term, peak L, peak R. In mic mode these are
    // calibrated dB(A) SPL on a 20–110 dB(A) scale (so they track the
    // calibration fader); in phone-audio mode they are LUFS/dBFS on −60..0.
    const bool spl = loudnessMode_.load(std::memory_order_relaxed) == 0;
    const float off = splOffset_.load(std::memory_order_relaxed);
    float values[4];
    float lo, hi;
    if (spl) {
        values[0] = a.momentaryDbaFs() + off;
        values[1] = a.shortTermDbaFs() + off;
        values[2] = a.peakDb(0) + off;
        values[3] = a.peakDb(1) + off;
        lo = 20.0f;
        hi = 110.0f;
    } else {
        values[0] = a.momentaryLufs();
        values[1] = a.shortTermLufs();
        values[2] = a.peakDb(0);
        values[3] = a.peakDb(1);
        lo = -60.0f;
        hi = 0.0f;
    }
    const float colors[4][3] = {{0.45f, 0.90f, 0.55f},
                                {0.30f, 0.70f, 0.45f},
                                {0.95f, 0.80f, 0.35f},
                                {0.95f, 0.80f, 0.35f}};
    for (int b = 0; b < 4; ++b) {
        const float v = std::clamp((values[b] - lo) / (hi - lo), 0.0f, 1.0f);
        const float x0 = 0.08f + b * 0.22f;
        const float x1 = x0 + 0.14f;
        verts_ = {x0, 0.0f, x1, 0.0f, x1, v, x0, v};
        draw(GL_TRIANGLE_FAN, colors[b][0], colors[b][1], colors[b][2], 0.9f);
    }
}
