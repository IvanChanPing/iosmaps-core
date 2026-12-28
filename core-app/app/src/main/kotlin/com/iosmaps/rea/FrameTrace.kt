package com.iosmaps.rea

import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.view.FrameMetrics
import android.view.Window
import androidx.compose.ui.Modifier
import androidx.compose.runtime.Composable
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.layout.layout

/**
 * DBG/frame — TEMPORARY frame-timing trace for the GO -> navigation transition (and End -> browse).
 * Remove all DBG/frame code once the transition is tuned.
 *
 * What: records every frame of this Activity's window for [start]'s duration via
 * Window.addOnFrameMetricsAvailableListener (API 24+, minSdk 26), plus timestamped marks
 * (nav state changes, slow main-thread calls), then uploads a summary through DiagLog
 * (collector /imelog/iosmaps-map) — no user action needed.
 * Limit: the Google map draws in its own surface; its GL frames are NOT in FrameMetrics. This
 * trace shows app-window frames and main-thread stalls (the usual cause of a hitchy transition).
 */
internal object FrameTrace {
    private val handler by lazy { Handler(HandlerThread("dbg-frametrace").apply { start() }.looper) }
    private var listener: Window.OnFrameMetricsAvailableListener? = null
    private var generation = 0
    private var t0 = 0L
    private var label = ""
    private val frames = ArrayList<LongArray>()
    private val marks = ArrayList<String>()
    private val accs = LinkedHashMap<String, LongArray>() // DBG/frame name -> [count, totalNs, maxNs] for this window
    val active: Boolean get() = listener != null

    // DBG/jank always-on: every frame over its deadline anywhere in the app, tagged with the last logged event.
    @Volatile var lastEvent = ""
    @Volatile var lastEventAt = 0L
    private var always: Window.OnFrameMetricsAvailableListener? = null
    private var secStart = 0L
    private var secCount = 0

    /** DBG/jank: starts the always-on slow-frame logger once per Activity window (cap 30 lines/s). */
    fun startAlways(window: Window) {
        if (!DiagLog.enabled || always != null) return
        if (LiveTune.jankStats) { JankTrace.start(window); always = Window.OnFrameMetricsAvailableListener { _, _, _ -> } } // DBG/jankstats
        if (LiveTune.jankStats && !LiveTune.mainMsgLog) return // DBG/jankstats: no own listener, no Looper printer
        val hz = window.decorView.display?.refreshRate?.takeIf { it > 1f } ?: 60f
        val budgetNs = (1_000_000_000L / hz).toLong()
        val l = Window.OnFrameMetricsAvailableListener { _, m, _ ->
            val total = m.getMetric(FrameMetrics.TOTAL_DURATION)
            val dl = if (android.os.Build.VERSION.SDK_INT >= 31) m.getMetric(FrameMetrics.DEADLINE) else 0L
            if (total <= (if (dl > 0) dl else budgetNs)) return@OnFrameMetricsAvailableListener
            val now = SystemClock.uptimeMillis()
            if (now - secStart >= 1000) { secStart = now; secCount = 0 }
            if (++secCount > 30) return@OnFrameMetricsAvailableListener
            fun ms(ns: Long) = "%.1f".format(ns / 1_000_000.0)
            DiagLog.post("DBG/jank frame ${ms(total)}ms dl=${ms(dl)} delay=${ms(m.getMetric(FrameMetrics.UNKNOWN_DELAY_DURATION))} anim=${ms(m.getMetric(FrameMetrics.ANIMATION_DURATION))} layout=${ms(m.getMetric(FrameMetrics.LAYOUT_MEASURE_DURATION))} draw=${ms(m.getMetric(FrameMetrics.DRAW_DURATION))} sync=${ms(m.getMetric(FrameMetrics.SYNC_DURATION))} cmd=${ms(m.getMetric(FrameMetrics.COMMAND_ISSUE_DURATION))} swap=${ms(m.getMetric(FrameMetrics.SWAP_BUFFERS_DURATION))} | after '$lastEvent' +${now - lastEventAt}ms")
        }
        always = l
        // DBG/main: time every main-thread message (Looper printer, no quota, no thread suspension). FrameMetrics
        // UNKNOWN_DELAY = UI thread busy before the frame; this names the message that kept it busy.
        var msgStart = 0L; var msgName = ""; var msgSec = 0L; var msgCount = 0
        if (LiveTune.mainMsgLog) android.os.Looper.getMainLooper().setMessageLogging { s ->
            if (s.startsWith(">")) { msgStart = System.nanoTime(); msgName = s }
            else if (s.startsWith("<") && msgStart != 0L) {
                val ms = (System.nanoTime() - msgStart) / 1e6; msgStart = 0L
                if (DiagLog.enabled && ms >= LiveTune.slowMsgMs) {
                    val now = SystemClock.uptimeMillis(); if (now - msgSec >= 1000) { msgSec = now; msgCount = 0 }
                    if (++msgCount <= 30) DiagLog.post("DBG/main slow msg ${"%.1f".format(ms)}ms ${msgName.removePrefix(">>>>> Dispatching to ").take(200)}")
                }
            }
        }
        if (!LiveTune.jankStats) window.addOnFrameMetricsAvailableListener(l, handler) // DBG/jankstats
        DiagLog.post("DBG/jank always-on logger started hz=${"%.0f".format(hz)}")
    }

    /** loggingOffStop — "Logging off" (3D hold) really stops the per-frame work: JankStats tracking, our own frame listener
     * (only registered when jankStats=false) and the main-Looper message timer. startAlways() turns them back on. */
    fun stopAlways(window: Window) {
        JankTrace.stop()
        always?.let { if (!LiveTune.jankStats) runCatching { window.removeOnFrameMetricsAvailableListener(it) } }
        if (LiveTune.mainMsgLog) android.os.Looper.getMainLooper().setMessageLogging(null)
        always = null
    }

    /** DBG/frame: adds one timed sample to this window's per-name counter (summary prints n/avg/max). */
    fun acc(name: String, ns: Long) {
        if (listener == null) return
        synchronized(frames) { val a = accs.getOrPut(name) { LongArray(3) }; a[0]++; a[1] += ns; if (ns > a[2]) a[2] = ns }
    }

    /** DBG/frame: runs [block] and adds its duration to counter [name] while a trace window is open. */
    inline fun <T> accTimed(name: String, block: () -> T): T {
        if (!active) return block()
        val s = System.nanoTime(); val r = block(); acc(name, System.nanoTime() - s); return r
    }

    fun start(window: Window, what: String, durationMs: Long = 8000) {
        if (!DiagLog.enabled) return // trace off (see DiagLog.enabled)
        stop(window)
        val gen = ++generation
        label = what; t0 = SystemClock.uptimeMillis()
        synchronized(frames) { frames.clear(); marks.clear(); accs.clear() }
        val l = Window.OnFrameMetricsAvailableListener { _, m, _ ->
            val row = longArrayOf(
                SystemClock.uptimeMillis() - t0,
                m.getMetric(FrameMetrics.TOTAL_DURATION),
                m.getMetric(FrameMetrics.UNKNOWN_DELAY_DURATION),
                m.getMetric(FrameMetrics.INPUT_HANDLING_DURATION),
                m.getMetric(FrameMetrics.ANIMATION_DURATION),
                m.getMetric(FrameMetrics.LAYOUT_MEASURE_DURATION),
                m.getMetric(FrameMetrics.DRAW_DURATION),
                m.getMetric(FrameMetrics.SYNC_DURATION),
                m.getMetric(FrameMetrics.COMMAND_ISSUE_DURATION),
                m.getMetric(FrameMetrics.SWAP_BUFFERS_DURATION),
                if (android.os.Build.VERSION.SDK_INT >= 31) m.getMetric(FrameMetrics.DEADLINE) else 0L, // Codex list #7
            )
            synchronized(frames) { if (frames.size < 3000) frames.add(row) }
        }
        listener = l
        window.addOnFrameMetricsAvailableListener(l, handler)
        DiagLog.post("DBG/frame start $what")
        // Auto-stop on the main Looper (the decorView.postDelayed version never fired: [end] summaries only arrived when the next GO stopped it).
        android.os.Handler(android.os.Looper.getMainLooper()).postDelayed({ if (gen == generation) { DiagLog.post("DBG/frame auto-stop $what"); stop(window) } }, durationMs)
    }

    fun mark(what: String) {
        if (listener == null) return
        synchronized(frames) { marks.add("+${SystemClock.uptimeMillis() - t0}ms $what") }
    }

    /** Runs [block] on the caller's thread and marks it when it takes >= 4 ms. */
    inline fun <T> timed(what: String, block: () -> T): T {
        val s = SystemClock.elapsedRealtimeNanos()
        val r = block()
        val ms = (SystemClock.elapsedRealtimeNanos() - s) / 1_000_000.0
        if (ms >= 4.0) mark("$what took ${"%.1f".format(ms)}ms (main thread)")
        return r
    }

    fun stop(window: Window) {
        val l = listener ?: return
        listener = null
        runCatching { window.removeOnFrameMetricsAvailableListener(l) }
        val (rows, mk) = synchronized(frames) { frames.toList() to (marks.toList() + accs.map { (k, a) -> "acc $k n=${a[0]} total=${"%.1f".format(a[1] / 1e6)}ms avg=${"%.2f".format(if (a[0] > 0) a[1] / 1e6 / a[0] else 0.0)}ms max=${"%.1f".format(a[2] / 1e6)}ms" }) }
        val hz = window.decorView.display?.refreshRate?.takeIf { it > 1f } ?: 60f
        val lbl = label
        handler.post { summarize(lbl, rows, mk, hz) } // Codex list #7: summary work off the main thread
    }

    private fun summarize(label: String, rows: List<LongArray>, mk: List<String>, hz: Float) {
        val budgetNs = (1_000_000_000L / hz).toLong()
        fun ms(ns: Long) = "%.1f".format(ns / 1_000_000.0)
        val totals = rows.map { it[1] }.sorted()
        // Jank = over this frame's own deadline when the OS reports one (API 31+), else the refresh budget.
        val jank = rows.filter { it[1] > (if (it[10] > 0) it[10] else budgetNs) }
        val p50 = totals.getOrNull(totals.size / 2) ?: 0L
        val p95 = totals.getOrNull((totals.size * 95) / 100) ?: 0L
        DiagLog.post("DBG/frame [$label] frames=${rows.size} hz=${"%.0f".format(hz)} budget=${ms(budgetNs)}ms jank=${jank.size} p50=${ms(p50)} p95=${ms(p95)} max=${ms(totals.lastOrNull() ?: 0L)}")
        mk.forEach { DiagLog.post("DBG/frame [$label] mark $it") }
        val names = arrayOf("delay", "input", "anim", "layout", "draw", "sync", "cmd", "swap")
        jank.sortedByDescending { it[1] }.take(15).sortedBy { it[0] }.forEach { r ->
            val parts = (2..9).joinToString(" ") { i -> "${names[i - 2]}=${ms(r[i])}" }
            DiagLog.post("DBG/frame [$label] slow @+${r[0]}ms total=${ms(r[1])} $parts")
        }
    }
}

/** DBG/frame: times one (re)composition of [content] into counter "compose <tag>"; marks any >= 4 ms. Remove with FrameTrace. */
@Composable
internal fun DbgCompose(tag: String, content: @Composable () -> Unit) {
    val t = System.nanoTime(); content(); val ns = System.nanoTime() - t
    FrameTrace.acc("compose $tag", ns)
    if (ns >= 4_000_000) FrameTrace.mark("compose $tag ${"%.1f".format(ns / 1e6)}ms")
}

/** DBG/frame: adds this node's draw-recording time (UI thread "draw" phase) to counter "draw <tag>". Remove with FrameTrace. */
internal fun Modifier.dbgDraw(tag: String): Modifier = this.drawWithContent {
    val t = System.nanoTime(); drawContent(); FrameTrace.acc("draw $tag", System.nanoTime() - t)
}

/** DBG/frame: marks any measure or placement of this node that takes >= 4 ms (Compose layout phase). Remove with FrameTrace. */
internal fun Modifier.dbgMeasure(tag: String): Modifier = this.layout { m, c ->
    val t = System.nanoTime(); val p = m.measure(c); val ms = (System.nanoTime() - t) / 1e6
    if (ms >= 4.0) FrameTrace.mark("$tag measure ${"%.1f".format(ms)}ms")
    layout(p.width, p.height) {
        val t2 = System.nanoTime(); p.place(0, 0); val ms2 = (System.nanoTime() - t2) / 1e6
        if (ms2 >= 4.0) FrameTrace.mark("$tag place ${"%.1f".format(ms2)}ms")
    }
}
