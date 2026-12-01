package android.media

class AudioRecord(source: Int, rate: Int, channel: Int, format: Int, buffer: Int) {
    companion object {
        const val STATE_INITIALIZED = 1
        @Volatile var creation: () -> Unit = {}
        @Volatile var starts = 0
        @Volatile var releases = 0
        fun getMinBufferSize(rate: Int, channel: Int, format: Int) = 3200
    }
    init { creation() }
    val state = STATE_INITIALIZED
    fun startRecording() { starts++ }
    fun read(data: ByteArray, offset: Int, count: Int): Int = count
    fun stop() {}
    fun release() { releases++ }
}
