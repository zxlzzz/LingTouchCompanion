package com.lingtouch.companion

/** Admission happens immediately before TTS, never when a status is merely displayed. */
class SpeechGate {
    companion object { const val CAMERA_FAILURE = "相机连接失败，请看屏幕" }
    private val spoken = mutableMapOf<String, Long>()
    private var cameraErrorSpoken = false
    @Synchronized fun allow(text: String, now: Long): Boolean {
        if (text == CAMERA_FAILURE && cameraErrorSpoken) return false
        val previous = spoken[text]
        if (previous != null && now - previous < 10000) return false
        spoken[text] = now
        if (text == CAMERA_FAILURE) cameraErrorSpoken = true
        return true
    }
    @Synchronized fun connectionSucceeded() { cameraErrorSpoken = false }
}
