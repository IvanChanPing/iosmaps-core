package com.iosmaps.rea

import android.graphics.Bitmap
import android.graphics.Paint
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.InlineTextContent
import androidx.compose.foundation.text.appendInlineContent
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.Placeholder
import androidx.compose.ui.text.PlaceholderVerticalAlign
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.applemaps.map.TransitIncident
import com.example.applemaps.map.TransitShield
import com.iosmaps.core.NativeCore
import com.iosmaps.core.R
import com.iosmaps.rea.coremap.BitmapDescriptorFactory
import com.iosmaps.rea.coremap.CoreMap
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.Marker
import com.iosmaps.rea.coremap.MarkerOptions
import com.iosmaps.rea.coremap.Polyline
import com.iosmaps.rea.coremap.PolylineOptions
import org.json.JSONArray
import org.json.JSONObject
import java.text.NumberFormat
import java.text.SimpleDateFormat
import java.util.Currency
import java.util.Date
import java.util.Locale

/**
 * TransitRoutes: a public transport route in Directions as on the iPhone (seen in the iOS 26 simulator, 2026-12-30: sim-art/transit-card).
 *  - transitRouteCard: "16 min", "Train departs now, 7 min ((· · 10:27 AM ETA · $3.00", a row of signs (walk 3 min ▸ B D train ▸ walk 2 min),
 *    "3 advisories More", and a Steps button. OURS: the selected card is blue with white text (owner 2026-12-30), on the iPhone it is grey.
 *  - transitStepsSheet: the steps on their own page. The logo of the operator is Apple's own picture (SystemLogo).
 *  - TransitRouteLine: the ride in the colour of its line with its stations, walks as dashes.
 * Data: NativeCore.plannedRoutes "transit" (apple_planner.cpp). The page and the advisories use the sheet of the station card (TransitDepartures.kt).
 */

/** A piece of one of Apple's sentences. */
sealed interface RoutePiece {
    data class Words(val text: String) : RoutePiece
    /** A line. wide = a sign for its whole name (bus lines), not a round one. */
    data class Sign(val shield: TransitShield, val wide: Boolean, val warn: Boolean) : RoutePiece
    /** Apple's number of a picture. */
    data class Picture(val kind: Int) : RoutePiece
}
/** The next departures, soonest first. words = "Train departs in {CountdownList}", "Train departs now, {CountdownList}", "Train departs now". */
data class RouteDepartures(val times: List<Long>, val words: List<String>, val live: Boolean, val late: Boolean = false) {
    /** null = the last one has left. Under an hour in minutes, else as a time of day. */
    fun text(now: Long): String? {
        val next = times.filter { it >= now - 30_000 }.distinct().sorted().take(2)
        if (next.isEmpty() || words.isEmpty()) return null
        val minutes = next.map { ((it - now) / 60_000).coerceAtLeast(0) }
        if (minutes[0] >= 60) return words.first().replace("in $LIST", "at " + clock(next[0])).replace(LIST, clock(next[0]))
        val near = minutes.filter { it in 1..59 }.joinToString(", ").let { if (it.isEmpty()) "" else "$it min" }
        return when {
            minutes[0] >= 1 -> words.first().replace(LIST, near)
            near.isEmpty() -> words.last()
            words.size > 2 -> words[1].replace(LIST, near)
            else -> words.last() + ", " + near
        }
    }
    private companion object { const val LIST = "{CountdownList}" }
}
data class RouteRide(val color: Int, val from: String, val to: String, val text: String, val stops: List<RideStop>, val time: String /* minutes to the last station */, val follow: List<RoutePiece> /* "Follow signs for …", "Transfer to the E train" */)
/** A station the train stops at, and the time since boarding ("3 min", empty = not known). */
data class RideStop(val name: String, val time: String)
/** Where and what you board: finds the card of the line behind "More". lines, trips = Apple's ids. */
data class Boarding(val station: Long, val name: String, val lat: Double, val lon: Double, val lines: Set<String>, val trips: Set<Long>)
/** One row of the Steps page. icon = walk, start, board, exit, arrive. Beside a boarding row stands the sign of the line, or with several lines
 * the logo of the operator (Apple's number, 0 = none). incidents = disruptions of these lines. */
data class TransitStep(val icon: String, val logo: Int, val title: List<RoutePiece>, val note: String, val fare: String, val departures: RouteDepartures?, val leaves: String, val ride: RouteRide?,
    val every: String = "" /* "Train runs every 5–10 min" */, val sign: RoutePiece.Sign? = null, val incidents: List<TransitIncident> = emptyList(), val boarding: Boarding? = null,
    val area: List<Double> = emptyList() /* south, west, north, east: where it happens */)
/** A stretch of the route's line, by point numbers. color 0 = on foot. */
data class RoutePart(val from: Int, val to: Int, val color: Int)
/** end = you get on or off here. change = the signs of the line you leave and the one you take ("7 ▸ E"); quiet = named where you got off. */
data class RouteStation(val lat: Double, val lon: Double, val name: String, val color: Int, val end: Boolean, val change: List<RoutePiece.Sign> = emptyList(), val quiet: Boolean = false)
data class TransitRoute(
    val departures: RouteDepartures?, val leaves: String, val price: String, val signs: List<List<RoutePiece>>, val advisory: String,
    val incidents: List<TransitIncident>, val steps: List<TransitStep>, val parts: List<RoutePart>, val stations: List<RouteStation>,
    val doors: List<RouteStation>, /* entrances and exits to take */ val every: String, /* shown when the known departures are over */
) {
    /** The same way with the same trains; only times and warnings may differ (Directions.refreshTransit). */
    fun sameWay(o: TransitRoute?) = o != null && parts == o.parts && stations == o.stations && signs.flatten().filterIsInstance<RoutePiece.Sign>().map { it.shield } == o.signs.flatten().filterIsInstance<RoutePiece.Sign>().map { it.shield }
    companion object {
        private fun <T> rows(a: JSONArray?, make: (JSONObject) -> T): List<T> = if (a == null) emptyList() else List(a.length()) { make(a.getJSONObject(it)) }
        private fun price(j: JSONObject) = NumberFormat.getCurrencyInstance().apply { runCatching { currency = Currency.getInstance(j.optString("currency")) } }.format(j.optDouble("price"))
        private fun pieces(a: JSONArray?): List<RoutePiece> = rows(a) { p ->
            when {
                p.has("line") -> RoutePiece.Sign(TransitShield(p.getString("line"), p.optLong("color").takeIf { it != 0L }, p.optInt("shape") == EXPRESS), p.optInt("shape") == BUS, p.optBoolean("warn"))
                p.has("icon") -> RoutePiece.Picture(p.getInt("icon"))
                p.has("m") -> RoutePiece.Words(DistanceUnits.format(p.getDouble("m")))
                p.optLong("to") > p.optLong("s") -> RoutePiece.Words("${(p.optLong("s") + 30) / 60}–${durationText(p.getLong("to"))}")
                p.has("s") -> RoutePiece.Words(durationText(p.getLong("s")))
                p.has("price") -> RoutePiece.Words(price(p))
                p.has("at") -> RoutePiece.Words(clock(p.getLong("at") * 1000))
                else -> RoutePiece.Words(p.optString("t"))
            }
        }
        private fun plain(a: JSONArray?) = pieces(a).joinToString("") { when (it) { is RoutePiece.Words -> it.text; is RoutePiece.Sign -> it.shield.text; is RoutePiece.Picture -> "" } }
        private fun departures(j: JSONObject?): RouteDepartures? = j?.let {
            val times = it.getJSONArray("times"); val words = it.getJSONArray("words")
            RouteDepartures(List(times.length()) { i -> times.getLong(i) * 1000 }, List(words.length()) { i -> words.getString(i) }, it.optBoolean("live"), it.optBoolean("late"))
        }
        private fun incidents(a: JSONArray?) = rows(a) { TransitIncident(it.optString("title"), it.optString("message").ifBlank { null }, it.optString("details").ifBlank { null },
            it.optLong("updated").takeIf { t -> t > 0 }?.times(1000), null, emptyList()) }
        private fun since(j: JSONObject) = j.optLong("s").let { if (it > 0) durationText(it) else "" }
        private fun strings(a: JSONArray?): List<String> = if (a == null) emptyList() else List(a.length()) { a.getString(it) }
        private fun boarding(s: JSONObject): Boarding? = s.optJSONArray("at")?.optJSONArray(0)?.let { p -> Boarding(s.optString("station").toULongOrNull()?.toLong() ?: 0L, s.optString("stationName"),
            p.getDouble(0), p.getDouble(1), strings(s.optJSONArray("lines")).toSet(), strings(s.optJSONArray("trips")).mapNotNull { it.toULongOrNull()?.toLong() }.toSet()) }
        private const val EXPRESS = 240387; private const val BUS = 200010

        fun of(j: JSONObject) = TransitRoute(
            departures(j.optJSONObject("departures")), plain(j.optJSONArray("leaves")), j.optJSONObject("price")?.let { price(it) }.orEmpty(),
            (j.optJSONArray("signs") ?: JSONArray()).let { a -> List(a.length()) { pieces(a.getJSONArray(it)) } }, j.optString("advisory"),
            incidents(j.optJSONArray("incidents")),
            rows(j.optJSONArray("steps")) { s -> TransitStep(s.optString("icon"), s.optInt("logo"), pieces(s.optJSONArray("title")), plain(s.optJSONArray("note")), plain(s.optJSONArray("fare")),
                departures(s.optJSONObject("departures")), plain(s.optJSONArray("leaves")), s.optJSONObject("ride")?.let { r ->
                    val stops = r.optJSONArray("stops") ?: JSONArray()
                    RouteRide(r.optLong("color").toInt(), r.optString("from"), r.optString("to"), plain(r.optJSONArray("text")), List(stops.length()) { stops.getJSONObject(it).let { s -> RideStop(s.optString("name"), since(s)) } }, since(r), pieces(r.optJSONArray("follow")))
                }, plain(s.optJSONArray("every")), s.optJSONObject("sign")?.let { pieces(JSONArray().put(it)).firstOrNull() as? RoutePiece.Sign }, incidents(s.optJSONArray("incidents")), boarding(s), s.optJSONArray("area")?.let { a -> List(a.length()) { a.getDouble(it) } }.orEmpty()) },
            rows(j.optJSONArray("parts")) { RoutePart(it.getInt("from"), it.getInt("to"), it.optLong("color").toInt()) },
            rows(j.optJSONArray("stations")) { RouteStation(it.getDouble("lat"), it.getDouble("lng"), it.optString("name"), it.optLong("color").toInt(), it.optBoolean("end"), pieces(it.optJSONArray("change")).filterIsInstance<RoutePiece.Sign>(), it.optBoolean("quiet")) },
            rows(j.optJSONArray("doors")) { RouteStation(it.getDouble("lat"), it.getDouble("lng"), it.optString("name"), 0xFF8FA3D1.toInt(), false) }, plain(j.optJSONArray("every")),
        )
    }
}

private fun clock(ms: Long): String = SimpleDateFormat("h:mm a", Locale.getDefault()).format(Date(ms))
private fun type(size: Float, color: Color, weight: FontWeight = FontWeight.Normal) = TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color, fontWeight = weight)
private val linkBlue = Color(0xFF007AFF)
private val liveGreen = Color(0xFF34C759)
private val lateRed = Color(0xFFFF3B30)

/** lineSign: the sign of a line, with a yellow triangle over it when there is a warning for it. */
@Composable
private fun LineSign(sign: RoutePiece.Sign, sizeDp: Float) {
    Box {
        if (sign.wide || sign.shield.text.length > 2) LineMark(MapLine.Line(0L, (sign.shield.color ?: 0xFF8E8E93).toInt(), sign.shield.text, "", ""), sizeDp)
        else TransitBadge(sign.shield, sizeDp)
        if (sign.warn) Canvas(Modifier.align(Alignment.Center).offset((sizeDp * 0.2f).dp, (sizeDp * 0.16f).dp).size((sizeDp * 0.7f).dp)) {
            val w = size.width
            val path = Path().apply { moveTo(w * 0.5f, w * 0.12f); lineTo(w * 0.92f, w * 0.86f); lineTo(w * 0.08f, w * 0.86f); close() }
            drawPath(path, Color(0xFFFFCC00)); drawPath(path, Color(0xFFFFCC00), style = Stroke(w * 0.14f, join = StrokeJoin.Round))
            drawLine(Color.Black, Offset(w * 0.5f, w * 0.38f), Offset(w * 0.5f, w * 0.6f), w * 0.1f, StrokeCap.Round)
            drawCircle(Color.Black, w * 0.055f, Offset(w * 0.5f, w * 0.77f))
        }
    }
}

/** A sentence with the signs of the lines in it. */
@Composable
private fun Sentence(pieces: List<RoutePiece>, style: TextStyle, modifier: Modifier = Modifier, signSize: Float = 1.2f /* of the letters */) {
    val size = style.fontSize.value * signSize
    val signs = pieces.filterIsInstance<RoutePiece.Sign>()
    val sizeDp = with(LocalDensity.current) { size.sp.toDp().value }
    BasicText(buildAnnotatedString {
        var n = 0
        pieces.forEach { p -> when (p) { is RoutePiece.Words -> append(p.text); is RoutePiece.Sign -> appendInlineContent("sign${n++}", p.shield.text); is RoutePiece.Picture -> Unit } }
    }, modifier, style, inlineContent = signs.mapIndexed { i, s ->
        val letters = s.shield.text.length   // the width LineMark takes, a little generous
        val width = if (s.wide || letters > 2) size * (0.5f + letters * if (letters > 2) 0.32f else 0.42f) else size
        "sign$i" to InlineTextContent(Placeholder(width.sp, size.sp, PlaceholderVerticalAlign.TextCenter)) { LineSign(s, sizeDp) }
    }.toMap())
}

/** signsRow: what to take in order: grey pill with a walking figure and its minutes, the signs of the lines, their kind of transport. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun SignsRow(signs: List<List<RoutePiece>>, foreground: Color, secondary: Color) {
    val known = signs.filter { row -> row.any { it is RoutePiece.Sign || it is RoutePiece.Picture && (it.kind in WALKING || it.kind == TRAIN || it.kind == BUS_ICON) } }
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        known.forEachIndexed { i, row ->
            Row(Modifier.height(24.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                if (i > 0) Canvas(Modifier.padding(end = 4.dp).size(6.dp, 7.dp)) { drawPath(Path().apply { lineTo(size.width, size.height / 2); lineTo(0f, size.height); this.close() }, foreground) }
                if (row.any { it is RoutePiece.Picture && it.kind in WALKING }) Row(Modifier.fillMaxHeight().clip(CircleShape).background(foreground.copy(alpha = 0.1f)).padding(horizontal = 8.dp),
                    verticalAlignment = Alignment.CenterVertically) {
                    Image(painterResource(R.drawable.sf_figure_walk), "Walk", Modifier.height(14.dp), colorFilter = ColorFilter.tint(secondary))
                    val time = row.filterIsInstance<RoutePiece.Words>().joinToString("") { it.text }
                    if (time.isNotEmpty()) BasicText(time, Modifier.padding(start = 4.dp), style = type(13f, secondary))
                } else row.forEach { p -> when {
                    p is RoutePiece.Sign -> LineSign(p, 22f)
                    p is RoutePiece.Picture && p.kind == TRAIN -> Image(painterResource(R.drawable.sf_tram_fill), "Train", Modifier.height(18.dp), colorFilter = ColorFilter.tint(secondary))
                    p is RoutePiece.Picture && p.kind == BUS_ICON -> VehicleIcon(bus = true, 22f)
                } }
            }
        }
    }
}
private val WALKING = setOf(210002, 210004)
private const val TRAIN = 220001
private const val BUS_ICON = 220003

/** The map's own blue train or bus icon; its picture has wide room for the shadow around the disc. */
@Composable
private fun VehicleIcon(bus: Boolean, sizeDp: Float) = Box(Modifier.size(sizeDp.dp), contentAlignment = Alignment.Center) {
    Image(painterResource(if (bus) R.drawable.ios_poi_bus else R.drawable.ios_poi_tram), if (bus) "Bus" else "Train", Modifier.requiredSize((sizeDp * 2.7f).dp))
}

/** transitRouteCard: see the head of the file. A tap selects the route, Steps opens its page, More the warnings. */
@Composable
internal fun TransitRouteCard(route: RouteOption, transit: TransitRoute, selected: Boolean, interactive: Boolean, onSelect: () -> Unit, onSteps: () -> Unit, onAdvisories: () -> Unit) {
    val now = rememberNow()
    val bg by animateColorAsState(if (selected) linkBlue else MapsAppearance.panel, tween(200), label = "transitRouteFill")
    val foreground = if (selected) Color.White else MapsAppearance.foreground
    val secondary = if (selected) Color.White.copy(alpha = 0.85f) else MapsAppearance.secondary
    val link = if (selected) Color.White else linkBlue
    Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(bg).clickable(enabled = interactive, onClick = onSelect).padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Column {
                BasicText(durationText(route.seconds), style = type(22f, foreground, FontWeight.Bold))
                val leaves = transit.departures?.text(now) ?: transit.leaves.ifEmpty { transit.every }
                val live = transit.departures?.live == true && transit.departures.text(now) != null
                val eta = clock(if (route.arrivesAtMs > 0) route.arrivesAtMs else now + route.seconds * 1000) + " ETA"
                BasicText(buildAnnotatedString {
                    append(leaves)
                    if (live) { append(" "); appendInlineContent("live", "live") }
                    if (leaves.isNotEmpty()) append(" · ")
                    append(eta)
                    if (transit.price.isNotEmpty()) append(" · ${transit.price}")
                }, style = type(17f, secondary), inlineContent = mapOf("live" to InlineTextContent(Placeholder(14.sp, 14.sp, PlaceholderVerticalAlign.TextCenter)) { LiveIcon(if (selected) Color.White else if (transit.departures?.late == true) lateRed else liveGreen, 13f) }))
            }
            SignsRow(transit.signs, foreground, secondary)
            if (transit.advisory.isNotEmpty()) Row(Modifier.clickable(enabled = interactive && transit.incidents.isNotEmpty(), role = Role.Button, onClick = onAdvisories), verticalAlignment = Alignment.CenterVertically) {
                WarningBadge(18f)
                BasicText(transit.advisory, Modifier.weight(1f, fill = false).padding(start = 8.dp), style = type(16f, secondary), maxLines = 2, overflow = TextOverflow.Ellipsis)
                if (transit.incidents.isNotEmpty()) BasicText("More", Modifier.padding(start = 5.dp), style = type(16f, link, if (selected) FontWeight.SemiBold else FontWeight.Normal))
            }
        }
        // stepsButton: two blue arrows above "Steps" on pale blue; white on the blue card
        Column(Modifier.padding(start = 12.dp).size(62.dp).clip(RoundedCornerShape(14.dp)).background(link.copy(alpha = if (selected) 0.2f else 0.1f)).clickable(enabled = interactive, role = Role.Button, onClick = onSteps),
            horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
            Canvas(Modifier.padding(bottom = 4.dp).size(17.dp, 16.dp)) {
                for (x in listOf(0.06f, 0.52f)) drawPath(Path().apply { moveTo(size.width * x, size.height * 0.06f); lineTo(size.width * (x + 0.42f), size.height * 0.5f); lineTo(size.width * x, size.height * 0.94f) },
                    link, style = Stroke(2.3.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
            }
            BasicText("Steps", style = type(14f, link, FontWeight.SemiBold))
        }
    }
}

/** transitStepsSheet: the page of the Steps button. [address] stands under "Arrive" when it is known. */
@Composable
internal fun TransitStepsSheet(transit: TransitRoute, destination: String, address: String?, onDismiss: () -> Unit) {
    val now = rememberNow()
    TransitSheet(fullHeight = true, onDismiss = onDismiss) { close ->
        Row(Modifier.fillMaxWidth().padding(start = 20.dp, end = 16.dp, top = 18.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            BasicText(destination, Modifier.weight(1f), style = type(28f, MapsAppearance.foreground, FontWeight.Bold), maxLines = 2, overflow = TextOverflow.Ellipsis)
            CloseX(close)
        }
        Column(Modifier.fillMaxWidth().weight(1f).verticalScroll(rememberScrollState())) {
            transit.steps.forEachIndexed { i, step ->
                StepRow(step, now, first = i == 0, address = address) { DiagLog.post("dir step shown on the map icon=${step.icon}"); Directions.onShowArea(step.area.toDoubleArray()); close() }
                if (i < transit.steps.lastIndex) Box(Modifier.fillMaxWidth().padding(start = 56.dp, end = 16.dp).height(0.5.dp).background(MapsAppearance.divider))
            }
        }
    }
}

@Composable
private fun StepRow(step: TransitStep, now: Long, first: Boolean, address: String?, onShow: () -> Unit) {   // a tap: the page goes down, the map goes there (as on the iPhone)
    val foreground = MapsAppearance.foreground; val secondary = MapsAppearance.secondary
    Row(Modifier.fillMaxWidth().background(if (first) foreground.copy(alpha = 0.05f) else Color.Transparent).then(if (step.area.size == 4) Modifier.clickable(onClick = onShow) else Modifier).padding(start = 12.dp, end = 16.dp, top = 24.dp, bottom = 20.dp)) {
        Box(Modifier.size(32.dp), contentAlignment = Alignment.Center) { StepIcon(step, foreground) }
        Column(Modifier.weight(1f).padding(start = 12.dp)) {
            Sentence(step.title, type(21f, foreground, FontWeight.Bold))
            val note = if (step.icon == "arrive" && address != null) address else step.note
            if (note.isNotEmpty()) BasicText(note, style = type(17f, secondary))
            if (step.fare.isNotEmpty()) BasicText(step.fare, style = type(16f, secondary))
            step.incidents.forEach { StepIncident(it) }
            if (step.departures != null || step.leaves.isNotEmpty() || step.every.isNotEmpty()) StepDepartures(step, now)
            step.ride?.let { Ride(it) }
        }
    }
}

/** stepIncident: yellow box with the disruption of this line; a tap opens its text. */
@Composable
private fun StepIncident(incident: TransitIncident) {
    var open by remember(incident) { mutableStateOf(false) }
    Row(Modifier.padding(top = 10.dp).fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(Color(0xFFFFB300).copy(alpha = 0.22f)).clickable(role = Role.Button) { open = true }.padding(horizontal = 12.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically) {
        WarningBadge(18f)
        BasicText(incident.title, Modifier.weight(1f).padding(horizontal = 8.dp), style = type(16f, MapsAppearance.foreground))
        Canvas(Modifier.size(7.dp, 12.dp)) { drawPath(Path().apply { lineTo(size.width, size.height / 2); lineTo(0f, size.height) }, Color(0xFFC79A3A), style = Stroke(2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)) }
    }
    if (open) TransitAdvisoriesSheet(listOf(incident)) { open = false }
}

/** The card of a line as from its station's card, for the train or bus of a step: next departures and all stops. Reads the station first. */
@Composable
private fun LineCard(b: Boarding, onDismiss: () -> Unit) {
    val context = androidx.compose.ui.platform.LocalContext.current
    // Kept while the route brings newer times (every 30 s): the card stays open as it is and only its data changes.
    var found by remember(b.station, b.lines) { mutableStateOf<Triple<com.example.applemaps.map.TransitDetails, com.example.applemaps.map.TransitGroup, com.example.applemaps.map.TransitDirection>?>(null) }
    LaunchedEffect(b) {
        val details = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { runCatching { PlaceSearch.placeAt(b.station, b.name, b.lat, b.lon)?.let { PlaceCardData.load(it) }?.transit }.getOrNull() }
        val rows = details?.groups.orEmpty().flatMap { g -> g.directions.map { g to it } }
        val byTrip = rows.firstOrNull { (_, d) -> d.departures.any { it.tripId in b.trips } }
        val row = byTrip ?: rows.firstOrNull { (_, d) -> d.lineMuid in b.lines }
        DiagLog.post("dir line card station=${b.station != 0L} rows=${rows.size} found=${if (byTrip != null) "trip" else if (row != null) "line" else "none"}")
        if (details == null || row == null) { if (found == null) { android.widget.Toast.makeText(context, "Departures aren't available right now", android.widget.Toast.LENGTH_SHORT).show(); onDismiss() } } else found = Triple(details, row.first, row.second)
    }
    found?.let { (t, g, d) -> TransitLineSheet(t, g, d, b.lat to b.lon, fullHeight = true, onDismiss) }
}

/** "Departs in 6, 9 min ((·      More": More opens the card of the line. */
@Composable
private fun StepDepartures(step: TransitStep, now: Long) {
    var more by remember { mutableStateOf(false) }
    val text = step.departures?.text(now) ?: step.leaves.ifEmpty { step.every }
    if (text.isEmpty()) return
    Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(text, style = type(17f, MapsAppearance.foreground))
        if (step.departures?.live == true) { Spacer(Modifier.width(4.dp)); LiveIcon(if (step.departures.late) lateRed else liveGreen, 13f) }
        if (step.departures?.late == true) BasicText("Delays", Modifier.padding(start = 4.dp), style = type(17f, lateRed))
        Spacer(Modifier.weight(1f))
        if (step.boarding != null) BasicText("More", Modifier.clickable(role = Role.Button) { more = true }.padding(start = 12.dp), style = type(17f, linkBlue))
    }
    if (more && step.boarding != null) LineCard(step.boarding) { more = false }
}

@Composable
private fun StepIcon(step: TransitStep, foreground: Color) = when (step.icon) {
    "walk" -> Image(painterResource(R.drawable.sf_figure_walk), null, Modifier.height(27.dp), colorFilter = ColorFilter.tint(foreground))
    "arrive" -> StopIcon(Stop("", "", uid = 0L), isLast = true)
    // exitIcon: an open frame with an arrow out of it
    "exit" -> Canvas(Modifier.size(28.dp, 24.dp)) {
        val w = size.width; val h = size.height; val stroke = Stroke(2.4.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)
        drawPath(Path().apply { moveTo(w * 0.62f, h * 0.28f); lineTo(w * 0.62f, h * 0.06f); lineTo(w * 0.06f, h * 0.06f); lineTo(w * 0.06f, h * 0.94f); lineTo(w * 0.62f, h * 0.94f); lineTo(w * 0.62f, h * 0.72f) }, foreground, style = stroke)
        drawPath(Path().apply { moveTo(w * 0.34f, h * 0.5f); lineTo(w * 0.95f, h * 0.5f); moveTo(w * 0.78f, h * 0.31f); lineTo(w * 0.95f, h * 0.5f); lineTo(w * 0.78f, h * 0.69f) }, foreground, style = stroke)
    }
    else -> if (step.sign != null) LineSign(step.sign, 30f) else SystemLogo(step.logo, bus = step.title.any { it is RoutePiece.Words && it.text.contains("bus", ignoreCase = true) })
}

/** The logo of an operator ("MTA"): assets/transit-logos, Apple's pictures of all transit systems in its sizes 6, 7 and 8; the page takes 7, as the iPhone.
 * Made on the build box: projects/iosmaps-core/tools-notes/transit/signs/logos.py (file format there). No such system: the train or bus icon. */
@Composable
private fun SystemLogo(system: Int, bus: Boolean) {
    val assets = androidx.compose.ui.platform.LocalContext.current.assets
    val picture by produceState<Result<androidx.compose.ui.graphics.ImageBitmap?>?>(null, system) {   // null = still reading
        value = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { runCatching {
            if (system <= 0) return@runCatching null
            val all = java.nio.ByteBuffer.wrap(assets.open("transit-logos/${system / 32}.bin").use { it.readBytes() }).order(java.nio.ByteOrder.LITTLE_ENDIAN)
            val row = (0 until all.getInt(4)).map { 8 + 12 * it }.firstOrNull { all.getShort(it).toInt() and 0xFFFF == system && all.get(it + 2).toInt() == 7 } ?: return@runCatching null
            android.graphics.BitmapFactory.decodeByteArray(all.array(), all.getInt(row + 4), all.getInt(row + 8))?.asImageBitmap()
        }.also { if (it.getOrNull() == null) DiagLog.post("transit logo missing system=$system ${it.exceptionOrNull()?.javaClass?.simpleName.orEmpty()}") } }
    }
    picture?.let { read -> read.getOrNull()?.let { Image(it, null, Modifier.size(32.dp)) } ?: VehicleIcon(bus, 32f) }
}

/** The ride in the colour of its line: first station, "Ride 3 stops, 6 min" (a tap lists the stops), last station, which signs to follow there. */
@Composable
private fun Ride(ride: RouteRide) {
    var open by remember(ride) { mutableStateOf(false) }
    val color = Color(ride.color); val name = type(17f, MapsAppearance.foreground, FontWeight.SemiBold)
    Column(Modifier.padding(top = 14.dp)) {
        RideRow(color, RideMark.First) { BasicText(ride.from, style = name) }
        RideRow(color, if (open || ride.stops.isEmpty()) RideMark.Line else RideMark.Dots) {
            BasicText(if (open) "Hide stops" else ride.text, Modifier.clickable(enabled = ride.stops.isNotEmpty(), role = Role.Button) { open = !open }.padding(vertical = 6.dp), style = type(17f, if (ride.stops.isEmpty()) MapsAppearance.secondary else linkBlue))
        }
        Unfold(open) { Column { ride.stops.forEach { RideRow(color, RideMark.Stop) { Timed(it.time, open) { m -> BasicText(it.name, m, style = type(15f, MapsAppearance.foreground)) } } } } }
        RideRow(color, RideMark.Last) {
            Timed(ride.time, open) { m -> BasicText(ride.to, m, style = name) }
            if (ride.follow.isNotEmpty()) Sentence(ride.follow, type(16f, MapsAppearance.secondary), signSize = 0.95f)
        }
    }
}
/** A station with the time since boarding at the right, while the stops are shown. */
@Composable
private fun Timed(time: String, shown: Boolean, station: @Composable (Modifier) -> Unit) = Row(Modifier.fillMaxWidth()) {
    station(Modifier.weight(1f))
    if (shown && time.isNotEmpty()) BasicText(time, Modifier.padding(start = 8.dp), style = type(15f, MapsAppearance.secondary))
}
internal enum class RideMark { First, Dots, Line, Stop, Here, Last }
/** One row beside the line of a ride. [above], [below] = the line's colour on each side of a Stop or Here; Here = a disc with [icon], the stop it is about. */
@Composable
internal fun RideRow(color: Color, mark: RideMark, above: Color = color, below: Color = color, icon: androidx.compose.ui.graphics.painter.Painter? = null, content: @Composable ColumnScope.() -> Unit) = Row(Modifier.height(IntrinsicSize.Min)) {
    Canvas(Modifier.width(18.dp).fillMaxHeight()) {
        val x = size.width / 2; val y = 16.dp.toPx().coerceAtMost(size.height); val line = 5.dp.toPx()   // y = the middle of the first line of text
        fun bar(from: Float, to: Float, c: Color = color) = drawLine(c, Offset(x, from), Offset(x, to), line)
        when (mark) {
            RideMark.First -> { bar(y, size.height); drawCircle(color, 7.5.dp.toPx(), Offset(x, y)); drawCircle(Color.White, 4.dp.toPx(), Offset(x, y)) }
            RideMark.Dots -> { for (k in 1..3) drawCircle(color, line / 2, Offset(x, size.height * k / 4)) }
            RideMark.Line -> bar(0f, size.height)
            RideMark.Stop -> { bar(0f, y, above); bar(y, size.height, below); drawCircle(color, 4.dp.toPx(), Offset(x, y)); drawCircle(Color.White, 2.5.dp.toPx(), Offset(x, y)) }
            RideMark.Here -> {
                bar(0f, y, above); bar(y, size.height, below); drawCircle(Color.White, 13.dp.toPx(), Offset(x, y)); drawCircle(color, 11.dp.toPx(), Offset(x, y))
                if (icon == null) drawCircle(Color.White, 4.dp.toPx(), Offset(x, y))
                else { val high = 13.dp.toPx(); val wide = high * icon.intrinsicSize.width / icon.intrinsicSize.height
                    translate(x - wide / 2, y - high / 2) { with(icon) { draw(androidx.compose.ui.geometry.Size(wide, high), colorFilter = ColorFilter.tint(Color.White)) } } }
            }
            RideMark.Last -> { bar(0f, y); drawCircle(color, 7.5.dp.toPx(), Offset(x, y)) }
        }
    }
    Column(Modifier.padding(start = 10.dp, top = 5.dp, bottom = 5.dp), content = content)
}

/** A piece that opens and closes smoothly. */
@Composable
internal fun Unfold(open: Boolean, content: @Composable () -> Unit) = AnimatedVisibility(open,
    enter = fadeIn(tween(LiveTune.dirResizeMs)) + expandVertically(tween(LiveTune.dirResizeMs)), exit = fadeOut(tween(LiveTune.dirResizeMs)) + shrinkVertically(tween(LiveTune.dirResizeMs))) { content() }

/**
 * TransitRouteLine: the selected public transport route on the map (ReaActivity.drawRoutes). Main thread.
 * Rides lie in the colour of their line with a dot at every stop and a name where you get on and off; walks are dashes, cut again when the
 * zoom changes, so that they keep their length on the screen (NativeCore.routeDashes).
 */
internal class TransitRouteLine(private val map: CoreMap, private val points: List<LatLng>, private val transit: TransitRoute, private val d: Float) {
    private val rides = ArrayList<Polyline>(); private val walks = ArrayList<Polyline>(); private val dots = ArrayList<Marker>()
    private var shown = false
    private var cutAt = Float.NaN

    private fun of(part: RoutePart) = points.subList(part.from.coerceIn(0, points.size), (part.to + 1).coerceIn(0, points.size))

    fun show(zoom: Float) {
        if (shown) return
        shown = true
        transit.parts.filter { it.color != 0 }.forEach { rides += map.addPolyline(PolylineOptions().addAll(of(it)).width(5 * d).color(it.color).zIndex(3f)) }
        var off = false   // you get on, then off, then on
        transit.stations.forEach { s ->
            dots += map.addMarker(MarkerOptions().position(LatLng(s.lat, s.lon)).anchor(0.5f, 0.5f).icon(BitmapDescriptorFactory.fromBitmap(dot(s.color, s.end, filled = s.end && off))).title(s.name).zIndex(5f))
            if (s.end) off = !off
            if (s.end && !s.quiet) names += Name(s, map.addMarker(MarkerOptions().position(LatLng(s.lat, s.lon)).title(s.name).zIndex(6f).visible(false)).also { dots += it }, name(s.name, s.change, false), name(s.name, s.change, true))
        }
        transit.doors.forEach { s -> dots += map.addMarker(MarkerOptions().position(LatLng(s.lat, s.lon)).anchor(0.5f, 0.5f).icon(BitmapDescriptorFactory.fromBitmap(dot(s.color, false, filled = true))).title(s.name).zIndex(4f)) }
        zoomed(zoom)
    }

    private class Name(val of: RouteStation, val marker: Marker, val right: Pair<Bitmap, Float>, val left: Pair<Bitmap, Float>) { var side = 0 /* 0 none yet, 1 right, 2 left */ }
    private val names = ArrayList<Name>()

    /** Names stand right of their dot, else left of it; one that would leave the screen, lie on another name or under the pin of the destination is left out. Stations where you change go first. */
    fun arrange(width: Int) {
        if (!shown) return
        val projection = map.projection; val taken = ArrayList<android.graphics.RectF>()
        points.lastOrNull()?.let { projection.toScreenLocation(it) }?.let { taken += android.graphics.RectF(it.x - 34 * d, it.y - 96 * d, it.x + 34 * d, it.y - 2 * d) }
        names.sortedBy { if (it.of.change.isEmpty()) 1 else 0 }.forEach { n ->
            val p = projection.toScreenLocation(n.marker.position)
            fun room(at: Pair<Bitmap, Float>, left: Boolean): android.graphics.RectF { val b = at.first; val x = if (left) p.x - b.width.toFloat() else p.x.toFloat(); val y = p.y - at.second * b.height; return android.graphics.RectF(x, y, x + b.width, y + b.height) }
            val side = (1..2).firstOrNull { s -> val r = room(if (s == 1) n.right else n.left, s == 2); r.left >= 0 && r.right <= width && taken.none { android.graphics.RectF.intersects(it, r) } }
            if (side != null) {
                val at = if (side == 1) n.right else n.left
                taken += room(at, side == 2)
                if (side != n.side) { n.side = side; n.marker.setAnchor(if (side == 1) 0f else 1f, at.second); n.marker.setIcon(BitmapDescriptorFactory.fromBitmap(at.first)) }
            }
            if (n.marker.isVisible != (side != null)) n.marker.isVisible = side != null
        }
    }

    fun zoomed(zoom: Float) {
        if (!shown || kotlin.math.abs(zoom - cutAt) < 0.25f) return
        cutAt = zoom
        walks.forEach { it.remove() }; walks.clear()
        transit.parts.filter { it.color == 0 }.map(::of).filter { it.size > 1 }.forEach { path ->
            val dash = 4.5 * 40075016.7 * kotlin.math.cos(Math.toRadians(path[0].latitude)) / (256 * Math.pow(2.0, zoom.toDouble()))   // 4.5 dp in metres
            val cut = NativeCore.routeDashes(DoubleArray(path.size * 2) { val p = path[it / 2]; if (it % 2 == 0) p.latitude else p.longitude }, dash * 0.6, dash * 1.4)
            var piece = ArrayList<LatLng>()
            fun done() { if (piece.size > 1) walks += map.addPolyline(PolylineOptions().addAll(piece).width(3 * d).color(0xFF46546E.toInt()).zIndex(2f)); piece = ArrayList() }
            for (i in cut.indices step 2) if (cut[i].isNaN()) done() else piece.add(LatLng(cut[i], cut[i + 1]))
            done()
        }
    }

    fun hide() {
        shown = false; cutAt = Float.NaN
        (rides + walks).forEach { it.remove() }; dots.forEach { it.remove() }
        rides.clear(); walks.clear(); dots.clear(); names.clear()
    }

    private fun dot(color: Int, end: Boolean, filled: Boolean): Bitmap {
        val size = kotlin.math.ceil((if (end) 16 else 11) * d).toInt()
        val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        return Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888).also { b ->
            b.density = Bitmap.DENSITY_NONE
            val canvas = android.graphics.Canvas(b); val c = size / 2f
            paint.color = 0xFFFFFFFF.toInt(); canvas.drawCircle(c, c, c, paint)
            paint.color = color; canvas.drawCircle(c, c, c - 1.2f * d, paint)
            if (!filled) { paint.color = 0xFFFFFFFF.toInt(); canvas.drawCircle(c, c, c - (if (end) 4 else 3) * d, paint) }
        }
    }
    /** The name beside its dot (the room of the dot is part of the picture), under it "7 ▸ E" where you change; and where the middle of the name is, 0..1. toLeft = it ends at the dot. */
    private fun name(text: String, change: List<RoutePiece.Sign>, toLeft: Boolean): Pair<Bitmap, Float> {
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 14 * d; typeface = android.graphics.Typeface.create("sans-serif", android.graphics.Typeface.BOLD); strokeJoin = Paint.Join.ROUND }
        val room = 11 * d; val m = paint.fontMetrics; val high = m.descent - m.ascent + 2 * d
        val b = Bitmap.createBitmap(kotlin.math.ceil(room + maxOf(paint.measureText(text), if (change.size == 2) 46 * d else 0f) + 3 * d).toInt(), kotlin.math.ceil(high + if (change.size == 2) 17 * d else 0f).toInt(), Bitmap.Config.ARGB_8888)
        b.density = Bitmap.DENSITY_NONE
        val canvas = android.graphics.Canvas(b); val y = d - m.ascent
        val left = if (toLeft) b.width - room - paint.measureText(text) else room
        val night = MapsAppearance.night
        paint.style = Paint.Style.STROKE; paint.strokeWidth = 3 * d; paint.color = if (night) 0xFF1C1C1E.toInt() else 0xFFFFFFFF.toInt(); canvas.drawText(text, left, y, paint)
        paint.style = Paint.Style.FILL; paint.color = if (night) 0xFFFFFFFF.toInt() else 0xFF46546E.toInt(); canvas.drawText(text, left, y, paint)
        if (change.size == 2) {
            val r = 7.5f * d; val row = high + r; val left = if (toLeft) b.width - room - 43 * d else room
            change.forEachIndexed { i, s ->
                val x = left + r + i * 28 * d
                paint.color = 0xFFFFFFFF.toInt(); canvas.drawCircle(x, row, r + d, paint)
                paint.color = (s.shield.color ?: 0xFF8E8E93).toInt(); canvas.drawCircle(x, row, r, paint)
                paint.color = 0xFFFFFFFF.toInt(); paint.textAlign = Paint.Align.CENTER; paint.textSize = (if (s.shield.text.length > 2) 6 else if (s.shield.text.length > 1) 8 else 11) * d
                canvas.drawText(s.shield.text, x, row - (paint.ascent() + paint.descent()) / 2, paint)
            }
            paint.color = if (night) 0xFFFFFFFF.toInt() else 0xFF46546E.toInt()
            val x = left + r + 11.5f * d
            canvas.drawPath(android.graphics.Path().apply { moveTo(x, row - 3.5f * d); lineTo(x + 6 * d, row); lineTo(x, row + 3.5f * d); close() }, paint)
        }
        return b to high / 2 / b.height
    }
}
