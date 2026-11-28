package com.lingtouch.companion

/** Main-thread state only; also exercised by the Android-free host tests.
 * Each channel permits one decode and one isolated late SDK call. Timeouts
 * invalidate results, but never pretend that the underlying SDK call finished.
 */
internal class PreviewGate(private val timeoutMs: Long = 2000) {
    data class Task(val token: Long, val generation: Long, val frame: Long, val started: Long, var expired: Boolean = false)
    private class Lane {
        var after = 0L
        val tasks = mutableListOf<Task>()
    }
    private val lanes = arrayOf(Lane(), Lane())
    var generation = 0L
        private set
    private var sequence = 0L
    var timeouts = 0L
        private set

    fun reset() {
        generation++
        lanes.forEach { lane -> lane.after = 0; lane.tasks.forEach { it.expired = true } }
    }

    fun readyMask(now: Long): Int {
        var mask = 0
        lanes.forEachIndexed { index, lane ->
            lane.tasks.forEach {
                if (!it.expired && now - it.started >= timeoutMs) { it.expired = true; timeouts++ }
            }
            if (lane.tasks.size < 2 && lane.tasks.none { !it.expired }) mask = mask or (1 shl index)
        }
        return mask
    }

    fun after(mask: Int): Long = lanes.indices.filter { mask and (1 shl it) != 0 }
        .minOfOrNull { lanes[it].after } ?: 0L

    fun begin(channel: Int, frame: Long, now: Long): Task? {
        val lane = lanes[channel]
        if (readyMask(now) and (1 shl channel) == 0 || frame <= lane.after) return null
        val task = Task(++sequence, generation, frame, now)
        lane.tasks += task
        lane.after = frame
        return task
    }

    fun finish(channel: Int, task: Task): Boolean {
        val removed = lanes[channel].tasks.remove(task)
        return removed && task.generation == generation && !task.expired
    }

    fun tasks(channel: Int): Int = lanes[channel].tasks.size
}
