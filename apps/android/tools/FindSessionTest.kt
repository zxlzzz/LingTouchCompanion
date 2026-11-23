package com.lingtouch.companion

import java.nio.file.Files
import java.nio.file.Paths

/** Exercises the production Kotlin session, decoder and frame encoder on the desktop JVM. */
object FindSessionTest {
    private var checks = 0
    private fun verify(value: Boolean, label: String) { checks++; check(value) { label } }
    private fun dots(frame: ByteArray) = frame.sumOf { Integer.bitCount(it.toInt() and 255) }
    private val a = FindDetection(100.0, 200.0, 140.0, 240.0, .9)
    private val b = FindDetection(300.0, 200.0, 340.0, 240.0, .3)
    private class Fixture(config: String) : FindSession.Output, FindSession.Clock, FindSession.Geometry {
        var now = 10000L
        var connected = true
        var calls = 0
        var near = true
        var ready = true
        var ok = true
        var distance = .55
        val sent = mutableListOf<ByteArray>()
        val spoken = mutableListOf<String>()
        val distances = mutableMapOf<Double, Double>()
        var boxes = listOf(a)
        val session = FindSession(FindConfig(config), this, this)
        init { session.begin(41) }
        override fun now() = now
        override fun connected() = connected
        override fun show(frame: ByteArray): Boolean { if (!connected) return false; sent.add(frame.copyOf()); return true }
        override fun say(text: String) { spoken.add(text) }
        override fun locate(box: FindDetection, temporal: Boolean, reset: Boolean) = FindSession.Position().also {
            calls++; it.ok = ok; it.near = near; it.shapeReady = ready
            it.distance = distances[box.x0] ?: distance; it.cells = "0".repeat(22) + "1" + "0".repeat(31)
        }
        fun tick() { val token = session.beginFrame(0.0); session.accept(token, 0.0, now, boxes, this) }
        fun last() = sent.last()
    }
    @JvmStatic fun main(args: Array<String>) {
        val speech = SpeechGate()
        verify(speech.allow("正在连接相机", 0), "first sentence admitted")
        verify(!speech.allow("正在连接相机", 9999), "same sentence blocked for ten seconds")
        verify(speech.allow("正在连接相机", 10000), "sentence admitted at ten seconds")
        verify(speech.allow("另一句话", 10001), "different sentence admitted")
        verify(speech.allow(SpeechGate.CAMERA_FAILURE, 10002), "camera failure generic once")
        verify(!speech.allow(SpeechGate.CAMERA_FAILURE, 30002), "failed connection never loops error speech")
        speech.connectionSucceeded()
        verify(speech.allow(SpeechGate.CAMERA_FAILURE, 40002), "next failure admitted after actual success")
        val config = String(Files.readAllBytes(Paths.get(args[0])), Charsets.UTF_8)
        val unique = mutableSetOf<String>()
        for (i in 0 until 54) {
            val frame = NewBoardFrame.encode("0".repeat(i) + "1" + "0".repeat(53-i), false, false)
            verify(frame[9].toInt() == 0 && dots(frame) == 1, "one dot and flat signals"); unique.add(frame.joinToString(","))
        }
        verify(unique.size == 54, "54 unique positions")
        verify(dots(NewBoardFrame.encode("1".repeat(54), false, false)) == 20, "20 dot cap")
        if (args.size > 1) for (line in Files.readAllLines(Paths.get(args[1]))) {
            val v = line.split('\t'); val frame = NewBoardFrame.encode(v[0], v[1] == "1", v[2] == "1")
            val hex = frame.joinToString("") { "%02x".format(it.toInt() and 255) }
            verify(hex == v[3], "exact Harmony frame")
        }
        val f = Fixture(config); f.tick(); verify(f.calls == 1 && dots(f.last()) == 0, "first hit flat")
        f.boxes = emptyList(); f.tick(); f.boxes = listOf(a); f.tick()
        verify(f.session.locked() && f.calls == 3, "2 of 3 with middle miss")
        verify(dots(f.last()) == 1 && f.last()[9].toInt() == 0, "near pattern, flat signals")
        verify(f.spoken.none { it.contains("已在手柄上显示") }, "no display claim before ACK")
        f.session.frameDone(ByteArray(10), true); verify(!f.session.sentence().contains("已在手柄上显示"), "wrong ACK rejected")
        f.session.frameDone(f.last(), false); verify(!f.session.sentence().contains("已在手柄上显示"), "timeout is not ACK")
        f.session.frameDone(f.last(), true); verify(f.session.sentence().contains("已在手柄上显示"), "matching ACK announces")
        f.boxes = emptyList(); f.now += 200; f.tick(); f.now += 200; f.tick(); verify(dots(f.last()) == 1, "brief misses hold")
        f.now += 900; f.session.checkFreshness(); verify(dots(f.last()) == 0, "stale clears")
        f.boxes = listOf(a); f.near = false; f.distance = 1.5; f.tick(); f.tick(); verify(dots(f.last()) == 0, "far stays flat")
        var token = f.session.beginFrame(0.0); f.session.end(); f.session.accept(token, 0.0, f.now, listOf(a), f)
        verify(!f.session.active() && dots(f.last()) == 0, "end cancels inference")
        f.session.begin(39); token = f.session.beginFrame(0.0); f.session.begin(41)
        val calls = f.calls; f.session.accept(token, 0.0, f.now, listOf(a), f)
        verify(f.calls == calls && f.session.category() == 41, "button switch cancels previous inference")
        f.session.begin(46); verify(f.session.category() == 41, "unknown button target ignored")
        verify(f.session.beginFrame(800.0) == -1L, "stale exposure rejected")
        token = f.session.beginFrame(0.0); f.session.accept(token, 0.0, f.now - 1100, listOf(a), f)
        verify(f.calls == calls, "slow inference rejected")
        val g = Fixture(config); g.boxes = listOf(a,b); g.distances[a.x0] = .7; g.distances[b.x0] = .4
        g.tick(); verify(g.session.previous() === b, "nearest beats confidence")
        g.tick(); verify(g.session.locked(), "continuous confirmation")
        g.distances[a.x0] = .2; g.tick(); verify(g.session.previous() === b, "locked identity")
        g.boxes = listOf(a); g.now += 200; g.tick(); verify(g.session.previous() === b, "unmatched cannot steal")
        g.now += 1100; g.tick(); verify(!g.session.locked() && g.session.previous() === a, "expired begins reacquisition")
        g.tick(); verify(g.session.locked(), "reacquires after two hits")
        val h = Fixture(config); h.ready = false; h.tick(); h.tick(); verify(dots(h.last()) == 0, "unbuilt shape flat")
        h.session.frameDone(h.last(), true); verify(!h.session.sentence().contains("已在手柄上显示"), "flat ACK no display claim")
        h.ready = true; h.tick(); verify(dots(h.last()) == 1, "built shape shown")
        h.session.cameraChanged(); verify(dots(h.last()) == 0, "camera disconnect clears")
        val j = Fixture(config); j.tick(); j.tick(); j.now += 1100; j.session.frameDone(j.last(), true)
        verify(!j.session.sentence().contains("已在手柄上显示"), "stale ACK rejected")
        j.session.connectionChanged(); verify(dots(j.last()) == 0, "stale reconnect flat")
        j.session.close(); val before = j.calls; j.tick(); verify(j.calls == before, "closed rejects frames")
        var c = FindConfig("FIND_USE_CLASS_OVERRIDES=true\nFIND_SCORE=.15\nFIND_CUP_SCORE=.27\nFIND_BOTTLE_SCORE=.31")
        verify(c.value("SCORE",41) == .27 && c.value("SCORE",39) == .31, "class overrides")
        c = FindConfig("FIND_USE_CLASS_OVERRIDES=false\nFIND_SCORE=.15\nFIND_CUP_SCORE=.27")
        verify(c.value("SCORE",41) == .15, "baseline switch")
        val tuned = Fixture(config + "\nFIND_CUP_CONFIRM_HITS=3\n")
        tuned.tick(); tuned.tick(); verify(!tuned.session.locked(), "class confirmation override applied")
        tuned.tick(); verify(tuned.session.locked(), "class three-hit confirmation")
        val baseline = Fixture(config + "\nFIND_CUP_CONFIRM_HITS=3\nFIND_USE_CLASS_OVERRIDES=false\n")
        baseline.tick(); baseline.tick(); verify(baseline.session.locked(), "baseline switch controls session")
        val rgb = IntArray(640*480) { 0xff804020.toInt() }; val input = FindDetection.rgbToNchw(rgb); val rgba = FindDetection.rgba(rgb)
        verify(input[0] == 128/255f && input[640*480] == 64/255f && input[2*640*480] == 32/255f, "NCHW RGB normalization")
        verify(rgba[0].toInt() and 255 == 128 && rgba[3].toInt() and 255 == 255, "RGBA order")
        val raw = FloatArray(84*6300); raw[0] = 300f; raw[6300] = 200f; raw[2*6300] = 40f; raw[3*6300] = 40f
        raw[(4+41)*6300] = .7f; raw[(4+39)*6300+1] = .99f
        verify(FindDetection.decode(raw,41,.15).size == 1, "requested class only")
        verify(FindDetection.decode(raw,41,.8).isEmpty(), "threshold")
        println("PASS: $checks assertions; production Kotlin session, HAP-equivalent confirmation/identity/timeout/ACK/cancellation, exact new-board wiring, decoder and preprocessing.")
    }
}
