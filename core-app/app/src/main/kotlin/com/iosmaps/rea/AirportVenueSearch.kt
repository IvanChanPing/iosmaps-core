package com.iosmaps.rea

import com.example.applemaps.map.AirportBrowseCategory
import com.example.applemaps.map.AirportDetails
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.net.HttpURLConnection
import java.net.URL

/**
 * AirportVenueSearch — rows for the airport category sheet ("Gates at JFK", any airport).
 *
 * Source (tested from the box 2026-12-08 at JFK, LAX, DEN, LHR, ATL; memory reference_airport_category_rows_ios_search):
 * the keyless iOS search, PDPlaceRequest requestType 1 SEARCH over dispatcher.arpc (functionId 60), with
 *   searchString = the button's word ("Gate" for Gates, "Baggage Claim" for Bag Claims — the plural words return nothing),
 *   viewport = the airport's own BOUNDS, searchFilter.venueFilter.venueId = the airport's own venueId (venueSearchType 1).
 * The server still mixes in off-airport places, so only results whose VENUE_INFO venueId equals the airport's are kept.
 * Each kept place gives name (ENTITY), category, rating (Yelp/other stars or Apple thumbs-up %), photo, terminal
 * (buildingId -> name from the card) and floor (levelId -> name). Results are capped at 100 by the server for "Gate".
 * Returns null on any failure; the sheet then shows "No Data". Logs "airport search ..." through DiagLog (auto-upload).
 * Not the exact iOS request (that is still unread in GeoServices); a stand-in the user approved ("doesn't have to be iOS").
 */
/** Place ids for places opened from an airport list ("apple:<muid>"): not Google ids, so PlaceDetailsStore first finds the
 * matching Google place by name near the coordinates (PlaceSearch.resolveGoogleId) before loading Call/Website/Hours/photos. */
internal const val AIRPORT_ROW_ID_PREFIX = "apple:"
internal fun isAirportRowId(id: String?) = id?.startsWith(AIRPORT_ROW_ID_PREFIX) == true

internal object AirportVenueSearch {
    private const val ENDPOINT = "https://gsp-ssl.ls.apple.com/dispatcher.arpc"
    private val COMPONENTS = longArrayOf(1, 2, 6, 8, 26, 48, 84)   // ENTITY, PLACE_INFO (center), RATING, PHOTO, CAPTIONED_PHOTO, VENUE_INFO, CATEGORIZED_PHOTOS
    private val VENDOR = mapOf("com.yelp" to "Yelp", "com.tripadvisor" to "Tripadvisor", "com.foursquare" to "Foursquare", "com.opentable" to "OpenTable")

    /** The category token (base64 suggestionEntryMetadata) names "venue_browse_terminals" for the Terminals button at any airport. */
    private fun isTerminals(c: AirportBrowseCategory) = c.metadata?.let {
        runCatching { String(android.util.Base64.decode(it, android.util.Base64.DEFAULT), Charsets.ISO_8859_1) }.getOrNull()
    }?.contains("venue_browse_terminals") ?: (c.label == "Terminals")

    fun searchWord(label: String) = when (label) { "Gates" -> "Gate"; "Bag Claims" -> "Baggage Claim"; else -> label }

    fun load(d: AirportDetails, c: AirportBrowseCategory): List<AirportCategoryRow>? {
        val venue = d.venueId?.toULongOrNull()?.toLong()
        val b = d.bounds
        if (venue == null || b == null) { DiagLog.post("airport search ${c.label}: no venueId=${d.venueId} or bounds=${b != null}"); return null }
        val word = searchWord(c.label)
        val req = PW().apply {
            s(3, "en-US")
            for (t in COMPONENTS) msg(5) { u(1, t); u(3, 1) }
            u(7, 1)
            msg(8) { msg(1) {
                u(2, 100); s(3, word)
                msg(4) { msg(1) { d(5, b.southLat); d(6, b.westLon); d(7, b.northLat); d(8, b.eastLon) } }
                msg(12) { msg(1) { msg(1) { u(1, venue) }; u(2, 1) } }
            } }
            s(9, "US")
        }.bytes()
        val payload = post(req) ?: run { DiagLog.post("airport search ${c.label} q=$word: request failed"); return null }
        val hits = runCatching { parseResponse(payload) }.getOrElse { DiagLog.post("airport search ${c.label}: parse error ${it.message}"); return null }
        var kept = hits.filter { it.venueId == venue && !it.name.isNullOrBlank() }
        // Terminals: iOS lists only the terminal buildings (sim f_0098: JFK Airport Terminal 5, Terminal 1, Terminal 4 ...).
        // The search also returns gates/shops inside, so keep rows whose place id is one of the card's building muids.
        if (isTerminals(c)) kept.filter { it.muid.toULong().toString() in d.buildingMuids }.takeIf { it.isNotEmpty() }?.let { kept = it }
        val rows = kept.map { row(it, d) }.sortedBy { it.name.lowercase() }
        DiagLog.post("airport search ${c.label} q=$word places=${hits.size} inVenue=${rows.size}")
        return rows
    }

    private fun row(h: Hit, d: AirportDetails): AirportCategoryRow {
        val building = h.buildingId?.let { d.buildingNames[it.toULong().toString()] }
        val level = h.levelId?.let { d.levelNames[it.toULong().toString()] }
        val place = listOfNotNull(listOfNotNull(d.code, building).joinToString(" ").ifBlank { null }, level).joinToString(", ").ifBlank { null }
        return AirportCategoryRow(h.name!!, listOfNotNull(h.category, place).joinToString(" · "), h.rating(), h.photo(), building,
            lat = h.lat, lon = h.lon, id = AIRPORT_ROW_ID_PREFIX + h.muid.toULong().toString(), category = h.category)
    }

    private fun post(body: ByteArray): ByteArray? = runCatching {
        fun s(x: String) = x.toByteArray().let { byteArrayOf((it.size shr 8).toByte(), it.size.toByte()) + it }
        val env = ByteArrayOutputStream().apply {
            write(byteArrayOf(0, 1)); write(s("en-US_US")); write(s("com.apple.Maps")); write(s("26.1.23B85"))
            write(intBytes(60)); write(intBytes(body.size)); write(body)
        }.toByteArray()
        val con = (URL(ENDPOINT).openConnection() as HttpURLConnection).apply {
            requestMethod = "POST"; doOutput = true; connectTimeout = 10_000; readTimeout = 20_000
            setRequestProperty("User-Agent", "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0")
        }
        try {
            con.outputStream.use { it.write(env) }
            if (con.responseCode != 200) { DiagLog.post("airport search http ${con.responseCode}"); return null }
            DataInputStream(con.inputStream.buffered()).use { inp ->
                inp.readUnsignedShort(); inp.readInt(); val n = inp.readInt()
                ByteArray(n).also { inp.readFully(it) }
            }
        } finally { con.disconnect() }
    }.getOrElse { DiagLog.post("airport search error ${it.javaClass.simpleName}: ${it.message}"); null }

    private fun intBytes(v: Int) = byteArrayOf((v ushr 24).toByte(), (v ushr 16).toByte(), (v ushr 8).toByte(), v.toByte())

    // ---- response: PDPlaceResponse.legacyPlaceResults(4) / mapsResults(10).place(2) -> PDPlace.components(4) ----
    private class Hit {
        var muid: Long = 0
        var lat: Double? = null; var lon: Double? = null   // PDPlaceInfo.center(1) LatLng {lat=1, lng=2}
        var name: String? = null; var category: String? = null; var categoryLevel = -1
        var venueId: Long? = null; var buildingId: Long? = null; var levelId: Long? = null
        val ratings = mutableListOf<Triple<Double, Double, Int>>(); val ratingVendor = mutableListOf<String?>()
        val photos = mutableListOf<Triple<Int, Int, String>>()
        fun rating(): String? {
            val i = ratings.indices.firstOrNull { ratings[it].second == 5.0 } ?: ratings.indices.firstOrNull { ratings[it].second == 100.0 } ?: return null
            val (score, max, n) = ratings[i]
            return if (max == 100.0) "👍 ${score.toInt()}% ($n)"
            else listOfNotNull("★ %.1f ($n)".format(score), VENDOR[ratingVendor[i]]).joinToString(" ")
        }
        fun photo(): String? {
            photos.filter { !it.third.contains('{') && it.first >= 120 }.minByOrNull { it.first }?.let { return it.third }
            photos.firstOrNull { it.third.contains('{') }?.third?.replace("{w}", "256")?.replace("{h}", "256")?.replace("{f}", "jpg")
                ?.takeIf { !it.contains('{') }?.let { return it }
            return photos.firstOrNull { !it.third.contains('{') }?.third
        }
    }

    private fun parseResponse(b: ByteArray): List<Hit> {
        val out = mutableListOf<Hit>()
        PR(b).each { f, w, r ->
            when {
                f == 4 && w == 2 -> { out += parsePlace(r.sub()); true }
                f == 10 && w == 2 -> { r.sub().each { f2, w2, r2 -> if (f2 == 2 && w2 == 2) { out += parsePlace(r2.sub()); true } else false }; true }
                else -> false
            }
        }
        return out
    }

    private fun parsePlace(p: PR): Hit {
        val h = Hit()
        p.each { f, w, r ->
            if (f == 1 && w == 0) { h.muid = r.varint(); return@each true }
            if (f == 4 && w == 2) {
                var type = 0L; var vendor: String? = null; val values = mutableListOf<PR>()
                r.sub().each { cf, cw, cr ->
                    when {
                        cf == 1 && cw == 0 -> { type = cr.varint(); true }
                        cf == 7 && cw == 2 -> { cr.sub().each { af, aw, ar -> if (af == 1 && aw == 2) { vendor = ar.str(); true } else false }; true }
                        cf == 8 && cw == 2 -> { values += cr.sub(); true }
                        else -> false
                    }
                }
                values.forEach { value(h, type, vendor, it) }
                true
            } else false
        }
        return h
    }

    private fun value(h: Hit, type: Long, vendor: String?, v: PR) = v.each { f, w, r ->
        if (w != 2) return@each false
        when (f) {
            1 -> { if (type == 1L) entity(h, r.sub()) else r.skip(2); true }
            2 -> { if (type == 2L) r.sub().each { pf, pw, pr -> if (pf == 1 && pw == 2) {
                    pr.sub().each { lf, lw, lr -> when { lf == 1 && lw == 1 -> { h.lat = lr.f64(); true }; lf == 2 && lw == 1 -> { h.lon = lr.f64(); true }; else -> false } }; true } else false }
                else r.skip(2); true }
            6 -> { var s = 0.0; var m = 0.0; var n = 0
                r.sub().each { rf, rw, rr -> when { rf == 2 && rw == 1 -> { s = rr.f64(); true }; rf == 3 && rw == 1 -> { m = rr.f64(); true }
                    rf == 4 && rw == 0 -> { n = rr.varint().toInt(); true }; else -> false } }
                h.ratings += Triple(s, m, n); h.ratingVendor += vendor; true }
            8 -> { photo(h, r.sub()); true }
            26 -> { captioned(h, r.sub()); true }
            48 -> { r.sub().each { vf, vw, vr -> if (vf == 1 && vw == 2 && h.venueId == null) {
                    vr.sub().each { idf, idw, idr -> when {
                        idw != 0 -> false
                        idf == 1 -> { h.venueId = idr.varint(); true }; idf == 2 -> { h.buildingId = idr.varint(); true }
                        idf == 3 -> { h.levelId = idr.varint(); true }; else -> false } }; true } else false }; true }
            84 -> { r.sub().each { pf, pw, pr -> if (pf == 3 && pw == 2) { captioned(h, pr.sub()); true } else false }; true }
            else -> false
        }
    }

    private fun entity(h: Hit, e: PR) = e.each { f, w, r ->
        when {
            f == 10 && w == 2 -> { val s = localized(r.sub()); if (h.name == null) h.name = s; true }
            // PDCategory {level=1, localizedNames=3}: iOS shows the most specific one (highest level, e.g. 99 "Airport Terminal",
            // not level 1 "Transportation") — saved JFK replies /tmp/apcat/Terminals_1.json
            f == 12 && w == 2 -> { var lvl = 0; var nm: String? = null
                r.sub().each { cf, cw, cr -> when { cf == 1 && cw == 0 -> { lvl = cr.varint().toInt(); true }
                    cf == 3 && cw == 2 -> { val s = localized(cr.sub()); if (nm == null && !s.isNullOrBlank()) nm = s; true }; else -> false } }
                if (nm != null && lvl > h.categoryLevel) { h.category = nm; h.categoryLevel = lvl }; true }
            else -> false
        }
    }

    private fun localized(l: PR): String? { var s: String? = null; l.each { f, w, r -> if (f == 3 && w == 2) { s = r.str(); true } else false }; return s }
    private fun captioned(h: Hit, c: PR) = c.each { f, w, r -> if (f == 5 && w == 2) { photo(h, r.sub()); true } else false }
    private fun photo(h: Hit, p: PR) = p.each { f, w, r ->
        if (f == 2 && w == 2) {
            var wd = 0; var ht = 0; var url: String? = null
            r.sub().each { cf, cw, cr -> when { cf == 1 && cw == 0 -> { wd = cr.varint().toInt(); true }; cf == 2 && cw == 0 -> { ht = cr.varint().toInt(); true }
                cf == 3 && cw == 2 -> { url = cr.str(); true }; else -> false } }
            url?.let { h.photos += Triple(wd, ht, it) }; true
        } else false
    }

    // ---- minimal protobuf writer / reader (wire types 0 varint, 1 fixed64, 2 length-delimited, 5 fixed32) ----
    private class PW {
        private val o = ByteArrayOutputStream()
        fun bytes(): ByteArray = o.toByteArray()
        private fun varint(v: Long) { var x = v; while (x and 0x7FL.inv() != 0L) { o.write(((x and 0x7F) or 0x80).toInt()); x = x ushr 7 }; o.write(x.toInt()) }
        private fun tag(f: Int, w: Int) = varint(((f shl 3) or w).toLong())
        fun u(f: Int, v: Long) { tag(f, 0); varint(v) }
        fun d(f: Int, v: Double) { tag(f, 1); val bits = java.lang.Double.doubleToLongBits(v); for (i in 0 until 8) o.write(((bits ushr (8 * i)) and 0xFF).toInt()) }
        fun s(f: Int, v: String) = raw(f, v.toByteArray())
        private fun raw(f: Int, v: ByteArray) { tag(f, 2); varint(v.size.toLong()); o.write(v) }
        fun msg(f: Int, block: PW.() -> Unit) = raw(f, PW().apply(block).bytes())
    }

    private class PR(val b: ByteArray, var p: Int = 0, val end: Int = b.size) {
        fun varint(): Long { var r = 0L; var s = 0; while (true) { val x = b[p++].toInt() and 0xFF; r = r or ((x and 0x7F).toLong() shl s); if (x and 0x80 == 0) return r; s += 7 } }
        fun f64(): Double { var v = 0L; for (i in 0 until 8) v = v or ((b[p + i].toLong() and 0xFF) shl (8 * i)); p += 8; return java.lang.Double.longBitsToDouble(v) }
        fun sub(): PR { val n = varint().toInt(); val r = PR(b, p, p + n); p += n; return r }
        fun str(): String { val n = varint().toInt(); val s = String(b, p, n, Charsets.UTF_8); p += n; return s }
        fun skip(w: Int) { when (w) { 0 -> varint(); 1 -> p += 8; 2 -> { val n = varint().toInt(); p += n }; 5 -> p += 4; else -> throw IllegalStateException("wire $w") } }
        /** Walks fields; [h] consumes the field and returns true, or returns false to have it skipped. */
        fun each(h: (Int, Int, PR) -> Boolean) {
            while (p < end) { val t = varint().toInt(); val f = t ushr 3; val w = t and 7; if (!h(f, w, this)) skip(w) }
        }
    }
}
