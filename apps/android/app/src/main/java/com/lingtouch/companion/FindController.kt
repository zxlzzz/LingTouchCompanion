package com.lingtouch.companion

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.speech.tts.TextToSpeech
import org.json.JSONObject
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/** USB continues in the foreground service. One worker owns each RGBD pair through inference + geometry. */
class FindController(private val context: Context, private val native: Long, private val link: HandleLink) {
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadScheduledExecutor()
    private val settings = FindConfig(NativeCore.nativeConfigText(native))
    @Volatile private var closed = false
    @Volatile private var speechReady = false
    private lateinit var tts: TextToSpeech
    @Volatile private var detector: FindDetector? = null
    @Volatile private var modelError: String? = null
    private var pairId = 0L
    private var lastError = 0L
    @Volatile private var cameraAvailable = false
    private val speechGate = SpeechGate()
    val session = FindSession(settings, object : FindSession.Output {
        override fun connected() = link.state == "已连接"
        override fun show(frame: ByteArray) = link.show(frame) == null
        override fun say(text: String) {
            AppDiagnostics.record("STATUS", text)
            main.post {
                if (!closed && speechReady && speechGate.allow(text, SystemClock.elapsedRealtime())) tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "find")
            }
        }
    }, { SystemClock.elapsedRealtime() })
    private val watchdog = object : Runnable {
        override fun run() {
            if (closed) return
            if (cameraAvailable) session.checkFreshness()
            main.postDelayed(this, 200)
        }
    }
    init {
        tts = TextToSpeech(context) { code ->
            main.post {
                if (closed) return@post
                if (code == TextToSpeech.SUCCESS) {
                    val language = tts.setLanguage(Locale.SIMPLIFIED_CHINESE)
                    speechReady = language != TextToSpeech.LANG_MISSING_DATA && language != TextToSpeech.LANG_NOT_SUPPORTED
                    if (!speechReady) session.status("请在手机设置中启用中文语音")
                } else session.status("手机语音播报未能启动")
            }
        }
        NativeCore.nativeSetColorEnabled(native, true)
        worker.execute {
            try { detector = FindDetector(context) }
            catch (e: Exception) { modelError = "识别模型未能启动：" + e.message; AppDiagnostics.error("MODEL", android.util.Log.getStackTraceString(e)); session.status("识别暂时不可用，请看屏幕") }
        }
        worker.scheduleWithFixedDelay({ tick() }, 100, 100, TimeUnit.MILLISECONDS)
        main.post(watchdog)
    }
    private fun tick() {
        if (closed || !cameraAvailable) return
        try {
            if (!NativeCore.nativeCameraStreaming(native)) {
                cameraFailed("相机取流已停止\n" + NativeCore.nativeUsbLog()); return
            }
            val pair = NativeCore.nativeLatestFindPair(native, pairId) ?: return
            if (pair.ageMs > 500) return
            pairId = pair.id
            val started = SystemClock.elapsedRealtime()
            val version = session.beginFrame(pair.ageMs)
            if (version < 0) return
            val category = session.category()
            val result = detector?.run(pair.jpeg, category, settings.value("SCORE", category)) ?: return
            session.accept(version, pair.ageMs, started, result.boxes) { box, temporal, reset ->
                val json = JSONObject(NativeCore.nativeLocateFind(native, pair.id,
                    box.x0, box.y0, box.x1, box.y1, result.rgba, category, temporal, reset))
                FindSession.Position().apply {
                    ok = json.optBoolean("ok")
                    near = json.optBoolean("near")
                    shapeReady = json.optBoolean("shape_ready")
                    distance = json.optDouble("distance")
                    bearing = json.optDouble("bearing")
                    cells = json.optString("cells", FindSession.FLAT)
                }
            }
        } catch (e: Exception) {
            session.miss()
            val now = SystemClock.elapsedRealtime()
            if (now - lastError > 5000) { lastError = now; AppDiagnostics.error("FIND", android.util.Log.getStackTraceString(e)); session.status("寻物暂时中断，请看屏幕") }
        }
    }
    fun begin(category: Int) {
        if (!cameraAvailable) {
            session.status("请先连接相机")
            return
        }
        if (detector == null) session.status(if (modelError != null) "识别暂时不可用，请看屏幕" else "正在准备识别模型，请稍后再点")
        else session.begin(category)
    }
    fun cameraStopped() { cameraAvailable = false; session.cameraChanged() }
    fun cameraConnected() { cameraAvailable = true; speechGate.connectionSucceeded() }
    fun cameraFailed(original: String) {
        cameraStopped()
        AppDiagnostics.error("CAMERA", original)
        session.status(SpeechGate.CAMERA_FAILURE)
    }
    fun close(afterNativeWork: () -> Unit) {
        session.close()
        closed = true
        main.removeCallbacks(watchdog)
        tts.stop(); tts.shutdown()
        // A running inference must finish before the engine is freed. Pending ticks see closed.
        worker.execute {
            try { detector?.close(); detector = null } finally { afterNativeWork() }
        }
        worker.shutdown()
    }
}
