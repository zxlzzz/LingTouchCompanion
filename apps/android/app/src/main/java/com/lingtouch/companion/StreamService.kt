package com.lingtouch.companion

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.os.Binder
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager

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

    private val binder = LocalBinder()
    private val main = Handler(Looper.getMainLooper())
    private var connection: UsbDeviceConnection? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private var foreground = false

    var handle: Long = 0
        private set
    lateinit var handleLink: HandleLink
        private set

    lateinit var finder: FindController
        private set

    lateinit var imuLink: WitImuLink
        private set

    @Volatile var cameraStatus = "未连接"
        private set(value) { field = value; AppDiagnostics.record("CAMERA status", value) }
    @Volatile var lastLog = ""
        private set(value) { field = value; AppDiagnostics.record("STATUS", value) }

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
        AppDiagnostics.init(this)
        handle = NativeCore.nativeCreate()
        if (handle == 0L) { cameraStatus = "核心初始化失败"; AppDiagnostics.error("CORE", NativeCore.nativeCreateError()) }
        else policy = NativeCore.nativeConfigUnknownPolicy(handle)
        handleLink = HandleLink(this, this)
        if (handle != 0L) finder = FindController(this, handle, handleLink)
        imuLink = WitImuLink(
            this,
            startInput = { if (handle == 0L) "核心未初始化" else NativeCore.nativeStartImu(handle) },
            stopInput = { if (handle != 0L) NativeCore.nativeStopImu(handle) },
            pushInput = { bytes, receivedNs ->
                if (handle != 0L) NativeCore.nativePushImuNotify(handle, bytes, receivedNs)
            },
        )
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

    /** 返回 null 表示已开流。会阻塞约 3 秒（Commit 约 2.36 s），不要在主线程调用。 */
    @Synchronized
    fun openCamera(device: UsbDevice): String? {
        AppDiagnostics.usb(this, "openCamera requested")
        if (handle == 0L) return failCamera("核心初始化失败：" + NativeCore.nativeCreateError())
        closeCamera()
        cameraStatus = "正在连接"
        val error = try {
            NativeCore.nativeSetColorEnabled(handle, true)
            openOnce(device)
        } catch (e: Exception) { android.util.Log.getStackTraceString(e) }
        if (error != null) return failCamera(error)
        acquireWakeLock()
        cameraStatus = "已开流"
        AppDiagnostics.connectionSucceeded()
        finder.cameraConnected()
        return null
    }

    private fun failCamera(original: String): String {
        cameraStatus = "连接失败，请再次点击连接"
        if (::finder.isInitialized) finder.cameraFailed(original) else AppDiagnostics.error("CAMERA", original)
        return original
    }

    private fun openOnce(device: UsbDevice): String? {
        val usb = getSystemService(Context.USB_SERVICE) as UsbManager
        AppDiagnostics.record("USB", "openDevice name=" + device.deviceName + " permission=" + usb.hasPermission(device))
        val conn = usb.openDevice(device)
        AppDiagnostics.record("USB", "openDevice isNull=" + (conn == null) + " fd=" + (conn?.fileDescriptor ?: -1))
        if (conn == null) return "UsbManager.openDevice returned null; permission=" + usb.hasPermission(device) + "; device=" + device.deviceName
        val error = try {
            claimCameraInterfaces(device, conn)
            NativeCore.nativeOpenCamera(handle, conn.fileDescriptor)?.let {
                it + "\n\nNative/libusb \u539f\u59cb\u65e5\u5fd7\uff1a\n" + NativeCore.nativeUsbLog()
            }
        } catch (e: Exception) {
            android.util.Log.getStackTraceString(e)
        }
        AppDiagnostics.record("USB", "nativeOpenCamera result=" + (error ?: "success"))
        if (error != null) {
            conn.close()
            AppDiagnostics.record("USB", "closed fd after failed open")
            return error
        }
        connection = conn
        return null
    }

    private fun claimCameraInterfaces(device: UsbDevice, conn: UsbDeviceConnection) {
        val interfaces = (0 until device.interfaceCount).map { device.getInterface(it) }
            .sortedBy { it.alternateSetting }
            .distinctBy { it.id }.associateBy { it.id }
        for (id in 0..1) {
            val usbInterface = checkNotNull(interfaces[id]) { "CS30 USB interface $id is missing" }
            val claimed = conn.claimInterface(usbInterface, true)
            AppDiagnostics.record("USB", "claimInterface id=$id alt=${usbInterface.alternateSetting} force=true result=$claimed")
            check(claimed) { "UsbDeviceConnection.claimInterface($id, force=true) returned false" }
        }
    }

    @Synchronized
    fun closeCamera() {
        if (::finder.isInitialized) finder.cameraStopped()
        AppDiagnostics.record("USB", "closeCamera fd=" + (connection?.fileDescriptor ?: -1))
        if (handle != 0L) NativeCore.nativeCloseCamera(handle)  // 先停流、release，再关 fd
        connection?.close()
        connection = null
        AppDiagnostics.record("USB", "closeCamera success")
        releaseWakeLock()
        cameraStatus = "未连接"
    }

    fun resetCamera(): String? = if (handle == 0L) cameraStatus else NativeCore.nativeResetCamera(handle)

    /** 把最新栅格编码成旧板帧发给手柄。返回 null 表示已发出或排队。 */
    fun sendLatest(): String? {
        if (handle == 0L) return cameraStatus
        if (policy == NativeCore.POLICY_UNSET) return "状态 2 的触点表示还没选（平或凸），不能发帧"
        val frame = NativeCore.nativeEncodeLatest(handle, policy) ?: return NativeCore.nativeLastError(handle)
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
        if (::finder.isInitialized) finder.session.connectionChanged()
    }

    override fun onFrameDone(frame: ByteArray, shown: Boolean) {
        if (shown) framesShown++
        if (::finder.isInitialized) finder.session.frameDone(frame, shown)
        if (continuousSend) main.postDelayed(continuousTick, CONTINUOUS_GAP_MS)
    }

    override fun onHandleButton() {
        lastLog = "手柄：按键扫描请求（0x04）"
        if (::finder.isInitialized) finder.session.repeat()
    }

    override fun onHandleLog(message: String) {
        lastLog = message
    }

    override fun onDestroy() {
        continuousSend = false
        imuLink.disconnect()
        if (::finder.isInitialized) {
            finder.close {
                closeCamera()
                if (handle != 0L) NativeCore.nativeDestroy(handle)
                handle = 0
            }
            main.postDelayed({ handleLink.disconnect() }, 1800)
        } else {
            closeCamera(); handleLink.disconnect()
            if (handle != 0L) NativeCore.nativeDestroy(handle)
            handle = 0
        }
        super.onDestroy()
    }
}
