package com.lingtouch.companion

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.widget.ImageView
import android.widget.TextView
import org.json.JSONObject
import java.util.concurrent.Executors

// Constructor signature is also used by jni_bridge.cpp.
data class CameraPreviewFrame(
    val epoch: Long,
    val frameId: Long,
    val colorJpeg: ByteArray,
    val depthArgb: IntArray,
    val depthWidth: Int,
    val depthHeight: Int,
    val captureAgeMs: Double,
    val nativePreviewMs: Double,
    val depthSummary: String,
)

/** Independent, bounded color/depth lanes; an ImageView keeps its last valid
 * bitmap until its replacement is ready. No per-frame clear/recycle flicker.
 */
class CameraPreview(
    private val colorView: ImageView,
    private val depthView: ImageView,
    private val status: TextView,
) {
    @Volatile private var latestColor: Bitmap? = null
    fun latestColorBitmap(): Bitmap? = latestColor?.copy(Bitmap.Config.ARGB_8888, false)
    private val main = Handler(Looper.getMainLooper())
    private val decoders = Array(2) { Executors.newFixedThreadPool(2) }
    private val gate = PreviewGate()
    private var active = false
    private var destroyed = false
    private var epoch: Long? = null
    // Kept across clear/stop: one request can still be waiting behind a control
    // operation. A timeout must not enqueue another request behind it.
    private var requestPending = false
    private var requestStarted = 0L
    private var lastLogAt = 0L
    private val shown = LongArray(2)
    private val decodeMs = DoubleArray(2)
    private val ageMs = DoubleArray(2) { -1.0 }
    private val errors = Array(2) { "" }

    fun start() { if (!destroyed) active = true }
    fun stop() { active = false; clear("预览已暂停") }
    fun destroy() {
        stop(); destroyed = true
        decoders.forEach { it.shutdown() }
    }

    fun clear(message: String = "尚无相机画面") {
        gate.reset()
        latestColor = null
        colorView.setImageDrawable(null); depthView.setImageDrawable(null)
        shown.fill(0); ageMs.fill(-1.0); errors.fill("")
        setStatus(message)
        // Displayed bitmaps are GC-managed: RenderThread may still reference
        // them. Only recycle a discarded result never bound to an ImageView.
    }

    fun diagnostics(): String = "预览彩色/深度帧 ${shown[0]}/${shown[1]}；解码 %.1f/%.1f ms；".format(decodeMs[0], decodeMs[1]) +
        "显示时帧龄约 %.0f/%.0f ms；任务 ${gate.tasks(0)}/2、${gate.tasks(1)}/2；超时 ${gate.timeouts}".format(ageMs[0], ageMs[1])

    fun update(service: StreamService) {
        if (!active) return
        val currentEpoch = service.currentPreviewEpoch()
        if (epoch != currentEpoch) { epoch = currentEpoch; clear() }
        if (currentEpoch == null) return
        val now = SystemClock.elapsedRealtime()
        val mask = gate.readyMask(now)
        renderStatus(now)
        if (now - lastLogAt >= 5000) {
            Log.i("LTCameraPreview", diagnostics() + "; " + errors.joinToString(";"))
            lastLogAt = now
        }
        if (requestPending || mask == 0) return
        requestPending = true; requestStarted = now
        val generation = gate.generation
        service.requestPreview(gate.after(mask), mask) { frame ->
            requestPending = false
            if (frame == null || !active || generation != gate.generation || service.currentPreviewEpoch() != frame.epoch) return@requestPreview
            val arrived = SystemClock.elapsedRealtime()
            for (channel in 0..1) {
                if (mask and (1 shl channel) == 0) continue
                val task = gate.begin(channel, frame.frameId, arrived) ?: continue
                decoders[channel].execute {
                    var bitmap: Bitmap? = null
                    var failure = ""
                    try {
                        bitmap = if (channel == 0) {
                            check(frame.colorJpeg.isNotEmpty()) { "无彩色数据" }
                            BitmapFactory.decodeByteArray(frame.colorJpeg, 0, frame.colorJpeg.size,
                                BitmapFactory.Options().apply { inSampleSize = 2; inPreferredConfig = Bitmap.Config.ARGB_8888 })
                                ?: throw IllegalStateException("JPEG 解码失败")
                        } else {
                            check(frame.depthWidth > 0 && frame.depthHeight > 0 &&
                                frame.depthArgb.size == frame.depthWidth * frame.depthHeight) { "深度缓冲尺寸不符" }
                            Bitmap.createBitmap(frame.depthArgb, frame.depthWidth, frame.depthHeight, Bitmap.Config.ARGB_8888)
                        }
                        if (channel == 1 && frame.depthSummary.isNotEmpty()) verifyDepth(frame, bitmap)
                    } catch (e: Exception) { failure = e.message ?: e.javaClass.simpleName }
                    val finished = SystemClock.elapsedRealtime()
                    val result = bitmap
                    main.post {
                        gate.readyMask(SystemClock.elapsedRealtime())
                        val accepted = gate.finish(channel, task)
                        if (!accepted || !active || destroyed || service.currentPreviewEpoch() != frame.epoch) {
                            result?.recycle()
                        } else {
                            decodeMs[channel] = (finished - task.started).toDouble()
                            errors[channel] = failure
                            if (failure.isEmpty() && result != null) {
                                if (channel == 0) {
                                    // The OCR worker holds a strong reference while copying.
                                    // Leave displayed frames to GC, just like the ImageView.
                                    latestColor = result
                                    colorView.setImageBitmap(result)
                                } else depthView.setImageBitmap(result)
                                shown[channel] = frame.frameId
                                ageMs[channel] = frame.captureAgeMs + SystemClock.elapsedRealtime() - arrived
                            } else result?.recycle()
                            renderStatus(SystemClock.elapsedRealtime())
                        }
                    }
                }
            }
        }
    }

    private fun renderStatus(now: Long) {
        val issues = mutableListOf<String>()
        if (requestPending && now - requestStarted >= 3000) issues += "预览读取等待超时（未重复排队）"
        for (channel in 0..1) {
            val label = if (channel == 0) "彩色" else "深度"
            if (gate.tasks(channel) >= 2) issues += "${label}解码等待中，旧任务已隔离"
            if (errors[channel].isNotEmpty()) issues += "$label：${errors[channel]}"
        }
        setStatus(if (issues.isEmpty()) "相机实时画面；深度 0.1～5 m，近亮远暗，黑色为无深度或超出显示范围"
            else issues.joinToString("；"))
    }

    private fun setStatus(message: String) { if (status.text.toString() != message) status.text = message }

    private fun verifyDepth(frame: CameraPreviewFrame, bitmap: Bitmap) {
        val expected = JSONObject(frame.depthSummary)
        val pixels = IntArray(bitmap.width * bitmap.height)
        bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
        var hash = 2166136261L.toInt()
        var nonBlack = 0
        for (pixel in pixels) {
            val gray = pixel and 255
            if (gray != 0) nonBlack++
            hash = (hash xor gray) * 16777619
        }
        val unsignedHash = hash.toLong() and 0xffffffffL
        val consistent = pixels.size == expected.getInt("previewPixels") && nonBlack == expected.getInt("nonBlack") && unsignedHash == expected.getLong("grayHash")
        val report = "frame=${frame.frameId} pixels=${pixels.size} nonBlack=$nonBlack grayHash=$unsignedHash consistent=$consistent"
        if (consistent) Log.i("LTCameraDepthPixelMap", report) else Log.e("LTCameraDepthPixelMap", report)
        check(consistent) { "深度 Bitmap 回读与原生缓冲不一致" }
    }
}
