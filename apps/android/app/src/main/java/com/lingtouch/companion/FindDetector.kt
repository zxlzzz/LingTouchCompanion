package com.lingtouch.companion

import android.content.Context
import android.graphics.BitmapFactory

/** Android only decodes the camera JPEG. Model execution and postprocessing are desktop-shared. */
class FindDetector(context: Context) : AutoCloseable {
    private val model = context.assets.open("models/yolov8s_640x480.onnx").use { FindModel(it.readBytes()) }
    fun run(jpeg: ByteArray, category: Int, threshold: Double): FindModel.Prediction {
        val bitmap = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size) ?: error("无法读取相机彩色画面")
        val pixels = IntArray(640 * 480)
        try {
            require(bitmap.width == 640 && bitmap.height == 480) { "相机彩色尺寸不符" }
            bitmap.getPixels(pixels, 0, 640, 0, 0, 640, 480)
        } finally { bitmap.recycle() }
        return model.run(pixels, category, threshold)
    }
    override fun close() { model.close() }
}

data class FindPair(val id: Long, val ageMs: Double, val jpeg: ByteArray)
