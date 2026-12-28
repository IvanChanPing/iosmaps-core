package com.iosmaps.rea

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.time.LocalTime
import java.time.format.DateTimeFormatter
import kotlin.math.roundToInt

data class RouteElevation(val samples: List<Double>, val ascentMeters: Double, val descentMeters: Double)
data class RouteStepDetail(val instruction: String, val meters: Int, val line: String? = null, val stops: String? = null, val departure: String? = null)

/** Purpose: reuse the first AppleMaps project's real elevation-profile and per-mode details contract.
 * Invocation: Directions.compute parses Google steps; fetch's existing worker enriches Walk/Cycle only.
 * Contract: at most 96 samples per request, bounded timeouts, exact count/null validation, no fake profiles;
 * coordinates go to the same OpenTopoData ASTER service used by the reference RouteRepository. Failures
 * preserve the usable route and log only status/count through the existing box uploader, never coordinates.
 * Verification: live two-point ASTER JSON and Google's transit response read; device execution pending. */
internal object RouteEnrichment {
    fun steps(route: JSONObject): List<RouteStepDetail> = buildList {
        val legs = route.optJSONArray("legs") ?: return@buildList
        for (li in 0 until legs.length()) {
            val steps = legs.optJSONObject(li)?.optJSONArray("steps") ?: continue
            for (si in 0 until steps.length()) {
                val step = steps.optJSONObject(si) ?: continue
                val transit = step.optJSONObject("transitDetails")
                val line = transit?.optJSONObject("transitLine")
                val lineName = line?.optString("nameShort")?.takeIf { it.isNotBlank() }
                    ?: line?.optString("name")?.takeIf { it.isNotBlank() }
                val stop = transit?.optJSONObject("stopDetails")
                val names = listOfNotNull(stop?.optJSONObject("departureStop")?.optString("name")?.takeIf { it.isNotBlank() },
                    stop?.optJSONObject("arrivalStop")?.optString("name")?.takeIf { it.isNotBlank() }).joinToString(" → ").ifBlank { null }
                val departure = transit?.optJSONObject("localizedValues")?.optJSONObject("departureTime")?.optJSONObject("time")?.optString("text")?.takeIf { it.isNotBlank() }
                val instruction = step.optJSONObject("navigationInstruction")?.optString("instructions").orEmpty()
                    .ifBlank { if (step.optString("travelMode") == "WALK") "Walk" else lineName.orEmpty() }
                if (instruction.isNotBlank() || names != null) add(RouteStepDetail(instruction, step.optInt("distanceMeters"), lineName, names, departure))
            }
        }
    }

    fun elevations(routes: List<RouteOption>): List<Pair<RouteOption, RouteElevation>> {
        val usable = routes.filter { it.points.size >= 2 }.take(12)
        if (usable.isEmpty()) return emptyList()
        val perRoute = (96 / usable.size).coerceIn(2, 32)
        val sampled = usable.map { r ->
            val count = minOf(perRoute, r.points.size)
            List(count) { r.points[it * (r.points.size - 1) / (count - 1)] }
        }
        val coordinates = sampled.flatten()
        val locations = coordinates.joinToString("|") { "${it.first},${it.second}" }
        return try {
            val c = URL("https://api.opentopodata.org/v1/aster30m?locations=${URLEncoder.encode(locations, "UTF-8")}").openConnection() as HttpURLConnection
            c.connectTimeout = 8000; c.readTimeout = 8000
            try {
                if (c.responseCode != 200) { DiagLog.post("dir elevation http=${c.responseCode}"); return emptyList() }
                val root = JSONObject(c.inputStream.bufferedReader().use { it.readText() })
                val results = root.optJSONArray("results")
                if (root.optString("status") != "OK" || results == null || results.length() != coordinates.size) {
                    DiagLog.post("dir elevation incomplete response"); return emptyList()
                }
                var offset = 0
                val profiles = usable.mapIndexedNotNull { index, route ->
                    val samples = List(sampled[index].size) { k ->
                        val row = results.optJSONObject(offset + k)
                        if (row == null || row.isNull("elevation")) Double.NaN else row.optDouble("elevation", Double.NaN)
                    }
                    offset += samples.size
                    if (samples.any { !it.isFinite() }) null else {
                        var up = 0.0; var down = 0.0
                        samples.zipWithNext().forEach { (a, b) -> if (b > a) up += b - a else down += a - b }
                        route to RouteElevation(samples, up, down)
                    }
                }
                DiagLog.post("dir elevation profiles=${profiles.size}/${usable.size}")
                profiles
            } finally { c.disconnect() }
        } catch (e: Exception) { DiagLog.post("dir elevation failed ${e.javaClass.simpleName}"); emptyList() }
    }
}

/** Purpose: add the original Walk/Cycle blue selected card, real climb chart and expandable step details.
 * Invocation: RouteRow dispatches non-Drive modes only; original car function is unchanged.
 * Contract: profile absence is explicit, never a made-up flat chart or bike-lane claim. Transit shows
 * provider line/station/departure details instead of attempting unsupported turn-by-turn guidance.
 * Visual: blue selected/appearance-colored alternate cards, contrasting chart, green GO only for Walk/Cycle.
 * Verification: source comparison and syntax only; actual Compose layout/input remains unverified. */
@Composable
internal fun ModeRouteCard(route: RouteOption, mode: TravelMode, selected: Boolean, interactive: Boolean, onSelect: () -> Unit, onGo: () -> Unit) {
    val active = mode == TravelMode.Walk || mode == TravelMode.Cycle
    val bg by animateColorAsState(if (selected) Color(0xFF007AFF) else MapsAppearance.panel, tween(200), label = "modeRouteFill")
    val foreground = if (selected) Color.White else MapsAppearance.foreground
    val secondary = if (selected) Color.White.copy(alpha = 0.85f) else MapsAppearance.secondary
    var expanded by remember(route) { mutableStateOf(false) }
    val eta = LocalTime.now().plusSeconds(route.seconds).format(DateTimeFormatter.ofPattern("h:mm a"))
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(bg).clickable(enabled = interactive, onClick = onSelect).padding(18.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                BasicText(durationText(route.seconds), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 26.sp, fontWeight = FontWeight.Bold, color = foreground))
                BasicText("$eta ETA · ${DistanceUnits.format(route.meters.toDouble())}", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = secondary))
                if (active) {
                    val elevation = route.elevation
                    val climb = elevation?.let { ((it.ascentMeters * if (DistanceUnits.imperial()) 3.28084 else 1.0).roundToInt()).toString() + if (DistanceUnits.imperial()) " ft climb" else " m climb" }
                    BasicText(climb ?: if (route.elevationFinished) "Elevation unavailable" else "Loading elevation…", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = secondary))
                }
            }
            Box(Modifier.size(36.dp).clip(CircleShape).clickable(enabled = interactive, role = Role.Button) { expanded = !expanded }, contentAlignment = Alignment.Center) {
                BasicText(if (expanded) "−" else "ⓘ", style = TextStyle(fontSize = 22.sp, color = foreground))
            }
            if (active && selected) {
                Spacer(Modifier.width(8.dp))
                Box(Modifier.size(64.dp, 48.dp).clip(RoundedCornerShape(12.dp)).background(Color(0xFF34C759)).clickable(enabled = interactive, role = Role.Button, onClick = onGo), contentAlignment = Alignment.Center) {
                    BasicText("GO", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 19.sp, fontWeight = FontWeight.Bold, color = Color.White))
                }
            }
        }
        if (active) route.elevation?.let { profile ->
            Spacer(Modifier.height(10.dp))
            RouteElevationChart(profile.samples, foreground, Modifier.fillMaxWidth().height(40.dp))
        }
        if (mode == TravelMode.Transit || expanded) {
            Spacer(Modifier.height(10.dp))
            if (route.steps.isEmpty()) BasicText("Route details unavailable", style = TextStyle(fontSize = 15.sp, color = secondary))
            route.steps.forEach { step ->
                val title = listOfNotNull(step.departure, step.line, step.instruction.takeIf { it != step.line && it.isNotBlank() }).joinToString(" · ")
                BasicText(title, Modifier.padding(top = 8.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = foreground))
                step.stops?.let { BasicText(it, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 14.sp, color = secondary)) }
            }
        }
    }
}

/** Purpose/Visual: first-repository elevation trace, full-width line and translucent fill below it.
 * Invocation: Walk/Cycle cards with real samples. Contract: requires finite data; normalizes only chart
 * scale, preserving actual samples and flat terrain. No networking or animation loop in composition.
 * Verification: source parity with reference ElevationChart; rendering pending. */
@Composable
private fun RouteElevationChart(samples: List<Double>, color: Color, modifier: Modifier) {
    if (samples.size < 2 || samples.any { !it.isFinite() }) return
    Canvas(modifier) {
        val min = samples.min(); val range = (samples.max() - min).coerceAtLeast(1.0)
        val path = Path()
        samples.forEachIndexed { index, value ->
            val x = index.toFloat() / samples.lastIndex * size.width
            val y = (size.height - (value - min) / range * (size.height - 2.dp.toPx())).toFloat()
            if (index == 0) path.moveTo(x, y) else path.lineTo(x, y)
        }
        val area = Path().apply { addPath(path); lineTo(size.width, size.height); lineTo(0f, size.height); close() }
        drawPath(area, color.copy(alpha = 0.15f))
        drawPath(path, color, style = Stroke(2.dp.toPx()))
    }
}
