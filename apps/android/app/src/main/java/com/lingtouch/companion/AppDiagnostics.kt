package com.lingtouch.companion

import android.content.Context
import android.hardware.usb.UsbManager
import android.os.Build
import android.util.Log
import java.io.File
import java.io.FileOutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Independent error channel: normal speech and status can never clear it. */
object AppDiagnostics {
    private var app: Context? = null
    @Volatile var latestError: String = ""
        private set
    private lateinit var logFile: File
    @Synchronized fun init(context: Context) {
        if (app != null) return
        val c = context.applicationContext
        app = c
        logFile = File(c.getExternalFilesDir(null) ?: c.filesDir, "lingtouch_log.txt")
        latestError = c.getSharedPreferences("diagnostics", Context.MODE_PRIVATE).getString("latest_error", "") ?: ""
        record("APP", "start manufacturer=" + Build.MANUFACTURER + " model=" + Build.MODEL + " Android=" + Build.VERSION.RELEASE + " sdk=" + Build.VERSION.SDK_INT + " log=" + logFile.absolutePath)
        NativeCore.nativeSetLogPath(logFile.absolutePath)
    }
    @Synchronized fun file(context: Context): File { init(context); return logFile }
    @Synchronized fun record(source: String, text: String) {
        if (app == null) return
        val stamp = SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS Z", Locale.ROOT).format(Date())
        val lines = text.split('\n').joinToString("\n", postfix = "\n") { "$stamp [$source] $it" }
        try { FileOutputStream(logFile, true).use { it.write(lines.toByteArray(Charsets.UTF_8)) } }
        catch (e: Exception) { Log.e("LingTouchLog", "Cannot append " + logFile.absolutePath, e) }
    }
    @Synchronized fun error(source: String, original: String) {
        latestError = original
        app?.getSharedPreferences("diagnostics", Context.MODE_PRIVATE)?.edit()?.putString("latest_error", original)?.commit()
        record("ERROR/$source", original)
    }
    @Synchronized fun connectionSucceeded() {
        latestError = ""
        app?.getSharedPreferences("diagnostics", Context.MODE_PRIVATE)?.edit()?.remove("latest_error")?.commit()
        record("USB", "connection succeeded; cleared latest error")
    }
    fun usb(context: Context, stage: String) {
        val manager = context.getSystemService(Context.USB_SERVICE) as UsbManager
        try {
            record("USB", "$stage deviceCount=" + manager.deviceList.size)
            for (d in manager.deviceList.values) {
                record("USB", "$stage name=" + d.deviceName + " VID=%04x PID=%04x permission=".format(d.vendorId, d.productId) + manager.hasPermission(d) + " interfaces=" + d.interfaceCount)
                for (i in 0 until d.interfaceCount) {
                    val intf = d.getInterface(i)
                    record("USB", "interface[$i] id=" + intf.id + " alternate=" + intf.alternateSetting + " class=" + intf.interfaceClass + " subclass=" + intf.interfaceSubclass + " protocol=" + intf.interfaceProtocol + " endpoints=" + intf.endpointCount)
                    for (j in 0 until intf.endpointCount) {
                        val ep = intf.getEndpoint(j)
                        record("USB", "endpoint[$i/$j] address=0x%02x".format(ep.address) + " direction=" + ep.direction + " type=" + ep.type + " maxPacketSize=" + ep.maxPacketSize + " interval=" + ep.interval)
                    }
                }
            }
        } catch (e: Exception) { error("USB inventory", Log.getStackTraceString(e)) }
    }
}
