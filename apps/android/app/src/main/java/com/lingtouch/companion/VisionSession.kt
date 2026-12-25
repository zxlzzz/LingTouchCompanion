package com.lingtouch.companion

internal class VisionSession(path: String, threads: Int = 2) : AutoCloseable {
    init { System.loadLibrary("lingtouch_jni") }
    private var handle = open(path, threads)
    private external fun open(path: String, threads: Int): Long
    private external fun release(handle: Long)
    private external fun describe(handle: Long, input: Boolean): Array<Any>
    @Synchronized fun specs(input: Boolean): Array<Any> {
        check(handle != 0L) { "Session closed" }
        return describe(handle, input)
    }
    private external fun infer(handle: Long, data: FloatArray, shape: LongArray): Array<Any>

    @Synchronized fun run(input: FloatArray, shape: LongArray): Pair<LongArray, FloatArray> {
        check(handle != 0L) { "Session closed" }
        val result = infer(handle, input, shape)
        return (result[0] as LongArray) to (result[1] as FloatArray)
    }

    @Synchronized override fun close() {
        release(handle)
        handle = 0
    }
}
