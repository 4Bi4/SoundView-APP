package com.soundview.app

import android.content.Context
import android.content.Intent
import android.provider.Settings as SystemSettings
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

enum class AudioSource { MIC, PHONE }

/**
 * Owns the current input mode (decision #14: exactly two) and starts/stops
 * whichever pipeline it needs.
 *
 * Phone audio is the default source, and its capture service deliberately
 * survives ON_PAUSE (revising decision #10 for this mode, user request
 * 2026-07-19): MediaProjection consent is single-use, so tearing the service
 * down on every focus change would re-prompt for screen-capture consent on
 * every quick app switch. The foreground service carries the projection
 * across pauses; analysis simply stalls while the renderer is paused (the
 * ring buffer drops overflow). The mic pipeline still stops on pause —
 * holding an open microphone in the background is a privacy hazard.
 */
object SourceController {
    var mode by mutableStateOf(AudioSource.PHONE)
        private set

    /**
     * True when the UI should launch the system consent dialog for phone
     * audio (cold start in PHONE mode, or the capture session died). The
     * activity observes this, calls [consentRequestLaunched], and fires the
     * MediaProjection intent.
     */
    var consentNeeded by mutableStateOf(false)
        private set

    // True once a phone-audio session has been requested (consent granted +
    // service started) and not yet torn down. Guards against the ON_RESUME
    // that fires right after the consent dialog closes, before the capture
    // service has flipped CaptureService.isRunning — without it, resume would
    // re-request consent in a loop.
    private var phoneSessionRequested = false

    // True between launching the consent dialog and its result arriving.
    // ON_RESUME can fire again while the dialog is up (or when the lifecycle
    // observer re-registers); without this it would queue a second dialog.
    private var consentInFlight = false

    fun selectMic(context: Context) {
        phoneSessionRequested = false
        consentNeeded = false
        consentInFlight = false
        mode = AudioSource.MIC
        context.stopService(Intent(context, CaptureService::class.java))
        updateBalanceComp(context)
        NativeEngine.start()
    }

    /** The activity is about to fire the consent intent. */
    fun consentRequestLaunched() {
        consentNeeded = false
        consentInFlight = true
    }

    fun onPhoneConsentGranted(context: Context, resultCode: Int, data: Intent) {
        mode = AudioSource.PHONE
        phoneSessionRequested = true
        consentNeeded = false
        consentInFlight = false
        NativeEngine.stop()  // never two producers on the SPSC ring
        updateBalanceComp(context)
        val intent = Intent(context, CaptureService::class.java)
            .putExtra(CaptureService.EXTRA_RESULT_CODE, resultCode)
            .putExtra(CaptureService.EXTRA_RESULT_DATA, data)
        context.startForegroundService(intent)
    }

    /** Consent dialog dismissed/denied: fall back to the microphone. */
    fun onPhoneConsentDenied(context: Context) {
        selectMic(context)
    }

    /**
     * Undo the system audio-balance setting on captured phone audio. Users
     * with uneven headphones shift Accessibility → audio balance, and that
     * attenuation is baked into playback capture, tilting the goniometer.
     * Reading the setting back lets us apply the inverse gain so the display
     * shows the source material.
     *
     * AudioFlinger (audio_utils::Balance) attenuates one channel — for
     * master_balance b, the quieter side gets the curve x·(x+0.2) with
     * x = 1−|b|, normalized by curve(1) = 1.2 (curve verified against
     * android-13 system/media/audio_utils/Balance.{h,cpp}; a plain linear
     * 1−|b| model leaves a visible residual tilt). Boost capped at 12 dB;
     * ROMs storing balance elsewhere read 0 and become a no-op. Mic input
     * plays back nothing, so it gets 1/1.
     */
    private fun updateBalanceComp(context: Context) {
        var gainL = 1.0f
        var gainR = 1.0f
        if (mode == AudioSource.PHONE) {
            val balance = try {
                SystemSettings.System.getFloat(context.contentResolver, "master_balance", 0f)
            } catch (_: Exception) {
                0f
            }
            val x = 1.0f - kotlin.math.abs(balance)
            val gain = (x * (x + 0.2f) / 1.2f).coerceAtLeast(0.25f)  // ≤ 12 dB boost
            if (balance > 0f) gainL = 1.0f / gain
            if (balance < 0f) gainR = 1.0f / gain
        }
        NativeEngine.setBalanceComp(gainL, gainR)
    }

    fun onResume(context: Context) {
        updateBalanceComp(context)
        when (mode) {
            AudioSource.MIC -> NativeEngine.start()
            AudioSource.PHONE -> {
                if (!CaptureService.isRunning && !phoneSessionRequested && !consentInFlight) {
                    // Cold start, or the session died while backgrounded
                    // (service killed / projection revoked). Ask again.
                    consentNeeded = true
                }
                // Otherwise the live service carried the projection across
                // the pause — nothing to restart.
            }
        }
    }

    fun onPause(context: Context) {
        if (mode == AudioSource.MIC) {
            // Foreground-only for the mic (decision #10).
            NativeEngine.stop()
        }
        // PHONE mode: leave the capture service (and its projection) alive.
    }

    /** Full teardown — activity is going away for real. */
    fun shutdown(context: Context) {
        phoneSessionRequested = false
        consentNeeded = false
        context.stopService(Intent(context, CaptureService::class.java))
        NativeEngine.stop()
    }
}
