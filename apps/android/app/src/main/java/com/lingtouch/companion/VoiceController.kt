package com.lingtouch.companion

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import org.json.JSONObject
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.concurrent.Executors

/** One bounded inference queue; recording is foreground-only and pauses playback. */
class VoiceController(private val context: Context, private val nativeHandle: Long) {
    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var closed = false
    @Volatile private var recording = false
    @Volatile private var sessionBusy = false
    @Volatile private var loading = false
    @Volatile private var cancelRecord = false
    @Volatile private var recorder: AudioRecord? = null
    private var track: AudioTrack? = null
    private var synthesizing = false
    private var pendingSpeech: Pair<Long, String>? = null
    private var lastAnnouncement = 0L
    private var playbackEpoch = 0L
    @Volatile private var ready = false
    @Volatile private var foreground = false
    @Volatile private var wakeFailed = false
    @Volatile private var captureForWake = false
    private var wakeEnabled = true
    private var manualRequested = false
    @Volatile var status = "语音准备中"
        private set

    private fun prepareSpeech(): Boolean {
        if (ready || JSONObject(NativeCore.nativeInteractionState(nativeHandle)).optBoolean("speechReady")) {
            ready = true; return true
        }
        loading = true
        status = "首次使用正在准备离线语音，请稍候"
        try {
            val error = runCatching {
                val root = installModels()
                NativeCore.nativeLoadSpeech(nativeHandle, root.absolutePath)
            }.getOrElse { "语音资源加载失败：${it.message}" }
            if (error != null) { status = "离线语音准备失败：$error；点击开始说话重试"; return false }
            ready = true; return true
        } finally { loading = false }
    }

    private fun installModels(): File {
        val manifest = JSONObject(context.assets.open("voice/manifest.json").bufferedReader().use { it.readText() })
        val root = File(context.filesDir, "voice").apply { mkdirs() }
        val files = manifest.getJSONArray("files")
        fun hash(file: File): String {
            val digest = MessageDigest.getInstance("SHA-256")
            file.inputStream().use { stream ->
                val buffer = ByteArray(65536)
                while (true) { val n = stream.read(buffer); if (n < 0) break; digest.update(buffer, 0, n) }
            }
            return digest.digest().joinToString("") { "%02x".format(it.toInt() and 255) }
        }
        for (i in 0 until files.length()) {
            val entry = files.getJSONObject(i)
            val name = entry.getString("path")
            val target = File(root, name)
            check(target.canonicalPath.startsWith(root.canonicalPath + File.separator)) { "模型资源路径无效" }
            val expected = entry.getString("sha256")
            if (target.isFile && target.length() == entry.getLong("bytes") && hash(target) == expected) continue
            target.parentFile?.mkdirs()
            val temporary = File(target.path + ".part")
            context.assets.open("voice/$name").use { input -> temporary.outputStream().use { input.copyTo(it) } }
            check(hash(temporary) == expected) { "模型文件校验失败：$name" }
            check(temporary.renameTo(target)) { "安装模型文件失败：$name" }
        }
        return root
    }

    fun startListening() {
        if (closed || (sessionBusy && !captureForWake) || nativeHandle == 0L) return
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            status = "请授予麦克风权限后重试"; return
        }
        stopPlayback()
        pendingSpeech = null
        manualRequested = true; wakeFailed = false
        if (sessionBusy && captureForWake) stopListening(true)
        pump()
    }

    fun setWakeEnabled(enabled: Boolean) {
        wakeEnabled = enabled; wakeFailed = false
        if (!enabled && captureForWake) stopListening(true)
        if (!enabled && !sessionBusy) status = "语音唤醒已关闭，点击开始说话可直接下指令"
        pump()
    }

    fun resume() { foreground = true; pump() }
    fun pause() { foreground = false; manualRequested = false; stopListening(true); stopPlayback(); pendingSpeech = null }

    private fun pump() {
        if (closed || !foreground || sessionBusy || loading || synthesizing || track != null || nativeHandle == 0L) return
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            status = "需要麦克风权限才能使用语音，可继续使用文字指令"; return
        }
        if (manualRequested) { manualRequested = false; capture(false); return }
        val next = pendingSpeech
        if (next != null && ready) { pendingSpeech = null; synthesize(next.second); return }
        if (wakeEnabled && !wakeFailed) capture(true)
    }

    private fun capture(waitForWake: Boolean) {
        captureForWake = waitForWake
        recording = true; sessionBusy = true; cancelRecord = false; status = "正在听，请说出指令"
        worker.execute {
            var input: AudioRecord? = null
            try {
                if (!recording || closed || cancelRecord) return@execute
                if (!prepareSpeech()) { wakeFailed = true; return@execute }
                if (!recording || closed || cancelRecord || !foreground) return@execute
                val error = NativeCore.nativeBeginSpeech(nativeHandle, waitForWake)
                check(error == null) { error ?: "无法开始识别" }
                val minimum = AudioRecord.getMinBufferSize(16000, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
                check(minimum > 0) { "设备不支持所需录音格式" }
                if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
                    throw SecurityException("麦克风权限已被撤销")
                input = AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, 16000,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, maxOf(minimum, 12800))
                check(input.state == AudioRecord.STATE_INITIALIZED) { "麦克风初始化失败" }
                recorder = input
                if (!recording || closed || cancelRecord) return@execute
                input.startRecording()
                status = if (waitForWake) "正在等待唤醒，请说“灵触随行”" else "正在听，请说出指令"
                val buffer = ByteArray(3200)
                while (recording && !closed) {
                    val count = input.read(buffer, 0, buffer.size)
                    if (!recording || closed) break
                    check(count > 0 && count % 2 == 0) { "录音中断：$count" }
                    val issue = NativeCore.nativeAcceptSpeech(nativeHandle, buffer.copyOf(count))
                    check(issue == null) { issue ?: "识别失败" }
                    val snapshot = JSONObject(NativeCore.nativeInteractionState(nativeHandle))
                    if (waitForWake && !snapshot.optBoolean("waitingForWake") && snapshot.optBoolean("listening")) status = "已唤醒，请说出指令"
                    if (!snapshot.optBoolean("listening")) break
                }
                if (cancelRecord || closed) NativeCore.nativeCancelSpeech(nativeHandle)
                else {
                    val issue = NativeCore.nativeFinishSpeech(nativeHandle)
                    check(issue == null) { issue ?: "识别失败" }
                }
                status = if (cancelRecord) "已取消收音" else "识别完成"
            } catch (e: Exception) {
                NativeCore.nativeCancelSpeech(nativeHandle)
                wakeFailed = true
                status = "语音识别失败：${e.message}"
            } finally {
                runCatching { input?.stop() }; input?.release(); recorder = null; recording = false; sessionBusy = false
                captureForWake = false
                main.post { pump() }
            }
        }
    }

    fun stopListening(cancel: Boolean = false) {
        // Finishing can still be queued/running after the user stopped recording.
        if (!sessionBusy) return
        if (cancel) cancelRecord = true
        recording = false
        if (cancel && nativeHandle != 0L) NativeCore.nativeCancelSpeech(nativeHandle)
        runCatching { recorder?.stop() }
    }

    fun onSnapshot(state: JSONObject) {
        if (closed) return
        val id = state.optLong("announcementId")
        if (id > lastAnnouncement) {
            lastAnnouncement = id
            pendingSpeech = id to state.optString("announcement")
        }
        if (state.optBoolean("speechReady")) ready = true
        if (foreground && captureForWake && state.optBoolean("waitingForWake") && pendingSpeech != null) stopListening(true)
        pump()
    }

    private fun synthesize(text: String) {
        if (text.isBlank() || closed) return
        synthesizing = true
        val epoch = ++playbackEpoch
        worker.execute {
            val audio = NativeCore.nativeSynthesize(nativeHandle, text)
            val error = if (audio == null) NativeCore.nativeLastError(nativeHandle) else ""
            main.post {
                synthesizing = false
                if (closed || !foreground || epoch != playbackEpoch || sessionBusy) { pump(); return@post }
                if (audio == null) { status = "播报失败：$error"; pump(); return@post }
                runCatching {
                    check(audio.size > 44) { "音频为空" }
                    stopPlayback(false)
                    val rate = ByteBuffer.wrap(audio, 24, 4).order(ByteOrder.LITTLE_ENDIAN).int
                    val current = AudioTrack.Builder()
                        .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_ACCESSIBILITY)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
                        .setAudioFormat(AudioFormat.Builder().setSampleRate(rate).setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                        .setTransferMode(AudioTrack.MODE_STATIC).setBufferSizeInBytes(audio.size - 44).build()
                    track = current
                    check(current.write(audio, 44, audio.size - 44) == audio.size - 44) { "播放缓冲写入失败" }
                    current.notificationMarkerPosition = (audio.size - 44) / 2
                    current.setPlaybackPositionUpdateListener(object : AudioTrack.OnPlaybackPositionUpdateListener {
                        override fun onMarkerReached(t: AudioTrack) { if (track === t) { stopPlayback(false); status = "播报完成"; pump() } }
                        override fun onPeriodicNotification(t: AudioTrack) {}
                    }, main)
                    current.play(); status = "正在播报：$text"
                }.onFailure { stopPlayback(false); status = "音频播放失败：${it.message}"; pump() }
            }
        }
    }

    private fun stopPlayback(invalidate: Boolean = true) {
        if (invalidate) playbackEpoch++
        track?.let { runCatching { it.stop() }; it.release() }; track = null
    }

    fun close(drained: () -> Unit) {
        closed = true; stopListening(true); stopPlayback(); pendingSpeech = null
        worker.execute { drained() }
        worker.shutdown()
    }
}
