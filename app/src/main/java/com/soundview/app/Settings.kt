package com.soundview.app

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.io.File

/**
 * User-facing display options from the config menu, persisted as a plain
 * key=value text file in the app's files dir (settings.txt) so they survive
 * restarts and stay human-readable/editable.
 */
object Settings {
    private const val FILE = "settings.txt"

    const val SPEED_MIN = 0.25f
    const val SPEED_MAX = 4.0f
    const val DECAY_MIN = 10.0f
    const val DECAY_MAX = 240.0f

    var multibandStereo by mutableStateOf(true)
        private set
    /**
     * Heatmap mode, named after what the user sees: true = solid vertical
     * columns colored by level, false (default) = horizontal ribbon gradient.
     */
    var heatmapVertical by mutableStateOf(false)
        private set
    /** Spectrum release rate in dB/s (uniform across all frequencies). */
    var spectrumDecay by mutableFloatStateOf(35.0f)
        private set
    var waveformRgb by mutableStateOf(true)
        private set
    var waveformSpeed by mutableFloatStateOf(1.0f)
        private set

    fun load(context: Context) {
        val f = File(context.filesDir, FILE)
        if (!f.exists()) return
        runCatching {
            f.readLines().forEach { line ->
                val (key, value) = line.split('=', limit = 2).takeIf { it.size == 2 }
                    ?: return@forEach
                when (key.trim()) {
                    "multiband_stereo" -> multibandStereo = value.trim() == "1"
                    "heatmap_mode" -> heatmapVertical = value.trim() == "vertical"
                    "spectrum_decay" -> value.trim().toFloatOrNull()?.let {
                        spectrumDecay = it.coerceIn(DECAY_MIN, DECAY_MAX)
                    }
                    "waveform_rgb" -> waveformRgb = value.trim() == "1"
                    "waveform_speed" -> value.trim().toFloatOrNull()?.let {
                        waveformSpeed = it.coerceIn(SPEED_MIN, SPEED_MAX)
                    }
                }
            }
        }
    }

    fun setMultibandStereo(context: Context, enabled: Boolean) {
        multibandStereo = enabled
        save(context)
    }

    fun setHeatmapVertical(context: Context, vertical: Boolean) {
        heatmapVertical = vertical
        save(context)
    }

    /** [persist] false while a slider drag is in flight; true when it settles. */
    fun setSpectrumDecay(context: Context, dbPerSec: Float, persist: Boolean = true) {
        spectrumDecay = dbPerSec.coerceIn(DECAY_MIN, DECAY_MAX)
        if (persist) save(context)
    }

    fun setWaveformRgb(context: Context, enabled: Boolean) {
        waveformRgb = enabled
        save(context)
    }

    /** [persist] false while a slider drag is in flight; true when it settles. */
    fun setWaveformSpeed(context: Context, speed: Float, persist: Boolean = true) {
        waveformSpeed = speed.coerceIn(SPEED_MIN, SPEED_MAX)
        if (persist) save(context)
    }

    private fun save(context: Context) {
        runCatching {
            File(context.filesDir, FILE).writeText(
                buildString {
                    appendLine("multiband_stereo=${if (multibandStereo) 1 else 0}")
                    appendLine("heatmap_mode=${if (heatmapVertical) "vertical" else "horizontal"}")
                    appendLine("spectrum_decay=$spectrumDecay")
                    appendLine("waveform_rgb=${if (waveformRgb) 1 else 0}")
                    appendLine("waveform_speed=$waveformSpeed")
                }
            )
        }
    }
}
