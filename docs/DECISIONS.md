# SoundView — Design Decision Log

Short ADR-style entries. Newest at the bottom. When a decision is revisited,
mark the old entry **Superseded by #N** rather than deleting it.

---

## #1 — Native C++ core for audio + DSP (not pure Kotlin)
**Date:** 2026-07-18 · **Status:** Accepted

Kotlin/ART garbage collection can pause threads at unpredictable times, which
is fatal for a real-time audio callback and harmful for a 120 Hz render loop.
The NDK path also gives us Oboe, NEON SIMD, and C FFT libraries directly.
**Cost:** JNI boundary complexity, two-language project. Mitigated by keeping
the JNI surface tiny (lifecycle + settings only, nothing per-frame).

## #2 — Oboe for audio input (not raw AAudio or Java AudioRecord)
**Date:** 2026-07-18 · **Status:** Accepted

Oboe wraps AAudio (with MMAP exclusive low-latency path) and transparently
falls back to OpenSL ES on older/broken devices, and encodes years of
device-specific workarounds we don't want to rediscover. Java `AudioRecord`
adds latency and puts the callback in managed code (see #1).

## #3 — OpenGL ES 3.0 for visualization (not Compose Canvas, not Vulkan)
**Date:** 2026-07-18 · **Status:** Accepted

- Compose Canvas: fine for static UI, but redrawing thousands of line segments
  + point clouds with glow/decay at 120 Hz through the UI toolkit invites
  jank and ties rendering to the main thread's recomposition machinery.
- Vulkan: maximum control but large complexity cost; our scenes are trivially
  simple for a GPU. GL ES 3.0 is universally supported at API 29+.
- Decision: dedicated GL render thread on a `SurfaceView`; Compose renders
  only chrome. Revisit Vulkan only if GL becomes a measured bottleneck
  (unlikely).

## #4 — pffft for FFT (not kissFFT, Ne10, or FFTW)
**Date:** 2026-07-18 · **Status:** Accepted

pffft is a single-file, BSD-like-licensed, NEON-optimized FFT that benchmarks
at or near the top for power-of-two real FFTs in our size range (1k–8k).
kissFFT is simpler but measurably slower; Ne10 is heavier and stale; FFTW is
GPL (license problem for a store app). Swappable behind a thin wrapper anyway.

## #5 — Min SDK 29 (Android 10)
**Date:** 2026-07-18 · **Status:** Accepted

`AudioPlaybackCapture` (analyzing other apps' audio — a headline feature)
requires API 29. AAudio is mature by 29, and 29+ covers the vast majority of
active devices in 2026. Supporting 26–28 would mean maintaining a
mic-only mode on the buggiest AAudio generation for a small user slice.

## #6 — Jetpack Compose for UI chrome
**Date:** 2026-07-18 · **Status:** Accepted

All non-realtime UI (settings, navigation, permission flows, layout editing)
uses Compose. It never touches the hot path — the GL `SurfaceView` is hosted
inside the Compose tree via `AndroidView`. Standard, productive, and the
performance-sensitive parts are explicitly outside it.

## #7 — Lock-free SPSC ring buffer + snapshot triple-buffering between threads
**Date:** 2026-07-18 · **Status:** Accepted

Audio callback → DSP thread: single-producer/single-consumer ring buffer with
atomic indices; overrun policy is "overwrite oldest" (an analyzer prefers
fresh data over completeness). DSP → render: fixed-size result snapshots
published by atomic pointer flip (triple buffer), so the render thread always
reads a coherent, latest-available frame without blocking anyone. No mutexes
anywhere on the audio or render path.

## #8 — Unprocessed mic source
**Date:** 2026-07-18 · **Status:** Accepted

Default input preset is `VOICE_UNPROCESSED` (fallback `MIC`) to disable AGC,
noise suppression, and echo cancellation. A measurement tool must see the raw
signal; the default voice-call processing would visibly corrupt every module
(pumping levels, vanished noise floor).

## #9 — DSP runs on its own thread, not in the audio callback
**Date:** 2026-07-18 · **Status:** Accepted

Even though FFTs are fast, doing analysis inside the audio callback risks
xruns on thermal throttling or big FFT sizes, and couples analysis cadence to
burst size. The callback only copies into the ring buffer; a dedicated
high-priority (but not RT) DSP thread does all analysis. Latency cost is
sub-millisecond; robustness gain is large.

## #10 — Foreground-only operation (no background metering)
**Date:** 2026-07-18 · **Status:** Accepted

The app analyzes audio only while it is open and visible. When the activity
leaves the foreground, capture and DSP stop; they resume on return. This
avoids battery drain, background-mic privacy concerns, and notification/
service UX complexity. Note: MediaProjection-based playback capture (M7)
still requires a `mediaProjection` foreground service *while capturing* —
that's a platform requirement, not background operation; the service stops
when the app is backgrounded.

## #11 — Portrait-first, responsive to landscape and split-screen
**Date:** 2026-07-18 · **Status:** Accepted

Primary design target is portrait phone use (modules stacked vertically).
The app must remain fully usable in landscape and in split-screen/free-form
windows: `resizeableActivity` stays enabled, no fixed orientation lock, and
the module layout system is driven by available surface size (reflowing the
module grid), not by orientation flags. Consequence for the renderer: surface
resize/recreate must be cheap and glitch-free, and module layouts are defined
in relative terms (weights/fractions), never absolute pixels.

## #12 — Multi-resolution FFT for the spectrum analyzer
**Date:** 2026-07-18 · **Status:** Accepted

A single FFT can't serve a log frequency axis well: sized for bass resolution
it smears transients in the highs; sized for responsiveness it has almost no
low-end resolution. Ship the spectrum module with parallel FFTs on the same
stream — e.g. 8192 points covering the lows, 2048 for the mids, 512 for the
highs — each windowed and hopped independently, stitched with crossfaded
seams on the shared log axis. Costs roughly 2–3× the FFT CPU of a single
transform, which is still small; pffft at these sizes is microseconds.
Constant-Q remains in the backlog as a possible future alternative, not a
requirement.

**Revised 2026-07-18 (#19):** four bands, not three — `32768 / 8192 / 2048 /
512` with crossovers at 160 / 640 / 3500 Hz, and display columns doubled to
480. The 32768-point sub-bass FFT gives 1.46 Hz bins (vs 5.86 at 8192), which
resolves individual bass notes — verified by a regression test separating two
tones 8 Hz apart. Cost measured at ~320 µs/frame for all four FFTs (host),
~2% of a 60 Hz budget; on-device shows 0 missed vsyncs. Tradeoff: the 32768
window is ~0.68 s, so the sub-bass band responds slowly in time — acceptable
because low frequencies need many cycles to resolve at all, and only the
lowest columns read that band. History buffer grew to 65536 to hold it.
Crossfaded seams between bands are still a TODO (currently a hard switch).

## #13 — Free app, no monetization, personal distribution
**Date:** 2026-07-18 · **Status:** Accepted

SoundView is free, with no in-app purchases, ads, accounts, or payment paths
of any kind, and no Play Store distribution planned (personal/sideload use).
This removes store-listing work from M9 (replaced by a signed release APK)
and relaxes third-party license constraints — though we stay with permissive
licenses anyway (see #4) to keep options open.

## #14 — Exactly two input modes: microphone and phone audio
**Date:** 2026-07-18 · **Status:** Accepted

The source switcher offers only **Microphone** (unprocessed mic input, see #8)
and **Phone audio** (AudioPlaybackCapture of other apps, see M7). No device
picker, no explicit USB-audio-interface support — in mic mode we read the
system's default input, so OS-routed devices (wired headsets, USB mics) work
implicitly, but SoundView never manages devices itself. Keeps the UI to a
single two-state toggle and removes a whole class of routing edge cases.

## #15 — Prototype simplifications: GLSurfaceView + DSP on the render thread
**Date:** 2026-07-18 · **Status:** Accepted (revisit at M9)

Two pragmatic deviations from the target architecture for the first prototype:

1. **`GLSurfaceView` instead of a hand-rolled native EGL thread.** It handles
   EGL setup, context loss, resize, and lifecycle for free; the cost is one
   trivial JNI call per frame. Swap for a native `SurfaceView`+EGL thread
   only if profiling shows a reason.
2. **Analysis runs on the GL thread, not a dedicated DSP thread** (softens #9).
   Each frame, the render thread drains the ring buffer, updates all
   analyzers, then draws. Analysis cadence = display cadence, which is
   exactly what an analyzer wants; total DSP cost per frame is tens of
   microseconds. The audio callback contract (copy-only, lock-free) is
   unchanged. Revisit if a module ever needs analysis faster than vsync or
   heavy enough to threaten frame time.

## #16 — Stream locked to 48 kHz
**Date:** 2026-07-18 · **Status:** Accepted

The Oboe input stream requests 48 kHz with medium-quality resampling allowed.
On 48 kHz devices (nearly all) this is a no-op; elsewhere Oboe resamples.
In exchange, every piece of DSP (K-weighting biquad constants, FFT bin maps,
block sizes) assumes one fixed rate — less code, fewer bugs, exact BS.1770
coefficients.

## #17 — Chrome as layout rows; modules never under the stats bar
**Date:** 2026-07-18 · **Status:** Accepted

The UI is a vertical `Column`: a top bar (title + MIC/PHONE AUDIO source
chips), the GL surface in a `weight(1)` slot, and a bottom stats bar
(LUFS / correlation / peak). The GL surface only ever occupies the middle
slot, so module graphics can't be drawn under the chrome. This replaces the
earlier approach where the stats row was an overlay floating on top of the GL
surface and covered the bottom modules. Stats bar uses
`navigationBarsPadding()` so it clears the gesture pill.

## #18 — Phone-audio capture: single-use consent, resume race guard
**Date:** 2026-07-18 · **Status:** Accepted

Playback capture (M7) is implemented as a `mediaProjection` foreground
service feeding the native ring via `NativeEngine.writeAudio` (Java
`AudioRecord` is the only API that supports `AudioPlaybackCapture`; Oboe
cannot). Two behaviors worth pinning down:

- **MediaProjection consent is single-use per session.** We don't try to
  persist or silently re-acquire it. Backgrounding the app tears the session
  down (foreground-only, #10); returning to the foreground falls back to MIC
  rather than re-prompting in a loop.
- **Resume race guard.** The consent dialog pauses our activity, so `ON_RESUME`
  fires immediately after the grant — before the capture service has flipped
  its `isRunning` flag. A `phoneSessionRequested` flag in `SourceController`
  bridges that gap so resume doesn't wrongly conclude the session died and
  revert the UI to MIC. (Found and fixed during on-device testing 2026-07-18.)

## #20 — Mode-dependent loudness units: dB(A) SPL for mic, LUFS for phone audio
**Date:** 2026-07-18 · **Status:** Accepted

The loudness readout depends on the source, because the two sources are
physically different kinds of signal:

- **MIC → dB(A) SPL.** For real-world sound, LUFS is the wrong unit — its "FS"
  is full-scale-referenced to a *digital* signal, which is why it's always
  negative. The real-world standard is A-weighted sound pressure level, dB(A),
  what physical sound-level meters report. The analyzer runs an IEC 61672
  A-weighting filter (built by bilinear transform in `LoudnessAnalyzer`,
  verified against the reference curve to <0.6 dB from 63 Hz–8 kHz; the top
  octave rolls off faster due to bilinear warping near Nyquist, within IEC's
  wide HF tolerance and acoustically negligible).
- **PHONE AUDIO → LUFS / dBFS.** Here the input genuinely *is* a digital
  full-scale stream, so LUFS is exactly the right, meaningful unit. Unchanged.

**Calibration.** A phone mic is not a calibrated measurement mic, so absolute
dB(A) SPL is impossible without a reference. The analyzer outputs an A-weighted
level referenced to full scale (1 kHz FS sine = 0 dBFS(A)); the UI adds a
user-adjustable calibration offset (persisted; default +120 dB, motivated by a
typical ~120 dB SPL acoustic overload point). The user trims it against a known
sound-level meter. Numbers may be ±10 dB off until calibrated — this is
inherent to uncalibrated phone mics, not a defect.

The calibration UI is just the number ("cal 120") in the stats bar; tapping it
reveals a vertical fader (a Compose `Popup`) you drag up/down to set the offset,
and tapping anywhere else dismisses it. The LOUDNESS module bars are also
mode-aware: in mic mode they show calibrated dB(A) SPL on a 20–110 dB(A) scale
(so they track the fader), in phone-audio mode LUFS/dBFS on −60..0. The native
renderer is told the mode+offset via `NativeEngine.setLoudnessDisplay`. The spectrum's log axis is labeled with
100 Hz / 1 kHz / 10 kHz marks (brighter grid lines in `renderer.cpp`, text in
the Compose `ModuleLabels` overlay).

---

## Open questions (to be decided when relevant)
- *(none currently — resolved questions were promoted to entries above)*
