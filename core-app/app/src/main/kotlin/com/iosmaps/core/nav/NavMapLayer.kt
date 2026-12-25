package com.iosmaps.core.nav

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.RectF
import android.graphics.Typeface
import com.iosmaps.core.NativeCore
import com.iosmaps.rea.DiagLog
import com.iosmaps.rea.flyover.FlyoverRules
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * NavMapLayer — what a live trip draws ON the map, and the follow camera. Port of the test app's NavMapOverlay.java; the
 * drawing goes through Core's own marks (NativeCore.markLine / markPin, VkMarks in the map's Vulkan frame), the camera
 * through NativeCore.followTo / flyTo.
 *
 *  routeLine        — blue line (iOS nav fill #1197FF, casing #004DE9; dark #0572F8 / #369EFF) along the route ahead,
 *                     the part already driven grey #9AA0A6; width from the iOS route-width table by zoom (style 5421).
 *  turnArrows       — iOS's light arrows on the blue line at every turn, the next one brighter and larger (route_arrows.rs).
 *  alternateLines   — the other routes in paler blue (#6EC1FC / #3896F6), only where they leave the main route; tap one
 *                     near the line (24 dp) to drive it.
 *  laterStretches   — the way after the next stop, in the paler blue of the alternates.
 *  stopPins         — blue circle with a white centre at every stop still ahead.
 *  destinationPin   — red circle with a white centre at the destination; walking leg + walker badge when the route ends
 *                     away from it.
 *  trafficLights    — small dark box with red/yellow/green dots at iOS's signal points within 1.5 km of the car.
 *  roadCallout      — white rounded label with the next road's name (blue) at the next turn.
 *  carPuck          — iOS puck art (assets ios_puck_circle.png tinted #007AFF + ios_puck_arrow.png white) at the car,
 *                     rotated to course before pitch compression. Behind buildings, use the test app's muted artwork.
 * Follow camera: Apple's own table of cameras (tilt, height range, car spot, how much road ahead to show) per situation, worked out
 * in Rust (core-app/navcam) and applied by [camera]. Each fix glides there in NAV_FOLLOW_GLIDE_MS (1.25 s). Touching the map pauses following.
 * Every number is a live hook (FlyoverRules NAV_*), same keys as the test app.
 * Threading: main thread only. Status: compile-only on CI; phone UNVERIFIED.
 */
object NavMapLayer {
    private const val IMG = 0x4E000000                  // image ids (CoreMap allocates small ones)
    private const val MARK = 1L shl 40                    // mark ids (CoreMap's counter stays far below)
    private val r get() = FlyoverRules
    private lateinit var app: Context
    private var density = 1f
    private var night = false

    var following = true; private set
    var flat = false
    var onFollowChanged: (() -> Unit)? = null
    private var chromeTop = 0f; private var chromeBottom = 0f   // viewable rect (px) between sign and road pill
    private var model: NavModel? = null
    private var state: NavTrip.State? = null
    private var carIdx = -1
    private var publishedZoom = Float.NaN
    private var publishedSlow: IntArray? = null
    private var publishedStep = -1
    private var entered = false
    private var enterMs = 1500.0; private var enterEnd = 0L   // the move into the trip: iOS 1.5 s (startWithPounce)
    private val usedMarks = HashSet<Long>()
    private val images = HashMap<String, Int>()
    private var nextImage = IMG
    private var cameraRoute: NavModel.Route? = null   // the route navCameraRoute was given

    fun init(ctx: Context) {
        if (::app.isInitialized) return
        app = ctx.applicationContext
        density = app.resources.displayMetrics.density
    }

    fun setChromeInsets(top: Float, bottom: Float) { chromeTop = top; chromeBottom = bottom }
    fun setNight(n: Boolean) {
        if (n == night) return
        night = n
        val old = images.values.toList()
        images.clear()
        publish(force = true)
        for (id in old) NativeCore.markImageRelease(id)
    }

    /** The map was touched by a finger (MainActivity forwards ACTION_DOWN): following pauses, "Recenter" appears. */
    fun userTouched() { if (state?.active == true && following) setFollowing(false, "user touched map") }

    private fun setFollowing(f: Boolean, why: String) {
        if (following == f) return
        following = f
        DiagLog.post("iosnav overlay follow=$f ($why)")
        onFollowChanged?.invoke()
    }

    /** New trip state / route (NavScreen, main thread). */
    fun update(s: NavTrip.State?, m: NavModel?) {
        if (s == null || s.ended || !s.active) { clear(); return }
        val newTrip = state?.trip != s.trip
        state = s
        if (m !== model) { model = m; carIdx = -1; altRuns.clear(); keptFrom = -1.0 }
        if (newTrip) { following = true; entered = false; enterMs = r.dbl("NAV_ENTER_CAMERA_MS", 1500.0) }
        publish(force = false)
        keepRoute()
        camera()
    }

    /** Every frame while a trip shows (NavScreen frame loop): route width follows zoom, the puck arrow the map bearing. */
    fun onFrame(cam: DoubleArray) {
        if (state == null || cam.size < 9) return
        val zoom = cam[3].toFloat()
        if (!(abs(zoom - publishedZoom) <= 0.05f)) publish(force = true)
    }

    fun clear() {
        if (state == null && usedMarks.isEmpty()) return
        for (id in usedMarks) NativeCore.markRemove(id)
        usedMarks.clear()
        for (id in images.values) NativeCore.markImageRelease(id)
        images.clear(); state = null; model = null; keptFrom = -1.0; carIdx = -1; publishedZoom = Float.NaN
        // The saved route goes with the trip, not with the screen (the screen is made anew while a trip goes on).
        if (NavTrip.state.value.let { it == null || it.ended || !it.active }) NativeCore.routeTiles(DoubleArray(0))
    }

    /** The map along the way ahead is downloaded at the start, after every change of the route and again every 10 km (a long route in parts). */
    private var keptFrom = -1.0
    private fun keepRoute() {
        val rt = model?.route ?: return
        val along = state?.status?.optDouble("along", 0.0) ?: 0.0
        if (keptFrom >= 0 && along - keptFrom < 10_000) return
        keptFrom = along
        val from = carIdx.coerceIn(0, max(0, rt.size - 1))
        val out = ArrayList<Double>()
        for (i in from until rt.size) { out.add(rt.lat[i]); out.add(rt.lng[i]) }
        for (part in rt.next) for (i in 0 until part.size) { out.add(part.lat[i]); out.add(part.lng[i]) }
        NativeCore.routeTiles(out.toDoubleArray())
    }

    // ---------------- camera ----------------
    /** Follow camera: Apple's camera for this moment (NativeCore.navCameraUpdate) as the glide target. */
    private fun camera() {
        val s = state ?: return
        val st = s.status ?: return
        val rt = model?.route ?: return
        if (!following) return
        if (s.stepsOnly) return   // Steps: the screen frames each maneuver (frameStep)
        val cam = NativeCore.mapCamera()
        if (cam.size < 9 || !(cam[7] > 0)) return   // no map frame yet; the next position tries again
        if (cameraRoute !== rt) {
            cameraRoute = rt
            NativeCore.navCameraRoute(DoubleArray(2 * rt.size) { if (it % 2 == 0) rt.lat[it / 2] else rt.lng[it / 2] },
                rt.steps.flatMap { listOf(it.endIndex.toDouble(), it.maneuverNumber.toDouble(), it.distanceMeters, if (it.endsOnFreeway) 1.0 else 0.0, if (it.toFreeway) 1.0 else 0.0) }.toDoubleArray(),
                rt.cameraMarks.filter { it.size == 4 }.flatMap { it.toList() }.toDoubleArray())
        }
        // On the way in the tilt is the one of the place it ends at: Apple's limit by zoom (none when zoomed out) would hold it flat, then tip it over.
        val moving = !entered || android.os.SystemClock.uptimeMillis() < enterEnd
        val places = s.alert?.optJSONArray("points")
        NativeCore.navCameraIncident(DoubleArray(2 * (places?.length() ?: 0)) { places!!.getJSONArray(it / 2).getDouble(it % 2) })
        val c = NativeCore.navCameraUpdate(doubleArrayOf(st.optDouble("lat"), st.optDouble("lng"), st.optDouble("course"), st.optDouble("along"),
            st.optDouble("toManeuver"), st.optInt("step").toDouble(), if (s.phase == "ARRIVED" || s.atStop) 1.0 else 0.0, if (flat) 1.0 else 0.0, cam[6], cam[7], cam[8],
            chromeTop.toDouble().coerceAtLeast(0.0), if (chromeBottom > chromeTop) (cam[7] - chromeBottom).coerceAtLeast(0.0) else 0.0, puckBox() / 2.0, if (moving) max(cam[3], 17.0) else cam[3],
            s.transport.toDouble()))
        if (c.size < 5) return
        val enter = !entered
        val ms = if (enter) enterMs else r.dbl("NAV_FOLLOW_GLIDE_MS", 1250.0)   // a little longer than positions are apart, so the map is still moving when the next one comes
        if (enter) enterEnd = android.os.SystemClock.uptimeMillis() + ms.toLong()
        entered = true
        NativeCore.followTo(c[0], c[1], c[2], c[3], c[4], 0.5, ms / 1000.0, if (enter) 1 else 2)
    }

    /** "Recenter" / "Turn-by-Turn Mode": back to the follow camera (enter glide again). */
    fun recenter() { setFollowing(true, "recenter"); entered = false; enterMs = r.dbl("NAV_RECENTER_MS", 1000.0); camera() }

    /** "Overview": the whole route on screen, north up, flat; following pauses (iOS overview insets L/R 50, T/B 40 pt). */
    fun overview() {
        val rt = model?.route ?: return
        setFollowing(false, "overview")
        val cam = NativeCore.mapCamera(); if (cam.size < 9 || cam[6] <= 0) return
        val w = cam[6]; val h = cam[7]; val dens = cam[8]
        var minX = 1e9; var maxX = -1e9; var minY = 1e9; var maxY = -1e9
        for (part in listOf(rt) + rt.next) for (i in 0 until part.size) {
            val x = (part.lng[i] + 180) / 360
            val s = sin(Math.toRadians(part.lat[i].coerceIn(-85.05, 85.05)))
            val y = 0.5 - ln((1 + s) / (1 - s)) / (4 * Math.PI)
            minX = min(minX, x); maxX = max(maxX, x); minY = min(minY, y); maxY = max(maxY, y)
        }
        val left = r.dbl("NAV_OVERVIEW_SIDE_PT", 50.0) * density + 0.0039216 * w
        var top = chromeTop + r.dbl("NAV_OVERVIEW_TOP_PT", 40.0) * density + r.dbl("NAV_OVERVIEW_TOP_FRAC", 0.0901961) * h
        var bottom = (if (chromeBottom > chromeTop) chromeBottom.toDouble() else h) - (r.dbl("NAV_OVERVIEW_BOTTOM_PT", 40.0) * density + 0.0039216 * h)
        if (bottom - top < h * 0.2) { top = h * 0.2; bottom = h * 0.8 }
        val spanX = max(maxX - minX, 1e-7); val spanY = max(maxY - minY, 1e-7)
        val ppw = min((w - 2 * left) / spanX, (bottom - top) / spanY)            // pixels per world unit
        val zoom = Math.log(ppw / (256.0 * dens)) / Math.log(2.0)
        val cy = (minY + maxY) / 2; val cx = (minX + maxX) / 2
        val lat = Math.toDegrees(Math.atan(Math.sinh(Math.PI * (1 - 2 * cy)))); val lng = cx * 360 - 180
        NativeCore.followTo(lat, lng, zoom, 0.0, 0.0, ((top + bottom) / 2) / h, 0.5, 0)
        DiagLog.post("iosnav overview zoom=${"%.2f".format(zoom)}")
    }

    /** Compass tap: north up around the screen centre, 0.25 s. */
    fun northUp() {
        if (following) setFollowing(false, "compass")
        val c = NativeCore.mapCamera(); if (c.size < 9) return
        NativeCore.flyTo(c[1], c[2], -1.0, 0.0, Double.NaN, 0.25)
    }

    /** Steps mode: flat north-up view centred on that maneuver point, 0.5 s (zoom NAV_STEPS_ZOOM_Z 16). */
    fun frameStep(stepIdx: Int) {
        val rt = model?.route ?: return
        if (rt.size == 0 || stepIdx !in rt.steps.indices) return
        if (following) setFollowing(false, "steps")
        val at = rt.steps[stepIdx].endIndex.coerceIn(0, rt.size - 1)
        NativeCore.flyTo(rt.lat[at], rt.lng[at], r.dbl("NAV_STEPS_ZOOM_Z", 16.0), 0.0, 0.0, 0.5)
    }

    /** Map tap (CoreMapEvents): the nearest alternate line within NAV_ALT_TAP_DP becomes the route. */
    fun onMapTap(x: Float, y: Float): Boolean {
        val s = state ?: return false; val m = model ?: return false
        if (!showAlternates(s, m)) return false
        val maxD = r.dbl("NAV_ALT_TAP_DP", 24.0) * density
        var best = Double.MAX_VALUE; var pick = -1
        m.alternates.forEachIndexed { k, a ->
            // Test only painted alternate runs. Tapping the shared blue stretch must keep the active route.
            val runs = altRuns[k] ?: return@forEachIndexed
            for (j in runs.indices step 2) {
                val xy = NativeCore.projectLine(pack(a, runs[j], runs[j + 1]), maxD.toFloat())
                for (i in 1 until xy.size / 2) {
                    val ax = xy[2 * i - 2]; val ay = xy[2 * i - 1]; val bx = xy[2 * i]; val by = xy[2 * i + 1]
                    if (ax.isNaN() || bx.isNaN()) continue
                    val d = segDist(x, y, ax, ay, bx, by)
                    if (d < best) { best = d; if (d <= maxD) pick = k }
                }
            }
        }
        DiagLog.post("iosnav alt tap nearestPx=${best.roundToInt()} pick=$pick alternates=${m.alternates.size}")
        if (pick < 0) return false
        NavTrip.selectAlternate(pick)
        return true
    }

    private fun segDist(px: Float, py: Float, ax: Float, ay: Float, bx: Float, by: Float): Double {
        val dx = (bx - ax).toDouble(); val dy = (by - ay).toDouble(); val l2 = dx * dx + dy * dy
        val t = if (l2 == 0.0) 0.0 else (((px - ax) * dx + (py - ay) * dy) / l2).coerceIn(0.0, 1.0)
        return hypot(px - (ax + t * dx), py - (ay + t * dy))
    }

    // ---------------- drawing ----------------
    private fun color(key: String, light: Long, dark: Long): Int =
        r.dbl(if (night) key + "_DARK" else key, (if (night) dark else light).toDouble()).toLong().toInt()

    // iOS native route-line style tables (style 5421 Route-Line-Widths): index = zoom 0..23; flat row (65617 = 0).
    private val P94 = floatArrayOf(5.8f,5.8f,5.8f,5.8f,5.8f,5.8f,5.8f,5.8f,5.9f,6.0f,6.1f,6.2f,6.3f,7.4f,7.5f,8.6f,8.8f,8.8f,8.8f,8.8f,8.8f,8.8f,8.8f,8.8f)
    private val P97 = floatArrayOf(1.5f,1.5f,1.5f,1.5f,1.5f,1.5f,1.5f,1.5f,1.5f,1.5f,2f,2f,2f,2f,2f,2f,2.5f,2.5f,2.5f,3f,3f,3f,3f,3f)
    /** {fill width, casing per side} in style units at zoom z (linear between integer zooms; gain P243 16 / P244 0.35 / P245 2). */
    private fun routeWidth(z: Float): FloatArray {
        val zc = z.coerceIn(0f, 23f); val i = floor(zc).toInt(); val j = min(23, i + 1); val f = zc - i
        val p94 = P94[i] + (P94[j] - P94[i]) * f; val p97 = P97[i] + (P97[j] - P97[i]) * f
        val gain = 1f + ((z - 16f) * 0.35f).coerceIn(0f, 2f)
        return floatArrayOf(p94 * gain, p97)
    }

    private fun mark(n: Long) = (MARK + n).also { usedMarks.add(it) }

    // NavGlLayer uses separate visible/hidden palettes for both route strokes.
    // Keep grey travelled segments and non-navigation marks outside this depth treatment.
    private fun routeStroke(id: Long, points: DoubleArray, width: Float, key: String, light: Long, dark: Long,
                            order: Float, hiddenLight: Long, hiddenDark: Long, traffic: IntArray? = null, trafficStart: Double = 0.0) {
        val hiddenKey = key.replace("ROUTE_", "ROUTE_OCCLUDED_")
        NativeCore.markLine(mark(id), points, width, color(key, light, dark), order, color(hiddenKey, hiddenLight, hiddenDark), traffic, trafficStart)
    }

    private fun publish(force: Boolean) {
        val s = state ?: return
        val rt = model?.route ?: return
        val minZoom = if (r.dbl("NAV_ROUTE_OCCLUSION", 1.0) > 0) r.dbl("NAV_ROUTE_OCCLUDED_MIN_Z", 15.0) else Double.POSITIVE_INFINITY
        // Follow the road surface at every zoom. Keep an explicit lift override for depth comparisons.
        NativeCore.markDepth(minZoom.toFloat(), r.dbl("NAV_ROUTE_DEPTH_LIFT_PX", 0.0).toFloat())
        val st = s.status
        // the car's polyline index from its distance along the route
        var idx = 0
        if (st != null) {
            val along = st.optDouble("along", 0.0); var acc = 0.0
            for (i in 1 until rt.size) {
                acc += hav(rt.lat[i - 1], rt.lng[i - 1], rt.lat[i], rt.lng[i])
                if (acc > along) { idx = i - 1; break }
                idx = i
            }
        }
        val cam = NativeCore.mapCamera()
        val zoom = if (cam.size >= 4) cam[3].toFloat() else 17f
        // slow parts: the newest from the trip updates, else those the route came with
        val slow = s.json.optJSONArray("slow")?.let { a -> IntArray(a.length()) { a.optInt(it) } } ?: rt.traffic
        val stepNow = st?.optInt("step", -1) ?: -1
        if (!force && idx == carIdx && abs(zoom - publishedZoom) <= 0.05f && slow.contentEquals(publishedSlow) && stepNow == publishedStep) { pins(s, rt); return }
        publishedStep = stepNow
        carIdx = idx; publishedZoom = zoom; publishedSlow = slow
        val unit = r.dbl("NAV_ROUTE_STYLE_UNIT_DP", 1.0).toFloat() * density
        val wc = routeWidth(zoom)
        val w = wc[0] * unit; val casingW = w + 2 * wc[1] * unit
        val arrived = s.phase == "ARRIVED" || s.atStop
        // alternates first (below), then driven part, casing, fill
        val m = model!!
        if (showAlternates(s, m)) {
            val tol = r.dbl("NAV_ALT_SHARED_M", 12.0)
            var n = 0
            m.alternates.forEachIndexed { k, a ->
                val runs = altRuns.getOrPut(k) { divergentRuns(a, rt, tol) }
                var i = 0
                while (i + 1 < runs.size) {
                    val points = pack(a, runs[i], runs[i + 1])
                    routeStroke(100L + n, points, casingW, "NAV_ALT_ROUTE_CASING_COLOR", 0xFF3896F6, 0xFF508BCE, 1f, 0x141B7ADB, 0x0A4896EF)
                    routeStroke(200L + n, points, w, "NAV_ALT_ROUTE_COLOR", 0xFF6EC1FC, 0xFF5584BD, 2f, 0x333FA6EE, 0x334975AD)
                    n++; i += 2
                }
            }
            for (k in n until altDrawn) { NativeCore.markRemove(MARK + 100L + k); NativeCore.markRemove(MARK + 200L + k) }
            altDrawn = n
        } else { for (k in 0 until altDrawn) { NativeCore.markRemove(MARK + 100L + k); NativeCore.markRemove(MARK + 200L + k) }; altDrawn = 0 }
        rt.next.forEachIndexed { k, part ->
            routeStroke(300L + k, pack(part, 0, part.size), casingW, "NAV_ALT_ROUTE_CASING_COLOR", 0xFF3896F6, 0xFF508BCE, 1f, 0x141B7ADB, 0x0A4896EF)
            routeStroke(400L + k, pack(part, 0, part.size), w, "NAV_ALT_ROUTE_COLOR", 0xFF6EC1FC, 0xFF5584BD, 2f, 0x333FA6EE, 0x334975AD)
        }
        for (k in rt.next.size until laterDrawn) { NativeCore.markRemove(MARK + 300L + k); NativeCore.markRemove(MARK + 400L + k) }
        laterDrawn = rt.next.size
        NativeCore.markLine(mark(1), pack(rt, 0, idx + 1), w, r.dbl("NAV_ROUTE_DONE_COLOR", 0xFF9AA0A6.toDouble()).toLong().toInt(), 3f)
        fun mainRoute(id: Long, points: DoubleArray, traffic: IntArray? = null, start: Double = 0.0) {
            routeStroke(id, points, casingW, "NAV_ROUTE_CASING_COLOR", 0xFF004DE9, 0xFF369EFF, 4f, 0x140031AC, 0x140B7BE3)
            routeStroke(id + 1, points, w, "NAV_ROUTE_COLOR", 0xFF1197FF, 0xFF0572F8, 5f, 0x33006DDC, 0x33106AC9, traffic, start)
        }
        mainRoute(2, pack(rt, idx, rt.size), slow, rt.along[idx])
        turnArrows(MARK + 3, rt, if (arrived) -1 else publishedStep, zoom, w, unit)
        // walking leg: route end -> the stop or destination when they are apart
        val dLat = s.goal.lat; val dLng = s.goal.lng
        val eLat = rt.lat[rt.size - 1]; val eLng = rt.lng[rt.size - 1]
        if (hav(eLat, eLng, dLat, dLng) >= r.dbl("NAV_WALK_MIN_M", 10.0)) {
            val leg = doubleArrayOf(eLat, eLng, dLat, dLng)
            mainRoute(4, leg)
            NativeCore.markPin(mark(6), image("walk", 28f, 28f) { c, x, y -> walker(c, x, y) }, eLat, eLng, 0.5f, 0.5f, 1f, 0f, 6f)
        } else for (k in 4L..6L) NativeCore.markRemove(MARK + k)
        if (arrived) NativeCore.markRemove(MARK + 7)
        pins(s, rt)
    }
    /** Apple's zoom limits for the arrows: route style settings 262 (all of them from 13) and 263 (only the next ones, above 6). */
    private fun turnArrows(line: Long, rt: NavModel.Route, step: Int, zoom: Float, width: Float, unit: Float) {
        if (step < 0 || zoom <= r.dbl("NAV_ARROWS_NEXT_Z", 6.0) || r.dbl("NAV_TURN_ARROWS", 1.0) <= 0) { NativeCore.markArrows(line, DoubleArray(0), -1, false, 0, 0f, 1f, IntArray(4)); return }
        val spans = DoubleArray(2 * rt.steps.size)
        rt.steps.forEachIndexed { k, s ->
            val end = rt.along[s.endIndex.coerceIn(0, rt.size - 1)]
            val before = if (k > 0) spans[2 * k - 1] else 0.0
            spans[2 * k] = if (s.turnStartMeters.isNaN()) end else s.turnStartMeters.coerceIn(min(before, end), end)
            spans[2 * k + 1] = end
        }
        val picture = image("turn-arrow", 128f, 64f, px = true) { c, _, _ -> art("route-arrow.png")?.let { c.drawBitmap(it, 0f, 0f, null) } }
        NativeCore.markArrows(line, spans, step, zoom >= r.dbl("NAV_ARROWS_ALL_Z", 13.0), picture, width, unit, intArrayOf(
            color("NAV_ARROW_COLOR", 0xFFA7D7FE, 0xFF83C6FB), color("NAV_ARROW_EDGE_COLOR", 0xFF2C59FD, 0xFF142873),
            color("NAV_NEXT_ARROW_COLOR", 0xFFF0F8FF, 0xFFDDEFFF), color("NAV_NEXT_ARROW_EDGE_COLOR", 0xFF2C59FD, 0xFF2851E6)))
    }
    private var altDrawn = 0; private var laterDrawn = 0; private var stopsDrawn = 0

    private fun pins(s: NavTrip.State, rt: NavModel.Route) {
        val dLat = s.json.optDouble("destLat"); val dLng = s.json.optDouble("destLng")
        NativeCore.markPin(mark(8), image("pin", 32f, 32f) { c, x, y -> destPin(c, x, y) }, dLat, dLng, 0.5f, 0.5f, 1f, 0f, 8f)
        s.stops.forEachIndexed { k, at -> NativeCore.markPin(mark(500L + k), image("stop-pin", 32f, 32f) { c, x, y -> destPin(c, x, y, 0xFF007AFF.toInt()) }, at.lat, at.lng, 0.5f, 0.5f, 1f, 0f, 8f) }
        for (k in s.stops.size until stopsDrawn) NativeCore.markRemove(MARK + 500L + k)
        stopsDrawn = s.stops.size
        val st = s.status
        // traffic lights near the car
        var n = 0
        if (st != null && s.phase != "ARRIVED" && r.dbl("NAV_TRAFFIC_LIGHTS", 1.0) > 0) {
            val range = r.dbl("NAV_TRAFFIC_LIGHT_RANGE_M", 1500.0)
            val lat = st.optDouble("lat"); val lng = st.optDouble("lng")
            for (g in rt.signals) {
                if (g.size < 3 || g[2] != 1.0 || hav(lat, lng, g[0], g[1]) > range) continue
                NativeCore.markPin(mark(1000L + n), image("signal", 16f, 30f) { c, x, y -> signal(c, x, y) }, g[0], g[1], 0.5f, 0.9f, 1f, 0f, 7f)
                n++
            }
        }
        for (k in n until signalsDrawn) NativeCore.markRemove(MARK + 1000L + k)
        signalsDrawn = n
        // road-name callout at the next turn
        val stepI = st?.optInt("step", -1) ?: -1
        val step = rt.steps.getOrNull(stepI)
        if (st != null && s.phase != "ARRIVED" && !s.atStop && r.dbl("NAV_ROAD_CALLOUT", 1.0) > 0 && step != null && step.endIndex in 0 until rt.size
            && step.names.isNotEmpty() && !step.maneuver.contains("ARRIVE") && !step.maneuver.contains("START_ROUTE")) {
            val name = step.names[0]
            NativeCore.markPin(mark(7), callout(name), rt.lat[step.endIndex], rt.lng[step.endIndex], 0.5f, 1f, 1f, 0f, 9f)
        } else NativeCore.markRemove(MARK + 7)
        puck()
    }
    private var signalsDrawn = 0

    private fun puck() {
        val s = state ?: return
        val st = s.status ?: run { NativeCore.markRemove(MARK + 10); NativeCore.markRemove(MARK + 11); return }
        val box = puckBox()
        val lat = st.optDouble("lat"); val lng = st.optDouble("lng")
        val circle = r.dbl("NAV_PUCK_CIRCLE_COLOR", 0xFF007AFF.toDouble()).toLong().toInt()
        val muted = r.dbl("NAV_PUCK_OCCLUDED_CIRCLE_COLOR", 0xFF719DDF.toDouble()).toLong().toInt()
        val alpha = r.dbl("NAV_PUCK_OCCLUDED_ALPHA", 0.6).coerceIn(0.0, 1.0).toFloat()
        val ground = r.dbl("NAV_PUCK_ON_GROUND", 1.0) > 0
        fun disc(tint: Int) = image("car-disc:$box:$tint", box, box, px = true) { c, x, y -> carDisc(c, x, y, box, tint) }
        val arrow = image("car-arrow:$box", box, box, px = true) { c, x, y -> carArrow(c, x, y, box) }
        // NaN means the disc has no heading. Core subtracts the bearing of the actual drawn frame.
        NativeCore.markPin(mark(10), disc(circle), lat, lng, 0.5f, 0.5f, 1f, Float.NaN, 20f, ground, disc(muted), alpha)
        NativeCore.markPin(mark(11), arrow, lat, lng, 0.5f, 0.5f, 1f, st.optDouble("course").toFloat(), 21f, ground, arrow, alpha)
    }

    /** Side of the square the 192 px puck art fills: the white disc edge (r84) spans NAV_PUCK_DP. */
    private fun puckBox(): Float = r.dbl("NAV_PUCK_DP", 46.0).toFloat() * density * 192f / 168f

    private fun pack(a: NavModel.Route, from: Int, to: Int): DoubleArray {
        val f = from.coerceIn(0, a.size); val t = to.coerceIn(f, a.size)
        return DoubleArray((t - f) * 2) { if (it % 2 == 0) a.lat[f + it / 2] else a.lng[f + it / 2] }
    }

    private fun showAlternates(s: NavTrip.State, m: NavModel) = r.dbl("NAV_ALT_ROUTES", 1.0) > 0 && s.phase != "ARRIVED" && !s.atStop && m.alternates.isNotEmpty()

    // Only the parts of an alternate that LEAVE the main route (test app divergentRuns + joinIndex, NAV_ALT_SHARED_M 12 m).
    private val altRuns = HashMap<Int, IntArray>()
    private fun divergentRuns(alt: NavModel.Route, main: NavModel.Route, tol: Double): IntArray {
        val n = alt.size
        if (n < 2 || main.size < 2 || tol <= 0) return intArrayOf(0, n)
        val on = BooleanArray(n) { distToLine(alt.lat[it], alt.lng[it], main) <= tol }
        val out = ArrayList<Int>(); var start = -1
        for (k in 0 until n - 1) {
            val shared = on[k] && on[k + 1] && distToLine((alt.lat[k] + alt.lat[k + 1]) / 2, (alt.lng[k] + alt.lng[k + 1]) / 2, main) <= tol
            if (!shared && start < 0) start = k
            if (shared && start >= 0) { out += start; out += k + 1; start = -1 }
        }
        if (start >= 0) { out += start; out += n }
        val runs = out.toIntArray()
        var i = 0
        while (i + 1 < runs.size) {
            runs[i] = joinIndex(alt, main, runs[i], -1, 3 * tol)
            if (runs[i + 1] < n) runs[i + 1] = joinIndex(alt, main, runs[i + 1] - 1, 1, 3 * tol) + 1
            i += 2
        }
        return runs
    }
    private fun joinIndex(alt: NavModel.Route, main: NavModel.Route, i: Int, dir: Int, maxPath: Double): Int {
        var best = i; var bestD = distToLine(alt.lat[i], alt.lng[i], main); var path = 0.0
        var j = i + dir
        while (j >= 0 && j < alt.size) {
            val mLng = 111320.0 * cos(Math.toRadians(alt.lat[j - dir]))
            path += hypot((alt.lat[j] - alt.lat[j - dir]) * 111320.0, (alt.lng[j] - alt.lng[j - dir]) * mLng)
            if (path > maxPath) break
            val d = distToLine(alt.lat[j], alt.lng[j], main)
            if (d < bestD) { bestD = d; best = j }
            j += dir
        }
        return best
    }
    private fun distToLine(lat: Double, lng: Double, line: NavModel.Route): Double {
        var best = Double.MAX_VALUE
        val mLat = 111320.0; val mLng = 111320.0 * cos(Math.toRadians(lat))
        for (j in 0 until line.size - 1) {
            val ax = (line.lng[j] - lng) * mLng; val ay = (line.lat[j] - lat) * mLat
            val bx = (line.lng[j + 1] - lng) * mLng; val by = (line.lat[j + 1] - lat) * mLat
            val dx = bx - ax; val dy = by - ay; val l2 = dx * dx + dy * dy
            val t = if (l2 > 0) (-(ax * dx + ay * dy) / l2).coerceIn(0.0, 1.0) else 0.0
            val x = ax + t * dx; val y = ay + t * dy
            best = min(best, x * x + y * y)
        }
        return Math.sqrt(best)
    }

    // ---------------- artwork (drawn once per look, uploaded with NativeCore.markImage) ----------------
    private fun image(key: String, w: Float, h: Float, px: Boolean = false, paint: (Canvas, Float, Float) -> Unit): Int {
        images[key]?.let { return it }
        val s = if (px) 1f else density
        val bmp = Bitmap.createBitmap(max(1, Math.ceil((w * s).toDouble()).toInt()), max(1, Math.ceil((h * s).toDouble()).toInt()), Bitmap.Config.ARGB_8888)
        paint(Canvas(bmp), bmp.width / 2f, bmp.height / 2f)
        val id = nextImage++
        NativeCore.markImage(id, bmp)
        images[key] = id
        return id
    }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)

    /** destinationPin — red #FF3B30 circle (12 dp) with a white centre and a soft shadow. */
    private fun destPin(c: Canvas, x: Float, y: Float, color: Int = 0xFFFF3B30.toInt()) {
        val d = density
        fill.style = Paint.Style.FILL
        fill.color = 0x40000000; c.drawCircle(x, y + 2 * d, 13 * d, fill)
        fill.color = color; c.drawCircle(x, y, 12 * d, fill)
        fill.color = 0xFFFFFFFF.toInt(); c.drawCircle(x, y, 4.5f * d, fill)
    }

    /** trafficLight — dark rounded box (white rim, soft shadow) with red / yellow / green dots, standing on the point. */
    private fun signal(c: Canvas, xc: Float, yc: Float) {
        val d = density; val w = 10 * d; val h = 22 * d; val cr = 3 * d; val dot = 2.5f * d
        val x = xc; val b = 30 * d * 0.9f - 2 * d; val t = b - h
        fill.style = Paint.Style.FILL
        fill.color = 0x40000000; c.drawRoundRect(x - w / 2, t + 1.5f * d, x + w / 2, b + 1.5f * d, cr, cr, fill)
        fill.color = 0xFFFFFFFF.toInt(); c.drawRoundRect(x - w / 2 - d, t - d, x + w / 2 + d, b + d, cr + d, cr + d, fill)
        fill.color = 0xFF2C2C2E.toInt(); c.drawRoundRect(x - w / 2, t, x + w / 2, b, cr, cr, fill)
        val cy = (t + b) / 2; val step = 6.5f * d
        fill.color = 0xFFFF3B30.toInt(); c.drawCircle(x, cy - step, dot, fill)
        fill.color = 0xFFFFCC00.toInt(); c.drawCircle(x, cy, dot, fill)
        fill.color = 0xFF34C759.toInt(); c.drawCircle(x, cy + step, dot, fill)
    }

    /** walkerBadge — white disc with an orange ring and a black walking figure, where the car is left (arrival walk leg). */
    private fun walker(c: Canvas, x: Float, y: Float) {
        val d = density; val rr = 11 * d
        fill.style = Paint.Style.FILL; fill.color = 0xFFFFFFFF.toInt(); c.drawCircle(x, y, rr, fill)
        fill.style = Paint.Style.STROKE; fill.strokeWidth = 2 * d; fill.color = 0xFFFF9F0A.toInt(); c.drawCircle(x, y, rr, fill)
        fill.color = 0xFF000000.toInt(); fill.strokeWidth = 1.6f * d; fill.strokeCap = Paint.Cap.ROUND
        c.drawLine(x, y - 3 * d, x - 1 * d, y + 2.5f * d, fill)
        c.drawLine(x - 1 * d, y + 2.5f * d, x - 3.5f * d, y + 7 * d, fill)
        c.drawLine(x - 1 * d, y + 2.5f * d, x + 2.5f * d, y + 7 * d, fill)
        c.drawLine(x - 0.5f * d, y - 1.5f * d, x + 3 * d, y + 1 * d, fill)
        c.drawLine(x - 0.5f * d, y - 1.5f * d, x - 3 * d, y + 0.5f * d, fill)
        fill.style = Paint.Style.FILL; c.drawCircle(x + 0.5f * d, y - 5.5f * d, 1.7f * d, fill)
    }

    /** roadCallout — white rounded label (28 dp tall, shadow) with the road name in blue #007AFF, 15 sp medium. */
    private fun callout(name: String): Int {
        val d = density
        val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 15 * d; color = 0xFF007AFF.toInt(); typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL) }
        val tw = text.measureText(name); val padX = 10 * d
        return image("callout:$name:$night", (tw + 2 * padX + 4 * d) / d, 40f) { c, x, _ ->
            val h = 28 * d; val cr = 9 * d; val b = 40 * d - 8 * d; val t = b - h; val l = x - tw / 2 - padX
            fill.style = Paint.Style.FILL
            fill.color = 0x33000000; c.drawRoundRect(l, t + 1.5f * d, l + tw + 2 * padX, b + 1.5f * d, cr, cr, fill)
            fill.color = 0xFFFFFFFF.toInt(); c.drawRoundRect(l, t, l + tw + 2 * padX, b, cr, cr, fill)
            c.drawText(name, l + padX, (t + b) / 2 - (text.descent() + text.ascent()) / 2, text)
        }
    }

    private var circleArt: Bitmap? = null
    private var arrowArt: Bitmap? = null
    private fun art(name: String): Bitmap? = try { app.assets.open(name).use { BitmapFactory.decodeStream(it) } }
        catch (e: Exception) { DiagLog.post("nav puck art missing $name $e"); null }

    /** carPuckDisc — iOS puck disc art + soft shadow, blue face up to the middle of the white rim (r77 of 192). */
    private fun carDisc(c: Canvas, x: Float, y: Float, box: Float, circle: Int) {
        val a = circleArt ?: art("ios_puck_circle.png").also { circleArt = it }
        val h = box / 2
        if (a != null) c.drawBitmap(a, null, RectF(x - h, y - h, x + h, y + h), Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG))
        fill.style = Paint.Style.FILL; fill.color = circle
        c.drawCircle(x, y, box * 77f / 192f, fill)
    }

    /** carPuckArrow — white rim ring + rounded notched arrow (mask art filled with NAV_PUCK_ARROW_COLOR), pointing up. */
    private fun carArrow(c: Canvas, x: Float, y: Float, box: Float) {
        val a = arrowArt ?: art("ios_puck_arrow.png").also { arrowArt = it } ?: return
        val h = box / 2
        val p = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply {
            colorFilter = PorterDuffColorFilter(r.dbl("NAV_PUCK_ARROW_COLOR", 0xFFFFFFFF.toDouble()).toLong().toInt(), PorterDuff.Mode.SRC_IN)
        }
        c.drawBitmap(a, null, RectF(x - h, y - h, x + h, y + h), p)
    }
}
