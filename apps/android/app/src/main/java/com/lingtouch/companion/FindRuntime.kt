package com.lingtouch.companion

import android.graphics.BitmapFactory
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Android inference and JPEG decoding used by the native FindView worker. */
class FindRuntime {
    private var session: VisionSession? = null

    fun load(path: String, threads: Int) {
        close()
        session = VisionSession(path, threads)
    }

    fun specs(input: Boolean): Array<Any> = checkNotNull(session).specs(input)

    fun predict(bytes: ByteArray, shape: LongArray): Array<Any> {
        val input = FloatArray(bytes.size / Float.SIZE_BYTES)
        ByteBuffer.wrap(bytes).order(ByteOrder.nativeOrder()).asFloatBuffer().get(input)
        val (sizes, values) = checkNotNull(session).run(input, shape)
        val data = ByteBuffer.allocate(values.size * Float.SIZE_BYTES).order(ByteOrder.nativeOrder())
        data.asFloatBuffer().put(values)
        return arrayOf(sizes, data.array())
    }

    fun decode(jpeg: ByteArray, width: Int, height: Int): ByteArray {
        val bitmap = checkNotNull(BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size))
        try {
            check(bitmap.width == width && bitmap.height == height)
            val pixels = IntArray(width * height)
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height)
            val rgba = ByteArray(pixels.size * 4)
            pixels.forEachIndexed { index, pixel ->
                rgba[index * 4] = (pixel ushr 16).toByte()
                rgba[index * 4 + 1] = (pixel ushr 8).toByte()
                rgba[index * 4 + 2] = pixel.toByte()
                rgba[index * 4 + 3] = 0xff.toByte()
            }
            return rgba
        } finally {
            bitmap.recycle()
        }
    }

    fun close() {
        session?.close()
        session = null
    }
}
