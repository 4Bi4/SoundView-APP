package com.soundview.app

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.setValue

/**
 * Mic SPL calibration offset in dB (decision #20). A phone mic is not a
 * calibrated measurement mic, so dB(A) SPL = A-weighted dBFS + this offset,
 * which the user trims against a reference sound-level meter.
 *
 * Default +120 dB is physically motivated: phone MEMS mics typically reach
 * full scale (0 dBFS) around a 120 dB SPL acoustic overload point, so a
 * full-scale A-weighted signal reads ~120 dB(A). Expect ±10 dB error until
 * calibrated per device.
 */
object Calibration {
    private const val PREFS = "soundview"
    private const val KEY = "spl_offset_db"
    private const val DEFAULT = 120.0f

    var offsetDb by mutableFloatStateOf(DEFAULT)
        private set

    fun load(context: Context) {
        offsetDb = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getFloat(KEY, DEFAULT)
    }

    const val MIN = 40.0f
    const val MAX = 160.0f

    fun set(context: Context, valueDb: Float) {
        offsetDb = valueDb.coerceIn(MIN, MAX)
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit().putFloat(KEY, offsetDb).apply()
    }
}
