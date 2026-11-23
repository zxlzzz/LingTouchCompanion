package com.lingtouch.companion

import android.Manifest
import android.app.Activity
import android.app.PendingIntent
import android.content.*
import android.content.pm.PackageManager
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.*
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.ScrollView
import android.net.Uri

/** Accessible finding screen: spoken sentence, two targets and connection entries. */
class MainActivity : Activity() {
    companion object {
        const val ACTION_USB_PERMISSION = "com.lingtouch.companion.USB_PERMISSION"
        const val CS30_VENDOR_ID = 0x2207
        const val CS30_PRODUCT_ID = 0x0016
        const val REQUEST_PERMISSIONS = 1
        private const val USB_DISCOVERY_RETRIES = 4
        private const val USB_DISCOVERY_DELAY_MS = 500L
    }
    private val main = Handler(Looper.getMainLooper())
    private var service: StreamService? = null
    private var bound = false
    private lateinit var sentence: TextView
    private lateinit var recentError: TextView
    private var cameraConnecting = false
    private var attachedCamera: UsbDevice? = null
    private lateinit var camera: Button
    private lateinit var handle: Button
    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName, binder: IBinder) {
            service = (binder as StreamService.LocalBinder).service()
        }
        override fun onServiceDisconnected(name: ComponentName) { service = null }
    }
    private fun message(text: String) {
        AppDiagnostics.record("STATUS", text)
        val s = service
        if (s != null && s.handle != 0L) s.finder.session.status(text) else sentence.text = text
    }
    private fun cameraFailure(original: String) {
        val s = service
        if (s != null && s.handle != 0L) s.finder.cameraFailed(original)
        else { AppDiagnostics.error("CAMERA", original); sentence.text = SpeechGate.CAMERA_FAILURE }
        recentError.text = "最近错误\n" + AppDiagnostics.latestError
    }
    private fun shareLog() {
        AppDiagnostics.record("UI", "share log requested")
        val uri = Uri.parse("content://" + packageName + ".logs/lingtouch_log.txt")
        val share = Intent(Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(Intent.EXTRA_STREAM, uri)
            clipData = ClipData.newRawUri("灵触日志", uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        try { startActivity(Intent.createChooser(share, "分享日志")) }
        catch (e: Exception) { AppDiagnostics.error("SHARE", android.util.Log.getStackTraceString(e)); message("无法打开分享，请看最近错误") }
    }
    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> {
                    AppDiagnostics.record("USB", "permission callback granted=" + intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false))
                    AppDiagnostics.usb(context, "permission callback")
                    if (intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)) {
                        connectCamera(cs30From(intent))
                    } else cameraFailure("USB permission denied: EXTRA_PERMISSION_GRANTED=false")
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val device = cs30From(intent)
                    if (device != null) {
                        if (attachedCamera?.deviceName == device.deviceName) attachedCamera = null
                        AppDiagnostics.usb(context, "USB_DEVICE_DETACHED name=" + device.deviceName)
                        val s = service ?: return
                        if (s.handle == 0L) return
                        cameraFailure("USB_DEVICE_DETACHED name=" + device.deviceName + " VID=%04x PID=%04x".format(device.vendorId, device.productId))
                        Thread { s.closeCamera() }.start()
                    }
                }
            }
        }
    }
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        AppDiagnostics.init(this)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(buildUi())
        val filter = IntentFilter(ACTION_USB_PERMISSION).apply { addAction(UsbManager.ACTION_USB_DEVICE_DETACHED) }
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        else registerReceiver(receiver, filter)
        recordUsbAttach(intent)
        permissions()
    }
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        recordUsbAttach(intent)
    }
    private fun isCs30(device: UsbDevice): Boolean =
        device.vendorId == CS30_VENDOR_ID && device.productId == CS30_PRODUCT_ID

    @Suppress("DEPRECATION")
    private fun cs30From(intent: Intent): UsbDevice? =
        intent.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE)?.takeIf(::isCs30)

    private fun recordUsbAttach(intent: Intent) {
        if (intent.action != UsbManager.ACTION_USB_DEVICE_ATTACHED) return
        attachedCamera = cs30From(intent) ?: return
        AppDiagnostics.usb(this, "USB_DEVICE_ATTACHED name=" + attachedCamera?.deviceName)
    }
    private fun requiredPermissions(): List<String> {
        val list = mutableListOf(Manifest.permission.CAMERA)
        if (Build.VERSION.SDK_INT >= 31) {
            list += Manifest.permission.BLUETOOTH_SCAN; list += Manifest.permission.BLUETOOTH_CONNECT
        } else list += Manifest.permission.ACCESS_FINE_LOCATION
        return list.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
    }
    private fun permissions(): Boolean {
        val missing = requiredPermissions()
        if (missing.isNotEmpty()) { requestPermissions(missing.toTypedArray(), REQUEST_PERMISSIONS); return false }
        startForegroundService(Intent(this, StreamService::class.java))
        if (!bound) bound = bindService(Intent(this, StreamService::class.java), connection, Context.BIND_AUTO_CREATE)
        return true
    }
    override fun onRequestPermissionsResult(code: Int, requested: Array<out String>, grants: IntArray) {
        super.onRequestPermissionsResult(code, requested, grants)
        AppDiagnostics.record("PERMISSION", "runtime result code=$code requested=" + requested.joinToString() + " results=" + grants.joinToString())
        if (requiredPermissions().isEmpty()) permissions()
        else { AppDiagnostics.error("PERMISSION", "Missing runtime permissions: " + requiredPermissions().joinToString()); message("请允许相机和蓝牙权限后再连接") }
    }
    private fun connectCamera(permissionDevice: UsbDevice? = null) {
        if (cameraConnecting || !permissions()) return
        cameraConnecting = true
        camera.isEnabled = false
        discoverCamera(permissionDevice, USB_DISCOVERY_RETRIES)
    }

    private fun finishCameraAttempt() {
        cameraConnecting = false
        camera.isEnabled = true
    }

    private fun discoverCamera(permissionDevice: UsbDevice?, retries: Int) {
        try {
            val usb = getSystemService(Context.USB_SERVICE) as UsbManager
            val devices = usb.deviceList
            val listed = devices.values.firstOrNull(::isCs30)
            // Activity intents can be supplied externally. Only use an event device if Android
            // already grants access. A stale descriptor still has to pass UsbManager.openDevice.
            val device = listed ?: (permissionDevice ?: attachedCamera)?.takeIf(usb::hasPermission)
            val s = service
            AppDiagnostics.record("USB", "discover deviceCount=${devices.size} source=" +
                when {
                    listed != null -> "deviceList"
                    device != null -> "system event with permission"
                    else -> "none"
                })
            if (retries > 0 && (s == null || device == null && devices.isEmpty())) {
                if (retries == USB_DISCOVERY_RETRIES) message("正在检测 USB 相机")
                main.postDelayed({ discoverCamera(permissionDevice, retries - 1) }, USB_DISCOVERY_DELAY_MS)
                return
            }
            if (device == null || s == null) {
                AppDiagnostics.usb(this, "camera discovery ended")
                val reason = when {
                    device != null -> "相机已找到，但连接服务未就绪"
                    devices.isEmpty() -> "系统未报告任何 USB 设备（deviceCount=0），未找到 CS30"
                    else -> "未找到 CS30（VID=2207 PID=0016），系统报告 ${devices.size} 个 USB 设备"
                }
                finishCameraAttempt()
                cameraFailure(reason)
                return
            }
            if (!usb.hasPermission(device)) {
                val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
                val intent = Intent(ACTION_USB_PERMISSION).setPackage(packageName)
                AppDiagnostics.record("USB", "requestPermission name=" + device.deviceName)
                usb.requestPermission(device, PendingIntent.getBroadcast(this, 0, intent, flags))
                finishCameraAttempt()
                return
            }
            AppDiagnostics.usb(this, "connecting to CS30")
            message("正在连接相机")
            Thread {
                try {
                    val error = s.openCamera(device)
                    main.post { if (error == null) message("相机已连接，请选择找杯子或找瓶子") }
                } catch (e: Exception) {
                    val original = android.util.Log.getStackTraceString(e)
                    main.post { cameraFailure(original) }
                } finally { main.post { finishCameraAttempt() } }
            }.start()
        } catch (e: Exception) {
            finishCameraAttempt()
            cameraFailure(android.util.Log.getStackTraceString(e))
        }
    }
    private fun begin(category: Int) {
        if (!permissions()) return
        val s = service ?: run { message("正在准备寻物，请稍后再点"); return }
        if (s.handle != 0L) s.finder.begin(category) else message(s.cameraStatus)
    }
    private fun buildUi(): View {
        val column = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(24, 32, 24, 24) }
        sentence = TextView(this).apply {
            text = "请连接相机和手柄，选择要找的物品"; textSize = 30f
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_NONE
            minHeight = (100 * resources.displayMetrics.density).toInt()
            column.addView(this, LinearLayout.LayoutParams(-1, -2))
        }
        fun button(label: String, action: () -> Unit) = Button(this).apply {
            text = label; textSize = 24f; minimumHeight = (88 * resources.displayMetrics.density).toInt()
            setOnClickListener { action() }; column.addView(this, LinearLayout.LayoutParams(-1, -2))
        }
        recentError = TextView(this).apply {
            textSize = 14f
            setTextIsSelectable(true)
            text = "最近错误\n" + AppDiagnostics.latestError.ifEmpty { "无" }
            column.addView(this, LinearLayout.LayoutParams(-1, -2))
        }
        button("分享日志") { shareLog() }
        button("找杯子") { begin(41) }
        button("找瓶子") { begin(39) }
        camera = button("连接相机") { connectCamera() }
        handle = button("连接手柄") { if (permissions()) service?.handleLink?.scanAndConnect() }
        return ScrollView(this).apply { addView(column) }
    }
    private val poll = object : Runnable {
        override fun run() {
            val errorText = "最近错误\n" + AppDiagnostics.latestError.ifEmpty { "无" }
            if (recentError.text.toString() != errorText) recentError.text = errorText
            service?.let { s ->
                if (s.handle != 0L) {
                    val current = s.finder.session.sentence()
                    if (sentence.text.toString() != current) sentence.text = current
                }
                camera.text = "连接相机 · " + s.cameraStatus
                handle.text = "连接手柄 · " + s.handleLink.state
            }
            main.postDelayed(this, 200)
        }
    }
    override fun onResume() { super.onResume(); main.post(poll) }
    override fun onPause() { main.removeCallbacks(poll); super.onPause() }
    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        service?.let { if (it.handle != 0L) it.finder.session.end() }
        stopService(Intent(this, StreamService::class.java)); finish()
    }
    override fun onDestroy() {
        main.removeCallbacksAndMessages(null); unregisterReceiver(receiver)
        if (bound) unbindService(connection)
        super.onDestroy()
    }
}
