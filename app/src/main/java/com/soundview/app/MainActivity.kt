package com.soundview.app

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.opengl.GLSurfaceView
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Button
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.window.Popup
import androidx.compose.ui.window.PopupProperties
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlinx.coroutines.delay

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme(colorScheme = darkColorScheme()) {
                SoundViewApp()
            }
        }
    }
}

private val BgColor = Color(0xFF0A0A0F)
private val DimText = Color(0xFF8A8A99)
private val Accent = Color(0xFF4DE0B3)

@Composable
fun SoundViewApp() {
    val context = LocalContext.current
    LaunchedEffect(Unit) {
        Calibration.load(context)
        Settings.load(context)
    }
    var hasPermission by remember {
        mutableStateOf(
            ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) ==
                PackageManager.PERMISSION_GRANTED
        )
    }
    val launcher = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted -> hasPermission = granted }

    LaunchedEffect(Unit) {
        if (!hasPermission) launcher.launch(Manifest.permission.RECORD_AUDIO)
    }

    Box(Modifier.fillMaxSize().background(BgColor)) {
        if (hasPermission) {
            AnalyzerScreen()
        } else {
            Column(
                modifier = Modifier.align(Alignment.Center),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(16.dp)
            ) {
                Text("SoundView needs microphone access to analyze audio.", color = DimText)
                Button(onClick = { launcher.launch(Manifest.permission.RECORD_AUDIO) }) {
                    Text("Grant microphone access")
                }
            }
        }
    }
}

@Composable
fun AnalyzerScreen() {
    val context = LocalContext.current
    var glView by remember { mutableStateOf<GLSurfaceView?>(null) }

    val consentLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        val data = result.data
        if (result.resultCode == Activity.RESULT_OK && data != null) {
            SourceController.onPhoneConsentGranted(context, result.resultCode, data)
        } else {
            SourceController.onPhoneConsentDenied(context)
        }
    }

    // Phone audio is the default source: whenever the controller flags that a
    // capture session needs (re)consent — cold start, or the session died —
    // fire the system MediaProjection dialog. Denying falls back to MIC.
    LaunchedEffect(SourceController.consentNeeded) {
        if (SourceController.consentNeeded) {
            SourceController.consentRequestLaunched()
            val mpm = context.getSystemService(MediaProjectionManager::class.java)
            consentLauncher.launch(mpm.createScreenCaptureIntent())
        }
    }

    // Lifecycle: the mic pipeline is foreground-only (decision #10), but the
    // phone-audio capture service survives pauses so quick app switches don't
    // re-prompt for consent; it is only torn down when the UI goes away.
    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner, glView) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> {
                    SourceController.onResume(context)
                    glView?.onResume()
                }
                Lifecycle.Event.ON_PAUSE -> {
                    glView?.onPause()
                    SourceController.onPause(context)
                }
                else -> {}
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
        }
    }
    DisposableEffect(Unit) {
        onDispose { SourceController.shutdown(context) }
    }

    // Keep the native loudness bars in sync with the source and calibration
    // so they show dB(A) SPL (mic) vs LUFS (phone audio) and track the fader.
    LaunchedEffect(SourceController.mode, Calibration.offsetDb) {
        NativeEngine.setLoudnessDisplay(
            if (SourceController.mode == AudioSource.MIC) 0 else 1,
            Calibration.offsetDb
        )
    }

    // Keep the native side in sync with the config-menu options.
    LaunchedEffect(
        Settings.multibandStereo, Settings.heatmapVertical,
        Settings.waveformSpeed, Settings.waveformRgb, Settings.spectrumDecay
    ) {
        NativeEngine.setConfig(
            Settings.multibandStereo, Settings.heatmapVertical,
            Settings.waveformSpeed, Settings.waveformRgb, Settings.spectrumDecay
        )
    }

    // Modules never draw under the chrome: top bar, GL area, stats bar are
    // separate rows; the GL surface only spans the middle weight(1) slot.
    Column(Modifier.fillMaxSize()) {
        TopBar(
            onSelectMic = { SourceController.selectMic(context) },
            onSelectPhone = {
                val mpm = context.getSystemService(MediaProjectionManager::class.java)
                consentLauncher.launch(mpm.createScreenCaptureIntent())
            }
        )
        Box(Modifier.fillMaxWidth().weight(1f)) {
            AndroidView(
                modifier = Modifier.fillMaxSize(),
                factory = { ctx ->
                    GLSurfaceView(ctx).apply {
                        setEGLContextClientVersion(3)
                        preserveEGLContextOnPause = true
                        setRenderer(object : GLSurfaceView.Renderer {
                            override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) =
                                NativeEngine.surfaceCreated()

                            override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) =
                                NativeEngine.surfaceChanged(width, height)

                            override fun onDrawFrame(gl: GL10?) = NativeEngine.drawFrame()
                        })
                        renderMode = GLSurfaceView.RENDERMODE_CONTINUOUSLY
                        glView = this
                    }
                }
            )
            SpectrumAxisLabels()
        }
        StatsBar()
    }
}

@Composable
private fun TopBar(onSelectMic: () -> Unit, onSelectPhone: () -> Unit) {
    val chipColors = FilterChipDefaults.filterChipColors(
        selectedContainerColor = Accent.copy(alpha = 0.18f),
        selectedLabelColor = Accent,
        labelColor = DimText,
    )
    Row(
        modifier = Modifier.fillMaxWidth().background(BgColor).padding(horizontal = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        ConfigMenu()
        Text(
            "SOUNDVIEW", color = Accent, fontSize = 12.sp,
            fontFamily = FontFamily.Monospace
        )
        Spacer(Modifier.weight(1f))
        FilterChip(
            selected = SourceController.mode == AudioSource.MIC,
            onClick = onSelectMic,
            label = { Text("MIC", fontSize = 11.sp, fontFamily = FontFamily.Monospace) },
            colors = chipColors
        )
        FilterChip(
            selected = SourceController.mode == AudioSource.PHONE,
            onClick = onSelectPhone,
            label = { Text("PHONE AUDIO", fontSize = 11.sp, fontFamily = FontFamily.Monospace) },
            colors = chipColors
        )
    }
}

/**
 * Gear button at the top-left that reveals the config menu: display-mode
 * toggles and the waveform speed slider, persisted via [Settings].
 */
@Composable
private fun ConfigMenu() {
    val context = LocalContext.current
    var open by remember { mutableStateOf(false) }
    val menuOffset = with(LocalDensity.current) { 28.dp.roundToPx() }

    Box {
        Icon(
            imageVector = Icons.Filled.Settings,
            contentDescription = "Config",
            tint = if (open) Accent else DimText,
            modifier = Modifier
                .size(28.dp)
                .clip(RoundedCornerShape(6.dp))
                .clickable { open = !open }
                .padding(5.dp)
        )
        if (open) {
            Popup(
                alignment = Alignment.TopStart,
                offset = IntOffset(0, menuOffset),
                onDismissRequest = { open = false },
                properties = PopupProperties(focusable = true)
            ) {
                Column(
                    modifier = Modifier
                        .width(270.dp)
                        .clip(RoundedCornerShape(14.dp))
                        .background(Color(0xF61A1A26))
                        .padding(vertical = 8.dp)
                ) {
                    ToggleRow("WAVEFORM RGB", Settings.waveformRgb) {
                        Settings.setWaveformRgb(context, it)
                    }
                    SliderRow(
                        label = "WAVEFORM SPEED",
                        value = Settings.waveformSpeed,
                        valueText = "×%.2f".format(Settings.waveformSpeed),
                        range = Settings.SPEED_MIN..Settings.SPEED_MAX,
                        onChange = { Settings.setWaveformSpeed(context, it, persist = false) },
                        onSettled = { Settings.setWaveformSpeed(context, Settings.waveformSpeed) }
                    )
                    ModeRow(
                        "HEATMAP MODE",
                        if (Settings.heatmapVertical) "VERTICAL" else "HORIZONTAL"
                    ) {
                        Settings.setHeatmapVertical(context, !Settings.heatmapVertical)
                    }
                    SliderRow(
                        label = "SPECTRUM DECAY",
                        value = Settings.spectrumDecay,
                        valueText = "%.0f dB/s".format(Settings.spectrumDecay),
                        range = Settings.DECAY_MIN..Settings.DECAY_MAX,
                        onChange = { Settings.setSpectrumDecay(context, it, persist = false) },
                        onSettled = { Settings.setSpectrumDecay(context, Settings.spectrumDecay) }
                    )
                    ToggleRow("MULTIBAND STEREO", Settings.multibandStereo) {
                        Settings.setMultibandStereo(context, it)
                    }
                }
            }
        }
    }
}

@Composable
private fun ToggleRow(label: String, checked: Boolean, onToggle: (Boolean) -> Unit) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .clickable { onToggle(!checked) }
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        Text(
            label, color = if (checked) Color(0xFFE8E8F0) else DimText,
            fontSize = 11.sp, fontFamily = FontFamily.Monospace
        )
        Spacer(Modifier.weight(1f))
        Text(
            if (checked) "ON" else "OFF",
            color = if (checked) Accent else Color(0xFF55555F),
            fontSize = 11.sp, fontFamily = FontFamily.Monospace
        )
    }
}

/** A row that cycles through named modes rather than toggling on/off. */
@Composable
private fun ModeRow(label: String, value: String, onCycle: () -> Unit) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .clickable { onCycle() }
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        Text(
            label, color = Color(0xFFE8E8F0),
            fontSize = 11.sp, fontFamily = FontFamily.Monospace
        )
        Spacer(Modifier.weight(1f))
        Text(
            value, color = Accent,
            fontSize = 11.sp, fontFamily = FontFamily.Monospace
        )
    }
}

@Composable
private fun SliderRow(
    label: String, value: Float, valueText: String,
    range: ClosedFloatingPointRange<Float>,
    onChange: (Float) -> Unit, onSettled: () -> Unit,
) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(
                label, color = DimText, fontSize = 11.sp,
                fontFamily = FontFamily.Monospace
            )
            Spacer(Modifier.weight(1f))
            Text(
                valueText,
                color = Accent, fontSize = 11.sp, fontFamily = FontFamily.Monospace
            )
        }
        Slider(
            value = value,
            onValueChange = onChange,
            onValueChangeFinished = onSettled,
            valueRange = range,
            colors = SliderDefaults.colors(
                thumbColor = Accent,
                activeTrackColor = Accent.copy(alpha = 0.6f),
                inactiveTrackColor = Color(0xFF3A3A48),
            )
        )
    }
}

/**
 * Frequency-axis labels positioned over the spectrum module. The fractions
 * mirror Renderer::computeLayout() in renderer.cpp — keep in sync.
 */
@Composable
fun SpectrumAxisLabels() {
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val w = maxWidth
        val h = maxHeight
        val portrait = h >= w

        // Frequency marks on the spectrum's log axis (10 Hz–24 kHz, mirroring
        // SpectrumAnalyzer::kMinFreq/kMaxFreq). x within the module =
        // log10(f/min) / log10(max/min); must match the grid lines in
        // renderer.cpp drawSpectrum().
        val minFreq = 10.0
        val maxFreq = 24000.0
        val specX = 0f
        val specW = if (portrait) 1f else 0.60f
        val specY = if (portrait) 0.20f else 0.34f
        val specH = if (portrait) 0.28f else 0.33f
        listOf(100f to "100", 1000f to "1k", 10000f to "10k").forEach { (freq, text) ->
            val fx = (Math.log10(freq / minFreq) / Math.log10(maxFreq / minFreq)).toFloat()
            Text(
                text = text,
                color = DimText,
                fontSize = 9.sp,
                fontFamily = FontFamily.Monospace,
                modifier = Modifier.offset(
                    x = w * (specX + specW * fx) + 3.dp,
                    y = h * specY + 4.dp
                )
            )
        }
    }
}

@Composable
private fun StatsBar() {
    val context = LocalContext.current
    var stats by remember { mutableStateOf(FloatArray(9) { -100f }) }
    LaunchedEffect(Unit) {
        val buf = FloatArray(9)
        while (true) {
            NativeEngine.getStats(buf)
            stats = buf.copyOf()
            delay(100)
        }
    }

    val running = stats[5] >= 0.5f
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(BgColor)
            .navigationBarsPadding()
            .padding(horizontal = 12.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically
    ) {
        if (SourceController.mode == AudioSource.MIC) {
            // Real-world sound level: A-weighted SPL (decision #20).
            val cal = Calibration.offsetDb
            val spl = { dbfsA: Float -> if (dbfsA <= -119f) "--" else "%.0f".format(dbfsA + cal) }
            Text(
                "SPL ${spl(stats[7])} dB(A)   S ${spl(stats[8])}" +
                    if (!running) "  ⏸" else "",
                color = Color(0xFF73E6A0), fontSize = 11.sp,
                fontFamily = FontFamily.Monospace, maxLines = 1, softWrap = false
            )
            CalibrationControl(
                offset = cal,
                onSet = { v -> Calibration.set(context, v) }
            )
        } else {
            // Digital program loudness: LUFS / dBFS (decision #20).
            val fmt = { v: Float -> if (v <= -99f) "-inf" else "%+.1f".format(v) }
            Text(
                "M ${fmt(stats[0])}  S ${fmt(stats[1])} LUFS",
                color = Color(0xFF73E6A0), fontSize = 11.sp,
                fontFamily = FontFamily.Monospace, maxLines = 1, softWrap = false
            )
            Text(
                "corr ${"%+.2f".format(stats[2])}  pk ${fmt(maxOf(stats[3], stats[4]))}dB" +
                    if (!running) " ⏸" else "",
                color = Color(0xFFF2CC59), fontSize = 11.sp,
                fontFamily = FontFamily.Monospace, maxLines = 1, softWrap = false
            )
        }
    }
}

/**
 * Calibration is shown as just the number ("cal 120"). Tapping it reveals a
 * vertical fader above; drag up/down to set the dB(A) offset. Tapping anywhere
 * else dismisses the fader.
 */
@Composable
private fun CalibrationControl(offset: Float, onSet: (Float) -> Unit) {
    var open by remember { mutableStateOf(false) }
    val faderHeight = 220.dp
    val faderPx = with(LocalDensity.current) { (faderHeight + 8.dp).roundToPx() }

    Box {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.clickable { open = !open }.padding(4.dp)
        ) {
            Text("cal ", color = DimText, fontSize = 10.sp, fontFamily = FontFamily.Monospace)
            Text(
                "%.0f".format(offset),
                color = if (open) Accent else Color(0xFFF2CC59),
                fontSize = 13.sp, fontFamily = FontFamily.Monospace
            )
        }
        if (open) {
            Popup(
                alignment = Alignment.TopEnd,
                offset = IntOffset(0, -faderPx),
                onDismissRequest = { open = false },
                properties = PopupProperties(focusable = true)
            ) {
                VerticalFader(
                    value = offset, min = Calibration.MIN, max = Calibration.MAX,
                    height = faderHeight, onValueChange = onSet
                )
            }
        }
    }
}

@Composable
private fun VerticalFader(
    value: Float, min: Float, max: Float,
    height: androidx.compose.ui.unit.Dp, onValueChange: (Float) -> Unit
) {
    val track = Color(0xFF3A3A48)
    Box(
        modifier = Modifier
            .size(72.dp, height)
            .clip(RoundedCornerShape(14.dp))
            .background(Color(0xF21A1A26))
            .pointerInput(min, max) {
                fun emit(y: Float) {
                    val frac = (1f - (y / size.height).coerceIn(0f, 1f))
                    onValueChange(min + frac * (max - min))
                }
                awaitEachGesture {
                    val down = awaitFirstDown()
                    emit(down.position.y)
                    down.consume()
                    do {
                        val e = awaitPointerEvent()
                        e.changes.forEach { if (it.pressed) { emit(it.position.y); it.consume() } }
                    } while (e.changes.any { it.pressed })
                }
            }
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val cx = size.width / 2f
            val frac = ((value - min) / (max - min)).coerceIn(0f, 1f)
            val handleY = size.height * (1f - frac)
            val sw = 6.dp.toPx()
            drawLine(track, Offset(cx, 0f), Offset(cx, size.height), sw, cap = androidx.compose.ui.graphics.StrokeCap.Round)
            drawLine(Accent, Offset(cx, handleY), Offset(cx, size.height), sw, cap = androidx.compose.ui.graphics.StrokeCap.Round)
            val hw = 26.dp.toPx()
            val hh = 12.dp.toPx()
            drawRoundRect(
                Accent, topLeft = Offset(cx - hw / 2f, handleY - hh / 2f),
                size = Size(hw, hh), cornerRadius = CornerRadius(hh / 2f, hh / 2f)
            )
        }
        Text(
            "%.0f".format(value),
            color = Accent, fontSize = 13.sp, fontFamily = FontFamily.Monospace,
            modifier = Modifier.align(Alignment.TopCenter).padding(top = 8.dp)
        )
        Text(
            "dB(A)",
            color = DimText, fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = 8.dp)
        )
    }
}
