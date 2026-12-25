package com.lingtouch.companion

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.BroadcastReceiver
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.os.Binder
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import android.util.Log
import org.json.JSONObject

/**
 * 前台服务（connectedDevice 类型）：持有核心、CS30 的 USB 连接和手柄 BLE 链路，切到后台或息屏后继续
 * 取流、计算、发蓝牙。息屏后 CPU 可能休眠，所以开流期间持有一个 PARTIAL_WAKE_LOCK。
 * 能否在息屏下持续运行只能真机测（docs/device_tests.md 第 4 条）。
 */
class StreamService : Service(), HandleLink.Listener {
    inner class LocalBinder : Binder() {
        fun service(): StreamService = this@StreamService
    }

    companion object {
        const val CHANNEL_ID = "stream"
        const val NOTIFICATION_ID = 1
        const val CONTINUOUS_GAP_MS = 50L
    }

    var rotationMessage = ""
        private set
    var rotationRecording = false
        private set
    var rotationFile: java.io.File? = null
        private set
    var rotationSnapshot = "{\"status\":\"no_recent_frame\",\"angles\":null}"
        private set
    private var activeRotationFile: java.io.File? = null

    // Main-thread polling continues while the activity is paused for file export.
    private val rotationTick = object : Runnable {
        override fun run() {
            if (destroying || handle == 0L) return
            rotationSnapshot = NativeCore.nativeRotationSnapshot(handle)
            main.postDelayed(this, 200)
        }
    }

    fun configureImuDepth(axes: String, height: Double, enable: Boolean) {
        if (handle == 0L) return
        if (enable && (!height.isFinite() || height !in 0.1..3.0)) {
            rotationMessage = "请填写实测镜头高度（0.1–3 米）"
            return
        }
        rotationMessage = NativeCore.nativeConfigureImuDepth(handle, axes, if (enable) height else 0.0)
            ?: if (enable) "已启用 IMU 检障，请保持镜头水平静止并设置参考" else "已恢复地面拟合"
    }

    fun referenceRotation() {
        if (handle == 0L) return
        rotationMessage = NativeCore.nativeReferenceRotation(handle) ?: "参考姿态已设置"
    }

    fun startRotationLog() {
        if (handle == 0L || rotationRecording) return
        val file = java.io.File(filesDir, "rotation-${System.currentTimeMillis()}.jsonl")
        val error = NativeCore.nativeStartRotationLog(handle, file.absolutePath)
        if (error != null) {
            rotationMessage = error
            return
        }
        activeRotationFile = file
        rotationRecording = true
        rotationMessage = "正在记录，请保持镜头水平静止后设置参考姿态"
    }

    fun stopRotationLog() {
        if (handle == 0L || !rotationRecording) return
        val error = NativeCore.nativeStopRotationLog(handle)
        rotationRecording = false
        if (error == null) rotationFile = activeRotationFile
        rotationMessage = error ?: "记录已结束，可以导出 JSONL"
    }

    private val binder = LocalBinder()
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var connection: UsbDeviceConnection? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private var foreground = false
    private val findRuntime = FindRuntime()
    private val cameraWorker = Executors.newSingleThreadScheduledExecutor()
    // Owned by the camera worker after onCreate. UI handle is cleared early on
    // destroy; in-flight work must keep using this handle until native teardown.
    private var cameraHandle = 0L
    private var cameraPoll: ScheduledFuture<*>? = null
    @Volatile private var wantCamera = false
    @Volatile private var destroying = false
    private var cameraDeviceName = ""
    private var retryCount = 0
    private var retryAt = Long.MAX_VALUE
    private var healthySince = 0L
    private val controlPending = AtomicBoolean(false)
    private val stopPending = AtomicBoolean(false)
    private var lastPerfAt = 0L
    private var lastReceived = 0L
    private var lastProcessed = 0L
    private var lastPerfEpoch = -1L
    @Volatile var captureProgress = "通道：Android 授权 FD；尚未取流"
        private set

    private val usbEvents = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            @Suppress("DEPRECATION")
            val device = intent.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE) ?: return
            if (device.vendorId != MainActivity.CS30_VENDOR_ID || device.productId != MainActivity.CS30_PRODUCT_ID) return
            cameraWorker.execute {
                if (destroying) return@execute
                if (intent.action == UsbManager.ACTION_USB_DEVICE_DETACHED && device.deviceName == cameraDeviceName) {
                    val error = closeCameraOnWorker()
                    cameraStatus = error ?: "相机已断开，等待重新插入"
                    retryAt = Long.MAX_VALUE
                } else if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED && wantCamera) {
                    retryCount = 0
                    retryAt = 0
                }
            }
        }
    }

    @Volatile var handle: Long = 0
        private set
    lateinit var handleLink: HandleLink
        private set

    lateinit var imuLink: WitImuLink
        private set
    lateinit var voice: VoiceController
        private set
    @Volatile var interactionText = ""
        private set
    private val interactionTick = object : Runnable {
        override fun run() {
            if (destroying || handle == 0L) return
            runCatching {
                val snapshot = JSONObject(NativeCore.nativeInteractionState(handle))
                interactionText = "模式：" + when (snapshot.optInt("mode")) {
                    2 -> "高度图"; 3 -> "寻找 ${snapshot.optString("target")}"; 4 -> "楼梯对准"; else -> "出行图"
                } + "\n" + snapshot.optString("announcement") + "\n" + snapshot.optString("unavailable") +
                    "\n听到：" + snapshot.optString("transcript")
                if (!snapshot.optBoolean("frameAvailable")) handleLink.cancelPending()
                voice.onSnapshot(snapshot)
            }.onFailure { lastLog = "交互状态读取失败：${it.message}" }
            main.postDelayed(this, 200)
        }
    }

    @Volatile var cameraStatus = "未连接"
        private set
    @Volatile var lastLog = ""
        private set
    private val findResult = java.util.concurrent.atomic.AtomicReference<String?>()
    @Volatile private var findDeadline = 0L
    private var singleTarget = ""
    fun findingNow() = findDeadline != 0L
    fun takeFindResult(): String? = findResult.getAndSet(null)

    private fun finishFind(message: String) {
        if (findDeadline == 0L) return
        android.util.Log.i("LingTouch", message)
        findResult.set(message)
        findDeadline = 0L
    }
    @Volatile var recording = false
        private set
    @Volatile var recordingBusy = false
        private set
    @Volatile var recordingPath = ""
        private set

    fun requestRecording(enabled: Boolean, note: String, completed: (String?) -> Unit) {
        if (recordingBusy || destroying || handle == 0L) {
            completed("录制操作尚未就绪")
            return
        }
        recordingBusy = true
        try {
            cameraWorker.execute {
                val error = try {
                    if (destroying || cameraHandle == 0L) "服务正在退出"
                    else if (enabled) {
                        val root = getExternalFilesDir(null) ?: filesDir
                        val folder = java.io.File(root, "recordings/session_${System.currentTimeMillis()}_${System.nanoTime()}")
                        NativeCore.nativeStartRecording(cameraHandle, folder.absolutePath, note).also {
                            if (it == null) {
                                recordingPath = folder.absolutePath
                                recording = true
                                acquireWakeLock()
                            }
                        }
                    } else {
                        NativeCore.nativeStopRecording(cameraHandle).also {
                            recording = false
                            if (!wantCamera) releaseWakeLock()
                        }
                    }
                } catch (e: Exception) { "录制操作失败：${e.message}" }
                finally { recordingBusy = false }
                main.post { if (!destroying) completed(error) }
            }
        } catch (e: java.util.concurrent.RejectedExecutionException) {
            recordingBusy = false
            completed("服务正在退出")
        }
    }

    /** 状态 2 在触点上的表示：0 = 还没选（不能发帧），1 = 平，2 = 凸。 */
    @Volatile var policy = NativeCore.POLICY_UNSET
    @Volatile var continuousSend = false
        set(value) {
            field = value
            main.removeCallbacks(continuousTick)
            if (value) main.post(continuousTick)
        }

    // 持续发送：每收到一次刷新完成（或超时）就发最新一帧；发不出去时 0.5 s 后重试
    private val continuousTick = object : Runnable {
        override fun run() {
            if (!continuousSend) return
            val error = sendLatest()
            if (error != null) {
                lastLog = "持续发送暂停：$error"
                main.postDelayed(this, 500)
            }
        }
    }

    @Volatile var framesSent = 0
        private set
    @Volatile var framesShown = 0
        private set
    @Volatile var lastFrameHex = ""
        private set

    override fun onCreate() {
        super.onCreate()
        installFindModels()
        handle = NativeCore.nativeCreate()
        cameraHandle = handle
        if (handle == 0L) cameraStatus = "核心初始化失败：" + NativeCore.nativeCreateError()
        else {
            policy = NativeCore.nativeConfigUnknownPolicy(handle)
            rotationMessage = NativeCore.nativeConfigureRotation(handle, NativeCore.nativeConfigText(handle)) ?: ""
            main.post(rotationTick)
        }
        handleLink = HandleLink(this, this)
        voice = VoiceController(this, handle)
        main.post(interactionTick)
        imuLink = WitImuLink(
            this,
            startInput = { if (handle == 0L) "核心未初始化" else NativeCore.nativeStartImu(handle) },
            stopInput = { if (handle != 0L) NativeCore.nativeStopImu(handle) },
            pushInput = { bytes, receivedNs ->
                if (handle != 0L) NativeCore.nativePushImuNotify(handle, bytes, receivedNs)
            },
        )
        val filter = IntentFilter(UsbManager.ACTION_USB_DEVICE_ATTACHED).apply {
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(usbEvents, filter, Context.RECEIVER_NOT_EXPORTED)
        else registerReceiver(usbEvents, filter)
        cameraPoll = cameraWorker.scheduleWithFixedDelay({ pollCamera() }, 200, 200, TimeUnit.MILLISECONDS)
    }

    private fun installFindModels() {
        val root = java.io.File(filesDir, "find-models")
        root.mkdirs()
        val names = listOf("find_models.tsv", "coco.labels.tsv", "world-s.labels.tsv", "world-m.labels.tsv",
            "coco.onnx", "world14.onnx", "world14m.onnx")
        for (name in names) {
            val target = java.io.File(root, name)
            if (name.endsWith(".onnx") && target.length() > 0) continue
            assets.open("models/$name").use { input -> target.outputStream().use { output -> input.copyTo(output) } }
        }
    }

    fun findModelStatus(): String {
        val root = java.io.File(filesDir, "find-models")
        val names = listOf("coco.onnx", "world14.onnx", "world14m.onnx", "find_models.tsv")
        return names.joinToString("; ") { name ->
            val f = java.io.File(root, name)
            "$name=${if (f.isFile && f.length() > 0) f.length() else 0}"
        }
    }

    /** Start one request; the next valid camera frame is consumed once. */
    fun requestSingleFind(target: String): String {
        val clean = target.trim()
        if (handle == 0L) return "寻物失败：核心尚未初始化"
        if (clean.isEmpty()) return "寻物失败：请先输入目标名称"
        if (findDeadline != 0L) return "正在处理上一次寻物"
        findResult.set(null)
        if (!wantCamera) return "寻物失败：请先连接 CS30"
        singleTarget = when (clean) {
            "水杯" -> "杯子"
            "水瓶" -> "瓶子"
            "电脑" -> "笔记本电脑"
            else -> clean
        }
        findDeadline = android.os.SystemClock.elapsedRealtime() + 5000
        return "正在寻找$clean，等待彩色帧"
    }

    override fun onBind(intent: Intent): IBinder = binder

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        enterForeground()
        return START_NOT_STICKY
    }

    private fun enterForeground() {
        if (foreground) return
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        nm.createNotificationChannel(NotificationChannel(CHANNEL_ID, "取流与触觉输出", NotificationManager.IMPORTANCE_LOW))
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE
        )
        val notification = Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle("灵触")
            .setContentText("正在取流和发送点阵")
            .setContentIntent(open)
            .setOngoing(true)
            .build()
        startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        foreground = true
    }

    /** All connection changes are serialized on the service's camera worker. */
    fun openCamera(device: UsbDevice, completed: (String?) -> Unit = {}) {
        if (!controlPending.compareAndSet(false, true)) {
            main.post { completed("相机正在处理操作，请稍后重试") }
            return
        }
        wantCamera = true
        cameraWorker.execute {
            try {
                if (destroying || !wantCamera || cameraHandle == 0L) return@execute
                retryCount = 0
                retryAt = Long.MAX_VALUE
                val error = closeCameraOnWorker() ?: openOnce(device)
                if (error != null) scheduleRecovery()
                main.post { if (!destroying) completed(error) }
            } finally { controlPending.set(false) }
        }
    }

    private fun openOnce(device: UsbDevice): String? {
        val activeHandle = cameraHandle
        if (activeHandle == 0L || destroying) return "采集服务正在关闭"
        cameraDeviceName = device.deviceName
        cameraStatus = "正在启动深度和彩色取流"
        acquireWakeLock()
        val error = try {
            NativeCore.nativeOpenCamera(activeHandle, this, device.deviceName, true)
        } catch (e: Exception) {
            "相机启动异常：${e.message}"
        }
        if (error != null) {
            cameraStatus = "开流失败：$error"
            if (!recording) releaseWakeLock()
        } else {
            cameraStatus = NativeCore.nativeCameraStatus(activeHandle)
        }
        healthySince = 0
        return error
    }

    // Called by JNI on the camera worker. These methods must remain available
    // if code shrinking is enabled in a future release build.
    fun usbDeviceIds(): Array<String> {
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        return usb.deviceList.values.filter {
            it.vendorId == MainActivity.CS30_VENDOR_ID && it.productId == MainActivity.CS30_PRODUCT_ID
        }.map { it.deviceName }.toTypedArray()
    }

    fun usbAuthorized(id: String): Boolean {
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        return usb.deviceList[id]?.let { usb.hasPermission(it) } ?: false
    }

    @Synchronized fun usbOpenFd(id: String): Int {
        // A timed-out cancel may still own this fd. Native cleanup is the only
        // authority allowed to close it; opening must never close it implicitly.
        if (connection != null) return -4
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        val device = usb.deviceList[id] ?: return -3
        if (!usb.hasPermission(device)) return -2
        val conn = usb.openDevice(device) ?: return -1
        val interfaces = (0 until device.interfaceCount).map { device.getInterface(it) }
            .sortedBy { it.alternateSetting }.distinctBy { it.id }
        for (iface in interfaces.filter { it.id == 0 || it.id == 1 }) {
            if (!conn.claimInterface(iface, true)) {
                conn.close()
                return -1
            }
        }
        connection = conn
        return conn.fileDescriptor
    }

    @Synchronized fun usbCloseFd() {
        connection?.close()
        connection = null
    }

    fun closeCamera() {
        wantCamera = false
        if (!stopPending.compareAndSet(false, true)) return
        cameraWorker.execute {
            try { if (!destroying) closeCameraOnWorker() }
            finally { stopPending.set(false) }
        }
    }

    private fun closeCameraOnWorker(): String? {
        finishFind("寻物失败：相机已断开")
        val error = if (cameraHandle != 0L) NativeCore.nativeCloseCamera(cameraHandle) else null
        findRuntime.close()
        // The native transport calls usbCloseFd only after real callback drain.
        if (!recording) releaseWakeLock()
        cameraStatus = error ?: "未连接"
        if (error != null) lastLog = error
        healthySince = 0
        return error
    }

    private fun scheduleRecovery(code: Int = NativeCore.nativeCameraCode(cameraHandle)) {
        retryAt = Long.MAX_VALUE
        if (cameraHandle == 0L || !wantCamera || destroying) return
        if (!recoverable(code)) return
        if (retryCount >= 3) {
            cameraStatus += "；自动重试已结束，请检查连接后重新连接"
            return
        }
        retryAt = android.os.SystemClock.elapsedRealtime() + (1000L shl retryCount)
        retryCount++
    }

    private fun recoverable(code: Int): Boolean = code == NativeCore.CAMERA_OPEN_FAILED || code == NativeCore.CAMERA_DISCONNECTED ||
        code == NativeCore.CAMERA_INTERRUPTED || code == NativeCore.CAMERA_IO_ERROR ||
        code == NativeCore.CAMERA_START_FAILED

    private fun pollCamera() {
        if (destroying || cameraHandle == 0L || !wantCamera) return
        val activeHandle = cameraHandle
        try {
            val now = android.os.SystemClock.elapsedRealtime()
            if (findDeadline != 0L && now >= findDeadline)
                finishFind("寻物失败：5 秒内未取得新帧，$cameraStatus")
            logPerformance(now)
            if (connection != null) {
                cameraStatus = NativeCore.nativeCameraStatus(activeHandle)
                val code = NativeCore.nativeCameraCode(activeHandle)
                if (recoverable(code)) {
                    if (retryAt == Long.MAX_VALUE) scheduleRecovery(code)
                } else if (NativeCore.nativeCameraStreaming(activeHandle)) {
                    if (healthySince == 0L) healthySince = now
                    if (now - healthySince >= 10000) retryCount = 0
                    if (findDeadline != 0L) {
                        val result = runCatching {
                            NativeCore.nativeFindTick(activeHandle, findRuntime, filesDir.resolve("find-models").absolutePath, singleTarget)
                        }.getOrElse { "推理异常：${it.message}" } ?: "寻物模式已退出或相机状态已改变"
                        when {
                            result.startsWith("寻物等待") -> Unit
                            result.startsWith("FIND_DIAG") || result.startsWith("寻物失败") -> finishFind(result)
                            else -> finishFind("寻物失败：$result")
                        }
                    }
                    return
                } else {
                    return
                }
            }
            if (now < retryAt) return
            retryAt = Long.MAX_VALUE
            // Drain the previous native owner before looking up/opening a new
            // Java connection. A timed-out drain keeps the FD and backs off.
            val closeError = closeCameraOnWorker()
            if (closeError != null) { scheduleRecovery(); return }
            val usb = getSystemService(Context.USB_SERVICE) as UsbManager
            val device = usb.deviceList.values.firstOrNull {
                it.vendorId == MainActivity.CS30_VENDOR_ID && it.productId == MainActivity.CS30_PRODUCT_ID
            } ?: run { retryAt = Long.MAX_VALUE; return }
            if (!usb.hasPermission(device)) {
                cameraStatus = "相机已重新插入，请在前台点击连接并授权"
                retryAt = Long.MAX_VALUE
                return
            }
            val error = openOnce(device)
            if (error != null) scheduleRecovery()
        } catch (e: Exception) {
            lastLog = "检查相机连接失败：${e.message}"
        }
    }

    fun resetCamera(): String? {
        if (handle == 0L) return cameraStatus
        if (!controlPending.compareAndSet(false, true)) return "相机正在处理操作，请稍后重试"
        wantCamera = true
        cameraWorker.execute {
            try {
                if (destroying || cameraHandle == 0L || !wantCamera) return@execute
                val usb = getSystemService(Context.USB_SERVICE) as UsbManager
                val device = usb.deviceList[cameraDeviceName] ?: run { cameraStatus = "未找到 CS30"; return@execute }
                if (!usb.hasPermission(device)) { cameraStatus = "请在前台连接相机并重新授权"; return@execute }
                retryCount = 0; retryAt = Long.MAX_VALUE
                val error = closeCameraOnWorker() ?: openOnce(device)
                if (error != null) { cameraStatus = error; scheduleRecovery() }
            } finally { controlPending.set(false) }
        }
        return null
    }

    // Keep JNI access serialized with open/close/destroy. JPEG decoding belongs
    // to a separate preview worker and never stalls USB callbacks or this queue.
    fun requestPreview(afterFrameId: Long, channels: Int, completed: (CameraPreviewFrame?) -> Unit) {
        try {
            cameraWorker.execute {
                val frame = runCatching {
                    if (!destroying && cameraHandle != 0L)
                        NativeCore.nativeCameraPreview(cameraHandle, afterFrameId, channels) else null
                }.getOrElse { lastLog = "读取预览失败：${it.message}"; null }
                main.post { completed(frame) }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            main.post { completed(null) }
        }
    }

    // UI-thread only: onDestroy clears handle on this same thread before the
    // native object is destroyed by cameraWorker.
    fun currentPreviewEpoch(): Long? {
        val activeHandle = handle
        return if (wantCamera && !destroying && activeHandle != 0L && NativeCore.nativeCameraStreaming(activeHandle))
            NativeCore.nativeCameraEpoch(activeHandle) else null
    }

    private fun logPerformance(now: Long) {
        if (now - lastPerfAt < 5000) return
        runCatching {
            val capture = JSONObject(NativeCore.nativeCameraMetrics(cameraHandle))
            val stats = JSONObject(NativeCore.nativeStatsJson(cameraHandle))
            val received = capture.getLong("received")
            val processed = stats.getLong("frames_processed")
            val epoch = capture.getLong("epoch")
            val seconds = if (epoch == lastPerfEpoch && lastPerfAt > 0) (now - lastPerfAt) / 1000.0 else 0.0
            capture.put("captureFps", if (seconds > 0) (received - lastReceived) / seconds else -1)
                .put("processFps", if (seconds > 0) (processed - lastProcessed) / seconds else -1)
                .put("engine", stats).put("diagnostics", NativeCore.nativeDeviceSummary(cameraHandle))
            Log.i("LTCameraCapture", capture.toString())
            Log.i("LTCameraGrid", NativeCore.nativeGridJson(cameraHandle))
            captureProgress = "通道：Android 授权 FD；已收 $received 组；预览复制 ${capture.getLong("previewCopies")} 次；" +
                "距新数据 %.0f ms".format(capture.getDouble("captureAgeMs"))
            lastReceived = received; lastProcessed = processed; lastPerfEpoch = epoch
        }.onFailure { lastLog = "采集诊断失败：${it.message}" }
        lastPerfAt = now
    }

    fun requestPlaneCheck(completed: (String) -> Unit) {
        cameraWorker.execute {
            if (destroying || cameraHandle == 0L) return@execute
            if (recording) { main.post { completed("录制中，算法暂停") }; return@execute }
            val report = NativeCore.nativePlaneCheck(cameraHandle)
            main.post { if (!destroying) completed(report) }
        }
    }

    /** 把最新栅格编码成新板（PCB1_2）帧发给手柄。返回 null 表示已发出或排队。 */
    fun sendLatest(): String? {
        if (handle == 0L) return cameraStatus
        if (policy == NativeCore.POLICY_UNSET) return "状态 2 的触点表示还没选（平或凸），不能发帧"
        val frame = NativeCore.nativeEncodeLatestPcb12(handle, policy) ?: return NativeCore.nativeLastError(handle)
        val error = handleLink.show(frame)
        if (error == null) {
            framesSent++
            lastFrameHex = frame.joinToString("") { "%02x".format(it.toInt() and 0xff) }
        }
        return error
    }

    private fun acquireWakeLock() {
        if (wakeLock?.isHeld == true) return
        val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "LingTouch:stream").apply { acquire() }
    }

    private fun releaseWakeLock() {
        wakeLock?.let { if (it.isHeld) it.release() }
        wakeLock = null
    }

    override fun onHandleState(state: String) {
        lastLog = "手柄：$state"
    }

    override fun isFrameCurrent(frame: ByteArray): Boolean {
        if (destroying || handle == 0L || policy == NativeCore.POLICY_UNSET) return false
        return NativeCore.nativeEncodeLatestPcb12(handle, policy)?.contentEquals(frame) == true
    }

    override fun onFrameDone(frame: ByteArray, shown: Boolean) {
        if (shown) framesShown++
        if (continuousSend) main.postDelayed(continuousTick, CONTINUOUS_GAP_MS)
    }

    override fun onHandleButton() {
        if (handle != 0L) NativeCore.nativeHandleButton(handle)
        lastLog = "手柄：模式切换请求（0x04）"
    }

    override fun onHandleLog(message: String) {
        lastLog = message
    }

    override fun onDestroy() {
        main.removeCallbacks(rotationTick)
        stopRotationLog()
        destroying = true
        main.removeCallbacks(interactionTick)
        wantCamera = false
        cameraPoll?.cancel(false)
        unregisterReceiver(usbEvents)
        continuousSend = false
        handleLink.disconnect()
        imuLink.disconnect()
        val closingHandle = handle
        handle = 0
        voice.close { cameraWorker.execute {
            if (closingHandle != 0L) {
                NativeCore.nativeCloseCamera(closingHandle)
                findRuntime.close()
                NativeCore.nativeDestroy(closingHandle)
            }
            cameraHandle = 0L
            // Native may retain one isolated owner while cancellation finishes.
            // Its JNI global ref keeps this service's connection alive safely.
            releaseWakeLock()
        }; cameraWorker.shutdown() }
        super.onDestroy()
    }
}
