package com.iosmaps.rea.flyover

import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Map update file + Flyover format rules (owner 2026-12-25: "a separate GitHub ... just an update file the app could
 * automatically pull"). The build box watches Apple's version list, checks that a new version really loads, and publishes
 * map-update.json as a new release of github.com/IvanChanPing/iosmaps-updates (tools/map-update on the box). The app reads
 * the newest release (owner 2026-12-25); that link answers with a redirect, which HttpURLConnection follows (https to https).
 * Invocation: refreshOnce at app startup; onOpen every time the app comes to the front.
 * Contract: one background fetch with 4 s timeouts, validated cache and built-in fallback.
 * GitHub serves only this small file; map tiles are always fetched directly from Apple.
 * "format" = how the file is written: a number above FORMAT means this app is too old for it, so the whole file is skipped
 * and what is loaded stays (owner 2026-12-25). "tiles" = newest version per Apple style (1 streets, 7 satellite, 98/100 Flyover), "stylesheet" = the map's style file.
 * The JSON supplies georeference markers, version pins/fallbacks and numeric tuning values.
 * Settings are permanent (owner 2026-12-25): the app runs on its built-in values without the file; every file it reads is
 * saved in the app's own storage and loaded at each start before GitHub is asked, and a "tune" setting received once stays
 * until a later file gives it another value (keepSaved).
 * Verification: public JSON parsed before publication; GitHub compilation checks the app integration.
 */
object FlyoverRules {
    class Rules(
        val rulesVersion: Int,
        val georefMarkers: List<ByteArray>,
        val pinVersion: Map<Int, Long>,
        val fallbackVersion: Map<Int, Long>,
        val source: String,
        /** Live tunables (user 2026-12-02 "live toggles"): name -> number, read by FlyoverTileOverlay's settings. */
        val tune: Map<String, Double> = emptyMap(),
        /** Newest Apple version per style id, checked by the box; empty in files older than 2026-12-25. */
        val tiles: Map<Int, Long> = emptyMap(),
        val stylesheet: String = "",
    )

    val DEFAULT = Rules(
        rulesVersion = 0,
        georefMarkers = listOf(byteArrayOf(1, 1, 0, 1, 0x6a)),
        pinVersion = emptyMap(),
        fallbackVersion = mapOf(98 to 1237L, 100 to 1237L),
        source = "built-in",
        // Purpose: native daytime 3D lighting defaults before remote/cache rules.
        // Invocation: renderer tune lookup. Contract: MAP never samples these keys;
        // negative AO U/Q/C selects reported port equivalents until native calibration.
        // Verification: source/default parity with flyover-rules.json and host shaders.
        tune = mapOf(
            "TESTAPP_SURFACE_STEEPNESS_FACTOR" to 0.0,
            "TESTAPP_LIGHTING" to 1.0,
            "TESTAPP_LIGHT_AZIMUTH" to 270.0, "TESTAPP_LIGHT_ALTITUDE" to 70.0,
            "TESTAPP_LIGHT_AZIMUTH_LOW" to 240.0, "TESTAPP_LIGHT_ALTITUDE_LOW" to 65.0,
            "TESTAPP_LIGHT_COLOUR" to 14606046.0, "TESTAPP_AMBIENT_COLOUR" to 11842740.0,
            "TESTAPP_AO" to 1.0, "TESTAPP_AO_RADIUS" to 0.07, "TESTAPP_AO_INTENSITY" to 0.5,
            "TESTAPP_AO_U" to -1.0, "TESTAPP_AO_Q" to -1.0, "TESTAPP_AO_C" to -1.0,
        ),
    )

    /** Newest "format" this app can read; a file without the number counts as 1. */
    const val FORMAT = 1

    const val URL_RULES = "https://github.com/IvanChanPing/iosmaps-updates/releases/latest/download/map-update.json"

    @Volatile var current: Rules = DEFAULT
        private set

    /** Human-readable status identifies repository, cache or built-in rules and any refresh error. */
    @Volatile var status: String = "rules v0 built-in"
        private set

    private val started = AtomicBoolean(false)
    private val fetching = AtomicBoolean(false)
    @Volatile private var fetchedAt = 0L          // System.nanoTime of the last good read, 0 = none yet
    private const val EVERY_NS = 60_000_000_000L  // flipping between apps does not ask again within a minute

    /** Live setting lookups (rules "tune" object, else the caller's built-in default). */
    fun int(key: String, def: Int): Int = current.tune[key]?.toInt() ?: def
    fun long(key: String, def: Long): Long = current.tune[key]?.toLong() ?: def
    fun dbl(key: String, def: Double): Double = current.tune[key] ?: def

    /** Once per process (= per app open). Never blocks the caller. */
    fun refreshOnce(filesDir: File, log: (String) -> Unit = {}) {
        if (!started.compareAndSet(false, true)) return
        Thread({
            val cache = File(filesDir, "flyover-rules.json")
            runCatching { if (cache.exists()) apply(parse(cache.readText(), "cache")) }
                .onFailure { log("flyover rules cache unreadable: ${it.message}") }
            val remoteNote = fetch(filesDir)
            val r = current
            status = "rules v${r.rulesVersion} from ${r.source}" + (if (remoteNote == "ok") "" else " (repository: $remoteNote)") +
                " markers=${r.georefMarkers.joinToString("|") { it.toHex() }} pin=${r.pinVersion} fallback=${r.fallbackVersion} tune=${r.tune}"
            log("flyover $status")
        }, "flyover-rules").apply { isDaemon = true }.start()
    }

    /** Every time the app comes to the front (MainActivity.onStart): read the update file again on its own thread, then hand
     *  it to [onRead] with whether the Flyover version changed. A failed read keeps what is loaded and is tried next time. */
    fun onOpen(filesDir: File, log: (String) -> Unit, onRead: (Rules, Boolean) -> Unit) {
        if (fetchedAt != 0L && System.nanoTime() - fetchedAt < EVERY_NS) return
        if (!fetching.compareAndSet(false, true)) return
        Thread({
            try {
                val before = current.tiles[98]
                val note = fetch(filesDir)
                val r = current
                if (note == "ok") onRead(r, before != null && before != r.tiles[98]) else log("update file not read: $note")
            } catch (t: Throwable) { log("update file failed: ${t.javaClass.simpleName} ${t.message}") }
            finally { fetching.set(false) }
        }, "map-update").apply { isDaemon = true }.start()
    }

    /** Blocking read of the file on GitHub: validated, applied, cached. "ok" or the reason it failed. */
    @Synchronized private fun fetch(filesDir: File): String = runCatching {
        val c = URL(URL_RULES).openConnection() as HttpURLConnection
        c.connectTimeout = 4000; c.readTimeout = 4000
        try {
            if (c.responseCode != 200) error("HTTP ${c.responseCode}")
            val received = c.inputStream.bufferedReader().use { it.readText() }
            parse(received, "repository")                // validate before saving
            val text = keepSaved(received, File(filesDir, "flyover-rules.json"))
            val r = parse(text, "repository")
            apply(r)
            fetchedAt = System.nanoTime()
            val tmp = File(filesDir, "flyover-rules.json.tmp"); tmp.writeText(text); tmp.renameTo(File(filesDir, "flyover-rules.json"))
            "ok"
        } finally { c.disconnect() }
    }.getOrElse { "${it.javaClass.simpleName}: ${it.message}" }

    /** The received file plus every "tune" setting that only the saved one has. Versions, pins and markers are not kept: leaving
     *  one out of the file means it no longer applies. An unreadable saved file adds nothing. */
    private fun keepSaved(received: String, saved: File): String {
        val old = runCatching { org.json.JSONObject(saved.readText()).optJSONObject("tune") }.getOrNull() ?: return received
        val o = org.json.JSONObject(received)
        val tune = o.optJSONObject("tune") ?: org.json.JSONObject().also { o.put("tune", it) }
        for (k in old.keys()) if (!tune.has(k)) tune.put(k, old.get(k))
        return o.toString()
    }

    /** Cache is applied first, then the validated repository copy, including intentional rule rollbacks. */
    private fun apply(r: Rules) { current = r }

    /** Strict parse; throws on anything malformed so a bad file never replaces good rules. */
    fun parse(text: String, source: String): Rules {
        val o = org.json.JSONObject(text)
        val format = o.optInt("format", 1)
        require(format <= FORMAT) { "format $format is newer than this app reads ($FORMAT), skipped" }
        val ver = o.getInt("rulesVersion")
        val ma = o.getJSONArray("georefMarkers")
        val markers = (0 until ma.length()).map { hex(ma.getString(it)) }
        require(markers.isNotEmpty() && markers.all { it.size in 3..16 }) { "bad georefMarkers" }
        fun versions(key: String): Map<Int, Long> {
            val m = HashMap<Int, Long>()
            val j = o.optJSONObject(key) ?: return m
            for (k in j.keys()) { if (j.isNull(k)) continue; val v = j.getLong(k); require(v > 0) { "bad $key" }; m[k.toInt()] = v }
            return m
        }
        val tune = HashMap<String, Double>()
        o.optJSONObject("tune")?.let { j -> for (k in j.keys()) { val v = j.getDouble(k); require(v.isFinite()) { "bad tune.$k" }; tune[k] = v } }
        return Rules(ver, markers, versions("pinVersion"), versions("fallbackVersion"), source, tune, versions("tiles"), o.optString("stylesheet"))
    }

    private fun hex(s: String): ByteArray {
        val t = s.replace(" ", ""); require(t.length % 2 == 0 && t.all { it.isDigit() || it.lowercaseChar() in 'a'..'f' }) { "bad hex" }
        return ByteArray(t.length / 2) { t.substring(2 * it, 2 * it + 2).toInt(16).toByte() }
    }

    private fun ByteArray.toHex() = joinToString("") { "%02x".format(it) }
}
