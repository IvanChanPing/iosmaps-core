package com.iosmaps.core.nav

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.location.LocationRequest
import android.os.IBinder
import android.text.format.DateFormat
import com.iosmaps.core.MainActivity
import com.iosmaps.core.NativeCore
import java.util.Date
import java.util.Locale
import kotlin.math.max
import kotlin.math.roundToLong

/**
 * NavService — foreground service ("location" type) that keeps a live trip running while the app is in the background or
 * the screen is off: it owns the GPS listener and the ongoing navigation notification. Port of the test app's
 * NavService.java (iosmaps-nav-screens); the trip logic it feeds is C++ (nav_session.cpp via [NavTrip]).
 *
 * navNotification — the silent ongoing notification while a trip runs (channel "Navigation"): title = next turn
 *   ("0.3 mi · Turn right onto Market St"), text = "Arrive 5:42 PM · 12 min · 3.1 mi" (or Locating / Getting directions… /
 *   Rerouting… / Directions Not Available / Arrived); tapping it reopens MainActivity. At most one update a second.
 * GPS: fused provider (GPS + Wi-Fi + cell, high accuracy, 1 s, 0 m) when precise location is granted — GPS alone gave no
 *   fix at all in 5-43 s on the phone (test app imelog 2026-12-06); else network. A cached fix < 30 s old starts the route
 *   request at once. Approximate-only permission -> NavTrip.setPrecise(false) (iOS "Precise Location: Off").
 * Tunnels: [TunnelBeacons] adds positions where there is no GPS.
 * Started by NavTrip.start / retry, stopped when the C++ state says the trip ended. Logging: core log "iosnav service ...".
 * Status: compile-only on CI; phone UNVERIFIED.
 */
class NavService : Service() {
    companion object {
        const val CHANNEL = "navigation"
        const val NOTIFICATION_ID = 4711
        @Volatile var running = false; private set
        private var instance: NavService? = null   // main thread only

        fun start(ctx: Context) { ctx.startForegroundService(Intent(ctx, NavService::class.java)) }
        fun stop(ctx: Context) { ctx.stopService(Intent(ctx, NavService::class.java)) }
        /** New C++ state (NavTrip, main thread): refresh the notification. */
        fun update(s: NavTrip.State) { instance?.show(s) }
    }

    private var lm: LocationManager? = null
    private var lastText = ""
    private var lastPost = 0L
    private var callbacks = 0L
    private val beacons by lazy { TunnelBeacons(this, NavTrip::onLocation) }
    private val gps = object : LocationListener {   // all four overridden: below Android 11 they are abstract (B01)
        override fun onLocationChanged(l: Location) { onGps(l, "callback") }
        override fun onProviderEnabled(p: String) { NativeCore.log("iosnav service provider $p on") }
        override fun onProviderDisabled(p: String) { NativeCore.log("iosnav service provider $p off"); NavTrip.serviceFailed("Location Services Is Off") }
        @Deprecated("Deprecated in Java") override fun onStatusChanged(p: String?, status: Int, extras: android.os.Bundle?) {}
    }

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        if (nm.getNotificationChannel(CHANNEL) == null) {
            nm.createNotificationChannel(NotificationChannel(CHANNEL, "Navigation", NotificationManager.IMPORTANCE_LOW).apply {
                description = "Next turn while directions are running"; setShowBadge(false)
            })
        }
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        try {
            startForeground(NOTIFICATION_ID, build("Directions", "Locating"), ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION)
        } catch (e: RuntimeException) {   // e.g. location permission missing -> Android refuses a location foreground service
            NativeCore.log("iosnav service startForeground failed ${e.javaClass.simpleName}: ${e.message}")
            NavTrip.serviceFailed("Navigation could not start in the background (${e.javaClass.simpleName}).")
            stopSelf()
            return START_NOT_STICKY
        }
        if (!NavTrip.wantsService) {   // no trip any more: MainActivity offers Resume Route. (Until 2026-12-25 this looked at the last trip's state: GO after an ended trip could stop its own GPS.)
            NativeCore.log("iosnav service started without a trip -> stop")
            stopSelf()
            return START_NOT_STICKY
        }
        if (!running) { running = true; instance = this; startGps(); beacons.start() }
        NativeCore.log("iosnav service started startId=$startId")
        return START_NOT_STICKY
    }

    private fun startGps() {
        val fine = checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
        val coarse = checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED
        NativeCore.log("iosnav service permissions fine=$fine coarse=$coarse")
        NavTrip.setPrecise(fine)
        if (!fine && !coarse) { NavTrip.serviceFailed("Location permission is off"); return }
        val m = getSystemService(LocationManager::class.java); lm = m
        val fused = fine && m.hasProvider(LocationManager.FUSED_PROVIDER)
        val provider = if (fused) LocationManager.FUSED_PROVIDER else if (fine) LocationManager.GPS_PROVIDER else LocationManager.NETWORK_PROVIDER
        try {
            if (!m.isProviderEnabled(provider)) {
                NativeCore.log("iosnav service provider $provider is OFF (Location Services off?)")
                NavTrip.serviceFailed("Location Services Is Off")
            }
            m.requestLocationUpdates(provider, LocationRequest.Builder(1000L).setQuality(LocationRequest.QUALITY_HIGH_ACCURACY)
                .setMinUpdateDistanceMeters(0f).build(), mainExecutor, gps)
            var last = m.getLastKnownLocation(provider)
            if (fused) {   // the fused cache can lag a fresher GPS-only fix: take the newer of the two
                val g = m.getLastKnownLocation(LocationManager.GPS_PROVIDER)
                if (g != null && (last == null || g.elapsedRealtimeNanos > last.elapsedRealtimeNanos)) last = g
            }
            val wallAgeMs = if (last != null) System.currentTimeMillis() - last.time else -1
            NativeCore.log("iosnav service gps on provider=$provider cache=${last != null} wallAgeMs=$wallAgeMs")
            if (last != null && wallAgeMs < 30_000) onGps(last, "cache")
        } catch (e: SecurityException) {
            NativeCore.log("iosnav service gps refused ${e.message}")
            NavTrip.serviceFailed("Location permission is off")
        }
    }

    private fun onGps(l: Location, source: String) {
        if (source == "callback" && ++callbacks <= 4) NativeCore.log("iosnav service fix source=$source n=$callbacks")
        if (beacons.real(l)) NavTrip.onLocation(l)
    }

    private fun show(s: NavTrip.State) {
        if (s.ended) { stopSelf(); return }
        TunnelBeacons.wanted = s.transport == 0 && s.status != null
        val t = notificationText(this, s, NavTrip.routes.value)
        val key = t.first + "\n" + t.second
        val now = System.currentTimeMillis()
        if (key == lastText || now - lastPost < 1000) return   // at most one update a second
        lastText = key; lastPost = now
        getSystemService(NotificationManager::class.java).notify(NOTIFICATION_ID, build(t.first, t.second))
    }

    private fun build(title: String, text: String): Notification {
        val open = Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP)
        val pi = PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_menu_directions)
            .setContentTitle(title).setContentText(text)
            .setOngoing(true).setOnlyAlertOnce(true).setShowWhen(false)
            .setCategory(Notification.CATEGORY_NAVIGATION)
            .setVisibility(Notification.VISIBILITY_PUBLIC)   // lock screen shows the next turn
            .setContentIntent(pi)
            .setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE)
            .build()
    }

    override fun onDestroy() {
        running = false
        if (instance === this) instance = null
        lm?.removeUpdates(gps)
        beacons.stop(); TunnelBeacons.wanted = false
        NativeCore.log("iosnav service destroyed callbacks=$callbacks")
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null
}

/** {title, text} of the navigation notification (test app IosNavView.notificationText). */
internal fun notificationText(ctx: Context, s: NavTrip.State, routes: org.json.JSONObject?): Pair<String, String> {
    val dest = "To " + s.destName
    when (s.phase) {
        "LOCATING" -> return dest to "Locating"
        "LOADING" -> return dest to "Getting directions…"
        "FAILED" -> return dest to "Directions Not Available"
        "ARRIVED" -> return s.destName to "Arrived"
        "AT_STOP" -> return s.goal.name to "Arrived"
        "REROUTING" -> return dest to "Rerouting…"
    }
    val st = s.status
    val steps = routes?.optJSONArray("routes")?.optJSONObject(0)?.optJSONArray("steps")
    if (st == null || steps == null || steps.length() == 0) return dest to ""
    if (s.lastFixMs == 0L || System.currentTimeMillis() - s.lastFixMs >= 10_000) return dest to "Locating"   // GPS quiet (B32)
    val step = steps.optJSONObject(st.optInt("step").coerceIn(0, steps.length() - 1))
    val names = step?.optJSONArray("names")
    val sign = step?.optString("sign", "") ?: ""
    val what = if (sign.isNotEmpty()) sign else if (names != null && names.length() > 0) names.optString(0) else step?.optString("list", "") ?: ""
    val km = NavTrip.isMetric(ctx)
    val m = st.optDouble("toManeuver", 0.0)
    val d = if (km) { if (m < 1000) "${(m / 10).roundToLong() * 10} m" else String.format(Locale.US, "%.1f km", m / 1000) }
            else { if (m * 3.28084 < 1000) "${(m * 3.28084 / 50).roundToLong() * 50} ft" else String.format(Locale.US, "%.1f mi", m / 1609.344) }
    val sec = st.optDouble("remainingSec", 0.0)
    val time = DateFormat.getTimeFormat(ctx).format(Date(System.currentTimeMillis() + sec.roundToLong() * 1000L))
    val rem = st.optDouble("remaining", 0.0)
    val left = if (km) String.format(Locale.US, "%.1f km", rem / 1000) else String.format(Locale.US, "%.1f mi", rem / 1609.344)
    return "$d · $what" to "Arrive $time · ${max(1L, (sec / 60).roundToLong())} min · $left"
}
