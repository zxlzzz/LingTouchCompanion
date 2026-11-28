package com.lingtouch.companion

/** Runs the real production gate on a host JVM; no mocked Android graphics. */
fun main() {
    fun test(name: String, block: () -> Unit) { block(); println("PASS $name") }
    test("color and depth advance independently without duplicate frames") {
        val gate = PreviewGate()
        check(gate.readyMask(0) == 3)
        val color = checkNotNull(gate.begin(0, 10, 1))
        val depth = checkNotNull(gate.begin(1, 10, 1))
        check(gate.readyMask(2) == 0)
        check(gate.finish(1, depth) && gate.readyMask(3) == 2)
        check(gate.begin(1, 10, 3) == null)
        val newerDepth = checkNotNull(gate.begin(1, 11, 3))
        check(gate.finish(1, newerDepth) && gate.after(3) == 10L)
        check(gate.finish(0, color) && gate.readyMask(4) == 3)
    }
    test("late color SDK result cannot overwrite its replacement") {
        val gate = PreviewGate(100)
        val old = checkNotNull(gate.begin(0, 1, 0))
        check(gate.readyMask(100) == 3 && gate.timeouts == 1L)
        val fresh = checkNotNull(gate.begin(0, 2, 100))
        check(!gate.finish(0, old) && gate.finish(0, fresh))
        check(gate.tasks(0) == 0 && gate.after(1) == 2L)
    }
    test("two stuck calls bound tasks while depth continues") {
        val gate = PreviewGate(100)
        val first = checkNotNull(gate.begin(0, 1, 0))
        checkNotNull(gate.begin(0, 2, 100))
        repeat(1000) {
            check(gate.readyMask(200L + it) == 2)
            check(gate.begin(0, 3L + it, 200L + it) == null && gate.tasks(0) == 2)
            val depth = checkNotNull(gate.begin(1, 1L + it, 200L + it))
            check(gate.finish(1, depth))
        }
        check(!gate.finish(0, first) && gate.readyMask(1300) == 3)
    }
    test("reconnect resets frame counters and rejects old generation") {
        val gate = PreviewGate()
        val old = checkNotNull(gate.begin(1, 999, 0))
        gate.reset()
        val fresh = checkNotNull(gate.begin(1, 1, 1))
        check(!gate.finish(1, old) && gate.finish(1, fresh) && gate.after(2) == 1L)
        check(!gate.finish(1, fresh))
    }
    test("repeated hide and reconnect never forget stuck physical tasks") {
        val gate = PreviewGate()
        val first = checkNotNull(gate.begin(0, 1, 0))
        gate.reset(); checkNotNull(gate.begin(0, 1, 1))
        repeat(10000) { gate.reset(); check(gate.begin(0, 1, it.toLong()) == null && gate.tasks(0) == 2) }
        check(!gate.finish(0, first))
        checkNotNull(gate.begin(0, 1, 10001))
        check(gate.tasks(0) == 2)
    }
    println("5 preview lifecycle cases passed")
}
