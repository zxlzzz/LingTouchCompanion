package com.lingtouch.companion

import android.content.Context
import android.media.AudioRecord
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

private fun await(latch: CountDownLatch) = check(latch.await(5, TimeUnit.SECONDS)) { "timed out" }
private fun close(voice: VoiceController) {
    val done = CountDownLatch(1)
    voice.close { done.countDown() }
    await(done)
}
private fun reset() {
    Context.permission=0
    NativeCore.cancellations.set(0); NativeCore.finishes.set(0)
    NativeCore.wakeBegins.set(0)
    NativeCore.accept = {}; AudioRecord.creation = {}; AudioRecord.starts = 0; AudioRecord.releases = 0
}

fun main() {
    reset()
    run {
        val entered = CountDownLatch(1); val release = CountDownLatch(1)
        NativeCore.accept = { entered.countDown(); await(release) }
        val voice = VoiceController(Context(), 1)
        voice.setWakeEnabled(false);voice.resume()
        voice.startListening(); await(entered)
        voice.stopListening()
        voice.stopListening(true)
        check(NativeCore.cancellations.get() == 1) { "cancel must reach native after recording stopped" }
        // Repeated finish requests must not revoke cancellation.
        voice.stopListening()
        release.countDown(); close(voice)
        check(NativeCore.finishes.get() == 0) { "cancelled utterance must not finish/execute" }
        check(AudioRecord.releases == 1)
        check(!voice.status.startsWith("语音识别失败")) { voice.status }
        println("PASS finish then cancel invalidates in-flight recognition and drains before close")
    }
    reset()
    run {
        val entered = CountDownLatch(1); val release = CountDownLatch(1)
        AudioRecord.creation = { entered.countDown(); await(release) }
        val voice = VoiceController(Context(), 1)
        voice.setWakeEnabled(false);voice.resume()
        voice.startListening(); await(entered)
        voice.stopListening(true)
        voice.startListening() // The old recorder still owns the task slot.
        release.countDown(); close(voice)
        check(AudioRecord.starts == 0) { "cancelled creation must never start the microphone" }
        check(AudioRecord.releases == 1) { "old recorder must release exactly once" }
        check(NativeCore.finishes.get() == 0)
        println("PASS cancel during recorder creation blocks restart, skips start and releases once")
    }
    reset()
    run {
        val entered = CountDownLatch(1); val release = CountDownLatch(1)
        AudioRecord.creation = { entered.countDown(); await(release) }
        val voice = VoiceController(Context(), 1)
        voice.resume();await(entered)
        check(NativeCore.wakeBegins.get()==1)
        voice.pause();release.countDown();close(voice)
        check(AudioRecord.starts==0);check(AudioRecord.releases==1)
        println("PASS foreground enters native wake gate; background cancels pending recorder without starting")
    }
    reset()
    run {
        Context.permission=1
        val voice=VoiceController(Context(),1)
        voice.resume();voice.startListening();close(voice)
        check(AudioRecord.starts==0);check(NativeCore.wakeBegins.get()==0)
        check(voice.status.contains("麦克风权限"))
        println("PASS denied microphone never starts wake/recording and keeps actionable status")
    }
    println("4 voice lifecycle cases passed (mock Android/native; not a real-device test)")
}
