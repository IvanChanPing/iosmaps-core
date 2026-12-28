package com.iosmaps.rea

import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.net.URLDecoder

/**
 * Apple Maps links opened with this app (owner 2026-12-25 "app should be able to handle iOS maps links and ope").
 * How a link gets here: a tapped maps.apple.com / maps.apple / maps:// link (AndroidManifest VIEW filters), or text with such a link shared to
 * "iOS Maps Core" (SEND filter). MainActivity hands it to ReaActivity.openMapLink, which waits for the map.
 * Forms: Apple's "Adopting unified Maps URLs" (/place, /search, /directions, /frame, /look-around, /guides) and the older ?q= &ll= &address= &auid=
 * &saddr= &daddr= &dirflg= &t= &z= form. Short links (host maps.apple) are answered with a redirect to the full link.
 * Pure text work, no Android classes, so it can be checked on a computer (core-app/hostcheck/MapLinksCheck.kt).
 */
object MapLinks {
    data class Point(val lat: Double, val lon: Double)
    /** One end or stop of a trip: Apple's place id, a point, or words to search for; all empty = where the user is. */
    data class Spot(val muid: Long? = null, val point: Point? = null, val text: String? = null) { val isUser get() = muid == null && point == null && text == null }
    sealed interface Action
    data class Place(val spot: Spot, val name: String?) : Action
    data class Search(val query: String, val center: Point?, val latSpan: Double?, val lonSpan: Double?) : Action
    data class Trip(val stops: List<Spot>, val mode: String?) : Action
    data class Frame(val center: Point?, val latSpan: Double?, val lonSpan: Double?, val zoom: Double?, val distance: Double?, val heading: Double?, val pitch: Double?) : Action
    data object MyLocation : Action
    data object Home : Action
    /** map: explore, driving, transit, satellite, hybrid or null = leave the map as it is. */
    data class Link(val action: Action, val map: String?)

    private val HOSTS = setOf("maps.apple.com", "maps.apple", "beta.maps.apple.com")

    /** The first Apple Maps link in a text (a shared message has the place's name before it). */
    fun find(text: String?): String? = text?.split(Regex("\\s+"))?.firstOrNull { isLink(it) }
    fun isLink(s: String) = s.startsWith("maps:", true) || hostOf(s) in HOSTS
    fun isShort(s: String) = hostOf(s) == "maps.apple"
    private fun hostOf(s: String): String? = if (!s.startsWith("http", true)) null else s.substringAfter("://", "").substringBefore('/').substringBefore('?').substringBefore('#').substringBefore(':').lowercase()

    /** Worker thread: the full link behind a short one; null = no answer. Only Apple's own hosts are followed. */
    fun expand(short: String): String? {
        var at = short.replaceFirst("http://", "https://", true)
        repeat(4) {
            if (!isLink(at)) return null
            if (!isShort(at)) return at
            val c = URL(at).openConnection() as HttpURLConnection
            try {
                c.instanceFollowRedirects = false; c.connectTimeout = 8000; c.readTimeout = 8000
                if (c.responseCode !in 300..399) return null
                at = URI(at).resolve(c.getHeaderField("Location") ?: return null).toString()
            } catch (_: Exception) { return null } finally { c.disconnect() }
        }
        return at.takeIf { isLink(it) && !isShort(it) }
    }

    fun parse(link: String): Link? {
        if (!isLink(link)) return null
        val query = link.substringAfter('?', "").substringBefore('#')
        val path = if (link.startsWith("maps:", true)) link.substringAfter(':').trimStart('/').substringBefore('?').substringAfter("maps.apple.com", "") .trim('/').lowercase()
            else link.substringAfter("://").substringBefore('?').substringBefore('#').substringAfter('/', "").trim('/').lowercase()
        val all = query.split('&').filter { it.isNotEmpty() }.map { decode(it.substringBefore('=')).lowercase() to decode(it.substringAfter('=', "")).trim() }.filter { it.second.isNotEmpty() }
        fun p(vararg names: String) = names.firstNotNullOfOrNull { n -> all.firstOrNull { it.first == n }?.second }
        val span = p("span", "spn")?.split(',')?.mapNotNull { number(it) }?.takeIf { it.size == 2 && it[0] > 0 && it[1] > 0 }
        val map = p("map") ?: when (p("t")) { "k" -> "satellite"; "h" -> "hybrid"; "r" -> "transit"; "m" -> "explore"; else -> null }
        val action = when {
            path.startsWith("directions") || p("daddr") != null || p("saddr") != null -> trip(all)
            path.startsWith("search") -> p("query", "q")?.let { Search(it, point(p("center", "near", "sll")), span?.get(0), span?.get(1)) }
            path.startsWith("frame") -> frame(p("center", "coordinate", "ll"), span, ::p)
            path.startsWith("guides") -> Home
            else -> place(::p) ?: p("q", "query")?.let { Search(it, point(p("sll", "near", "center")), span?.get(0), span?.get(1)) } ?: frame(p("center"), span, ::p) ?: Home
        } ?: return null
        return Link(action, map?.lowercase())
    }

    /** A place: its id, a point (with the name the link gives it) or an address. "q" next to a point is only its name; alone it is a search. */
    private fun place(p: (Array<String>) -> String?): Action? {
        fun g(vararg n: String) = p(arrayOf(*n))
        val id = g("place-id")
        if (id == "my-location") return MyLocation
        val muid = id?.let { muid(it) } ?: g("auid")?.toULongOrNull()?.toLong()?.takeIf { it != 0L }
        val point = point(g("coordinate", "ll")); val address = g("address")
        val named = g("name", "q", "query")?.takeIf { point(it) == null }
        val at = point ?: point(g("q"))
        // ?ll= with a zoom and no name is a view of the map, not a pin.
        if (muid == null && address == null && named == null && g("coordinate") == null && point != null && g("z") != null) return Frame(point, null, null, number(g("z")), null, null, null)
        return if (muid == null && at == null && address == null) null else Place(Spot(muid, at, address), named)
    }
    private fun frame(center: String?, span: List<Double>?, p: (Array<String>) -> String?): Action? {
        fun g(n: String) = number(p(arrayOf(n)))
        val f = Frame(point(center), span?.get(0), span?.get(1), g("z"), g("distance")?.takeIf { it > 0 }, g("heading"), g("pitch"))
        return f.takeIf { it.center != null || it.zoom != null || it.distance != null || it.latSpan != null }
    }
    private fun trip(all: List<Pair<String, String>>): Action? {
        fun first(vararg n: String) = all.firstOrNull { it.first in n }?.second
        fun spot(text: String?, id: String?): Spot = if (id == "my-location" || text.equals("Current Location", true) || text.equals("My Location", true)) Spot()
            else Spot(id?.let { muid(it) }, point(text), text?.takeIf { point(it) == null })
        // The old form puts more stops into daddr: "A to:B".
        val old = first("daddr")?.split(Regex("\\s+to:"))?.map { it.trim() }?.filter { it.isNotEmpty() }.orEmpty()
        val to = first("destination") ?: old.lastOrNull(); val toId = first("destination-place-id")
        if (to == null && toId == null) return null
        // Every waypoint may be followed by the id that belongs to it.
        val between = ArrayList<Spot>()
        all.forEachIndexed { i, (k, v) ->
            if (k == "waypoint") between += spot(v, all.drop(i + 1).takeWhile { it.first != "waypoint" }.firstOrNull { it.first == "waypoint-place-id" }?.second)
            else if (k == "waypoint-place-id" && all.take(i).none { it.first == "waypoint" }) between += spot(null, v)
        }
        val mode = first("mode") ?: when (first("dirflg")) { "d" -> "driving"; "w" -> "walking"; "r" -> "transit"; "b", "c" -> "cycling"; else -> null }
        return Trip(listOf(spot(first("source", "saddr"), first("source-place-id"))) + between + old.dropLast(1).map { spot(it, null) } + spot(to, toId), mode?.lowercase())
    }

    /** "I521E602783BA9605" -> Apple's 64-bit place number. */
    fun muid(id: String): Long? = id.takeIf { it.length in 2..17 && (it[0] == 'I' || it[0] == 'i') }?.drop(1)?.toULongOrNull(16)?.toLong()?.takeIf { it != 0L }
    fun point(s: String?): Point? {
        val v = s?.split(',')?.takeIf { it.size == 2 }?.map { number(it) ?: return null } ?: return null
        return Point(v[0], v[1]).takeIf { it.lat in -90.0..90.0 && it.lon in -180.0..180.0 }
    }
    private fun number(s: String?) = s?.trim()?.toDoubleOrNull()?.takeIf { it.isFinite() }
    private fun decode(s: String) = try { URLDecoder.decode(s, "UTF-8") } catch (_: IllegalArgumentException) { s }
}
