package com.soundview.app

/**
 * JNI surface to the native engine. Deliberately tiny (decision #1): lifecycle,
 * surface events, and an occasional stats poll — never per-frame data traffic.
 */
object NativeEngine {
    init {
        System.loadLibrary("soundview")
    }

    external fun start(): Boolean
    external fun stop()
    external fun surfaceCreated()
    external fun surfaceChanged(width: Int, height: Int)
    external fun drawFrame()

    /**
     * Fills [out] (size >= 9) with: momentary LUFS, short-term LUFS,
     * correlation, peak L dBFS, peak R dBFS, running flag, xrun count,
     * momentary dBFS(A), short-term dBFS(A). The two dBFS(A) values are
     * full-scale referenced; add the mic calibration offset for dB(A) SPL.
     */
    external fun getStats(out: FloatArray)

    /**
     * Phone-audio mode: marks the native ring as externally fed (stops the
     * mic stream) so [writeAudio] frames from the capture service are the
     * single producer.
     */
    external fun setExternalActive(active: Boolean)

    /** Pushes interleaved stereo float frames captured by [CaptureService]. */
    external fun writeAudio(data: FloatArray, frames: Int)

    /**
     * Per-channel input gains that undo the system audio-balance attenuation
     * on captured phone audio, so a user-side balance fix (e.g. compensating
     * uneven headphones) doesn't tilt the stereo display. Pass 1/1 to disable.
     */
    external fun setBalanceComp(gainL: Float, gainR: Float)

    /**
     * Configures the loudness module bars: mode 0 = mic (dB(A) SPL using
     * [splOffset]), 1 = phone audio (LUFS/dBFS).
     */
    external fun setLoudnessDisplay(mode: Int, splOffset: Float)

    /**
     * Pushes the config-menu options ([Settings]) to the native side:
     * multiband goniometer, heatmap mode (true = vertical solid columns by
     * level, false = horizontal ribbon gradient), waveform scroll-speed
     * multiplier (0.25–4), RGB waveform coloring, and spectrum decay (dB/s).
     */
    external fun setConfig(
        multibandStereo: Boolean,
        heatmapVertical: Boolean,
        waveformSpeed: Float,
        waveformRgb: Boolean,
        spectrumDecay: Float,
    )
}
