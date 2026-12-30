package com.iosmaps.core

/** Android value adapter for navcam/small_issues.rs. Rust owns selection/calculation policy;
 * callers retain their existing views, request workers and saved-state ownership.
 * Visual: fixes existing values and recovery behavior, adding no replacement UI shell.
 * Verification: Rust policy/FFI tests; Android click paths require their own runtime checks. */
internal object SmallIssues {
    private fun flag(value: Boolean) = if (value) 1.0 else 0.0
    private fun policy(kind: Int, vararg values: Double) = NativeCore.uiPolicy(kind, values)

    /** GO: explicit edited stop, matching original place, or captured user fix. Rust rejects invalid points. */
    fun destination(lat: Double?, lon: Double?, isUser: Boolean, user: Pair<Double, Double>?, samePlace: Boolean,
                    originalLat: Double, originalLon: Double): Pair<Double, Double>? =
        policy(0, lat ?: Double.NaN, lon ?: Double.NaN, originalLat, originalLon, flag(samePlace),
            user?.first ?: Double.NaN, user?.second ?: Double.NaN, flag(isUser)).takeIf { it.size == 2 }?.let { it[0] to it[1] }

    /** Route-row ETA: epoch milliseconds; Rust retains scheduled departure and saturates arithmetic. */
    fun eta(now: Long, departure: Long, seconds: Long) = policy(1, now.toDouble(), departure.toDouble(), seconds.toDouble()).single().toLong()

    /** Voice Controls: three distinct platform-valid volume scalars from Rust's logarithmic policy. */
    fun volume(level: Int) = policy(2, level.toDouble()).single().toFloat()

    /** Link camera: NaN means omitted; Rust preserves current orientation. */
    fun orientation(heading: Double?, pitch: Double?, currentHeading: Float, currentPitch: Float) =
        policy(3, heading ?: Double.NaN, pitch ?: Double.NaN, currentHeading.toDouble(), currentPitch.toDouble())

    /** Canonical map bounds use the shortest circular longitude arc, including every point. */
    fun bounds(points: DoubleArray) = NativeCore.uiPolicy(4, points)
    fun center(south: Double, west: Double, north: Double, east: Double) = policy(5, south, west, north, east)
    fun contains(south: Double, west: Double, north: Double, east: Double, lat: Double, lon: Double) =
        policy(12, south, west, north, east, lat, lon).single() != 0.0

    /** Photo gesture: dimensions/offsets are pixels; Rust clamps against the fitted, zoomed bitmap. */
    fun pan(imageWidth: Int, imageHeight: Int, width: Int, height: Int, scale: Float, x: Float, y: Float) =
        policy(6, imageWidth.toDouble(), imageHeight.toDouble(), width.toDouble(), height.toDouble(), scale.toDouble(), x.toDouble(), y.toDouble())

    /** Existing request owners use monotonic milliseconds; loading suppresses duplicate refreshes. */
    fun expired(loaded: Long, now: Long, ttl: Long, loading: Boolean = false) =
        policy(7, loaded.toDouble(), now.toDouble(), ttl.toDouble(), flag(loading)).single() != 0.0

    /** Look Around: proximity caches only ready content or an active request, never failure. */
    fun reusable(near: Boolean, ready: Boolean, loading: Boolean) = policy(8, flag(near), flag(ready), flag(loading)).single() != 0.0

    /** Delivery-time generation gate; native policy is shared by link/search/update adapters. */
    fun current(expected: Int, actual: Int) = policy(9, expected.toDouble(), actual.toDouble()).single() != 0.0

    /** Persisted Android flags -> Rust's per-transport mask -> the existing native protobuf writer. */
    fun avoids(stairs: Boolean, walkHills: Boolean, walkBusy: Boolean, cycleHills: Boolean, cycleBusy: Boolean) {
        policy(10, flag(stairs), flag(walkHills), flag(walkBusy), flag(cycleHills), flag(cycleBusy))
    }

    /** Time picker: Rust retains a nonzero selected departure rather than silently replacing it with now. */
    fun departure(selected: Long, now: Long) = policy(11, selected.toDouble(), now.toDouble()).single().toLong()

    /** Existing updater file owner asks Rust's retention policy before deleting known release artifacts. */
    fun reclaim(build: Int, installed: Int, retained: Int, protected: Boolean) =
        policy(13, build.toDouble(), installed.toDouble(), retained.toDouble(), flag(protected)).single() != 0.0

    /** Parse HTTP headers in Android; calculate the monotonic admission deadline in Rust. */
    fun retryDeadline(now: Long, wall: Long, after: Double?, reset: Double?, remaining: Double?) =
        policy(14, now.toDouble(), wall.toDouble(), after ?: Double.NaN, reset ?: Double.NaN, remaining ?: Double.NaN).single().toLong()
}
