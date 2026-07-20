# SoundView — Roadmap

Status legend: ⬜ not started · 🟨 in progress · ✅ done

> **2026-07-18:** first prototype pass built M0–M6 in simplified form in one
> shot (see decision #15 for the shortcuts taken). Statuses below reflect
> what the prototype actually covers; unchecked bullets inside a 🟨 milestone
> are the remaining gaps.

## M0 — Project scaffolding ✅
- Android project: Kotlin, Compose, NDK/CMake wired up, min SDK 29.
- Vendored pffft; Oboe via Maven prefab. GL surface inside a Compose screen,
  continuous render at display rate.
- **Exit criteria:** app installs and shows a vsync-paced GL animation. ✅
  (verified on API 35 emulator, 2026-07-18)

## M1 — Audio engine core 🟨
- ✅ Oboe input stream (mic, UNPROCESSED), low-latency/exclusive with fallbacks,
  locked to 48 kHz (decision #16).
- ✅ Lock-free SPSC ring buffer; analysis drains it on the GL thread (#15).
- ✅ Mic permission flow; engine strictly foreground-only (decision #10).
- ⬜ Debug overlay: burst size, callback timing, ring fill level, xrun count
  (xruns are counted natively and exposed via getStats, just not displayed).
- ⬜ **Remaining exit criteria:** 30+ min soak on real hardware, systrace pass.

## M2 — Waveform module 🟨
- ✅ Min/max peak decimation, scrolling GL renderer (~8 s window).
- ⬜ Adjustable time window; CPU baseline measurement on real hardware.

## M3 — Spectrum analyzer 🟨
- ✅ pffft, Hann window, **multi-resolution FFT** — 4 bands 32768/8192/2048/512,
  480 display columns (decisions #12/#19).
- ✅ Log-frequency / dB display, attack/release smoothing, peak hold, +4.5 dB/oct tilt.
- ✅ Verified by host DSP tests (`tests/`): 60 Hz, 1 kHz, 10 kHz sines peak at
  the correct column; level accurate to <0.5 dB; digital silence draws nothing
  (no phantom tilt ramp); two bass tones 8 Hz apart resolve as separate peaks.
- ✅ Log-axis frequency labels (100 Hz / 1 kHz / 10 kHz).
- ⬜ Crossfaded seams between bands (currently hard switch); FFT size setting;
  pink-noise visual check on hardware.

## M4 — Oscilloscope 🟨
- ✅ Rising zero-crossing trigger with hysteresis (host-test verified).
- ⬜ Adjustable trigger level and window length.

## M5 — Stereometer 🟨
- ✅ Goniometer (45°-rotated point cloud, additive blending) + correlation bar.
- ✅ Exit criteria verified in host tests: identical channels → +1.00 corr,
  inverted → −1.00 corr.
- ⬜ Real stereo content end-to-end (arrives with playback capture, M7).

## M6 — Loudness meter 🟨
- ✅ BS.1770-4 K-weighting, momentary (400 ms) + short-term (3 s) LUFS,
  sample peak with hold/decay; bars + numeric readouts.
- ✅ EBU R128 reference case verified: 997 Hz @ −23 dBFS reads −23.00 LUFS.
- ✅ Real-world **dB(A) SPL** for the mic source (IEC 61672 A-weighting,
  verified against the reference curve) with user calibration offset; LUFS
  kept for phone audio (decision #20). Units switch with the source.
- ⬜ Integrated (gated) loudness with reset; true peak (4× oversampling).

## M7 — App playback capture ✅
- ✅ AudioPlaybackCapture via MediaProjection consent flow; source switcher is
  a two-state toggle, MIC / PHONE AUDIO (decisions #14, #18).
- ✅ `mediaProjection` foreground service feeding the native ring buffer.
- ✅ Single-use consent + resume race guard (decision #18).
- **Exit criteria met:** verified on-device 2026-07-18 in split-screen next to
  a media app — all modules show true stereo internal audio (goniometer wide,
  corr ~+0.1 vs the mono mic's +1.0). Foreground-only teardown works.

## M8 — Layout & settings 🟨
- ✅ Top-bar chrome with source switcher; stats bar in its own row, no overlap
  (decision #17).
- ✅ Responsive layout (decision #11): portrait-first stacking with reflow for
  landscape and split-screen (verified on-device 2026-07-18).
- ⬜ Module grid: show/hide, resize, rearrange modules (MiniMeters-style).
- ⬜ Per-module settings surfaces, persisted (DataStore); color themes.
- **Remaining exit criteria:** user can build their own meter layout and it
  persists.

## M9 — Performance pass & release prep ⬜
- Profile on a low-end and high-end device (systrace/perfetto, GPU profiler).
- Battery/thermal soak test; APK size audit.
- Polish: app icon, onboarding for permissions.
- Signed release APK for sideloading (decision #13: free app, no store
  distribution, no monetization of any kind).
- **Exit criteria:** hits the README's principles measurably; signed release
  APK installs and runs clean.

## Later / ideas backlog
- Pitch-tracked oscilloscope trigger (MiniMeters-style cycle lock).
- Constant-Q spectrum as an alternative to multi-resolution FFT; octave-band
  display option; spectrogram module.
- Adjustable FFT window functions, decay rates, and other analyzer options.
- MIDI-controlled or shareable layout presets.
- Desktop-class extras: VU meter, spectrogram history export.
