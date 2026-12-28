package com.iosmaps.rea

import android.animation.ValueAnimator
import android.location.Location
import android.view.animation.LinearInterpolator
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.Polyline

/** Purpose/Invocation: Routes worker prepares immutable reveal geometry before publishing RouteOption.
 * Contract: value-only LatLng conversion and geodesic distance; native polylines remain main-thread Track owners.
 * Visual: identical distance-based reveal. Verification: PSI/caller review; perf: preparation CPU span, phone pending. */
internal class RouteGeometry(coordinates: List<Pair<Double, Double>>) {
    val points: List<LatLng>
    val distances: DoubleArray
    init {
        val started = System.nanoTime()
        points = coordinates.map { LatLng(it.first, it.second) }
        distances = DoubleArray(points.size).apply {
            val result = FloatArray(1)
            for (i in 1 until points.size) {
                Location.distanceBetween(points[i - 1].latitude, points[i - 1].longitude, points[i].latitude, points[i].longitude, result)
                this[i] = this[i - 1] + result[0]
            }
        }
        DiagLog.post("perf: route geometry points=${points.size} prepare=${(System.nanoTime() - started) / 1e6}ms thread=${Thread.currentThread().name}")
    }
}

/** Purpose: restore the first project's origin-to-destination blue route reveal by trimming each polyline to its drawn prefix each frame (was StyleSpan; see applyProgress).
 * Invocation: MainActivity prepares newly returned routes, starts after camera fit, and clears before removal.
 * Contract: UI thread only; full geometry stays uploaded. The drawn end advances by cumulative distance (interpolated point),
 * not vertex count. Selection refreshes colors without replaying or refitting. Each prepared set has a token;
 * stale camera callbacks cannot start the next set. Pause finishes, destroy clears, no recurring idle loop.
 * Visual: thin round blue stroke draws over its casing, then ETA labels fade in; no sheet/car UI changes.
 * Reference: applemaps-ui-extract RouteLayer REVEAL_MS=650, label fade=300; these are repository values,
 * not a claim about exact native iOS timing. Verification: SDK 8.1 span signatures and syntax; UI pending. */
internal class RouteLineMotion(private val labelsChanged: (Float) -> Unit) {
    class Track(geometry: RouteGeometry, val casing: Polyline, val stroke: Polyline) {
        val points = geometry.points
        val distances = geometry.distances
        var casingColor = casing.color
        var strokeColor = stroke.color
    }

    var labelAlpha = 1f; private set
    private var tracks = emptyList<Track>()
    private var generation = 0L
    private var animator: ValueAnimator? = null
    private var progress = 1f
    private var pending = false

    /** Purpose/Invocation: bind one newly returned route set before the camera moves.
     * Contract: old animation is detached before removal; caller stores the returned camera callback token.
     * Visual: routes and labels initially hidden. Verification: ownership/source review, UI pending. */
    fun prepare(value: List<Track>): Long {
        clear()
        tracks = value
        pending = value.isNotEmpty()
        progress = if (pending) 0f else 1f
        labelAlpha = progress
        applyProgress()
        labelsChanged(labelAlpha)
        return generation
    }

    /** Purpose/Invocation: camera settled or canceled for this set; reveal once.
     * Contract: generation and pending gates reject stale/repeated callbacks. Android duration-scale is honored.
     * Visual: reference 650 ms linear line draw, then 300 ms label fade. Verification: syntax, UI pending. */
    fun start(token: Long) {
        if (token != generation || !pending) return
        pending = false
        DiagLog.post("route reveal start tracks=${tracks.size} pts=${tracks.map { it.points.size }} ms=${LiveTune.routeRevealMs}")
        val reveal = LiveTune.routeRevealMs.coerceAtLeast(0)
        val labels = LiveTune.routeLabelFadeMs.coerceAtLeast(0)
        if (reveal + labels == 0L) { finish(); return }
        // DBG/frame reveal cadence: gaps between animator frames (>17 ms at 90 Hz = a dropped frame) + per-frame polyline update cost.
        var dbgLast = 0L; var dbgFrames = 0; var dbgMaxGap = 0L; var dbgDrops = 0; var dbgApplyMax = 0L
        animator = ValueAnimator.ofFloat(0f, (reveal + labels).toFloat()).apply {
            duration = reveal + labels
            interpolator = LinearInterpolator()
            addUpdateListener {
                if (token != generation) return@addUpdateListener
                val now = System.nanoTime(); if (dbgLast != 0L) { val g = now - dbgLast; if (g > dbgMaxGap) dbgMaxGap = g; if (g > 17_000_000L) dbgDrops++ }; dbgLast = now; dbgFrames++ // DBG/frame
                val elapsed = (it.animatedValue as Float).toDouble()
                val next = if (reveal == 0L) 1f else (elapsed / reveal).coerceIn(0.0, 1.0).toFloat()
                if (progress != next) { progress = next; val a0 = System.nanoTime(); applyProgress(); (System.nanoTime() - a0).let { if (it > dbgApplyMax) dbgApplyMax = it } }
                val a = if (labels == 0L) { if (next == 1f) 1f else 0f } else ((elapsed - reveal) / labels).coerceIn(0.0, 1.0).toFloat()
                if (a != labelAlpha) { labelAlpha = a; labelsChanged(a) } // Codex list #2: no per-frame marker writes while alpha is unchanged
            }
            addListener(object : android.animation.AnimatorListenerAdapter() {
                override fun onAnimationEnd(a: android.animation.Animator) { if (token == generation) DiagLog.post("route reveal done frames=$dbgFrames maxGap=${dbgMaxGap / 1_000_000}ms drops(>17ms)=$dbgDrops setPointsMax=${"%.1f".format(dbgApplyMax / 1e6)}ms") }
            })
            start()
        }
    }

    /** Purpose/Invocation: restyle an alternative while preserving reveal position.
     * Contract: caches colors outside the frame loop; doesn't replace points or request a route.
     * Verification: caller review; selected/alternate rendering pending. */
    fun refreshColors() {
        tracks.forEach { it.casingColor = it.casing.color; it.strokeColor = it.stroke.color }
        applyProgress()
    }

    /** Purpose/Invocation: Activity stop finishes existing visual work without replay on resume.
     * Contract: removes animator listeners before cancel and invalidates pending camera callbacks.
     * Verification: source lifecycle review; real background/resume pending. */
    fun finish() {
        generation++; pending = false
        animator?.removeAllUpdateListeners(); animator?.cancel(); animator = null
        progress = 1f; labelAlpha = 1f
        applyProgress(); labelsChanged(1f)
    }

    /** Purpose/Invocation: close, replacement or Activity destroy before polylines are removed.
     * Contract: releases tracks and callbacks to native objects; stale callbacks become no-ops.
     * Verification: source lifecycle review; rapid close/reopen pending. */
    fun clear() {
        generation++; pending = false
        animator?.removeAllUpdateListeners(); animator?.cancel(); animator = null
        tracks = emptyList(); progress = 1f; labelAlpha = 1f
    }

    /** 2026-12-01 (user: "the blue line movement didn't work"): the reveal no longer relies on fractional
     * StyleSpan segment lengths (undocumented rendering; routes here have only ~8 vertices, so a vertex-step
     * reveal would jump). Each frame both polylines get the drawn prefix of the path, ending at a point
     * interpolated by cumulative distance, so the blue end slides smoothly on any renderer/vertex count. */
    private fun applyProgress() {
        tracks.forEach { track ->
            val pts = track.points
            if (pts.size < 2) return@forEach
            val visible = when {
                progress >= 1f -> pts
                progress <= 0f -> listOf(pts.first())
                else -> {
                    val seg = routeRevealSegment(track.distances, progress.toDouble())
                    val i = seg.toInt().coerceIn(0, pts.lastIndex - 1)
                    val f = (seg - i).coerceIn(0.0, 1.0)
                    val a = pts[i]; val b = pts[i + 1]
                    pts.subList(0, i + 1) + LatLng(a.latitude + (b.latitude - a.latitude) * f, a.longitude + (b.longitude - a.longitude) * f)
                }
            }
            // Codex list #2: a hidden casing (alternative routes) is not re-sent every frame; the final full set still is.
            if (progress >= 1f || track.casing.isVisible) track.casing.points = visible
            track.stroke.points = visible
        }
    }
}

/** Purpose: map a normalized path distance to Google's fractional segment count.
 * Invocation: one binary search per retained route per reveal frame. Contract: cumulative nonnegative
 * distances; repeated vertices and zero-length routes are safe, endpoints exact, no coordinate rewriting.
 * Verification: mathematical boundary cases inspected; native span rendering pending. */
internal fun routeRevealSegment(cumulative: DoubleArray, progress: Double): Double {
    if (cumulative.size < 2 || progress <= 0.0) return 0.0
    if (progress >= 1.0 || cumulative.last() <= 0.0) return cumulative.lastIndex.toDouble()
    val target = cumulative.last() * progress
    val found = cumulative.binarySearch(target)
    if (found >= 0) return found.toDouble()
    val hi = (-found - 1).coerceIn(1, cumulative.lastIndex)
    val length = cumulative[hi] - cumulative[hi - 1]
    return if (length <= 0.0) hi.toDouble() else hi - 1 + (target - cumulative[hi - 1]) / length
}
