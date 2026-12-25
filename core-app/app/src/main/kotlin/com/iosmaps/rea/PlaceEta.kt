package com.iosmaps.rea

import android.os.Handler
import android.os.Looper
import androidx.compose.runtime.mutableStateMapOf
import org.json.JSONObject

/**
 * PlaceEta — driving time from the user to an opened place, for the place card's Directions button
 * (iOS shows car + "5 min" a moment after the card opens: user screenshots 2026-12-05 Tartine, sim DETAILS.md T3).
 * Invocation: PlaceBodyTop LaunchedEffect(place.id, has location). Contract: existing native Apple directions per place
 * per ~500 m of user movement (cached), using the first driving route's expectedTime;
 * worker thread, result posted to main state. Failure -> no entry -> button keeps the "Directions" label.
 * Logs "eta <ok|fail>" via DiagLog (auto-upload). No Google API key is required.
 */
internal object PlaceEta {
    val seconds = mutableStateMapOf<String, Long>()
    // Purpose/Invocation: marked card distinguishes in-flight ETA from a completed unavailable route.
    // Contract: main-thread publication, same worker and request identity as seconds; no second network owner.
    // Visual: Calculating… until completion. Verification: source/PSI; real route replies pending.
    val loading = mutableStateMapOf<String, Boolean>()
    private val asked = HashMap<String, Pair<Double, Double>>()
    private val main = Handler(Looper.getMainLooper())

    fun request(place: PlaceResult, from: Pair<Double, Double>) {
        if (!LiveTune.directionsEta) return
        asked[place.id]?.let { prev ->
            val d = FloatArray(1); android.location.Location.distanceBetween(prev.first, prev.second, from.first, from.second, d)
            if (d[0] < 500f) return
        }
        asked[place.id] = from
        loading[place.id] = true
        Thread({
            val secs = try {
                val reply = JSONObject(com.iosmaps.core.NativeCore.directions(from.first, from.second, place.lat, place.lon,
                    "drive", RoutePrefs.avoidTolls, RoutePrefs.avoidHighways, -1.0))
                if (reply.has("error")) null else reply.optJSONArray("routes")?.optJSONObject(0)
                    ?.takeIf { it.has("expectedTime") }?.getLong("expectedTime")
            } catch (e: Exception) { DiagLog.post("eta fail ${e.javaClass.simpleName}"); null }
            main.post {
                if (asked[place.id] != from) return@post // a newer origin owns its ETA/loading state
                loading[place.id] = false
                if (secs != null && secs >= 0) { DiagLog.post("eta ok ${secs}s"); seconds[place.id] = secs }
                else { seconds.remove(place.id); asked.remove(place.id) } // allow a retry on the next open
            }
        }, "PlaceEta").start()
    }
}
