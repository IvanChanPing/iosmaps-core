package com.iosmaps.rea.coremap

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Point
import android.os.Handler
import android.os.Looper
import android.view.Choreographer
import com.iosmaps.core.NativeCore
import kotlin.math.abs
import kotlin.math.atan
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.log2
import kotlin.math.min
import kotlin.math.sinh
import kotlin.math.tan

/**
 * CoreMap — the iOS Maps REA screens' map object, driving iOS Maps Core's own Vulkan map instead of Google's map kit
 * (owner 2026-12-18: "port the UI search etc from branch claude/5zer-splat-shading" into iOS Maps Core).
 *
 * What it is: a stand-in with the same names as the small part of Google's GoogleMap API the REA code uses (camera
 * position/animation, newLatLngZoom/newLatLngBounds/newCameraPosition, projection, markers, polylines, click/camera
 * listeners, padding), so the ported REA files only swap their imports from com.google.android.gms.maps.* to this package.
 * Camera moves go to NativeCore.flyTo. Pins and lines are drawn by Core's own Vulkan renderer (marks_gpu.cpp) in the same
 * frame as the map: this class only sends changes (NativeCore.markImage/markPin/markLine/markRemove), nothing per frame.
 * [CoreMapEvents] turns map frames into the camera listeners and map touches into taps / long presses.
 *
 * OURS / STAND-IN (not iOS, not Google): camera easing is Core's ease-in-out
 * cubic (Camera::animateTo). Default animation length 750 ms (Google's default is not documented). Things the REA code
 * sets that Core has no equivalent for (map type, traffic, indoor, buildings, colour scheme, UI settings) are kept as
 * plain values and do nothing. POI taps: no Core label hit-test yet, so the POI click listener is never called.
 *
 * Threading: UI thread only, like GoogleMap. Logging: NativeCore.log "coremap ..." lines (auto-uploaded core log).
 * Status: compile-only until the CI build; phone UNVERIFIED.
 */
data class LatLng(val latitude: Double, val longitude: Double)

/** Map fitting and search viewports share Rust's circular bounds and center. West > east crosses the date line.
 * Invocation: Builder/center below; visual: retain the short map arc. Verification: RFC 7946 Fiji policy test,
 * existing native camera already handles wrapped x bounds; actual Android camera use is checked separately. */
class LatLngBounds(val southwest: LatLng, val northeast: LatLng) {
    fun contains(p: LatLng): Boolean {
        if (p.latitude < southwest.latitude || p.latitude > northeast.latitude) return false
        return if (southwest.longitude <= northeast.longitude) p.longitude in southwest.longitude..northeast.longitude
        else p.longitude >= southwest.longitude || p.longitude <= northeast.longitude   // crosses the antimeridian
    }
    val center: LatLng get() = com.iosmaps.core.SmallIssues.center(southwest.latitude, southwest.longitude, northeast.latitude, northeast.longitude).let { LatLng(it[0], it[1]) }
    class Builder {
        private val points = ArrayList<Double>()
        fun include(p: LatLng): Builder {
            points.add(p.latitude); points.add(p.longitude); return this
        }
        // Rust retains date-line crossings; arithmetic longitude min/max selects the complementary arc.
        fun build(): LatLngBounds { val b = com.iosmaps.core.SmallIssues.bounds(points.toDoubleArray()); check(b.size == 4) { "no valid points included" }; return LatLngBounds(LatLng(b[0], b[1]), LatLng(b[2], b[3])) }
    }
    companion object { fun builder() = Builder() }
}

data class CameraPosition(val target: LatLng, val zoom: Float, val tilt: Float, val bearing: Float) {
    class Builder(from: CameraPosition? = null) {
        private var target = from?.target ?: LatLng(0.0, 0.0); private var zoom = from?.zoom ?: 0f
        private var tilt = from?.tilt ?: 0f; private var bearing = from?.bearing ?: 0f
        fun target(t: LatLng) = apply { target = t }
        fun zoom(z: Float) = apply { zoom = z }
        fun tilt(t: Float) = apply { tilt = t }
        fun bearing(b: Float) = apply { bearing = b }
        fun build() = CameraPosition(target, zoom, tilt, bearing)
    }
    companion object { fun builder() = Builder() }
}

sealed class CameraUpdate {
    internal class To(val target: LatLng?, val zoom: Float?, val tilt: Float?, val bearing: Float?) : CameraUpdate()
    internal class Bounds(val bounds: LatLngBounds, val paddingPx: Int) : CameraUpdate()
}

object CameraUpdateFactory {
    fun newLatLng(target: LatLng): CameraUpdate = CameraUpdate.To(target, null, null, null)
    fun newLatLngZoom(target: LatLng, zoom: Float): CameraUpdate = CameraUpdate.To(target, zoom, null, null)
    fun newCameraPosition(p: CameraPosition): CameraUpdate = CameraUpdate.To(p.target, p.zoom, p.tilt, p.bearing)
    /** Google: fits the bounds with this padding, bearing 0 and tilt 0 (CameraUpdateFactory reference). */
    fun newLatLngBounds(bounds: LatLngBounds, padding: Int): CameraUpdate = CameraUpdate.Bounds(bounds, padding)
}

class BitmapDescriptor internal constructor(internal val bitmap: Bitmap) {
    internal var nativeId = 0   // NativeCore image id while at least one shown marker uses it
    internal var uses = 0
}
object BitmapDescriptorFactory { fun fromBitmap(bitmap: Bitmap) = BitmapDescriptor(bitmap) }

/** Polyline cap/joint options are accepted for source compatibility; Core always draws round caps and joins (marks_gpu.cpp). */
class RoundCap
object JointType { const val ROUND = 2 }

class MarkerOptions {
    internal var position = LatLng(0.0, 0.0); internal var u = 0.5f; internal var v = 1f; internal var icon: BitmapDescriptor? = null
    internal var zIndex = 0f; internal var title: String? = null; internal var alpha = 1f; internal var visible = true; internal var rotation = 0f
    internal var flat = false
    fun position(p: LatLng) = apply { position = p }
    fun anchor(u: Float, v: Float) = apply { this.u = u; this.v = v }
    fun icon(i: BitmapDescriptor?) = apply { icon = i }
    fun zIndex(z: Float) = apply { zIndex = z }
    fun title(t: String?) = apply { title = t }
    fun alpha(a: Float) = apply { alpha = a }
    fun visible(b: Boolean) = apply { visible = b }
    fun rotation(r: Float) = apply { rotation = r }
    /** true = lies on the map: rotation is a compass direction and turns / tilts with the map (Google flat marker). */
    fun flat(b: Boolean) = apply { flat = b }
}

class Marker internal constructor(private val map: CoreMap, o: MarkerOptions) {
    internal val nativeId = map.newMarkId()
    internal var heldIcon: BitmapDescriptor? = null   // the icon whose NativeCore image this marker holds
    var position: LatLng = o.position; set(v) { field = v; map.markerChanged(this) }
    var alpha: Float = o.alpha; set(v) { field = v; map.markerChanged(this) }
    var rotation: Float = o.rotation; set(v) { field = v; map.markerChanged(this) }
    var zIndex: Float = o.zIndex; set(v) { field = v; map.markerChanged(this) }
    var isVisible: Boolean = o.visible; set(v) { field = v; map.markerChanged(this) }
    var title: String? = o.title
    var tag: Any? = null
    internal var icon: BitmapDescriptor? = o.icon
    internal var u = o.u; internal var v = o.v
    internal var scale = 1f; internal var shiftY = 0f
    /** One animation step in one call: size around the anchor, anchor moved down by [shiftY] pixels, turn and see-through. */
    fun pose(scale: Float, shiftY: Float, rotation: Float, alpha: Float) {
        this.scale = scale; this.shiftY = shiftY
        muted = true; this.rotation = rotation; this.alpha = alpha; muted = false
        map.markerChanged(this)
    }
    internal var muted = false
    var touchable = true   // false: a tap goes to what lies under it
    internal val flat = o.flat
    internal var removed = false
    fun setIcon(i: BitmapDescriptor?) { icon = i; map.markerChanged(this) }
    fun setAnchor(u: Float, v: Float) { this.u = u; this.v = v; map.markerChanged(this) }
    fun remove() { if (!removed) { removed = true; map.removeMarker(this) } }
    fun showInfoWindow() = Unit
    fun hideInfoWindow() = Unit
}

class PolylineOptions {
    internal val points = ArrayList<LatLng>(); internal var width = 10f; internal var color = 0xFF000000.toInt()
    internal var zIndex = 0f; internal var visible = true; internal var clickable = false
    fun addAll(p: Iterable<LatLng>) = apply { points.addAll(p) }
    fun add(p: LatLng) = apply { points.add(p) }
    fun width(w: Float) = apply { width = w }
    fun color(c: Int) = apply { color = c }
    fun zIndex(z: Float) = apply { zIndex = z }
    fun visible(b: Boolean) = apply { visible = b }
    fun clickable(b: Boolean) = apply { clickable = b }
    fun startCap(@Suppress("UNUSED_PARAMETER") c: Any?) = this
    fun endCap(@Suppress("UNUSED_PARAMETER") c: Any?) = this
    fun jointType(@Suppress("UNUSED_PARAMETER") j: Int) = this
}

class Polyline internal constructor(private val map: CoreMap, o: PolylineOptions) {
    internal val nativeId = map.newMarkId()
    var points: List<LatLng> = ArrayList(o.points); set(v) { field = ArrayList(v); packed = null; map.polylineChanged(this) }
    var width: Float = o.width; set(v) { field = v; map.polylineChanged(this) }
    var color: Int = o.color; set(v) { field = v; map.polylineChanged(this) }
    var zIndex: Float = o.zIndex; set(v) { field = v; map.polylineChanged(this) }
    var isVisible: Boolean = o.visible; set(v) { field = v; map.polylineChanged(this) }
    /** Slow parts in the traffic colours (NativeCore.markLine); shown with the next change of the line. */
    var traffic: IntArray? = null
    var isClickable: Boolean = o.clickable
    var tag: Any? = null
    internal var packed: DoubleArray? = null   // lat/lon pairs for NativeCore, rebuilt when points change
    internal fun packedPoints(): DoubleArray = packed ?: DoubleArray(points.size * 2).also { a ->
        points.forEachIndexed { i, p -> a[2 * i] = p.latitude; a[2 * i + 1] = p.longitude }; packed = a }
    internal var removed = false
    fun remove() { if (!removed) { removed = true; map.removePolyline(this) } }
}

class VisibleRegion(val latLngBounds: LatLngBounds)

/** Projection of the frame on screen (Google: a snapshot of the camera when it was asked for). */
class Projection internal constructor(private val corners: VisibleRegion) {
    private val one = DoubleArray(2); private val xy = FloatArray(2)
    fun toScreenLocation(p: LatLng): Point {
        one[0] = p.latitude; one[1] = p.longitude; NativeCore.project(one, xy)
        return if (xy[0].isNaN()) Point(Int.MIN_VALUE / 2, Int.MIN_VALUE / 2) else Point(xy[0].toInt(), xy[1].toInt())
    }
    /** Off the ground (sky) Google has no defined answer; this returns the screen-centre camera target then. */
    fun fromScreenLocation(p: Point): LatLng = NativeCore.unproject(p.x.toFloat(), p.y.toFloat())?.let { LatLng(it[0], it[1]) }
        ?: NativeCore.mapCamera().let { LatLng(it[1], it[2]) }
    val visibleRegion: VisibleRegion get() = corners
}

class CoreMap internal constructor(private val context: Context) {
    interface CancelableCallback { fun onFinish(); fun onCancel() }
    fun interface OnCameraMoveStartedListener {
        fun onCameraMoveStarted(reason: Int)
        companion object { const val REASON_GESTURE = 1; const val REASON_API_ANIMATION = 2; const val REASON_DEVELOPER_ANIMATION = 3 }
    }
    fun interface OnCameraMoveListener { fun onCameraMove() }
    fun interface OnCameraIdleListener { fun onCameraIdle() }
    fun interface OnMapClickListener { fun onMapClick(p: LatLng) }
    fun interface OnMapLongClickListener { fun onMapLongClick(p: LatLng) }
    fun interface OnMarkerClickListener { fun onMarkerClick(m: Marker): Boolean }
    fun interface OnPolylineClickListener { fun onPolylineClick(p: Polyline) }
    fun interface OnMapLoadedCallback { fun onMapLoaded() }

    internal val markers = ArrayList<Marker>()
    internal val polylines = ArrayList<Polyline>()
    private val density = context.resources.displayMetrics.density
    private val slop = 12 * density   // tap tolerance around pins / lines, px
    private var nextMarkId = 1L; private var nextImageId = 1
    // Padding: Google moves the camera target to the centre of the padded area and fits bounds inside it.
    private var padL = 0; private var padT = 0; private var padR = 0; private var padB = 0
    private var moveStarted: OnCameraMoveStartedListener? = null
    private var moveListener: OnCameraMoveListener? = null
    private var idleListener: OnCameraIdleListener? = null
    private var clickListener: OnMapClickListener? = null
    private var longClickListener: OnMapLongClickListener? = null
    private var markerClick: OnMarkerClickListener? = null
    private var polylineClick: OnPolylineClickListener? = null
    private var loaded: OnMapLoadedCallback? = null
    // Values Core has no switch for (see class header): kept so reads return what was written.
    var mapType = 1
    var isTrafficEnabled = false
    var isBuildingsEnabled = false
    var isMyLocationEnabled = false
    val minZoomLevel = 2f
    val uiSettings = UiSettings()
    class UiSettings { var isMyLocationButtonEnabled = false; var isIndoorLevelPickerEnabled = false
        var isMapToolbarEnabled = false; var isCompassEnabled = false }

    // ---- camera ----
    /** Camera of the frame on screen. Target = ground point under the centre of the padded area (Google semantics). */
    val cameraPosition: CameraPosition get() {
        val c = NativeCore.mapCamera()
        if (padL == padR && padT == padB) return CameraPosition(LatLng(c[1], c[2]), c[3].toFloat(), c[5].toFloat(), c[4].toFloat())
        val t = NativeCore.unproject((c[6] / 2 + (padL - padR) / 2.0).toFloat(), (c[7] / 2 + (padT - padB) / 2.0).toFloat())
        return CameraPosition(if (t != null) LatLng(t[0], t[1]) else LatLng(c[1], c[2]), c[3].toFloat(), c[5].toFloat(), c[4].toFloat())
    }
    val projection: Projection get() = Projection(VisibleRegion(visibleBounds()))

    fun moveCamera(update: CameraUpdate) = start(update, 0, null, CoreMap.OnCameraMoveStartedListener.REASON_DEVELOPER_ANIMATION)
    fun animateCamera(update: CameraUpdate) = start(update, AUTO_MS, null, CoreMap.OnCameraMoveStartedListener.REASON_API_ANIMATION)
    fun animateCamera(update: CameraUpdate, callback: CancelableCallback?) =
        start(update, AUTO_MS, callback, CoreMap.OnCameraMoveStartedListener.REASON_API_ANIMATION)
    fun animateCamera(update: CameraUpdate, durationMs: Int, callback: CancelableCallback?) =
        start(update, durationMs, callback, CoreMap.OnCameraMoveStartedListener.REASON_API_ANIMATION)

    private var pending: CancelableCallback? = null
    private var pendingUntilMs = 0L

    private fun start(update: CameraUpdate, durationMs: Int, callback: CancelableCallback?, reason: Int) {
        val c = NativeCore.mapCamera()
        if (c[0] == 0.0) { NativeCore.log("coremap camera update before the first frame: ignored"); callback?.onCancel(); return }
        val prev = pending; pending = null; prev?.onCancel()   // a new camera update cancels the running one (Google)
        val w = c[6]; val h = c[7]
        var lat: Double; var lon: Double; var zoom: Double; var tilt = Double.NaN; var bearing = Double.NaN
        when (update) {
            is CameraUpdate.To -> {
                val cur = cameraPosition
                lat = update.target?.latitude ?: cur.target.latitude; lon = update.target?.longitude ?: cur.target.longitude
                zoom = update.zoom?.toDouble() ?: c[3]
                update.tilt?.let { tilt = it.toDouble() }; update.bearing?.let { bearing = it.toDouble() }
            }
            is CameraUpdate.Bounds -> {
                val b = update.bounds
                val x0 = mercX(b.southwest.longitude); var x1 = mercX(b.northeast.longitude); if (x1 < x0) x1 += 1.0
                val y0 = mercY(b.northeast.latitude); val y1 = mercY(b.southwest.latitude)
                val availW = (w - padL - padR - 2.0 * update.paddingPx).coerceAtLeast(1.0)
                val availH = (h - padT - padB - 2.0 * update.paddingPx).coerceAtLeast(1.0)
                val spanX = (x1 - x0).coerceAtLeast(1e-9); val spanY = (y1 - y0).coerceAtLeast(1e-9)
                zoom = log2(min(availW / (spanX * 256 * density), availH / (spanY * 256 * density))).coerceIn(minZoomLevel.toDouble(), 20.5)
                val mid = latLonOf((x0 + x1) / 2, (y0 + y1) / 2); lat = mid.latitude; lon = mid.longitude
                tilt = 0.0; bearing = 0.0
            }
        }
        // Padding: put the target at the centre of the padded area -> the camera centre sits half the padding
        // difference away (flat Mercator at the destination zoom).
        if (padL != padR || padT != padB) {
            // The middle of the free area lies `right` / `up` pixels from the middle of the screen: that spot on the ground of the turned and
            // tilted map (camera distance = half the height / tan 15 deg, globe.cpp tanHalfV). Before 2026-12-25 it was taken as north up.
            val s = 256 * Math.pow(2.0, zoom) * density
            val turn = Math.toRadians(if (bearing.isNaN()) c[4] else bearing); val lean = Math.toRadians(if (tilt.isNaN()) c[5] else tilt)
            val up = (padB - padT) / 2.0
            val far = (Math.cos(lean) - up * Math.tan(Math.toRadians(15.0)) / (h / 2) * Math.sin(lean)).coerceAtLeast(0.2)
            val ahead = up / far; val aside = (padL - padR) / 2.0 * Math.cos(lean) / far
            val cx = mercX(lon) - (aside * Math.cos(turn) + ahead * Math.sin(turn)) / s
            val cy = mercY(lat) - (aside * Math.sin(turn) - ahead * Math.cos(turn)) / s
            val ll = latLonOf(cx, cy); lat = ll.latitude; lon = ll.longitude
        }
        // AUTO_MS = iOS -[VKMapCameraController durationToAnimateToMapRegion:]: clamp(1300 * |eye move|, 0.2, 1.0) s, eye move in
        // world units (1 = whole map). OURS: eye height taken as half the visible world height (iOS field of view not read).
        val ms = if (durationMs >= 0) durationMs else {
            var dx = mercX(lon) - mercX(c[2]); if (dx > 0.5) dx -= 1.0 else if (dx < -0.5) dx += 1.0
            val dy = mercY(lat) - mercY(c[1])
            val dz = h / (512 * density) * (Math.pow(2.0, -c[3]) - Math.pow(2.0, -zoom))
            (Math.sqrt(dx * dx + dy * dy + dz * dz) * 1300 * 1000).coerceIn(200.0, 1000.0).toInt()
        }
        NativeCore.log("coremap camera reason=$reason ms=$ms lat=${"%.5f".format(lat)} lon=${"%.5f".format(lon)} zoom=${"%.2f".format(zoom)}")
        moveStarted?.onCameraMoveStarted(reason)
        NativeCore.flyTo(lat, lon, zoom, bearing, tilt, ms / 1000.0)
        if (callback != null) { pending = callback; pendingUntilMs = android.os.SystemClock.uptimeMillis() + ms }
    }

    /** Centre and zoom that show all of [area] in the free part of the screen, with the turn the map has. */
    fun fit(area: LatLngBounds): Pair<LatLng, Float> {
        val c = NativeCore.mapCamera(); val turn = Math.toRadians(c[4])
        val x0 = mercX(area.southwest.longitude); var x1 = mercX(area.northeast.longitude); if (x1 < x0) x1 += 1.0
        val y0 = mercY(area.northeast.latitude); val y1 = mercY(area.southwest.latitude)
        val a = Math.abs(Math.cos(turn)); val b = Math.abs(Math.sin(turn))
        val wide = ((x1 - x0) * a + (y1 - y0) * b).coerceAtLeast(1e-9); val high = ((x1 - x0) * b + (y1 - y0) * a).coerceAtLeast(1e-9)
        val zoom = log2(min((c[6] - padL - padR).coerceAtLeast(1.0) / wide, (c[7] - padT - padB).coerceAtLeast(1.0) / high) / (256 * density))
        return latLonOf((x0 + x1) / 2, (y0 + y1) / 2) to zoom.coerceIn(minZoomLevel.toDouble(), 20.5).toFloat()
    }

    /** Which of these places are in sight now: on the screen and not under the card. */
    fun inSight(places: List<LatLng>): BooleanArray {
        val c = NativeCore.mapCamera(); val xy = FloatArray(places.size * 2)
        if (c[0] == 0.0 || NativeCore.project(DoubleArray(places.size * 2) { val p = places[it / 2]; if (it % 2 == 0) p.latitude else p.longitude }, xy) == 0L)
            return BooleanArray(places.size)
        return BooleanArray(places.size) { xy[2 * it] >= padL && xy[2 * it] <= c[6] - padR && xy[2 * it + 1] >= padT && xy[2 * it + 1] <= c[7] - padB }   // NaN = no
    }

    fun setPadding(left: Int, top: Int, right: Int, bottom: Int) { padL = left; padT = top; padR = right; padB = bottom }

    // ---- objects ----
    fun addMarker(o: MarkerOptions): Marker = Marker(this, o).also { markers += it; markerChanged(it) }
    fun addPolyline(o: PolylineOptions): Polyline = Polyline(this, o).also { polylines += it; polylineChanged(it) }
    internal fun removeMarker(m: Marker) {
        markers.remove(m); NativeCore.markRemove(m.nativeId); release(m.heldIcon); m.heldIcon = null
    }
    internal fun removePolyline(p: Polyline) { polylines.remove(p); NativeCore.markRemove(p.nativeId) }
    internal fun newMarkId() = nextMarkId++

    // Native marks: one call per change (add / move / restyle / hide), never per frame.
    internal fun markerChanged(m: Marker) {
        if (m.removed || m.muted) return
        val icon = m.icon
        if (icon !== m.heldIcon) { acquire(icon); release(m.heldIcon); m.heldIcon = icon }
        if (!m.isVisible || m.alpha <= 0f || icon == null || icon.nativeId == 0) NativeCore.markRemove(m.nativeId)
        else NativeCore.markPin(m.nativeId, icon.nativeId, m.position.latitude, m.position.longitude, m.u, m.v, m.alpha.coerceIn(0f, 1f),
                                m.rotation, m.zIndex, ground = m.flat,
                                // the core applies map turn/tilt only to pins with a covered-by-buildings image: same image, same alpha
                                hiddenImage = if (m.flat) icon.nativeId else 0, hiddenAlpha = m.alpha.coerceIn(0f, 1f),
                                scale = m.scale, shiftY = m.shiftY)
    }
    internal fun polylineChanged(p: Polyline) {
        if (p.removed) return
        if (!p.isVisible || p.points.size < 2) NativeCore.markRemove(p.nativeId)
        else NativeCore.markLine(p.nativeId, p.packedPoints(), p.width, p.color, p.zIndex, traffic = p.traffic)
    }
    // Pin images: uploaded once per BitmapDescriptor while a marker uses it, released with the last user.
    private fun acquire(icon: BitmapDescriptor?) {
        icon ?: return
        if (icon.uses++ > 0) return
        icon.nativeId = nextImageId++
        val b = icon.bitmap
        val pixels = if (b.config == Bitmap.Config.ARGB_8888 && b.isPremultiplied) b else b.copy(Bitmap.Config.ARGB_8888, false)
        if (pixels == null || !NativeCore.markImage(icon.nativeId, pixels)) {
            NativeCore.log("coremap pin image upload failed ${b.width}x${b.height} config=${b.config}")
            icon.nativeId = 0
        }
    }
    private fun release(icon: BitmapDescriptor?) {
        icon ?: return
        if (--icon.uses > 0) return
        if (icon.nativeId != 0) NativeCore.markImageRelease(icon.nativeId)
        icon.nativeId = 0; icon.uses = 0
    }

    // ---- listeners ----
    fun setOnCameraMoveStartedListener(l: OnCameraMoveStartedListener?) { moveStarted = l }
    fun setOnCameraMoveListener(l: OnCameraMoveListener?) { moveListener = l }
    fun setOnCameraIdleListener(l: OnCameraIdleListener?) { idleListener = l }
    fun setOnMapClickListener(l: OnMapClickListener?) { clickListener = l }
    /** A place icon, station dot or name of the map itself was tapped: Apple place id (0 = known by name only), name, position. True = handled. */
    var onPlaceTap: ((Long, String, LatLng) -> Boolean)? = null
    /** A tap that hit no pin of the app, map-surface pixels: traffic icons (MapIncident), which lie over the map's own places. True = handled. */
    var onIncidentTap: ((Float, Float) -> Boolean)? = null
    /** A tap on a line's badge under a station name, before the station itself (MapLine). True = handled. */
    var onBadgeTap: ((Float, Float) -> Boolean)? = null
    /** A tap that hit no pin and no place, map-surface pixels: train and bus lines (MapLine). True = handled. */
    var onLineTap: ((Float, Float) -> Boolean)? = null
    fun setOnMapLongClickListener(l: OnMapLongClickListener?) { longClickListener = l }
    fun setOnMarkerClickListener(l: OnMarkerClickListener?) { markerClick = l }
    fun setOnPolylineClickListener(l: OnPolylineClickListener?) { polylineClick = l }
    /** POI taps need a Core label hit-test (not built yet): accepted and never called. */
    fun setOnPoiClickListener(@Suppress("UNUSED_PARAMETER") l: Any?) = Unit
    fun setOnMapLoadedCallback(l: OnMapLoadedCallback?) { loaded = l }

    // Called by CoreMapEvents.
    internal fun gestureStarted() {
        com.iosmaps.core.MapSurface.moving(true)
        val prev = pending; pending = null; prev?.onCancel()
        moveStarted?.onCameraMoveStarted(CoreMap.OnCameraMoveStartedListener.REASON_GESTURE)
    }
    internal fun frameMoved() { moveListener?.onCameraMove() }
    internal fun cameraIdle() {
        com.iosmaps.core.MapSurface.moving(false)
        val done = pending
        if (done != null && android.os.SystemClock.uptimeMillis() >= pendingUntilMs) { pending = null; done.onFinish() }
        idleListener?.onCameraIdle()
    }
    internal fun firstFrame() { loaded?.onMapLoaded(); loaded = null }
    internal fun tap(x: Float, y: Float) {
        if (com.iosmaps.core.nav.NavMapLayer.onMapTap(x, y)) return   // live trip: tap an alternate line to drive it
        if (com.iosmaps.rea.MapFloors.open) { com.iosmaps.rea.MapFloors.open = false; return }   // as on the iPhone: the tap only closes the floor list
        val hit = markerAt(x, y)
        if (hit != null && markerClick?.onMarkerClick(hit) == true) return
        polylineAt(x, y)?.let { pl -> polylineClick?.onPolylineClick(pl); return }
        if (onIncidentTap?.invoke(x, y) == true) return
        if (onBadgeTap?.invoke(x, y) == true) return
        onPlaceTap?.let { open ->
            val hitPlace = NativeCore.placeAt(x, y)?.toString(Charsets.UTF_8)?.split('\n', limit = 4)
            if (hitPlace != null && hitPlace.size == 4 &&
                open(hitPlace[0].toULong().toLong(), hitPlace[3], LatLng(hitPlace[1].toDouble(), hitPlace[2].toDouble()))) return
        }
        if (onLineTap?.invoke(x, y) == true) return
        NativeCore.unproject(x, y)?.let { clickListener?.onMapClick(LatLng(it[0], it[1])) }
    }

    /** Two quick taps: one zoom level closer, the tapped spot stays under the finger. iOS -[VKDaVinciCameraController tapZoom:levels:]
     *  0x1b7287b2c: 0.25 s, ease in and out, eye height straight down to 2^-levels around the tapped point = the centre moves the same share of
     *  the way to it, which is what flyTo does. OURS: levels = 1 (its caller was not read). */
    internal fun doubleTap(x: Float, y: Float) {
        val at = NativeCore.unproject(x, y) ?: return
        val c = NativeCore.mapCamera()
        val zoom = min(c[3] + 1.0, MAX_ZOOM)
        if (zoom <= c[3]) return
        val left = Math.pow(2.0, c[3] - zoom)
        val fx = mercX(at[1]); val fy = mercY(at[0])
        var dx = mercX(c[2]) - fx; if (dx > 0.5) dx -= 1.0 else if (dx < -0.5) dx += 1.0
        val to = latLonOf(fx + dx * left, fy + (mercY(c[1]) - fy) * left)
        NativeCore.log("coremap double tap zoom ${"%.2f".format(c[3])} to ${"%.2f".format(zoom)}")
        NativeCore.flyTo(to.latitude, to.longitude, zoom, Double.NaN, Double.NaN, 0.25)
    }

    // One-finger zoom: second tap held and dragged, down = closer, up = further away (owner 2026-12-25 "On Google doubl tap then drag").
    // Rule = MapLibre's quick zoom (MapGestureDetector, QUICK_ZOOM_MAX_ZOOM_CHANGE): 4 zoom levels per screen height, around the tapped spot.
    private var dragFrom: DoubleArray? = null   // zoom, tapped spot x y, way from it to the centre x y (Mercator)
    internal fun dragZoomStart(x: Float, y: Float) {
        val at = NativeCore.unproject(x, y); val c = NativeCore.mapCamera()
        if (at == null) { dragFrom = null; return }
        val fx = mercX(at[1]); val fy = mercY(at[0])
        var dx = mercX(c[2]) - fx; if (dx > 0.5) dx -= 1.0 else if (dx < -0.5) dx += 1.0
        dragFrom = doubleArrayOf(c[3], fx, fy, dx, mercY(c[1]) - fy, c[7])
        NativeCore.log("coremap one-finger zoom from ${"%.2f".format(c[3])}")
    }
    internal fun dragZoom(down: Float) {
        val s = dragFrom ?: return
        val zoom = (s[0] + (down / s[5]).coerceIn(-1.0, 1.0) * 4.0).coerceIn(min(s[0], 1.0), MAX_ZOOM)
        val left = Math.pow(2.0, s[0] - zoom)
        val to = latLonOf(s[1] + s[3] * left, (s[2] + s[4] * left).coerceIn(0.0, 1.0))
        NativeCore.flyTo(to.latitude, to.longitude, zoom, Double.NaN, Double.NaN, 0.0)
    }

    // Hit tests on a tap only: one NativeCore.project call with the presented frame (pins as the renderer placed them).
    private fun markerAt(x: Float, y: Float): Marker? {
        val shown = markers.filter { it.touchable && it.isVisible && it.alpha > 0f && it.icon != null }.sortedByDescending { it.zIndex }
        if (shown.isEmpty()) return null
        val ll = DoubleArray(shown.size * 2); val xy = FloatArray(shown.size * 2)
        shown.forEachIndexed { i, m -> ll[2 * i] = m.position.latitude; ll[2 * i + 1] = m.position.longitude }
        NativeCore.project(ll, xy)
        for ((i, m) in shown.withIndex()) {
            val px = xy[2 * i]; val py = xy[2 * i + 1]; val b = m.icon?.bitmap ?: continue
            if (px.isNaN()) continue
            val w = b.width * m.scale; val h = b.height * m.scale   // as drawn: a closed pin is small and sits on its place
            val left = px - m.u * w; val top = py + m.shiftY - m.v * h
            if (x >= left - slop / 2 && x <= left + w + slop / 2 && y >= top - slop / 2 && y <= top + h + slop / 2) return m
        }
        return null
    }
    private fun polylineAt(x: Float, y: Float): Polyline? {
        var best: Polyline? = null; var bestD = Float.MAX_VALUE
        for (pl in polylines) {
            if (!pl.isVisible || !pl.isClickable || pl.points.size < 2) continue
            // Tap a visible crossing even when both original endpoints project outside the screen.
            val pts = NativeCore.projectLine(pl.packedPoints(), slop + pl.width / 2)
            var i = 0
            while (i + 3 < pts.size) {
                val d = segmentDistance(x, y, pts[i], pts[i + 1], pts[i + 2], pts[i + 3])
                if (d < bestD) { bestD = d; best = pl }
                i += 2
            }
        }
        return if (bestD <= slop + (best?.width ?: 0f) / 2) best else null
    }
    private fun segmentDistance(px: Float, py: Float, ax: Float, ay: Float, bx: Float, by: Float): Float {
        if (ax.isNaN() || bx.isNaN()) return Float.MAX_VALUE
        val dx = bx - ax; val dy = by - ay; val len2 = dx * dx + dy * dy
        val t = if (len2 > 0) (((px - ax) * dx + (py - ay) * dy) / len2).coerceIn(0f, 1f) else 0f
        return hypot(px - (ax + t * dx), py - (ay + t * dy))
    }
    internal fun longPress(x: Float, y: Float) { NativeCore.unproject(x, y)?.let { longClickListener?.onMapLongClick(LatLng(it[0], it[1])) } }

    private fun visibleBounds(): LatLngBounds {
        val c = NativeCore.mapCamera(); val w = c[6].toFloat(); val h = c[7].toFloat()
        val b = LatLngBounds.builder()
        var any = false
        for (x in listOf(0f, w, w / 2)) {
            NativeCore.unproject(x, h)?.let { b.include(LatLng(it[0], it[1])); any = true }
            // On a tilted map the top can be sky: down the edge to where the ground begins.
            for (k in 0..16) { val at = NativeCore.unproject(x, h * k / 20) ?: continue; b.include(LatLng(at[0], at[1])); any = true; break }
        }
        return if (any) b.build() else LatLngBounds(LatLng(c[1], c[2]), LatLng(c[1], c[2]))
    }

    companion object {
        const val MAP_TYPE_NONE = 0; const val MAP_TYPE_NORMAL = 1; const val MAP_TYPE_SATELLITE = 2; const val MAP_TYPE_HYBRID = 4
        private const val AUTO_MS = -1   // iOS duration from the distance (start())
        private const val MAX_ZOOM = 20.99   // camera.cpp kMaxZoom
        internal fun mercX(lon: Double) = (lon + 180.0) / 360.0
        internal fun mercY(lat: Double): Double { val r = Math.toRadians(lat.coerceIn(-85.05112878, 85.05112878)); return 0.5 - ln(tan(Math.PI / 4 + r / 2)) / (2 * Math.PI) }
        internal fun latLonOf(x: Double, y: Double): LatLng {
            val wx = x - floor(x)
            return LatLng(Math.toDegrees(atan(sinh(Math.PI * (1 - 2 * y)))), wx * 360.0 - 180.0)
        }
    }
}

/**
 * CoreMapEvents — map frames and map touches for CoreMap (no drawing, no View: pins and lines are drawn natively).
 * Camera listeners: every vsync it reads NativeCore.mapCamera's frame id; a new id = the map moved (onCameraMove), the same
 * id for IDLE_FRAMES vsyncs with no finger down = idle (onCameraIdle once); the first presented frame = onMapLoaded.
 * Touches: MainActivity's map touch handler forwards each event to [onTouch] (taps / double taps / long presses, 12 dp slop). A tap counts
 * once no second one followed it within Android's double-tap time (0.3 s), so a double tap zooms and opens nothing.
 * Invocation: MainActivity creates it, start() in onResume, stop() in onPause. UI thread only. Status: compile-only; phone
 * UNVERIFIED.
 */
class CoreMapEvents(context: Context, private val map: CoreMap) : Choreographer.FrameCallback {
    private val handler = Handler(Looper.getMainLooper())
    private var lastFrame = 0L; private var stillFrames = 0; private var running = false
    private var idleSent = true; private var fingerDown = false; private var loadedSent = false

    fun start() { if (running) return; running = true; Choreographer.getInstance().postFrameCallback(this) }
    fun stop() { running = false; Choreographer.getInstance().removeFrameCallback(this); handler.removeCallbacks(longRunnable); handler.removeCallbacks(tapRunnable); tapWaits = false }

    override fun doFrame(frameTimeNanos: Long) {
        if (!running) return
        val id = NativeCore.mapCamera()[0].toLong()
        if (id != 0L && !loadedSent) { loadedSent = true; map.firstFrame() }
        if (id != lastFrame) {
            lastFrame = id; stillFrames = 0
            if (idleSent) idleSent = false
            map.frameMoved()
        } else if (!idleSent && !fingerDown && ++stillFrames >= IDLE_FRAMES) {
            idleSent = true; map.cameraIdle()
        }
        Choreographer.getInstance().postFrameCallback(this)
    }

    private var downX = 0f; private var downY = 0f; private var downAt = 0L; private var moved = false; private var longSent = false
    private val slop = 12 * context.resources.displayMetrics.density
    private val longRunnable = Runnable { if (fingerDown && !moved) { longSent = true; map.longPress(downX, downY) } }
    private var tapWaits = false; private var tapX = 0f; private var tapY = 0f; private var second = false
    private val tapRunnable = Runnable { if (tapWaits) { tapWaits = false; map.tap(tapX, tapY) } }
    private val near = android.view.ViewConfiguration.get(context).scaledDoubleTapSlop
    private var zooming = false
    /** True = this event belongs to the one-finger zoom (second tap held and dragged): the map itself must not pan with it. */
    fun oneFingerZoom(action: Int, y: Float, pointers: Int): Boolean {
        if (action == 0 || action == 5) { zooming = false; if (action == 5) second = false }   // another finger: an ordinary pinch from here on
        if (action == 2 && second && !longSent && pointers == 1 && (zooming || !moved)) {
            if (!zooming && abs(y - downY) > slop) { zooming = true; moved = true; handler.removeCallbacks(longRunnable); dragY = y; map.dragZoomStart(downX, downY) }
            if (zooming) map.dragZoom(y - dragY)
            return true
        }
        return zooming && (action == 1 || action == 3)
    }
    private var dragY = 0f
    fun onTouch(action: Int, x: Float, y: Float, pointers: Int) {
        when (action) {
            0 -> { second = tapWaits && hypot(x - tapX, y - tapY) <= near
                handler.removeCallbacks(tapRunnable)
                if (second) tapWaits = false else tapRunnable.run()   // a finger somewhere else: the tap before it was a single one
                fingerDown = true; downX = x; downY = y; downAt = android.os.SystemClock.uptimeMillis(); moved = false; longSent = false
                map.gestureStarted(); idleSent = false; handler.postDelayed(longRunnable, android.view.ViewConfiguration.getLongPressTimeout().toLong()) }
            2 -> if (pointers > 1 || hypot(x - downX, y - downY) > slop) { moved = true; handler.removeCallbacks(longRunnable) }
            5 -> { moved = true; handler.removeCallbacks(longRunnable) }
            1 -> { handler.removeCallbacks(longRunnable); fingerDown = false
                if (!moved && !longSent && android.os.SystemClock.uptimeMillis() - downAt < android.view.ViewConfiguration.getLongPressTimeout()) {
                    if (second) map.doubleTap(x, y)
                    else { tapWaits = true; tapX = x; tapY = y; handler.postDelayed(tapRunnable, android.view.ViewConfiguration.getDoubleTapTimeout().toLong()) }
                } }
            3 -> { handler.removeCallbacks(longRunnable); fingerDown = false }
        }
    }

    private companion object { const val IDLE_FRAMES = 3 }
}
