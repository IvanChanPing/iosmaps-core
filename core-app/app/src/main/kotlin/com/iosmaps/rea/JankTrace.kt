package com.iosmaps.rea

import android.os.SystemClock
import android.view.Window
import androidx.metrics.performance.FrameDataApi31
import androidx.metrics.performance.JankStats
import androidx.metrics.performance.PerformanceMetricsState

/**
 * DBG/jankstats — every late frame in the app window, tagged with what the app was doing (2026-12-05, user: capture
 * dropped frames in one run without lagging the app, and know exactly what was happening).
 * What: androidx JankStats (FrameMetrics underneath, listener on the FrameMetrics thread, no per-frame allocation) plus
 * PerformanceMetricsState tags: card (drag/settle, single frame), search (open), camera (moving + reason), flight.
 * Output: DiagLog "DBG/jank frame ..." lines (OpenTelemetry -> Loki, service iosmaps-rea), capped at 30 per second.
 * Limit: the Google map draws in its own surface; its GL frames are not in this window's FrameMetrics.
 * Status: compile-only until a phone run shows "DBG/jank jankstats started".
 */
internal object JankTrace {
    private var stats: JankStats? = null
    private var holder: PerformanceMetricsState.Holder? = null
    private var secStart = 0L
    private var secCount = 0

    fun start(window: Window) {
        if (!DiagLog.enabled || stats != null) return
        val s = JankStats.createAndTrack(window) { fd ->
            if (!fd.isJank) return@createAndTrack
            val now = SystemClock.uptimeMillis()
            if (now - secStart >= 1000) { secStart = now; secCount = 0 }
            if (++secCount > 30) return@createAndTrack
            fun ms(ns: Long) = "%.1f".format(ns / 1_000_000.0)
            val extra = if (fd is FrameDataApi31) " total=${ms(fd.frameDurationTotalNanos)} overrun=${ms(fd.frameOverrunNanos)}" else ""
            val tags = fd.states.joinToString(",") { "${it.key}:${it.value}" }
            DiagLog.post("DBG/jank frame ui=${ms(fd.frameDurationUiNanos)}ms$extra states=[$tags] | after '${FrameTrace.lastEvent}' +${now - FrameTrace.lastEventAt}ms")
        }
        s.jankHeuristicMultiplier = LiveTune.jankMultiplier
        stats = s
        holder = PerformanceMetricsState.getHolderForHierarchy(window.decorView)
        DiagLog.post("DBG/jank jankstats started multiplier=${LiveTune.jankMultiplier}")
    }

    /** Logging off: stop JankStats frame tracking (JankStats.isTrackingEnabled) and drop the state holder. */
    fun stop() {
        stats?.isTrackingEnabled = false
        stats = null; holder = null
    }

    fun state(key: String, value: String) { holder?.state?.putState(key, value) }
    fun frameState(key: String, value: String) { holder?.state?.putSingleFrameState(key, value) }
    fun clear(key: String) { holder?.state?.removeState(key) }
}
