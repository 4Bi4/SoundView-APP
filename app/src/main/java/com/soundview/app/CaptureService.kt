package com.soundview.app

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioPlaybackCaptureConfiguration
import android.media.AudioRecord
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Handler
import android.os.IBinder
import android.util.Log

/**
 * Captures other apps' playback via AudioPlaybackCapture and feeds the native
 * ring buffer. A foreground service with type mediaProjection is a platform
 * requirement for holding a MediaProjection. The service deliberately
 * survives activity pauses (user request 2026-07-19): consent is single-use,
 * so keeping the projection alive here is what lets quick app switches come
 * back without re-prompting. The activity stops the service on real teardown.
 *
 * Note: apps can opt out of playback capture (many streaming apps do), in
 * which case the capture yields silence.
 */
class CaptureService : Service() {
    companion object {
        const val EXTRA_RESULT_CODE = "result_code"
        const val EXTRA_RESULT_DATA = "result_data"
        private const val TAG = "SoundViewCapture"
        private const val CHANNEL_ID = "capture"
        private const val NOTIFICATION_ID = 1

        @Volatile
        var isRunning = false
            private set
    }

    private var projection: MediaProjection? = null
    private var record: AudioRecord? = null
    private var readThread: Thread? = null

    private val projectionCallback = object : MediaProjection.Callback() {
        override fun onStop() {
            // User revoked the projection from the system UI.
            stopSelf()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (isRunning) return START_NOT_STICKY

        val resultCode = intent?.getIntExtra(EXTRA_RESULT_CODE, Activity.RESULT_CANCELED)
            ?: Activity.RESULT_CANCELED
        @Suppress("DEPRECATION")
        val resultData = intent?.getParcelableExtra<Intent>(EXTRA_RESULT_DATA)
        if (resultCode != Activity.RESULT_OK || resultData == null) {
            stopSelf()
            return START_NOT_STICKY
        }

        startForeground(
            NOTIFICATION_ID, buildNotification(),
            ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
        )

        val manager = getSystemService(MediaProjectionManager::class.java)
        val proj = manager.getMediaProjection(resultCode, resultData)
        if (proj == null) {
            Log.e(TAG, "getMediaProjection returned null")
            stopSelf()
            return START_NOT_STICKY
        }
        proj.registerCallback(projectionCallback, Handler(mainLooper))
        projection = proj

        val config = AudioPlaybackCaptureConfiguration.Builder(proj)
            .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
            .addMatchingUsage(AudioAttributes.USAGE_GAME)
            .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
            .build()
        val format = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
            .setSampleRate(48000)
            .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
            .build()
        val rec = try {
            AudioRecord.Builder()
                .setAudioPlaybackCaptureConfig(config)
                .setAudioFormat(format)
                .setBufferSizeInBytes(48000 * 2 * 4 / 10)  // ~100 ms of stereo float
                .build()
        } catch (e: Exception) {
            Log.e(TAG, "AudioRecord build failed", e)
            stopSelf()
            return START_NOT_STICKY
        }
        if (rec.state != AudioRecord.STATE_INITIALIZED) {
            Log.e(TAG, "AudioRecord not initialized")
            rec.release()
            stopSelf()
            return START_NOT_STICKY
        }
        record = rec
        rec.startRecording()
        NativeEngine.setExternalActive(true)
        isRunning = true
        Log.i(TAG, "Playback capture started: 48000 Hz stereo float")

        readThread = Thread {
            val buf = FloatArray(960 * 2)  // 20 ms stereo chunks
            while (isRunning) {
                val n = rec.read(buf, 0, buf.size, AudioRecord.READ_BLOCKING)
                if (n > 0) NativeEngine.writeAudio(buf, n / 2) else break
            }
        }.apply {
            name = "sv-capture"
            start()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        isRunning = false
        readThread?.join(500)
        readThread = null
        record?.run {
            try { stop() } catch (_: IllegalStateException) {}
            release()
        }
        record = null
        projection?.unregisterCallback(projectionCallback)
        projection?.stop()
        projection = null
        NativeEngine.setExternalActive(false)
        Log.i(TAG, "Playback capture stopped")
        super.onDestroy()
    }

    private fun buildNotification(): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_ID, "Audio capture", NotificationManager.IMPORTANCE_LOW)
        )
        return Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setContentTitle("SoundView is analyzing phone audio")
            .build()
    }
}
