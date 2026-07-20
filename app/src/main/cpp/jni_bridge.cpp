#include <jni.h>

#include "audio_engine.h"
#include "dsp/processor.h"
#include "renderer.h"

// Single engine/processor/renderer per process. Threading contract:
// - start/stop/getStats: UI thread
// - surfaceCreated/surfaceChanged/drawFrame: GLSurfaceView's GL thread
// - the Oboe callback only touches gEngine.ring (lock-free SPSC)
namespace {
AudioEngine gEngine;
Processor gProcessor;
Renderer gRenderer;
}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_soundview_app_NativeEngine_start(JNIEnv*, jobject) {
    if (!gProcessor.configured()) {
        gProcessor.configure(AudioEngine::kSampleRate);
    }
    return gEngine.start() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_stop(JNIEnv*, jobject) {
    gEngine.stop();
    gEngine.setExternalActive(false);
}

// Phone-audio mode: the capture service pushes AudioPlaybackCapture frames
// here (Java AudioRecord is the only API that supports playback capture).
JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_setExternalActive(JNIEnv*, jobject, jboolean active) {
    if (active) {
        gEngine.stop();  // never two producers on the SPSC ring
        if (!gProcessor.configured()) {
            gProcessor.configure(AudioEngine::kSampleRate);
        }
    }
    gEngine.setExternalActive(active);
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_writeAudio(JNIEnv* env, jobject,
                                               jfloatArray data, jint frames) {
    // Single writer thread (the capture service's read loop), so one static
    // scratch buffer is safe.
    static float scratch[16384];
    jint count = frames * 2;
    if (count > 16384) count = 16384;
    if (count <= 0) return;
    env->GetFloatArrayRegion(data, 0, count, scratch);
    gEngine.ring.write(scratch, static_cast<size_t>(count));
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_setLoudnessDisplay(JNIEnv*, jobject, jint mode, jfloat splOffset) {
    gRenderer.setLoudnessDisplay(mode, splOffset);
}

// Config-menu options: display modes live in the renderer; waveform scroll
// speed and spectrum decay reach into the analyzers (atomics, safe from the
// UI thread).
JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_setConfig(JNIEnv*, jobject, jboolean multibandStereo,
                                              jboolean heatmapVertical, jfloat waveformSpeed,
                                              jboolean waveformRgb, jfloat spectrumDecay) {
    gRenderer.setConfig(multibandStereo, heatmapVertical, waveformRgb);
    gProcessor.waveform.setSpeed(waveformSpeed);
    gProcessor.spectrum.setDecay(spectrumDecay);
}

// Inverse of the system output-balance attenuation (phone-audio mode only;
// the UI passes 1/1 for mic).
JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_setBalanceComp(JNIEnv*, jobject, jfloat gainL, jfloat gainR) {
    gProcessor.setBalanceComp(gainL, gainR);
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_surfaceCreated(JNIEnv*, jobject) {
    gRenderer.onSurfaceCreated();
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_surfaceChanged(JNIEnv*, jobject, jint width, jint height) {
    gRenderer.onSurfaceChanged(width, height);
}

JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_drawFrame(JNIEnv*, jobject) {
    gProcessor.drainAndProcess(gEngine.ring);
    gRenderer.drawFrame(gProcessor);
}

// out[0] = momentary LUFS, out[1] = short-term LUFS, out[2] = correlation,
// out[3] = peak L dBFS, out[4] = peak R dBFS, out[5] = running, out[6] = xruns,
// out[7] = momentary dBFS(A), out[8] = short-term dBFS(A)
// (dBFS(A) is full-scale referenced; the UI adds a calibration offset for SPL)
JNIEXPORT void JNICALL
Java_com_soundview_app_NativeEngine_getStats(JNIEnv* env, jobject, jfloatArray out) {
    float stats[9] = {
            gProcessor.loudness.momentaryLufs(),
            gProcessor.loudness.shortTermLufs(),
            gProcessor.stereo.correlation(),
            gProcessor.loudness.peakDb(0),
            gProcessor.loudness.peakDb(1),
            gEngine.running() ? 1.0f : 0.0f,
            static_cast<float>(gEngine.xrunCount()),
            gProcessor.loudness.momentaryDbaFs(),
            gProcessor.loudness.shortTermDbaFs(),
    };
    const jsize len = env->GetArrayLength(out);
    env->SetFloatArrayRegion(out, 0, len < 9 ? len : 9, stats);
}

}  // extern "C"
