# SoundView

A lightweight, real-time audio analyzer for Android, inspired by [MiniMeters](https://minimeters.app/).

SoundView captures audio from one of two sources — the **microphone** or **phone audio** (other apps' playback) — and visualizes it through a set of modules rendered with the lowest achievable latency:

| Module | What it shows |
|---|---|
| **Waveform** | Scrolling amplitude history of the signal over time |
| **Spectrum Analyzer** | FFT-based frequency content, EQ-style, log-frequency / dB scale |
| **Stereometer** | Goniometer (Lissajous) view of stereo width + correlation meter |
| **Oscilloscope** | Triggered, "zoomed-in" waveform view with a stable trace |
| **Loudness Meter** | LUFS (momentary / short-term / integrated), dBFS peak, true peak |

## Core principles

1. **Real-time first.** Nothing on the audio path may allocate, lock, or block. Ever.
2. **Lightweight.** Small APK, low CPU/battery use, no heavyweight frameworks on the hot path.
3. **Smooth.** Visuals render at the display's native refresh rate (60–120 Hz), vsync-paced.
4. **Low latency.** Capture-to-pixel target under ~50 ms on a mid-range device.

## Documentation

- [`docs/ROADMAP.md`](docs/ROADMAP.md) — milestones and current status
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — tech stack, threading model, DSP design per module
- [`docs/DECISIONS.md`](docs/DECISIONS.md) — running log of design decisions (ADR-style)

## Status

🧪 **Working prototype** (2026-07-18): all five modules render live mic audio
at the display refresh rate. Verified on an API 35 emulator + host-side DSP
tests (`tests/run_tests.sh`), including the EBU R128 −23 LUFS reference case.
See `docs/ROADMAP.md` for what's real vs. still simplified.

## Building

Requires JDK 17+, Android SDK (platform 35, NDK 27.2, CMake 3.22).

```
./gradlew assembleDebug          # or: gradle assembleDebug
tests/run_tests.sh               # host-side DSP verification
```
