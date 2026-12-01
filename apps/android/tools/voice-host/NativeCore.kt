package com.lingtouch.companion

import java.util.concurrent.atomic.AtomicInteger

object NativeCore {
    val cancellations = AtomicInteger()
    val finishes = AtomicInteger()
    val wakeBegins = AtomicInteger()
    @Volatile var accept: () -> Unit = {}
    fun nativeLoadSpeech(handle: Long, root: String): String? = error("not a model test")
    fun nativeBeginSpeech(handle: Long, waitForWake: Boolean): String? { if(waitForWake)wakeBegins.incrementAndGet();return null }
    fun nativeAcceptSpeech(handle: Long, bytes: ByteArray): String? { accept(); return null }
    fun nativeInteractionState(handle: Long) = "{\"speechReady\":true,\"listening\":false,\"waitingForWake\":false}"
    fun nativeCancelSpeech(handle: Long) { cancellations.incrementAndGet() }
    fun nativeFinishSpeech(handle: Long): String? { finishes.incrementAndGet(); return null }
    fun nativeSynthesize(handle: Long, text: String): ByteArray? = error("not a synthesis test")
    fun nativeLastError(handle: Long) = ""
}
