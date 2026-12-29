package com.iosmaps.rea

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.content.pm.PackageManager
import android.hardware.GeomagneticField
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.location.LocationRequest
import android.view.Surface
import com.iosmaps.core.NativeCore
import kotlin.math.abs
import kotlin.math.atan2

/**
 * Feeds the blue location dot of the browse map (owner item 7): a location every second and the phone's compass, only while the app is on
 * screen. The dot itself (ring, wedge, pulse, glide) is native: core-app/navcam/src/puck.rs.
 * [start] in onStart / once the permission is there, [stop] in onStop, [hidden] while turn-by-turn draws its own car.
 * No new location for [LOST_MS] while one is asked for every second = lost: the dot turns grey as on iOS, which does that when the phone
 * reports that it has no location. Android sends no such report, so the time is OURS.
 * [onFix]: every location also goes to the rest of the app (place distances, directions). Main thread only; the first few locations and
 * every on/off are in the uploaded log, never coordinates.
 */
internal class UserDot(private val activity: Activity, private val onFix: (Location) -> Unit) {
    private val locations = activity.getSystemService(LocationManager::class.java)
    private val sensors = activity.getSystemService(SensorManager::class.java)
    private var running = false
    private var last: Location? = null
    private var fixes = 0
    private var lost = false
    private val main = android.os.Handler(activity.mainLooper)
    private val nothingNew = Runnable {
        if (running && last != null) { lost = true; DiagLog.post("user dot lost: no location for ${LOST_MS / 1000} s, fixes=$fixes"); if (!hidden) NativeCore.userLocationLost() }
    }
    private var sentHeading = Float.NaN
    private var sentAccuracy = Float.NaN
    private var headings = 0

    var hidden = false
        set(value) {
            if (field == value) return
            field = value
            if (value) NativeCore.hideUser() else last?.let(::show)
        }

    private val gps = object : LocationListener {
        override fun onLocationChanged(location: Location) {
            main.removeCallbacks(nothingNew)
            main.postDelayed(nothingNew, LOST_MS)
            if (lost) { lost = false; DiagLog.post("user dot location is back") }
            fix(location, "live")
        }
        override fun onProviderDisabled(provider: String) { DiagLog.post("user dot: $provider switched off"); last = null; NativeCore.hideUser() }
        override fun onProviderEnabled(provider: String) = Unit
    }

    @SuppressLint("MissingPermission")
    fun start() {
        if (running) return
        val fine = granted(Manifest.permission.ACCESS_FINE_LOCATION)
        if (!fine && !granted(Manifest.permission.ACCESS_COARSE_LOCATION)) return
        val provider = listOf(LocationManager.FUSED_PROVIDER, if (fine) LocationManager.GPS_PROVIDER else LocationManager.NETWORK_PROVIDER)
            .firstOrNull(locations::hasProvider) ?: run { DiagLog.post("user dot: no location provider"); return }
        try {
            locations.requestLocationUpdates(provider, LocationRequest.Builder(1000L).setQuality(LocationRequest.QUALITY_HIGH_ACCURACY).build(),
                activity.mainExecutor, gps)
            running = true
            fixes = 0; headings = 0
            main.postDelayed(nothingNew, LOST_MS)
            locations.getProviders(true).mapNotNull(locations::getLastKnownLocation).maxByOrNull { it.elapsedRealtimeNanos }?.let { fix(it, "last known") }
        } catch (e: SecurityException) { DiagLog.post("user dot: location refused ${e.message}"); return }
        val compass = sensors.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR)
        val on = compass != null && sensors.registerListener(turned, compass, SensorManager.SENSOR_DELAY_UI)
        DiagLog.post("user dot on provider=$provider fine=$fine compass=$on")
    }

    fun stop() {
        if (!running) return
        running = false
        locations.removeUpdates(gps)
        main.removeCallbacks(nothingNew)
        sensors.unregisterListener(turned)
        sentHeading = Float.NaN
        DiagLog.post("user dot off fixes=$fixes headings=$headings")
    }

    private fun fix(l: Location, source: String) {
        if (last.let { it != null && it.elapsedRealtimeNanos > l.elapsedRealtimeNanos }) return
        last = l
        if (++fixes <= 3) DiagLog.post("user dot fix source=$source provider=${l.provider} acc=${l.accuracy}")
        if (!hidden) show(l)
        onFix(l)
    }

    private fun show(l: Location) {
        NativeCore.userLocation(l.latitude, l.longitude, if (l.hasAccuracy()) l.accuracy else 0f)
        if (lost) NativeCore.userLocationLost()
    }

    private val turned = object : SensorEventListener {
        private val r = FloatArray(9)
        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
        override fun onSensorChanged(e: SensorEvent) {
            val here = last
            if (hidden || here == null) return   // no dot, no wedge
            SensorManager.getRotationMatrixFromVector(r, e.values)
            // The way the phone points on the ground: the top of the screen plus the back of the phone, so it is right lying flat and held up.
            val (ux, uy) = when (activity.display?.rotation) {
                Surface.ROTATION_90 -> -1f to 0f
                Surface.ROTATION_180 -> 0f to -1f
                Surface.ROTATION_270 -> 1f to 0f
                else -> 0f to 1f
            }
            val east = r[0] * ux + r[1] * uy - r[2]
            val north = r[3] * ux + r[4] * uy - r[5]
            val magnetic = GeomagneticField(here.latitude.toFloat(), here.longitude.toFloat(), here.altitude.toFloat(), here.time).declination
            val heading = Math.toDegrees(atan2(east, north).toDouble()).toFloat() + magnetic
            // Fifth value = the sensor's own estimate in radians (-1 = none given); without it the calibration level stands in (OURS).
            val own = e.values.getOrElse(4) { -1f }
            val accuracy = if (own >= 0) Math.toDegrees(own.toDouble()).toFloat() else when (e.accuracy) {
                SensorManager.SENSOR_STATUS_ACCURACY_HIGH -> 10f
                SensorManager.SENSOR_STATUS_ACCURACY_MEDIUM -> 25f
                SensorManager.SENSOR_STATUS_ACCURACY_LOW -> 45f
                else -> -1f
            }
            val turn = abs((heading - sentHeading + 540f).mod(360f) - 180f)
            if (turn < 2f && abs(accuracy - sentAccuracy) < 3f) return   // NaN (nothing sent yet) passes on
            sentHeading = heading; sentAccuracy = accuracy
            if (++headings == 1) DiagLog.post("user dot compass first accuracy=$accuracy own=$own status=${e.accuracy}")
            NativeCore.userHeading(heading, accuracy)
        }
    }

    private companion object { const val LOST_MS = 20_000L }

    private fun granted(permission: String) = activity.checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED
}
