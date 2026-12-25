package com.iosmaps.core.nav

import android.content.Context
import android.location.Location
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import com.iosmaps.core.NativeCore
import com.iosmaps.rea.DiagLog
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.json.JSONObject
import java.util.Locale
import kotlin.concurrent.thread

/**
 * NavTrip — the Kotlin side of a live trip (owner 2026-12-19: nav logic in C++, only Android parts in Kotlin).
 *
 * The trip itself (route request / reroute / 120 s refresh / retries / alternates / arrival / which turn line to speak and
 * its text) runs in C++ (cpp/nav_session.cpp, port of the test app's NavSession + NavPrompter). This object:
 *  - starts/ends it and forwards GPS fixes (from [NavService]) and settings (SharedPreferences "ios-nav-settings", the
 *    test app's iOS keys) to C++,
 *  - reads the C++ state on its own "nav-state" thread (NativeCore.navAwaitState blocks until it changes, max 1 s) and
 *    publishes it as [state] / [routes] for the Compose nav screens,
 *  - speaks the prompts C++ picked with [NavVoice] (main thread) and reports a prompt that could not play back to C++
 *    (navSpokenResult) so it is tried again while its window lasts,
 *  - keeps the "Resume Route to …" save (prefs "nav-trip", same keys as the test app) and runs [NavService].
 * Logging: DiagLog "iosnav trip ..." here; the session itself logs "nav session/engine/prompt ..." into the core log.
 * Verification: the C++ part by tools/nav_session_check (host, 157 checks). This Kotlin part: compile-only on CI; phone
 * UNVERIFIED.
 */
object NavTrip {
    const val SETTINGS = "ios-nav-settings"
    const val KEY_AVOID_TOLLS = "MapsDefaultAvoidTollsKey"
    const val KEY_AVOID_HIGHWAYS = "MapsDefaultAvoidHighwaysKey"
    const val KEY_DISTANCE_UNITS = "DistanceUnits"                    // FromLocale | Metric | Imperial
    const val KEY_VOICE_LEVEL = "NavigationVoiceGuidanceLevelDriving" // 0 all, 1 alerts only, 2 none
    const val KEY_VOICE_VOLUME = "SpokenGuidanceVolumeUserChoice"            // Rust volume level (default 1 = Normal)
    const val KEY_SPOKEN_VOICE = "NavSpokenVoice"                     // NavVoice.CHOICES
    const val KEY_TRAFFIC_ALERTS = "NavTrafficAlerts"                // Apple's traffic alerts during a drive (default on)
    const val KEY_NAV_COLORS = "NavColors"                           // Apple's navigation colours on the map during a trip (default on)
    const val KEY_TRAFFIC = "NavShowTraffic"                         // live traffic on the map during a trip (default on, as iOS: NavigationDisplay setTransportType)
    const val KEY_WAKE_DEVICE = "SpokenDirectionsWakeDevice"
    private const val SAVE = "nav-trip"
    private const val STALE_FIX_MS = 10_000L

    class Stop(val name: String, val lat: Double, val lng: Double)

    /** One C++ state snapshot (nav_session.cpp snapshot()). [json] keeps every field for the screens. */
    class State(val version: Long, val json: JSONObject) {
        val active get() = json.optBoolean("active")
        val ended get() = json.optBoolean("ended")
        val trip get() = json.optLong("trip")
        val phase: String get() = json.optString("phase", "")   // LOCATING LOADING FAILED GUIDING REROUTING AT_STOP ARRIVED
        val failReason: String get() = json.optString("failReason", "")
        val destName: String get() = json.optString("destName", "")
        val stepsOnly get() = json.optBoolean("stepsOnly")
        /** 0 car, 1 on foot, 2 bike. */
        val transport get() = json.optInt("transport")
        val routeVersion get() = json.optInt("routeVersion")
        val lastFixMs get() = json.optLong("lastFixMs")
        val status: JSONObject? get() = json.optJSONObject("status")
        /** Stops still ahead, in order; at one of them ([atStop]) it is the first. */
        val stops: List<Stop> = json.optJSONArray("stops").let { a -> List(a?.length() ?: 0) { i -> a!!.getJSONObject(i).let { Stop(it.optString("name"), it.optDouble("lat"), it.optDouble("lng")) } } }
        val atStop get() = phase == "AT_STOP"
        /** How often Apple had no route for a changed list of stops. */
        val stopFailures get() = json.optInt("stopFailures")
        /** Where the stretch being driven ends: the next stop, else the destination. */
        val goal: Stop get() = stops.firstOrNull() ?: Stop(destName, json.optDouble("destLat"), json.optDouble("destLng"))
        /** The traffic alert to show now (nav_session.cpp snapshot), or null. */
        val alert: JSONObject? get() = json.optJSONObject("alert")
    }

    private val main = Handler(Looper.getMainLooper())
    private val stateFlow = MutableStateFlow<State?>(null)
    private val routesFlow = MutableStateFlow<JSONObject?>(null)
    val state: StateFlow<State?> = stateFlow.asStateFlow()
    /** {routeVersion, routes:[current, alternates...] (compact Apple route JSON), voiceLines:[...]} of the trip. */
    val routes: StateFlow<JSONObject?> = routesFlow.asStateFlow()
    private val modelFlow = MutableStateFlow<NavModel?>(null)
    /** The same routes parsed once per route version (NavModel), for the nav screen and the map layer. */
    val model: StateFlow<NavModel?> = modelFlow.asStateFlow()

    private lateinit var app: Context
    private var observer = false
    private var voice: NavVoice? = null
    // main thread only
    private var trip = 0L; private var lastSeq = 0L; private var lastEpoch = 0L; private var lastRouteVersion = 0
    private var serviceAsked = false
    /** A trip was started and has not ended: NavService may run. Main thread. Not taken from [state]: right after GO that is still the trip before. */
    val wantsService get() = serviceAsked
    private var starts = 0L   // trips started here = the number of the newest one (nav_session.cpp counts the same way)
    private var preferRoute = 0   // Directions row whose GO was tapped: on the first route, drive that alternative if Apple sent it

    fun init(ctx: Context) {
        if (::app.isInitialized) return
        app = ctx.applicationContext
    }

    /** Starts a trip to [lat]/[lng] (replacing any running one). [stepsOnly] = iOS "Steps" trip: nothing is spoken.
     *  [transport] 0 car, 1 on foot, 2 bike. */
    fun start(ctx: Context, lat: Double, lng: Double, name: String, stepsOnly: Boolean = false, preferRoute: Int = 0, transport: Int = 0,
              avoidTolls: Boolean? = null, avoidHighways: Boolean? = null) {
        init(ctx); observe()
        this.preferRoute = preferRoute
        // GO's captured options own this trip. Resume/retry keep the persisted choices.
        app.getSharedPreferences(SETTINGS, Context.MODE_PRIVATE).edit().apply {
            avoidTolls?.let { putBoolean(KEY_AVOID_TOLLS, it) }
            avoidHighways?.let { putBoolean(KEY_AVOID_HIGHWAYS, it) }
        }.apply()
        pushSettings()
        app.getSharedPreferences(SAVE, Context.MODE_PRIVATE).edit()
            .putLong("lat", lat.toRawBits()).putLong("lng", lng.toRawBits()).putString("name", name).putInt("transport", transport).putBoolean("stepsOnly", stepsOnly).apply()
        ++starts
        NativeCore.navStart(lat, lng, name, stepsOnly, transport)
        DiagLog.post("iosnav trip start dest=$name steps=$stepsOnly transport=$transport")
        serviceAsked = true
        NavService.start(app)
    }

    fun end(why: String) {
        if (!::app.isInitialized) return
        NativeCore.navEnd(why)
        clearSavedTrip(app)
        DiagLog.post("iosnav trip end why=$why")
    }

    /** "Try Again" after Directions Not Available: GPS/service again if it stopped, then a new route request. */
    fun retry() {
        if (!::app.isInitialized) return
        if (!NavService.running) { serviceAsked = true; NavService.start(app) }
        pushSettings()
        NativeCore.navRetry()
    }

    fun selectAlternate(index: Int) = NativeCore.navSelectAlternate(index)
    fun addStop(lat: Double, lng: Double, name: String) { DiagLog.post("iosnav trip add stop"); NativeCore.navAddStop(lat, lng, name) }
    fun removeStop(index: Int) { DiagLog.post("iosnav trip remove stop $index"); NativeCore.navRemoveStop(index) }
    fun nextStop() { DiagLog.post("iosnav trip next stop"); NativeCore.navNextStop() }

    /** Settings changed in the nav settings sheet (or at start): avoid tolls/highways, units, voice level. */
    fun pushSettings() {
        if (!::app.isInitialized) return
        val p = app.getSharedPreferences(SETTINGS, Context.MODE_PRIVATE)
        NativeCore.navSettings(p.getBoolean(KEY_AVOID_TOLLS, false), p.getBoolean(KEY_AVOID_HIGHWAYS, false), isMetric(app),
            p.getInt(KEY_VOICE_LEVEL, 0).coerceIn(0, 2), p.getBoolean(KEY_TRAFFIC_ALERTS, true))
    }

    /** The traffic alert's card was answered: "Yes" (drive the faster route) or "No" / X. */
    fun answerAlert(accept: Boolean) = NativeCore.navAnswerAlert(accept)

    data class SavedTrip(val lat: Double, val lng: Double, val name: String, val transport: Int, val stepsOnly: Boolean)
    /** Resume Route dialog reads the existing prefs save; Rust rejects corrupt/missing coordinates.
     * The saved mode and steps-only choice survive a process restart. No automatic navigation start. */
    fun savedTrip(ctx: Context): SavedTrip? {
        val p = ctx.getSharedPreferences(SAVE, Context.MODE_PRIVATE)
        if (!p.contains("name") || !p.contains("lat") || !p.contains("lng")) return null
        val at = com.iosmaps.core.SmallIssues.destination(Double.fromBits(p.getLong("lat", 0)), Double.fromBits(p.getLong("lng", 0)),
            false, null, false, Double.NaN, Double.NaN) ?: return null
        val transport = p.getInt("transport", 0).takeIf { it in 0..2 } ?: return null
        return SavedTrip(at.first, at.second, p.getString("name", "") ?: "", transport, p.getBoolean("stepsOnly", false))
    }
    fun clearSavedTrip(ctx: Context) { ctx.getSharedPreferences(SAVE, Context.MODE_PRIVATE).edit().clear().apply() }

    /** A GPS fix from NavService. Time = when the fix was taken (elapsed-realtime age), stale (> 10 s) dropped (test app B03). */
    fun onLocation(l: Location) {
        val ageMs = (SystemClock.elapsedRealtimeNanos() - l.elapsedRealtimeNanos) / 1_000_000L
        if (ageMs > STALE_FIX_MS) { DiagLog.post("iosnav trip stale fix ignored ageMs=$ageMs"); return }
        NativeCore.navFix(l.latitude, l.longitude,
            if (l.hasAccuracy()) l.accuracy.toDouble() else -1.0,
            if (l.hasBearing()) l.bearing.toDouble() else -1.0,
            if (l.hasBearingAccuracy()) l.bearingAccuracyDegrees.toDouble() else -1.0,
            if (l.hasSpeed()) l.speed.toDouble() else -1.0,
            System.currentTimeMillis() - ageMs.coerceAtLeast(0))
    }
    fun setPrecise(precise: Boolean) = NativeCore.navPrecise(precise)
    fun serviceFailed(reason: String) = NativeCore.navServiceFailed(reason)

    fun isMetric(ctx: Context): Boolean {
        val u = ctx.getSharedPreferences(SETTINGS, Context.MODE_PRIVATE).getString(KEY_DISTANCE_UNITS, "FromLocale")
        return u == "Metric" || (u == "FromLocale" && Locale.getDefault().country !in setOf("US", "LR", "MM", "GB"))
    }

    @Synchronized private fun observe() {
        if (observer) return
        observer = true
        thread(name = "nav-state", isDaemon = true) {
            var version = -1L
            while (true) {
                val o = JSONObject(NativeCore.navAwaitState(version))
                val v = o.getLong("version")
                if (v == version) continue
                version = v
                val s = State(v, o.getJSONObject("state"))
                main.post { onState(s) }
            }
        }
    }

    // Main thread: publish, speak new prompts, keep the service / notification in step.
    private fun onState(s: State) {
        if (s.trip == 0L) return   // the C++ state before any trip ({"active":false}); must not stop a service just started
        if (s.trip < starts) { if (s.ended) voice?.stop(); return }   // the end of a trip that GO has replaced already: it must not stop the new one's GPS
        if (s.trip != trip) { trip = s.trip; lastSeq = 0; lastEpoch = 0; lastRouteVersion = 0; routesFlow.value = null; modelFlow.value = null }
        if (s.routeVersion != lastRouteVersion) {
            lastRouteVersion = s.routeVersion
            val r = JSONObject(NativeCore.navRoutes())
            routesFlow.value = r
            modelFlow.value = NavModel.parse(s.routeVersion, r)
            if (s.routeVersion == 1 && preferRoute > 0) {
                val n = r.optJSONArray("routes")?.length() ?: 0
                DiagLog.post("iosnav trip prefer route $preferRoute of $n")
                if (preferRoute < n) NativeCore.navSelectAlternate(preferRoute - 1)
                preferRoute = 0
            }
            if (!s.stepsOnly && s.active) {
                val lines = r.optJSONArray("voiceLines")
                val list = if (lines == null) emptyList() else List(lines.length()) { lines.optString(it) }
                voice().prefetch(spokenVoice(), list)
            }
        }
        stateFlow.value = s
        if (s.ended) {
            voice?.stop()
            if (serviceAsked) { serviceAsked = false; NavService.stop(app) }
            return
        }
        val epoch = s.json.optLong("voiceEpoch")
        if (epoch != lastEpoch) { lastEpoch = epoch; voice?.clearPending() }
        val prompts = s.json.optJSONArray("prompts")
        if (prompts != null) for (i in 0 until prompts.length()) {
            val p = prompts.getJSONObject(i)
            val seq = p.getLong("seq")
            if (seq <= lastSeq) continue
            lastSeq = seq
            speak(seq, p.getString("text"))
        }
        NavService.update(s)
    }

    private fun speak(seq: Long, text: String) {
        val p = app.getSharedPreferences(SETTINGS, Context.MODE_PRIVATE)
        val vol = com.iosmaps.core.SmallIssues.volume(p.getInt(KEY_VOICE_VOLUME, 1))
        wake(p.getBoolean(KEY_WAKE_DEVICE, true))
        voice().speak(spokenVoice(), text, vol, null) { ok -> if (!ok) NativeCore.navSpokenResult(seq, false) }
    }

    private fun voice(): NavVoice = voice ?: NavVoice(app, NavVoice.NAV_SPEECH).also { voice = it }

    private fun spokenVoice(): String {
        val v = app.getSharedPreferences(SETTINGS, Context.MODE_PRIVATE).getString(KEY_SPOKEN_VOICE, NavVoice.CHOICES[0])
        return if (v != null && v in NavVoice.CHOICES) v else NavVoice.CHOICES[0]
    }

    /** "Directions Wake Device": light a sleeping screen for 10 s for the prompt (test app NavPrompter.wake). */
    @Suppress("DEPRECATION")
    private fun wake(enabled: Boolean) {
        if (!enabled) return
        val pm = app.getSystemService(PowerManager::class.java) ?: return
        if (pm.isInteractive) return
        pm.newWakeLock(PowerManager.SCREEN_BRIGHT_WAKE_LOCK or PowerManager.ACQUIRE_CAUSES_WAKEUP, "iosmaps:navprompt").acquire(10_000)
    }
}
