package com.lingtouch.companion

import java.util.ArrayDeque
import java.util.Locale

/** Direct port of Harmony FindSession.ets, free of Android APIs for desktop equivalence tests.
 * Inference runs outside this lock. Generation rejects its result after a target change or end.
 */
class FindSession(private val config: FindConfig, private val out: Output, private val clock: Clock) {
    interface Output { fun show(frame: ByteArray): Boolean; fun connected(): Boolean; fun say(text: String) }
    fun interface Geometry { fun locate(box: FindDetection, temporal: Boolean, reset: Boolean): Position }
    fun interface Clock { fun now(): Long }
    class Position {
        @JvmField var ok = false
        @JvmField var near = false
        @JvmField var shapeReady = false
        @JvmField var distance = 0.0
        @JvmField var bearing = 0.0
        @JvmField var cells = FLAT
    }
    companion object { @JvmField val FLAT = "0".repeat(54) }
    private val history = ArrayDeque<Int>()
    private var category = 39
    private var generation = 0L
    private var lastSeen = 0L
    private var lastPair = clock.now()
    private var lastGuide = 0L
    private var lastLost = clock.now()
    private var active = false
    private var closed = false
    private var locked = false
    private var resetShape = true
    private var wasNear = false
    private var nearAnnounced = false
    private var previous: FindDetection? = null
    private var lastPosition: Position? = null
    private var desired = FLAT
    private var sent = ""
    private var sentence = "请连接相机和手柄，选择要找的物品"
    private fun setting(key: String) = config.value(key, category)
    private fun name() = if (category == 41) "杯子" else "瓶子"
    private fun say(text: String) { if (!closed) { sentence = text; out.say(text) } }
    private fun send() {
        if (!closed && desired != sent && out.show(NewBoardFrame.encode(desired, false, false))) sent = desired
    }
    private fun clear() { desired = FLAT; wasNear = false; nearAnnounced = false; send() }
    private fun add(hit: Int) { history.add(hit); while (history.size > setting("CONFIRM_WINDOW")) history.removeFirst() }
    private fun anyHit() = history.contains(1)
    private fun resetIdentity() { locked = false; resetShape = true; history.clear(); previous = null }
    @Synchronized fun begin(target: Int) {
        if (closed || (target != 39 && target != 41)) return
        generation++; resetIdentity(); category = target; lastSeen = 0; lastLost = clock.now(); lastGuide = 0
        clear(); active = true; say("开始寻找" + name() + "，请缓慢转动身体")
    }
    @Synchronized fun end() { generation++; resetIdentity(); active = false; clear(); say("已结束寻物") }
    @Synchronized fun repeat() { if (!closed) out.say(sentence) }
    @Synchronized fun connectionChanged() {
        sent = ""
        if (active && clock.now() - lastSeen > setting("HOLD_MS")) clear() else send()
    }
    @Synchronized fun cameraChanged() { generation++; resetIdentity(); lastSeen = 0; clear() }
    @Synchronized fun status(text: String) { say(text) }
    @Synchronized fun category() = category
    @Synchronized fun active() = active
    @Synchronized fun locked() = locked
    @Synchronized fun previous() = previous
    @Synchronized fun sentence() = sentence
    /** A new exposure is owned until the serial worker finishes both inference and geometry. */
    @Synchronized fun beginFrame(ageMs: Double): Long {
        if (closed || ageMs > 500) return -1
        lastPair = clock.now()
        return if (active) generation else -1
    }
    @Synchronized fun accept(version: Long, ageMs: Double, started: Long, boxes: List<FindDetection>, geometry: Geometry) {
        if (closed || !active || version != generation) return
        if (clock.now() - started + ageMs > setting("HOLD_MS")) { miss(); return }
        val before = previous
        var box: FindDetection? = null
        if (locked && clock.now() - lastSeen > setting("HOLD_MS")) resetIdentity()
        if (locked && before != null) {
            var best = .15
            for (candidate in boxes) {
                val score = FindDetection.overlap(before, candidate)
                if (score > best) { best = score; box = candidate }
            }
            if (box == null) { miss(); return }
        } else {
            var bestDistance = Double.MAX_VALUE
            for (candidate in boxes) {
                val prior = previous
                if (prior != null && anyHit() && FindDetection.overlap(prior, candidate) <= .15) continue
                val p = geometry.locate(candidate, false, false)
                if (p.ok && p.distance < bestDistance) { bestDistance = p.distance; box = candidate }
            }
            if (box == null) { miss(); return }
            add(1); previous = box
            if (history.count { it == 1 } < setting("CONFIRM_HITS")) return
            locked = true
        }
        previous = box
        val p = geometry.locate(box, true, resetShape)
        if (!p.ok) { miss(); return }
        // Reject a position that expired during native computation as well as during inference.
        if (clock.now() - started + ageMs > setting("HOLD_MS")) { miss(); return }
        resetShape = false; lastSeen = clock.now(); lastPosition = p
        desired = if (p.near && p.shapeReady) p.cells else FLAT
        send()
        val entered = p.near && p.shapeReady && !wasNear
        wasNear = p.near && p.shapeReady
        if (!p.near) nearAnnounced = false
        if ((!entered || !out.connected()) && clock.now() - lastGuide >= 3000) {
            val direction = if (kotlin.math.abs(p.bearing) < 10) "正前方" else if (p.bearing < 0) "左前方" else "右前方"
            val suffix = if (p.near) {
                if (!out.connected()) "，请连接手柄" else if (nearAnnounced) "，已在手柄上显示" else "，目标已到跟前"
            } else ""
            lastGuide = clock.now()
            say(name() + "在" + direction + "，约" + String.format(Locale.ROOT, "%.1f", p.distance) + "米" + suffix)
        }
    }
    @Synchronized fun miss() {
        add(0)
        if (!locked && !anyHit()) previous = null
        if (locked && clock.now() - lastSeen > setting("HOLD_MS")) resetIdentity()
        if (clock.now() - lastSeen > setting("HOLD_MS")) clear()
    }
    @Synchronized fun checkFreshness() {
        if (closed) return
        send(); val now = clock.now()
        if (active && now - lastSeen > setting("HOLD_MS")) clear()
        if (now - lastPair > 3000 && now - lastLost > 5000) { lastLost = now; say("相机画面已中断，请检查连接") }
        else if (active && now - lastSeen > 5000 && now - lastLost > 5000) {
            lastLost = now; say("暂时没有看到" + name() + "，请缓慢转动身体")
        }
    }
    @Synchronized fun frameDone(frame: ByteArray, shown: Boolean) {
        if (!shown) { sent = ""; return }
        if (!active || !wasNear || nearAnnounced || closed || clock.now() - lastSeen > setting("HOLD_MS")) return
        if (!frame.contentEquals(NewBoardFrame.encode(desired, false, false))) return
        lastPosition?.let { p ->
            say(name() + "已在正前方" + String.format(Locale.ROOT, "%.1f", p.distance) + "米内，已在手柄上显示")
            nearAnnounced = true; lastGuide = clock.now()
        }
    }
    @Synchronized fun close() { desired = FLAT; sent = ""; send(); closed = true; generation++; active = false }
}
