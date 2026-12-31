package com.iosmaps.rea

import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL

/**
 * AppleSearch — the search box's data source (item 11, owner 2026-12-21 "replace the Google calls behind the search box
 * with these Apple requests"): Apple Maps' own keyless place service, the same requests iOS Maps sends.
 *
 * Wire spec: projects/iosmaps-core/APPLE_SEARCH_SPEC.md (field numbers read from the geo_pb2 descriptors, every request
 * type sent live from the box 2026-12-21: SEARCH "pizza" 10 places, AUTOCOMPLETE "starbu" 1 query + 7 businesses,
 * PLACE_LOOKUP muid 2594120952793383001 -> Starbucks Reserve Roastery 40.741601,-74.005301).
 * - POST https://gsp-ssl.ls.apple.com/dispatcher.arpc, User-Agent geod/1 CFNetwork/3826.400.120 Darwin/25.1.0;
 *   body u16be 1 | str "en-US_US" | str "com.apple.Maps" | str "26.1.23B85" | u32be 60 | u32be len | PDPlaceRequest
 *   (str = u16be length + UTF-8); reply u16be version | u32be type | u32be len | PDPlaceResponse.
 * - Icon: entity styleAttributes key 6 = the iOS POI type, the same number as our iOS badge artwork (live 2026-12-21:
 *   8 coffee, 10 hospital, 11 hotel, 16 museum, 17 bar, 18 park, 112 gas, 120 pharmacy, 145 gym, 159 grocery,
 *   188 subway, 314 pizza, 336 ramen) -> [PlaceResult.poiType], picked by [placeGlyph].
 * Only the fields the app uses are written/read (hand-written protobuf: a protobuf library would need Apple's .proto
 * files, which we only have as Python descriptors). Blocking calls: worker threads only. Failures return null, logged.
 */
object AppleSearch {
    private const val URL_DISPATCHER = "https://gsp-ssl.ls.apple.com/dispatcher.arpc"
    private const val UA = "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0"
    const val ID_PREFIX = "apple:"
    /** Plain street addresses: Apple sends the exact point but NO muid (live 2026-12-23), so their id is the point itself. */
    const val ADDRESS_PREFIX = "address:"

    /** [south, west, north, east] in degrees. */
    data class Region(val south: Double, val west: Double, val north: Double, val east: Double)
    class SearchReply(val places: List<PlaceResult>, val region: Region?)
    enum class EntryType { QUERY, BUSINESS, ADDRESS, OTHER }
    class Entry(val type: EntryType, val main: String, val mainSpans: List<IntRange>, val extra: String?, val completion: String?, val muid: Long?)

    fun muidOf(id: String?): Long? = id?.takeIf { it.startsWith(ID_PREFIX) }?.removePrefix(ID_PREFIX)?.toULongOrNull()?.toLong()

    /** SEARCH (requestType 1): searchParameters { maxResults 2, searchString 3, viewportInfo 4 { mapRegion 1 } }. */
    fun search(query: String, viewport: Region?, max: Int = 20): SearchReply? {
        if (OfflineMaps.searchHere(viewport)) onPhone(query, viewport, false, max)?.takeIf { it.isNotEmpty() }?.let { return SearchReply(it, null) }
        val sp = Pb().varint(2, max.toLong()).str(3, query).also { b -> viewport?.let { b.msg(4, Pb().msg(1, region(it))) } }
        val r = call(1, Pb().msg(1, sp)) ?: return onPhone(query, viewport, false, max)?.let { SearchReply(it, null) }
        val gr = r.msg(3)?.msg(1)?.msg(1)
        val reg = gr?.let(::regionOf)
        return SearchReply(places(r), reg)
    }

    /** AUTOCOMPLETE (requestType 10): autocompleteParameters { requestType 1 = ALL_ENTRIES, allEntries 3 { query 1, viewportInfo 2, maxResults 3 } }. */
    fun autocomplete(query: String, viewport: Region?, max: Int = 10): List<Entry>? {
        val all = Pb().str(1, query).also { b -> viewport?.let { b.msg(2, Pb().msg(1, region(it))) } }.varint(3, max.toLong())
        val r = call(10, Pb().msg(10, Pb().varint(1, 1).msg(3, all)))
            ?: return onPhone(query, viewport, true, max)?.map { Entry(EntryType.BUSINESS, it.name, emptyList(), it.address, null, muidOf(it.id)) }
        val out = mutableListOf<Entry>()
        for (sec in r.msg(3)?.msg(10)?.msgs(1).orEmpty()) for (e in sec.msgs(3)) {
            val hm = e.msg(1) ?: continue; val main = hm.str(1)?.takeIf { it.isNotBlank() } ?: continue
            val spans = hm.msgs(2).mapNotNull { s ->
                val a = (s.long(1) ?: 0L).toInt().coerceIn(0, main.length); val b = (a + (s.long(2) ?: 0L).toInt()).coerceIn(0, main.length)
                if (b > a) a until b else null
            }
            val type = when (e.long(3) ?: 0L) { 0L -> EntryType.QUERY; 1L -> EntryType.BUSINESS; 2L -> EntryType.ADDRESS; else -> EntryType.OTHER }
            out += Entry(type, main, spans, e.msg(2)?.str(1)?.takeIf { it.isNotBlank() }, e.msg(4)?.str(1)?.takeIf { it.isNotBlank() }, e.msg(5)?.long(2))
        }
        return out
    }

    /** PLACE_LOOKUP (requestType 5): placeLookupParameters { muids 2 }. */
    fun lookup(muid: Long): PlaceResult? {
        val r = call(5, Pb().msg(5, Pb().varint(2, muid))) ?: return com.iosmaps.core.NativeCore.offlinePlace(muid)?.let(::records)?.firstOrNull()
        return places(r).firstOrNull()
    }

    /** Apple can't be reached: the places in the offline areas (Profile > Offline Maps, navcam/src/offline_search.rs); null = none of them has search.
     *  Businesses, stations and sights; plain street addresses are in another Apple file we don't read yet. */
    private fun onPhone(query: String, near: Region?, typing: Boolean, max: Int): List<PlaceResult>? {
        val words = java.text.Normalizer.normalize(query, java.text.Normalizer.Form.NFD).replace(Regex("[\\p{M}'’]"), "")
            .lowercase(java.util.Locale.ROOT).replace(Regex("[^\\p{L}\\p{N}]+"), " ").trim()
        if (words.isEmpty()) return null
        val t0 = System.nanoTime()
        val found = com.iosmaps.core.NativeCore.offlineSearch(words.toByteArray(), typing, near?.let { (it.south + it.north) / 2 } ?: 0.0,
            near?.let { (it.west + it.east) / 2 } ?: 0.0, max)?.let(::records)
        DiagLog.post("offline search typing=$typing found=${found?.size} ms=${(System.nanoTime() - t0) / 1_000_000}")
        return found
    }
    /** Place records of the offline file: 1 id, 2 / 3 the point, 8 entity and 14 bounds as in [places], 13 address as its value 5. Categories are keys there. */
    private fun records(b: ByteArray): List<PlaceResult> = Pb.parse(b, 0, b.size).msgs(1).mapNotNull { p ->
        fun point(n: Int) = p.long(n)?.let { Float.fromBits(it.toInt()).toDouble() }
        val e = p.msg(8) ?: return@mapNotNull null; val id = p.long(1) ?: return@mapNotNull null
        val name = e.msgs(10).firstNotNullOfOrNull { it.str(3)?.takeIf(String::isNotBlank) } ?: return@mapNotNull null
        val cats = e.msgs(12).mapNotNull { k -> k.str(4)?.let { (k.long(1) ?: 0L) to it } }
        val cat = (cats.firstOrNull { it.first == 99L } ?: cats.lastOrNull())?.second?.replace('_', ' ')?.replaceFirstChar { it.uppercase() }
        val lines = p.msg(13)?.msgs(1)?.firstOrNull()?.msg(3)?.strs(11).orEmpty()
        PlaceResult("$ID_PREFIX${id.toULong()}", name, (if (lines.size >= 3) lines.dropLast(1) else lines).joinToString(", ").takeIf { it.isNotBlank() }, cat,
            point(2) ?: return@mapNotNull null, point(3) ?: return@mapNotNull null,
            e.msg(25)?.msgs(1)?.firstOrNull { it.long(1) == 6L }?.long(2)?.toInt(), p.msg(14)?.let { a -> (a.msg(2) ?: a.msg(1))?.let(::regionOf) })
    }

    private fun regionOf(m: Pb): Region? = Region(m.dbl(5) ?: return null, m.dbl(6) ?: return null, m.dbl(7) ?: return null, m.dbl(8) ?: return null)
    private fun region(r: Region) = Pb().dbl(5, r.south).dbl(6, r.west).dbl(7, r.north).dbl(8, r.east)

    /** legacyPlaceResults 4 [ { muid 1, components 4 [ { values 8 [ entity 1 | placeInfo 2 | address 5 ] } ] } ]. */
    private fun places(r: Pb): List<PlaceResult> = r.msgs(4).mapNotNull { p ->
        val muid = p.long(1)?.takeIf { it != 0L }
        var name: String? = null; var cat: String? = null; var poi: Int? = null; var lat: Double? = null; var lon: Double? = null; var addr: String? = null; var area: Region? = null
        for (c in p.msgs(4)) for (v in c.msgs(8)) {
            v.msg(1)?.let { e ->
                name = e.msgs(10).firstNotNullOfOrNull { it.str(3)?.takeIf(String::isNotBlank) } ?: name
                // localizedCategorys 12 {level 1, localizedNames 3}: level 99 = the most specific name ("Pizza Restaurant"), else level 2.
                val cats = e.msgs(12).mapNotNull { k -> k.msgs(3).firstNotNullOfOrNull { it.str(3) }?.let { (k.long(1) ?: 0L) to it } }
                cat = cats.firstOrNull { it.first == 99L }?.second ?: cats.firstOrNull { it.first == 2L }?.second ?: cats.lastOrNull()?.second ?: cat
                e.msg(25)?.msgs(1)?.firstOrNull { it.long(1) == 6L }?.long(2)?.let { poi = it.toInt() }
            }
            // bounds 4 { mapRegion 1, area to show 2 }: about 1 km around a shop, a whole park, a whole city (asked live 2026-12-25; the
            // search's own area equals field 2 when one place is found).
            v.msg(4)?.let { b -> (b.msg(2) ?: b.msg(1))?.let(::regionOf) }?.let { area = it }
            v.msg(2)?.msg(1)?.let { ll -> lat = ll.dbl(1); lon = ll.dbl(2) }
            // address 5 { localizedAddress 1 [ { address 3 { formattedAddressLines 11 } } ] }: drop the country line.
            v.msg(5)?.msgs(1)?.firstOrNull()?.msg(3)?.strs(11)?.let { lines -> addr = (if (lines.size >= 3) lines.dropLast(1) else lines).joinToString(", ").takeIf { it.isNotBlank() } }
        }
        val la = lat ?: return@mapNotNull null; val lo = lon ?: return@mapNotNull null
        PlaceResult(if (muid != null) "$ID_PREFIX${muid.toULong()}" else "$ADDRESS_PREFIX$la,$lo", name ?: addr ?: return@mapNotNull null, addr, cat, la, lo, poi, area)
    }

    private fun call(type: Int, params: Pb): Pb? {
        val req = Pb().str(3, "en-US")
        for (c in intArrayOf(1, 2, 4, 5)) req.msg(5, Pb().varint(1, c.toLong()).varint(3, 1))   // ENTITY, PLACE_INFO, BOUNDS, ADDRESS
        req.varint(7, type.toLong()).msg(8, params).str(9, "US")
        val body = req.bytes()
        val env = ByteArrayOutputStream()
        fun u16(v: Int) { env.write(v ushr 8 and 0xff); env.write(v and 0xff) }
        fun u32(v: Int) { u16(v ushr 16); u16(v and 0xffff) }
        fun s(t: String) { val b = t.toByteArray(); u16(b.size); env.write(b) }
        u16(1); s("en-US_US"); s("com.apple.Maps"); s("26.1.23B85"); u32(60); u32(body.size); env.write(body)
        val t0 = System.nanoTime()
        return try {
            val c = URL(URL_DISPATCHER).openConnection() as HttpURLConnection
            c.requestMethod = "POST"; c.connectTimeout = 10_000; c.readTimeout = 15_000; c.doOutput = true
            c.setRequestProperty("User-Agent", UA); c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
            c.outputStream.use { it.write(env.toByteArray()) }
            try {
                if (c.responseCode != 200) { DiagLog.post("apple search type=$type http ${c.responseCode}"); return null }
                val d = c.inputStream.use { it.readBytes() }
                if (d.size < 10) { DiagLog.post("apple search type=$type short reply ${d.size} B"); return null }
                val len = ((d[6].toInt() and 0xff) shl 24) or ((d[7].toInt() and 0xff) shl 16) or ((d[8].toInt() and 0xff) shl 8) or (d[9].toInt() and 0xff)
                if (len < 0 || 10 + len > d.size) { DiagLog.post("apple search type=$type bad length $len of ${d.size}"); return null }
                val r = Pb.parse(d, 10, 10 + len)
                DiagLog.post("apple search type=$type status=${r.long(1) ?: 0L} bytes=${d.size} ms=${(System.nanoTime() - t0) / 1_000_000}")
                r
            } finally { c.disconnect() }
        } catch (e: Exception) {
            DiagLog.post("apple search type=$type failed: ${e.javaClass.simpleName} ${e.message?.take(120)}"); null
        }
    }

    /** Minimal protobuf message: writer (field order as added) and reader (fields by number; varint/fixed64/fixed32 as
     *  Long, length-delimited as bytes). An unknown wire type or a truncated field ends parsing of that message. */
    class Pb {
        private val out = ByteArrayOutputStream()
        private val fields = HashMap<Int, MutableList<Any>>()

        fun bytes(): ByteArray = out.toByteArray()
        private fun raw(v: Long) { var x = v; while (x and 0x7FL.inv() != 0L) { out.write(((x and 0x7F) or 0x80).toInt()); x = x ushr 7 }; out.write(x.toInt()) }
        private fun tag(n: Int, w: Int) = raw((n.toLong() shl 3) or w.toLong())
        fun varint(n: Int, v: Long) = apply { tag(n, 0); raw(v) }
        fun dbl(n: Int, v: Double) = apply { tag(n, 1); val b = java.lang.Double.doubleToRawLongBits(v); for (i in 0 until 8) out.write((b ushr (8 * i)).toInt() and 0xff) }
        fun str(n: Int, s: String) = apply { val b = s.toByteArray(); tag(n, 2); raw(b.size.toLong()); out.write(b) }
        fun msg(n: Int, m: Pb) = apply { val b = m.bytes(); tag(n, 2); raw(b.size.toLong()); out.write(b) }

        private fun all(n: Int): List<Any> = fields[n].orEmpty()
        fun long(n: Int): Long? = all(n).lastOrNull { it is Long } as Long?
        fun dbl(n: Int): Double? = long(n)?.let { java.lang.Double.longBitsToDouble(it) }
        fun str(n: Int): String? = (all(n).lastOrNull { it is ByteArray } as ByteArray?)?.let { String(it) }
        fun strs(n: Int): List<String> = all(n).filterIsInstance<ByteArray>().map { String(it) }
        fun msg(n: Int): Pb? = (all(n).lastOrNull { it is ByteArray } as ByteArray?)?.let { parse(it, 0, it.size) }
        fun msgs(n: Int): List<Pb> = all(n).filterIsInstance<ByteArray>().map { parse(it, 0, it.size) }

        companion object {
            fun parse(d: ByteArray, from: Int, to: Int): Pb {
                val m = Pb(); var i = from
                fun rv(): Long {
                    var r = 0L; var s = 0
                    while (i < to && s <= 63) { val b = d[i++].toInt() and 0xff; r = r or ((b and 0x7f).toLong() shl s); if (b < 0x80) return r; s += 7 }
                    throw IllegalArgumentException("varint")
                }
                try {
                    while (i < to) {
                        val key = rv(); val n = (key ushr 3).toInt(); val list = m.fields.getOrPut(n) { mutableListOf() }
                        when ((key and 7).toInt()) {
                            0 -> list += rv()
                            1 -> { require(i + 8 <= to); var v = 0L; for (k in 0 until 8) v = v or ((d[i + k].toLong() and 0xff) shl (8 * k)); i += 8; list += v }
                            2 -> { val len = rv().toInt(); require(len in 0..(to - i)); list += d.copyOfRange(i, i + len); i += len }
                            5 -> { require(i + 4 <= to); var v = 0L; for (k in 0 until 4) v = v or ((d[i + k].toLong() and 0xff) shl (8 * k)); i += 4; list += v }
                            else -> return m
                        }
                    }
                } catch (e: IllegalArgumentException) { /* truncated field: keep what was read */ }
                return m
            }
        }
    }
}
