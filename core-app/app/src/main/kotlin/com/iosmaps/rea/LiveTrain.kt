package com.iosmaps.rea

import android.animation.ValueAnimator
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Typeface
import android.view.animation.AccelerateDecelerateInterpolator
import androidx.activity.ComponentActivity
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.example.applemaps.map.IosPlaceSearch
import com.example.applemaps.map.TransitShield
import com.example.applemaps.map.VehiclePosition
import com.iosmaps.rea.coremap.CameraUpdateFactory
import com.iosmaps.rea.coremap.CoreMap as GoogleMap
import com.iosmaps.rea.coremap.BitmapDescriptor
import com.iosmaps.rea.coremap.BitmapDescriptorFactory
import com.iosmaps.rea.coremap.CameraPosition
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.LatLngBounds
import com.iosmaps.rea.coremap.Marker
import com.iosmaps.rea.coremap.MarkerOptions
import kotlin.math.roundToInt
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * LiveTrain: the moving train on the map while a line sheet is open (user 2026-12-23 "live train icons").
 * Behaviour read from iOS 24B156 (GeoServices GEOTransitVehicleUpdateRequester, Maps.app TransitSchedulesViewController and
 * TransitVehiclePositionAnnotationView):
 *  - one train: the selected departure, or the next one leaving; on while the line screen shows, off when it closes;
 *  - asks again 15 s after each answer; gives up after 5 failures in a row;
 *  - marker: 28 white circle, 22 circle in the line colour, 14 line symbol; heading only when known; the same marker slides
 *    to its new spot in 0.3 s; a failed update keeps the last spot;
 *  - "x ago" under it: 11 semibold, 16 below the centre, stepping every 10 s in the first minute and then every minute.
 * Ours, not iOS: the arrow shape and the label wording (that iOS code was not read), and moving the camera once so station and
 * train are both visible (iOS frames the whole line, which we do not have); the old camera comes back when the sheet closes.
 * Only cities that publish positions have a train (2026-12-23: Washington DC and Boston yes, New York subway and London no).
 * Logs (DiagLog): "live train ...". Verification: compile and host request test only; the map look is UNVERIFIED on a phone.
 */
internal object LiveTrain {
    data class Trip(val tripId: Long, val shield: TransitShield?, val station: Pair<Double, Double>)

    /** Set by TransitLineSheet; null = no line sheet open. */
    var trip by mutableStateOf<Trip?>(null)

    private const val REFRESH_MS = 15_000L
    private const val MAX_FAILURES = 5

    /** Invocation: once per map (ReaActivity.wirePlaceSearch). Main thread; only the request runs on IO. */
    fun wire(activity: ComponentActivity, map: GoogleMap) {
        var before: CameraPosition? = null
        activity.lifecycleScope.launch {
            activity.repeatOnLifecycle(Lifecycle.State.STARTED) {
                snapshotFlow { trip }.collectLatest { t ->
                    if (t == null) {
                        before?.let { map.animateCamera(CameraUpdateFactory.newCameraPosition(it)) }
                        before = null
                    } else follow(activity, map, t) { if (before == null) before = map.cameraPosition }
                }
            }
        }
    }

    private suspend fun follow(activity: ComponentActivity, map: GoogleMap, trip: Trip, beforeMove: () -> Unit): Unit = coroutineScope {
        val marker = TrainMarker(map, trip.shield, activity.resources.displayMetrics.density)
        var failures = 0
        var label: Job? = null
        try {
            while (failures < MAX_FAILURES) {
                try {
                    val pos = withContext(Dispatchers.IO) { IosPlaceSearch.vehicle(trip.tripId) }
                    failures = 0
                    DiagLog.post("live train trip=${trip.tripId} " + if (pos == null) "no position" else "age=${pos.ageMs() / 1000}s heading=${pos.heading}")
                    if (pos != null) {
                        val first = !marker.shown
                        marker.show(pos)
                        label?.cancel()
                        label = launch { while (true) { delay(marker.untilNextLabel()); marker.refreshLabel() } }
                        if (first) frame(map, trip, pos, activity.resources.displayMetrics.density, beforeMove)
                    }
                } catch (e: CancellationException) { throw e
                } catch (e: Exception) { // no network, bad status or an unreadable reply
                    failures++
                    DiagLog.post("live train failed $failures/$MAX_FAILURES ${e.javaClass.simpleName} ${e.message}")
                }
                delay(REFRESH_MS)
            }
            awaitCancellation() // like iOS: the last marker stays, its "x ago" keeps growing, until the sheet closes
        } finally { marker.remove() }
    }

    private fun frame(map: GoogleMap, trip: Trip, pos: VehiclePosition, density: Float, beforeMove: () -> Unit) {
        val train = LatLng(pos.lat, pos.lon)
        if (map.inSight(listOf(train))[0]) return   // on the screen itself: the box around a turned map is much bigger than what is seen
        val bounds = LatLngBounds.builder().include(train).include(LatLng(trip.station.first, trip.station.second)).build()
        beforeMove()
        try { map.animateCamera(CameraUpdateFactory.newLatLngBounds(bounds, (48 * density).roundToInt()), LiveTune.placeFlyMs, null) }
        catch (e: IllegalStateException) { DiagLog.post("live train frame skipped ${e.message}") } // map area too small for the margin
    }
}

/** liveTrainMarker: badge + "x ago" label in one upright marker, heading arrow in a second flat one that turns with the map. */
private class TrainMarker(private val map: GoogleMap, private val shield: TransitShield?, private val dp: Float) {
    private var badge: Marker? = null
    private var arrow: Marker? = null
    private var move: ValueAnimator? = null
    private var timeMs: Long? = null
    private var text: String? = null
    val shown get() = badge != null

    private val lineColor = shield?.color?.toInt() ?: 0xFF8E8E93.toInt()

    fun show(pos: VehiclePosition) {
        val to = LatLng(pos.lat, pos.lon)
        timeMs = pos.timeMs
        val b = badge
        if (b == null) {
            text = ago()
            badge = map.addMarker(MarkerOptions().position(to).anchor(0.5f, CENTER_Y / HEIGHT).icon(badgeIcon(text)).zIndex(5f))
        } else { refreshLabel(); slide(b, to) }
        val heading = pos.heading
        if (heading == null) { arrow?.remove(); arrow = null }
        else {
            val a = arrow ?: map.addMarker(MarkerOptions().position(badge?.position ?: to).anchor(0.5f, 0.5f).flat(true).icon(arrowIcon()).zIndex(4f))
            a?.rotation = heading
            arrow = a
        }
    }

    private fun slide(b: Marker, to: LatLng) {
        move?.cancel()
        val from = b.position
        if (from == to) return
        move = ValueAnimator.ofFloat(0f, 1f).apply {
            duration = 300L
            interpolator = AccelerateDecelerateInterpolator()
            addUpdateListener {
                val k = it.animatedValue as Float
                val p = LatLng(from.latitude + (to.latitude - from.latitude) * k, from.longitude + (to.longitude - from.longitude) * k)
                b.position = p; arrow?.position = p
            }
            start()
        }
    }

    fun refreshLabel() {
        val now = ago()
        if (now == text) return
        text = now
        badge?.setIcon(badgeIcon(now))
    }

    private fun ageSec(): Long? = timeMs?.let { ((System.currentTimeMillis() - it) / 1000).coerceAtLeast(0) }

    /** Next label step: 10 s steps in the first minute, then whole minutes. */
    fun untilNextLabel(): Long {
        val age = timeMs?.let { (System.currentTimeMillis() - it).coerceAtLeast(0) } ?: return 60_000
        val step = if (age < 60_000) 10_000 else 60_000
        return step - age % step + 20
    }

    private fun ago(): String? = ageSec()?.let { s ->
        when { s < 60 -> "${s / 10 * 10} sec ago"; s < 3600 -> "${s / 60} min ago"; else -> "${s / 3600} hr ago" }
    }

    fun remove() { move?.cancel(); badge?.remove(); arrow?.remove(); badge = null; arrow = null }

    private fun badgeIcon(label: String?): BitmapDescriptor {
        val bmp = Bitmap.createBitmap((WIDTH * dp).roundToInt(), (HEIGHT * dp).roundToInt(), Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp); val x = bmp.width / 2f; val y = CENTER_Y * dp
        val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.color = android.graphics.Color.WHITE
        paint.setShadowLayer(2f * dp, 0f, 0.5f * dp, 0x55000000)
        c.drawCircle(x, y, 14f * dp, paint)
        paint.clearShadowLayer()
        paint.color = lineColor
        c.drawCircle(x, y, 11f * dp, paint)
        paint.textAlign = Paint.Align.CENTER
        shield?.text?.takeIf { it.isNotBlank() }?.let { t ->
            paint.color = android.graphics.Color.WHITE
            paint.typeface = Typeface.create(Typeface.DEFAULT, Typeface.BOLD)
            paint.textSize = 14f * dp
            val wide = paint.measureText(t)
            if (wide > 16f * dp) paint.textSize = 14f * dp * 16f * dp / wide
            c.drawText(t, x, y - (paint.ascent() + paint.descent()) / 2, paint)
        }
        if (label != null) {
            paint.typeface = Typeface.create(Typeface.DEFAULT, 600, false)
            paint.textSize = 11f * dp
            paint.color = if (MapsAppearance.night) android.graphics.Color.WHITE else android.graphics.Color.BLACK
            c.drawText(label, x, y + 16f * dp - paint.ascent(), paint)
        }
        return BitmapDescriptorFactory.fromBitmap(bmp)
    }

    private fun arrowIcon(): BitmapDescriptor {
        val size = (44f * dp).roundToInt()
        val bmp = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val m = size / 2f
        val path = Path().apply { moveTo(m, m - 21f * dp); lineTo(m - 6f * dp, m - 13f * dp); lineTo(m + 6f * dp, m - 13f * dp); close() }
        Canvas(bmp).drawPath(path, Paint(Paint.ANTI_ALIAS_FLAG).apply { color = lineColor })
        return BitmapDescriptorFactory.fromBitmap(bmp)
    }

    private companion object { const val WIDTH = 96f; const val HEIGHT = 48f; const val CENTER_Y = 17f }
}
