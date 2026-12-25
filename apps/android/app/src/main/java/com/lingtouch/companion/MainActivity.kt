package com.lingtouch.companion

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.ClipData
import android.content.ClipboardManager
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.graphics.Color
import android.graphics.Bitmap
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.SystemClock
import android.view.View
import android.widget.Button
import android.widget.CompoundButton
import android.widget.LinearLayout
import android.widget.ImageView
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.Switch
import android.widget.TextView
import android.widget.EditText
import org.json.JSONObject
import java.util.Locale

/**
 * 骨架界面：USB 授权 → 打开 CS30 → 核心开流 → 读屏可读的 9×6 栅格 → 连接手柄写一帧。
 * 界面不放假数据：没连设备显示「未连接」，拿不到的值不显示。
 */
class MainActivity : Activity() {
    companion object {
        const val ACTION_USB_PERMISSION = "com.lingtouch.companion.USB_PERMISSION"
        const val CS30_VENDOR_ID = 0x2207
        const val CS30_PRODUCT_ID = 0x0016
        const val REQUEST_PERMISSIONS = 1
        const val REQUEST_MICROPHONE = 2
        const val POLL_MS = 200L
        private const val EXPORT_ROTATION = 2
    }

    private val main = Handler(Looper.getMainLooper())
    private var service: StreamService? = null
    private var pendingUsbDevice: String? = null
    private var voiceForeground = false
    private var voicePermissionAsked = false
    private var directVoiceRequested = false
    private var devicePermissionsPending = false
    private var wakeEnabled = true

    private lateinit var cameraText: TextView
    private lateinit var gridStatusText: TextView
    private lateinit var groundDetailText: TextView
    private lateinit var preview: CameraPreview
    private lateinit var gridRows: List<TextView>
    private lateinit var handleText: TextView
    private lateinit var imuText: TextView
    private lateinit var rotationText: TextView
    private lateinit var rotationMessage: TextView
    private lateinit var rotationRecordButton: Button
    private lateinit var rotationExportButton: Button
    private var pendingRotationExport: String? = null
    private lateinit var policyGroup: RadioGroup
    private lateinit var sendText: TextView
    private lateinit var continuousSwitch: Switch
    private lateinit var planeText: TextView
    private lateinit var detailText: TextView
    private lateinit var usbLogText: TextView
    private lateinit var interactionText: TextView
    private lateinit var voiceText: TextView
    private lateinit var resultText: TextView
    private lateinit var recordingSwitch: Switch
    private lateinit var recordingText: TextView
    private var changingRecordingSwitch = false
    private var recordingError = ""
    private var ocrRuntime: OcrRuntime? = null
    private val ocrWorker = java.util.concurrent.Executors.newSingleThreadExecutor()
    private var readingPanel = false
    private var timedFindStart = 0L
    private lateinit var trialMetrics: TextView
    private var lastFindResult = ""
    private var lastOcrResult = ""

    private var lastFrames = -1L
    private var lastFramesAt = 0L
    private var fps = -1.0
    private var lastGridStatus = ""
    private var lastGroundAt = 0L
    private var lastDetailAt = 0L
    private var lastCells: String? = ""

    private val connectionToService = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName, binder: IBinder) {
            val s = (binder as StreamService.LocalBinder).service()
            service = s
            s.voice.setWakeEnabled(wakeEnabled)
            if (voiceForeground) enableForegroundVoice() else s.voice.pause()
            when (s.policy) {
                NativeCore.POLICY_FLAT -> policyGroup.check(idFlat)
                NativeCore.POLICY_RAISED -> policyGroup.check(idRaised)
                else -> policyGroup.clearCheck()  // 配置留空：不预选
            }
            continuousSwitch.isChecked = s.continuousSend
        }

        override fun onServiceDisconnected(name: ComponentName) {
            service = null
            preview.clear()
        }
    }

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            if (intent.action != ACTION_USB_PERMISSION) return
            @Suppress("DEPRECATION")
            val device = intent.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE) ?: return
            if (pendingUsbDevice != device.deviceName || device.vendorId != CS30_VENDOR_ID || device.productId != CS30_PRODUCT_ID) return
            pendingUsbDevice = null
            val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
            val usb = getSystemService(Context.USB_SERVICE) as UsbManager
            if (!granted || !usb.hasPermission(device)) {
                cameraText.text = "相机：没有得到 USB 权限"
                return
            }
            openCamera(device)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        pendingRotationExport = savedInstanceState?.getString("rotation_export")
        setContentView(buildUi())
        registerUsbReceiver()
        bindService(Intent(this, StreamService::class.java), connectionToService, Context.BIND_AUTO_CREATE)
        requestRuntimePermissions()
    }

    override fun onResume() {
        super.onResume()
        voiceForeground = true
        enableForegroundVoice()
        preview.start()
        main.post(poller)
    }

    override fun onPause() {
        voiceForeground = false
        service?.voice?.pause()
        preview.stop()
        super.onPause()
        main.removeCallbacks(poller)
    }

    override fun onDestroy() {
        pendingUsbDevice = null
        preview.destroy()
        ocrWorker.execute { ocrRuntime?.close() }
        ocrWorker.shutdown()
        unregisterReceiver(usbReceiver)
        unbindService(connectionToService)
        super.onDestroy()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        outState.putString("rotation_export", pendingRotationExport)
        super.onSaveInstanceState(outState)
    }

    @Suppress("DEPRECATION")
    private fun exportRotationLog() {
        val s = service ?: return
        if (s.rotationRecording) return
        val file = s.rotationFile ?: return
        pendingRotationExport = file.absolutePath
        try {
            startActivityForResult(Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "application/octet-stream"
                putExtra(Intent.EXTRA_TITLE, file.name)
            }, EXPORT_ROTATION)
        } catch (e: Exception) {
            pendingRotationExport = null
            planeText.text = "无法打开导出窗口：${e.message}"
        }
    }

    @Deprecated("Activity result API retained for this Activity-based app")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != EXPORT_ROTATION) return
        val source = pendingRotationExport
        pendingRotationExport = null
        val uri = data?.data
        if (resultCode != RESULT_OK || source == null || uri == null) return
        val resolver = applicationContext.contentResolver
        Thread {
            val message = runCatching {
                java.io.File(source).inputStream().use { input ->
                    val output = resolver.openOutputStream(uri, "wt") ?: error("无法打开目标文件")
                    output.use { input.copyTo(it) }
                }
                "JSONL 已导出"
            }.getOrElse { "导出失败：${it.message}，原始日志保留在应用内，可重试" }
            runOnUiThread { if (!isDestroyed) planeText.text = message }
        }.start()
    }

    private fun registerUsbReceiver() {
        val filter = IntentFilter(ACTION_USB_PERMISSION)
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(usbReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            // Android 10-12 have no RECEIVER_NOT_EXPORTED API. The callback
            // also requires an outstanding request, matching device and a real
            // UsbManager grant, including after cancellation.
            @SuppressLint("UnspecifiedRegisterReceiverFlag")
            registerReceiver(usbReceiver, filter)
        }
    }

    // ---- 权限 -------------------------------------------------------------------------------

    private fun neededPermissions(): List<String> {
        val list = mutableListOf(Manifest.permission.CAMERA)  // 安卓 9 起，UVC 设备的 USB 授权要求 CAMERA 权限
        if (Build.VERSION.SDK_INT >= 31) {
            list += Manifest.permission.BLUETOOTH_SCAN
            list += Manifest.permission.BLUETOOTH_CONNECT
        } else {
            list += Manifest.permission.ACCESS_FINE_LOCATION
            list += Manifest.permission.ACCESS_COARSE_LOCATION
        }
        if (Build.VERSION.SDK_INT >= 33) list += Manifest.permission.POST_NOTIFICATIONS
        return list.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
    }

    private fun requestRuntimePermissions() {
        val missing = neededPermissions()
        if (missing.isEmpty()) startStreamService() else {
            devicePermissionsPending = true
            requestPermissions(missing.toTypedArray(), REQUEST_PERMISSIONS)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQUEST_MICROPHONE) {
            if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
                if (voiceForeground) service?.voice?.resume()
                if (directVoiceRequested) service?.voice?.startListening()
            }
            else voiceText.text = "未获得麦克风权限，仍可使用文字指令和设备功能"
            directVoiceRequested = false
            return
        }
        devicePermissionsPending = false
        val missing = neededPermissions()
        if (missing.isEmpty()) startStreamService()
        else detailText.text = "缺少权限：" + missing.joinToString("、") { it.substringAfterLast('.') }
        if (voiceForeground) enableForegroundVoice()
    }

    private fun enableForegroundVoice() {
        if (service?.recording == true || service?.recordingBusy == true) {
            service?.voice?.pause()
            return
        }
        val voice = service?.voice ?: return
        voice.resume()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED && !voicePermissionAsked && !devicePermissionsPending) {
            voicePermissionAsked = true
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_MICROPHONE)
        }
    }

    // 安卓 14 起，connectedDevice 类型的前台服务要在蓝牙/USB 权限到手后才能启动
    private fun startStreamService() {
        startForegroundService(Intent(this, StreamService::class.java))
    }

    // ---- 相机 -------------------------------------------------------------------------------

    private fun findCs30(): UsbDevice? {
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        return usb.deviceList.values.firstOrNull { it.vendorId == CS30_VENDOR_ID && it.productId == CS30_PRODUCT_ID }
    }

    private fun connectCamera() {
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            requestRuntimePermissions()
            return
        }
        val device = findCs30() ?: run { cameraText.text = "相机：未连接（没找到 2207:0016）"; return }
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        if (usb.hasPermission(device)) {
            pendingUsbDevice = null
            openCamera(device)
            return
        }
        val intent = Intent(ACTION_USB_PERMISSION).setPackage(packageName)
        val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        pendingUsbDevice = device.deviceName
        usb.requestPermission(device, PendingIntent.getBroadcast(this, 0, intent, flags))
        cameraText.text = "相机：等待 USB 授权"
    }

    private fun openCamera(device: UsbDevice) {
        val s = service ?: run { cameraText.text = "相机：服务还没启动"; return }
        // USB authorization itself satisfies connectedDevice's prerequisite.
        // Notification/BLE permission denial must not leave camera capture in
        // a bound-only service that disappears when the page goes away.
        try {
            startStreamService()
        } catch (e: RuntimeException) {
            cameraText.text = "相机：无法启动后台采集服务，请回到前台重新连接（${e.message}）"
            return
        }
        cameraText.text = "相机：启动中（Commit 约需 2–3 秒）"
        s.openCamera(device) { error ->
            cameraText.text = if (error == null) "相机：${s.cameraStatus}" else "相机：开流失败：$error"
        }
    }

    // ---- 定时刷新 ----------------------------------------------------------------------------

    private val poller = object : Runnable {
        override fun run() {
            refresh()
            main.postDelayed(this, POLL_MS)
        }
    }

    private fun refresh() {
        service?.let {
            interactionText.text = it.interactionText
            voiceText.text = it.voice.status
            it.takeFindResult()?.let { result ->
                lastFindResult = if (result.startsWith("FIND_DIAG")) formatFindDiagnostic(result) else result
                if (timedFindStart != 0L && result.startsWith("FIND_DIAG"))
                    trialMetrics.text = "寻物单次总耗时 ${SystemClock.elapsedRealtime()-timedFindStart} ms"
                timedFindStart = 0L
                renderResults()
            }
        }
        val s = service
        if (s == null || s.handle == 0L) {
            gridStatusText.text = "栅格：未连接"
            return
        }
        cameraText.text = "相机：" + s.cameraStatus
        recordingSwitch.isEnabled = !s.recordingBusy
        if (!s.recordingBusy && recordingSwitch.isChecked != s.recording) {
            changingRecordingSwitch = true
            recordingSwitch.isChecked = s.recording
            changingRecordingSwitch = false
        }
        val recording = JSONObject(NativeCore.nativeRecordingStats(s.handle))
        recordingText.text = (if (s.recordingBusy) "录制操作处理中" else if (recording.optBoolean("active")) "录制中，算法暂停" else "录制已停止") +
            "\n相机 ${recording.optLong("frames_written")} 帧，IMU ${recording.optLong("imu_notifies_written")} 条，" +
            "丢弃相机 ${recording.optLong("frames_dropped")} 帧 / IMU ${recording.optLong("imu_notifies_dropped")} 条，" +
            "${recording.optLong("bytes_written")} 字节\n${s.recordingPath}" +
            (if (recordingError.isEmpty()) "" else "\n$recordingError")
        preview.update(s)
        val reading = JSONObject(s.rotationSnapshot)
        val angles = reading.optJSONObject("angles")
        rotationText.text = if (angles != null) {
            "深度帧 ${reading.optLong("frame_id")} · 右偏 %.1f° · 下俯 %.1f° · 顺时针 %.1f°\n最近 IMU 时间差 %.1f ms".format(
                angles.getDouble("yaw_right_deg"), angles.getDouble("pitch_down_deg"),
                angles.getDouble("roll_clockwise_deg"), reading.optLong("nearest_delta_ns") / 1000000.0)
        } else "相对角度：" + reading.optString("status") +
            if (reading.optString("status") == "ok") "（此姿态欧拉角不唯一，旋转矩阵见日志）" else ""
        rotationMessage.text = s.rotationMessage
        rotationRecordButton.text = if (s.rotationRecording) "结束记录" else "开始记录"
        rotationExportButton.isEnabled = !s.rotationRecording && s.rotationFile != null
        handleText.text = "手柄：" + s.handleLink.state
        renderGrid(JSONObject(NativeCore.nativeGridJson(s.handle)))
        val now = SystemClock.elapsedRealtime()
        // Keep live status/grid responsive; format longer diagnostics once a
        // second instead of relaying out the whole scroll view every 200 ms.
        if (now - lastDetailAt < 1000) return
        lastDetailAt = now
        val usbLog = NativeCore.nativeUsbLog()
        if (usbLogText.text.toString() != usbLog) usbLogText.text = usbLog
        val imuSample = NativeCore.nativeLatestImu(s.handle)
        imuText.text = "IMU：" + s.imuLink.state + if (imuSample.isEmpty()) "" else "\n$imuSample"
        val stats = JSONObject(NativeCore.nativeStatsJson(s.handle))
        val frames = stats.getLong("frames_processed")
        if (frames < lastFrames) { lastFrames = -1; fps = -1.0 }
        if (lastFrames >= 0 && now - lastFramesAt >= 2000) {
            fps = (frames - lastFrames) * 1000.0 / (now - lastFramesAt)
            lastFrames = frames
            lastFramesAt = now
        } else if (lastFrames < 0) {
            lastFrames = frames
            lastFramesAt = now
        }
        val streaming = NativeCore.nativeCameraStreaming(s.handle)
        val lines = mutableListOf<String>()
        if (streaming && fps >= 0) lines += "处理帧率 %.1f 帧/秒（实测，最近 2 秒）".format(fps)
        lines += "已处理 ${stats.getLong("frames_processed")} 帧，计算忙时替换 ${stats.getLong("frames_dropped_busy")}，" +
            "上一帧计算 ${stats.getDouble("last_process_ms")} ms"
        lines += "算法排队 %.1f ms，结果帧龄 %.1f ms".format(stats.optDouble("last_queue_wait_ms"), stats.optDouble("last_frame_age_ms"))
        lines += s.captureProgress
        lines += preview.diagnostics()
        lines += "已发帧 ${s.framesSent}，手柄确认刷新 ${s.framesShown}" +
            (if (s.lastFrameHex.isNotEmpty()) "，最后一帧 ${s.lastFrameHex}" else "")
        if (s.lastLog.isNotEmpty()) lines += s.lastLog
        lines += NativeCore.nativeDeviceSummary(s.handle)
        detailText.text = lines.joinToString("\n")
    }


    private fun formatFindDiagnostic(raw: String): String {
        val parts = raw.removePrefix("FIND_DIAG ").split(" ")
            .filter { it.contains('=') }
            .associate {
                val p = it.split('=', limit = 2)
                p[0] to p[1]
            }
        val target = parts["target"] ?: "目标"
        val result = parts["result"] ?: "unknown"
        val scoreValue = parts["score"]?.toDoubleOrNull()
        val score = scoreValue?.let { String.format(Locale.US, "%.1f%%", it * 100.0) }
            ?: (parts["score"] ?: "0")
        val cx = parts["cx"]?.toDoubleOrNull() ?: 0.5
        val side = when {
            cx < 0.4 -> "左"
            cx > 0.6 -> "右"
            else -> "中"
        }
        return if (result == "seen" || parts["candidate"] == "yes") {
            val cm = parts["distance_cm"]?.toIntOrNull() ?: 0
            "找到 $target，置信度 $score，$side" + if (cm > 0) "，水平距离 $cm cm" else ""
        } else {
            "未找到 $target（最高置信度 $score）"
        }
    }

    private fun renderResults() {
        if (::resultText.isInitialized) {
            resultText.text = "寻物：${if (lastFindResult.isEmpty()) "暂无" else lastFindResult}\nOCR：${if (lastOcrResult.isEmpty()) "暂无" else lastOcrResult}"
        }
    }

    private fun renderGrid(g: JSONObject) {
        val status = g.getString("status")
        val gridMessage = when (status) {
            "ok" -> if (g.optBoolean("imu_depth")) "栅格：IMU 检障（实验）" else "栅格：正常"
            "pose_unavailable" -> "栅格：等待 IMU 与水平参考，当前帧未知"
            "ground_fit_failed" -> "栅格：地面拟合失败，整张为未知"
            "no_calibration" -> "栅格：没有可用内参，整张为未知"
            else -> "栅格：未连接"
        }
        if (gridStatusText.text.toString() != gridMessage) gridStatusText.text = gridMessage
        val now = SystemClock.elapsedRealtime()
        if (status != lastGridStatus || now - lastGroundAt >= 1000) {
            groundDetailText.text = if (status == "ok") {
                val ground = g.getJSONObject("ground")
                val source = if (g.optBoolean("imu_depth")) "IMU 检障" else "地面估计"
                "$source：离地 %.2f m，俯仰 %.0f°".format(ground.getDouble("height_m"), ground.getDouble("pitch_deg"))
            } else g.optString("failure").let { if (it.isEmpty()) "" else "地面诊断：$it" }
            lastGridStatus = status
            lastGroundAt = now
        }
        val cells = if (g.isNull("cells")) null else g.getString("cells")
        if (cells == lastCells) return
        lastCells = cells
        for (row in 0 until 6) {
            val far = 3.4 - 0.4 * row
            val label = "第 ${row + 1} 行（%.1f 到 %.1f 米）".format(far - 0.4, far)
            val view = gridRows[row]
            if (cells == null) {
                view.text = "—"
                view.contentDescription = "$label：无数据"
                continue
            }
            val part = cells.substring(row * 9, row * 9 + 9)
            view.text = part.map { symbol(it) }.joinToString(" ")
            view.contentDescription = label + "：" + part.map { word(it) }.joinToString("，")
        }
    }

    private fun symbol(c: Char) = when (c) { '0' -> '·'; '1' -> '■'; else -> '?' }
    private fun word(c: Char) = when (c) { '0' -> "空"; '1' -> "障碍"; else -> "未知" }

    // ---- 界面 -------------------------------------------------------------------------------

    private val idFlat = View.generateViewId()
    private val idRaised = View.generateViewId()

    private fun buildUi(): View {
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(32, 32, 32, 32)
        }
        fun text(size: Float = 16f, mono: Boolean = false) = TextView(this).apply {
            textSize = size
            if (mono) typeface = Typeface.MONOSPACE
            column.addView(this)
        }
        fun button(label: String, onClick: () -> Unit) = Button(this).apply {
            text = label
            setOnClickListener { onClick() }
            column.addView(this)
        }

        interactionText = text()
        voiceText = text().apply { text = "语音准备中" }
        val command = EditText(this).apply { hint = "输入指令，例如：帮我找水杯"; column.addView(this) }
        fun readPanel(timed: Boolean = false) {
            if (readingPanel || service?.findingNow() == true) return
            readingPanel = true
            trialMetrics.text = ""
            val started = SystemClock.elapsedRealtime()
            lastOcrResult = "识别中…"
            renderResults()
            ocrWorker.execute {
                val result = runCatching {
                    val frame = preview.latestColorBitmap() ?: error("暂无彩色帧，请先连接 CS30")
                    try {
                        val runtime = ocrRuntime ?: OcrRuntime(this@MainActivity).also {
                            it.loadBundled()
                            ocrRuntime = it
                        }
                        runtime.recognize(frame).ifBlank { "未识别到文字" }
                    } finally { frame.recycle() }
                }.getOrElse { "失败：${it.javaClass.simpleName}: ${it.message}" }
                runOnUiThread {
                    readingPanel = false
                    if (!isDestroyed) {
                        lastOcrResult = result
                        if (timed) trialMetrics.text = "OCR 单次总耗时 ${SystemClock.elapsedRealtime()-started} ms"
                        renderResults()
                    }
                }
            }
        }
        fun findOnce(raw: String, timed: Boolean = false) {
            if (readingPanel || service?.findingNow() == true) return
            trialMetrics.text = ""
            timedFindStart = if (timed) SystemClock.elapsedRealtime() else 0L
            lastFindResult = service?.requestSingleFind(findTarget(raw)) ?: "寻物失败：核心尚未初始化"
            renderResults()
        }
        val labels = TextView(this)
        button("单帧找物") { findOnce(command.text.toString().trim()) }
        button("读面板") { readPanel() }
        button("寻物跑分") { findOnce(command.text.toString().trim(), true) }
        button("OCR 跑分") { readPanel(true) }
        button("词表") {
            labels.text = if (labels.text.isNotEmpty()) "" else
                listOf("coco", "world-s", "world-m").joinToString("\n") { model ->
                    val names = assets.open("models/$model.labels.tsv").bufferedReader().useLines { rows ->
                        rows.map { it.substringBefore('\t') }.filter { it != "-" }.joinToString("、")
                    }
                    "$model · $names"
                }
        }
        button("清除最近结果") {
            if (!readingPanel && service?.findingNow() != true) {
                service?.takeFindResult()
                trialMetrics.text = ""
                timedFindStart = 0L
                lastFindResult = ""
                lastOcrResult = ""
                interactionText.text = service?.interactionText.orEmpty()
                renderResults()
            }
        }
        resultText = text()
        renderResults()
        trialMetrics = text(14f)
        button("执行文字指令") {
            val raw = command.text.toString().trim()
            when {
                raw == "读面板" || raw == "读取面板" -> readPanel()
                listOf("读取", "读", "切换", "停止", "取消", "不找了").any { raw.startsWith(it) } ->
                    service?.let { if (it.handle != 0L) {
                        lastFindResult = ""
                        renderResults()
                        voiceText.text = NativeCore.nativeSubmitText(it.handle, raw) ?: "指令已处理：$raw"
                    } }
                else -> findOnce(raw)
            }
        }
        column.addView(labels)
        Switch(this).apply {
            text = "前台语音唤醒：灵触随行"; isChecked = true
            setOnCheckedChangeListener { _, enabled -> wakeEnabled = enabled; service?.voice?.setWakeEnabled(enabled) }
            column.addView(this)
        }
        button("开始说话") {
            if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                directVoiceRequested = true
                requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_MICROPHONE)
            } else service?.voice?.startListening()
        }
        button("结束说话并执行") { service?.voice?.stopListening() }
        button("取消本次说话") { service?.voice?.stopListening(true) }
        text(22f).text = "灵触 · 端侧骨架"
        cameraText = text()
        cameraText.text = "相机：未连接"
        button("连接相机（CS30）") { connectCamera() }
        button("断开相机") { pendingUsbDevice = null; service?.closeCamera(); preview.clear() }

        val previewRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        fun previewPanel(label: String): ImageView {
            val panel = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            panel.addView(TextView(this).apply { text = label; textSize = 13f })
            val image = ImageView(this).apply {
                scaleType = ImageView.ScaleType.FIT_CENTER
                setBackgroundColor(Color.BLACK)
                contentDescription = label
                layoutParams = LinearLayout.LayoutParams(-1, (160 * resources.displayMetrics.density).toInt())
            }
            panel.addView(image)
            previewRow.addView(panel, LinearLayout.LayoutParams(0, -2, 1f))
            return image
        }
        val colorPreview = previewPanel("彩色画面")
        val depthPreview = previewPanel("深度画面（近亮远暗，黑色为无深度或超出显示范围）")
        column.addView(previewRow)
        preview = CameraPreview(colorPreview, depthPreview, text(12f).apply { text = "尚无相机画面" })

        gridStatusText = text()
        gridStatusText.text = "栅格：未连接"
        text(13f).text = "从远到近 6 行、从左到右 9 列；· 空  ■ 障碍  ? 未知（相机视角，未做穿戴镜像）"
        gridRows = (0 until 6).map { text(24f, mono = true).apply { text = "—" } }
        groundDetailText = text(13f)

        handleText = text()
        handleText.text = "手柄：未连接"
        button("扫描并连接手柄") { service?.handleLink?.scanAndConnect() }

        imuText = text()
        imuText.text = "IMU：未连接"
        button("扫描并连接 IMU") { service?.imuLink?.scanAndConnect() }
        button("断开 IMU") { service?.imuLink?.disconnect() }

        text(18f).text = "任务二 · 相机相对姿态"
        rotationText = text().apply { text = "等待深度帧" }
        text().text = "实验性 IMU 检障 · 仅用于联调。按实物填写方向与高度，启用后重新设置水平参考。"
        val axes = EditText(this).apply { hint = "IMU 三轴方向，格式如 +z,-x,-y"; column.addView(this) }
        val lensHeight = EditText(this).apply { hint = "镜头离地高度（米）"; column.addView(this) }
        button("启用 IMU 检障") {
            val height = lensHeight.text.toString().toDoubleOrNull() ?: Double.NaN
            service?.configureImuDepth(axes.text.toString().trim(), height, true)
            refresh()
        }
        button("恢复地面拟合") { service?.configureImuDepth("", 0.0, false); refresh() }
        button("镜头水平朝前，静止后设为参考") { service?.referenceRotation(); refresh() }
        rotationRecordButton = button("开始记录") {
            service?.let { if (it.rotationRecording) it.stopRotationLog() else it.startRotationLog() }
            refresh()
        }
        rotationExportButton = button("导出 JSONL") { exportRotationLog() }.apply { isEnabled = false }
        rotationMessage = text()

        val recordingNote = EditText(this).apply { hint = "调试录制备注（可选）"; column.addView(this) }
        recordingSwitch = Switch(this).apply {
            text = "调试录制相机与 IMU（录制时暂停算法）"
            setOnCheckedChangeListener { _, enabled ->
                if (!changingRecordingSwitch) {
                    val activeService = service
                    if (activeService == null) {
                        recordingError = "服务尚未就绪"
                        changingRecordingSwitch = true; isChecked = false; changingRecordingSwitch = false
                    } else {
                        try {
                            if (enabled) { activeService.voice.pause(); startStreamService() }
                            recordingError = ""
                            activeService.requestRecording(enabled, recordingNote.text.toString()) { error ->
                                recordingError = error ?: ""
                                changingRecordingSwitch = true
                                recordingSwitch.isChecked = activeService.recording
                                changingRecordingSwitch = false
                                if (!activeService.recording && voiceForeground) enableForegroundVoice()
                            }
                        } catch (e: RuntimeException) {
                            recordingError = "录制启动失败：${e.message}"
                            changingRecordingSwitch = true; isChecked = activeService.recording; changingRecordingSwitch = false
                            if (!activeService.recording && voiceForeground) enableForegroundVoice()
                        }
                    }
                }
            }
            column.addView(this)
        }
        recordingText = text(13f)

        text().text = "未知（状态 2）在触点上表示为：（默认平，测试时可改）"
        policyGroup = RadioGroup(this).apply {
            orientation = RadioGroup.HORIZONTAL
            addView(RadioButton(context).apply { id = idFlat; text = "平" })
            addView(RadioButton(context).apply { id = idRaised; text = "凸" })
            setOnCheckedChangeListener { _, checked ->
                service?.policy = when (checked) {
                    idFlat -> NativeCore.POLICY_FLAT
                    idRaised -> NativeCore.POLICY_RAISED
                    else -> NativeCore.POLICY_UNSET
                }
            }
            column.addView(this)
        }
        sendText = text()
        button("发送一帧到手柄") {
            val s = service
            val error = if (s == null) "服务还没启动" else s.sendLatest()
            sendText.text = if (error == null) "已发出，等待手柄刷新完成" else "没有发送：$error"
        }
        continuousSwitch = Switch(this).apply {
            text = "持续发送（后台测试用）"
            setOnCheckedChangeListener { _: CompoundButton, on: Boolean -> service?.continuousSend = on }
            column.addView(this)
        }

        button("平面检查（对着平整的墙或斜看地面）") {
            val s = service ?: return@button
            planeText.text = "计算中…"
            s.requestPlaneCheck { report -> if (!isDestroyed) planeText.text = report }
        }
        planeText = text(13f, mono = true)
        // 真机验收第 1、3 条：帧文件放在 /sdcard/Android/data/com.lingtouch.companion/files/
        button("保存当前帧（latest_frame.bin）") {
            val s = service ?: return@button
            val file = java.io.File(getExternalFilesDir(null), "latest_frame.bin")
            val error = NativeCore.nativeSaveLatestFrame(s.handle, file.absolutePath)
            planeText.text = if (error == null) "已保存：${file.absolutePath}" else "没有保存：$error"
        }
        button("核对帧文件（frame.bin → 栅格与摘要）") {
            val s = service ?: return@button
            if (s.recording) { planeText.text = "录制中，算法暂停"; return@button }
            val file = java.io.File(getExternalFilesDir(null), "frame.bin")
            val g = JSONObject(NativeCore.nativeProcessFrameFile(s.handle, file.absolutePath))
            planeText.text = if (g.has("error")) "核对失败：${g.getString("error")}（${file.absolutePath}）"
            else "${file.name}：${g.getString("status")}，摘要 ${g.getString("digest")}\n" +
                (0 until 6).joinToString("\n") { g.getString("cells").substring(it * 9, it * 9 + 9) }
        }
        button("重新启动取流") {
            val s = service
            val error = if (s == null) "服务还没启动" else s.resetCamera()
            cameraText.text = if (error == null) "相机：正在重新启动取流" else "相机：重启失败：$error"
        }
        detailText = text(13f)
        button("复制诊断信息") {
            val usb = getSystemService(Context.USB_SERVICE) as UsbManager
            val devices = usb.deviceList.values.joinToString("\n") {
                "%s %04x:%04x USB %s，%d 个接口".format(it.deviceName, it.vendorId, it.productId, it.version, it.interfaceCount)
            }
            val report = "${Build.MANUFACTURER} ${Build.MODEL}，安卓 ${Build.VERSION.RELEASE}\n" +
                "相机：${service?.cameraStatus}\n${detailText.text}\n${preview.diagnostics()}\nUSB 设备：\n$devices\n日志：\n${NativeCore.nativeUsbLog()}"
            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("灵触诊断", report))
            planeText.text = "已复制，可直接粘贴发出"
        }
        usbLogText = text(12f, mono = true)
        button("显示当前参数") { planeText.text = service?.let { NativeCore.nativeConfigText(it.handle) } ?: "" }

        return ScrollView(this).apply {
            addView(column)
            // targetSdk 35 enables edge-to-edge on Android 15. Keep controls
            // clear of the status/navigation bars on a real phone.
            setOnApplyWindowInsetsListener { view, insets ->
                @Suppress("DEPRECATION")
                view.setPadding(insets.systemWindowInsetLeft, insets.systemWindowInsetTop,
                    insets.systemWindowInsetRight, insets.systemWindowInsetBottom)
                insets
            }
        }
    }

    private fun isFindCommand(command: String): Boolean =
        command.startsWith("帮我找") || command.startsWith("寻找") || command.startsWith("找")

    private fun findTarget(command: String): String = command
        .removePrefix("帮我找").removePrefix("寻找").removePrefix("找").trim()
}
