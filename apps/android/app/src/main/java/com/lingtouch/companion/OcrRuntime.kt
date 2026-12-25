package com.lingtouch.companion

import android.content.Context
import android.graphics.Bitmap
import java.io.File

class OcrRuntime(private val context: Context) : AutoCloseable {
    init { System.loadLibrary("lingtouch_jni") }
    private var handle = 0L
    private external fun openReader(path: String): Long
    private external fun closeReader(handle: Long)
    private external fun readImage(handle: Long, rgba: ByteArray, width: Int, height: Int): ByteArray

    fun loadBundled() {
        close()
        val dir = File(context.filesDir, "ocr").apply { mkdirs() }
        for (name in listOf("ocr_det.onnx", "ocr_rec.onnx")) {
            context.assets.open("ocr/$name").use { input ->
                File(dir, name).outputStream().use { input.copyTo(it) }
            }
        }
        val dictionary = context.assets.open("ocr/ocr_rec.yml").bufferedReader().useLines { lines ->
            lines.dropWhile { it.trim() != "character_dict:" }.drop(1)
                .takeWhile { it.startsWith("  - ") }.map {
                    val raw = it.substring(4)
                    if (raw.startsWith("'") && raw.endsWith("'")) raw.drop(1).dropLast(1).replace("''", "'")
                    else raw
                }.toList()
        }
        File(dir, "ctc.txt").writeText((listOf("") + dictionary + " ").joinToString("\n") + "\n")
        File(dir, "ocr_models.tsv").writeText("ocr_det.onnx ocr_rec.onnx ctc.txt\n")
        handle = openReader(dir.absolutePath)
        check(handle != 0L) { "OCR 初始化失败" }
    }

    fun recognize(bitmap: Bitmap): String {
        check(handle != 0L) { "OCR 模型未加载" }
        val w = bitmap.width
        val h = bitmap.height
        val pixels = IntArray(w * h)
        bitmap.getPixels(pixels, 0, w, 0, 0, w, h)
        val rgba = ByteArray(w * h * 4)
        pixels.forEachIndexed { i, pixel ->
            rgba[i * 4] = (pixel ushr 16).toByte()
            rgba[i * 4 + 1] = (pixel ushr 8).toByte()
            rgba[i * 4 + 2] = pixel.toByte()
            rgba[i * 4 + 3] = 0xff.toByte()
        }
        return readImage(handle, rgba, w, h).toString(Charsets.UTF_8)
    }

    override fun close() {
        closeReader(handle)
        handle = 0
    }
}
