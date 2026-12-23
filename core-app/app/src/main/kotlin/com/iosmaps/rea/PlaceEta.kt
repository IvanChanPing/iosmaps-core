package com.iosmaps.rea

import android.os.Handler
import android.os.Looper
import androidx.compose.runtime.mutableStateMapOf
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL

/**
 * PlaceEta — driving time from the user to an opened place, for the place card's Directions button
 * (iOS shows car + "5 min" a moment after the card opens: user screenshots 2026-12-05 Tartine, sim DETAILS.md T3).
 * Invocation: PlaceBodyTop LaunchedEffect(place.id, has location). Contract: ONE Routes API computeRoutes per place
 * per ~500 m of user movement (cached), DRIVE + TRAFFIC_AWARE, no alternatives, field mask routes.duration only;
 * worker thread, result posted to main state. Failure -> no entry -> button keeps the "Directions" label.
 * Logs "eta <ok|http|fail>" via DiagLog (auto-upload). Cost: one billed Routes request per new place open.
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
        val key = PlaceSearch.apiKeyForRoutes()
        if (key.isEmpty()) { DiagLog.post("eta no key"); return }
        loading[place.id] = true
        Thread({
            val body = JSONObject()
                .put("origin", JSONObject().put("location", JSONObject().put("latLng", JSONObject().put("latitude", from.first).put("longitude", from.second))))
                .put("destination", if (isCoordinateId(place.id)) // Mark My Location: no place ID -> its coordinates
                    JSONObject().put("location", JSONObject().put("latLng", JSONObject().put("latitude", place.lat).put("longitude", place.lon)))
                    else JSONObject().put("placeId", place.id))
                .put("travelMode", "DRIVE").put("routingPreference", "TRAFFIC_AWARE")
            val secs = try {
                val c = URL("https://routes.googleapis.com/directions/v2:computeRoutes").openConnection() as HttpURLConnection
                c.requestMethod = "POST"; c.connectTimeout = 10_000; c.readTimeout = 15_000; c.doOutput = true
                c.setRequestProperty("Content-Type", "application/json")
                c.setRequestProperty("X-Goog-Api-Key", key)
                c.setRequestProperty("X-Goog-FieldMask", "routes.duration")
                c.outputStream.use { it.write(body.toString().toByteArray()) }
                try {
                    if (c.responseCode != 200) { DiagLog.post("eta http ${c.responseCode}"); null }
                    else JSONObject(c.inputStream.bufferedReader().use { it.readText() }).optJSONArray("routes")?.optJSONObject(0)
                        ?.optString("duration")?.removeSuffix("s")?.toDoubleOrNull()?.toLong()
                } finally { c.disconnect() }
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
