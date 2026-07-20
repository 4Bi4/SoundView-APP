# SoundView — Architecture & Tech Stack

## 1. Tech stack summary

| Layer | Choice | Why |
|---|---|---|
| App shell / UI chrome | **Kotlin + Jetpack Compose** | Modern default for Android UI; only used for non-realtime chrome (settings, navigation, permissions) |
| Audio + DSP core | **C++20 via NDK** | No GC pauses on the hot path, SIMD (NEON), direct access to Oboe |
| Audio I/O | **[Oboe](https://github.com/google/oboe)** | Google's C++ low-latency audio library; uses AAudio (MMAP exclusive mode where available), falls back to OpenSL ES on old devices |
| Visualization rendering | **OpenGL ES 3.0** on a dedicated render thread (`SurfaceView`) | Only way to reliably hit 60–120 fps with thousands of points/lines while staying off the UI toolkit |
| FFT | **pffft** | Tiny (~1 file), permissive license, NEON-optimized, among the fastest for our sizes (1k–8k) |
| Build | Gradle (Kotlin DSL) + CMake for native code | Standard NDK setup |
| Min SDK | **API 29 (Android 10)** | Required for AudioPlaybackCapture; AAudio mature; covers the vast majority of active devices |

## 2. High-level dataflow

```
┌──────────────────┐   lock-free    ┌──────────────┐   published     ┌───────────────┐
│  Audio callback   │   SPSC ring    │  DSP thread   │   snapshots     │  Render thread │
│  (Oboe, RT prio)  │──────────────▶│  (FFT, LUFS,  │───────────────▶│  (OpenGL ES,   │
│  read mic/capture │    buffer      │  peaks, corr) │  (triple-buffer │   vsync-paced) │
└──────────────────┘                └──────────────┘   / seqlock)    └───────────────┘
                                                                            │
                                            Kotlin/Compose UI chrome ◀──────┘ (overlay)
```

Three threads, three rules:

1. **Audio callback** (managed by Oboe, real-time priority): copies samples into a
   lock-free single-producer/single-consumer ring buffer. Nothing else. No
   allocation, no locks, no logging, no JNI calls.
2. **DSP thread**: drains the ring buffer, runs all analysis (FFT, loudness
   filters, peak decimation, correlation), and publishes fixed-size result
   snapshots via triple buffering (write to a free slot, atomically flip a
   pointer — readers never block writers and vice versa).
3. **Render thread**: owns the EGL context on a `SurfaceView` surface. Each
   vsync it grabs the latest snapshot from every module and draws. Paced by
   `Choreographer`/EGL so we render exactly once per display frame (60–120 Hz).

Compose hosts the `SurfaceView` and draws chrome (labels, buttons, settings)
around/over it. Module layout (which meters are visible, their arrangement) is
plain data passed down to the render thread.

## 3. Audio input

### Sources
Exactly two input modes (decision #14):

- **Microphone** — default source. Use `VOICE_UNPROCESSED` (falling back to
  `MIC`) to bypass AGC, noise suppression, and echo cancellation — we want the
  raw signal, not a phone-call-tuned one.
- **Phone audio** (`AudioPlaybackCapture`, API 29+) — analyze what other apps
  are playing. Requires a MediaProjection consent dialog, and apps can opt out
  of being captured (many streaming apps do). This is the killer feature for a
  MiniMeters-style tool, so it's high priority despite the caveats.

No explicit device management beyond that: in microphone mode we simply read
the system's current default input, so if the OS routes a wired headset or
USB mic as the input device it works implicitly — but there is no device
picker and no dedicated USB-interface support.

### Latency strategy
- Request `PerformanceMode::LowLatency` + `SharingMode::Exclusive` from Oboe →
  AAudio MMAP path where the device supports it.
- Use the device's native sample rate and burst size (`FramesPerBurst`) to stay
  on the FAST mixer path — never force a sample rate that triggers resampling.
- Keep the ring buffer small (a few bursts) — for an analyzer, dropped old data
  is better than latency. Overruns overwrite; the DSP thread tolerates gaps.
- Realistic budget on a good device: ~10–20 ms input latency + ≤1 frame of
  analysis + 1 frame of render ≈ 30–50 ms capture-to-pixel.

## 4. Module DSP design

All modules consume `float` samples at the stream's native rate (typically 48 kHz).

### 4.1 Waveform display
- Min/max **peak decimation**: for each display column, store the min and max
  sample over its time slice; draw as a vertical line pair. Cheap, alias-free.
- Ring buffer of decimated columns; scrolls left. Window length user-adjustable
  (~1–20 s).

### 4.2 Spectrum analyzer
- **Multi-resolution FFT** (see decision #12): parallel windowed FFTs on the
  same stream — large (~8192) for the low band, medium (~2048) for the mids,
  small (~512) for the highs — so the log axis gets real bass resolution
  *and* snappy treble response. Bands are stitched with short crossfades at
  the seam frequencies.
- Hann window default (Blackman–Harris option for lower leakage); each FFT
  hops independently with ≥50% overlap so the display updates every frame.
- Magnitude → dB, mapped to a **log frequency axis** (20 Hz – 20 kHz).
- Per-bin smoothing: fast attack, slower exponential release (classic analyzer
  feel), optional peak-hold trace and slope tilt (e.g. +4.5 dB/oct) so pink
  noise reads flat.

### 4.3 Oscilloscope
- Short window (a few ms – ~100 ms) with **triggering** for a stable trace:
  rising zero-crossing with hysteresis, level-adjustable.
- Stretch goal: pitch-tracked trigger (autocorrelation-based) so periodic
  signals lock to exactly N cycles like MiniMeters does.

### 4.4 Stereometer
- **Goniometer**: plot (L, R) pairs rotated 45° (i.e. mid/side axes) as a
  point cloud / connected trace with decay. Rendered as GL points with additive
  blending + fade-out shader — this is where GL really pays off.
- **Correlation meter**: Pearson correlation of L/R over a sliding window
  (~300 ms), displayed −1…+1 with slew limiting.

### 4.5 Loudness meter
- **ITU-R BS.1770-4**: K-weighting (two fixed biquads), mean-square over
  gated blocks.
  - Momentary: 400 ms window.
  - Short-term: 3 s window.
  - Integrated: gated (−70 LUFS absolute, −10 LU relative) — needs start/reset.
- **True peak**: 4× oversampling (polyphase FIR) per BS.1770 Annex 2.
- Also plain dBFS sample peak and RMS bars with peak-hold.
- Validate against reference files (EBU R128 test set) before trusting numbers.

## 5. Rendering design

- One fullscreen GL surface; each module renders into its assigned viewport
  rectangle (scissor + viewport per module). A simple layout tree maps modules
  to rectangles; Compose only edits that layout data.
- Layout rectangles are expressed as fractions of the surface, and the layout
  reflows on surface size changes — portrait is the primary design, but
  landscape and split-screen/free-form windows must work without glitches
  (decision #11). Surface resize is a first-class event, not an edge case.
- Persistent VBOs sized at init; per-frame updates via `glBufferSubData` (or
  mapped buffers). No per-frame allocation in steady state.
- Shaders kept trivial (colored lines/points/quads); visual polish (glow,
  decay) done with cheap tricks: additive blending, feedback textures.
- `SurfaceView` over `TextureView` (composited by the system compositor, one
  copy less). Handle surface size changes and 90/120 Hz displays via
  `Choreographer` frame callbacks.

## 6. Project structure (planned)

```
soundview_app/
├── app/                      # Android app module (Kotlin, Compose)
│   └── src/main/
│       ├── java/...          # UI chrome, permissions, settings, JNI bindings
│       └── cpp/              # native core
│           ├── audio/        # Oboe streams, ring buffer, source selection
│           ├── dsp/          # fft wrapper, filters, per-module analyzers
│           ├── render/       # EGL/GL context, module renderers, layout
│           └── third_party/  # pffft, etc. (vendored)
├── docs/
└── ...
```

JNI surface stays minimal: start/stop engine, select source, push layout &
settings, query occasional non-realtime state. No per-frame JNI traffic.
