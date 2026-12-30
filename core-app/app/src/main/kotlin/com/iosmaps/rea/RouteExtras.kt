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
import java.time.Instant
import java.time.LocalTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import kotlin.math.roundToInt

/** Climb of a walk or a ride from Apple: heights in metres at even distances along the route, and the metres that go up. */
data class RouteElevation(val samples: List<Double>, val ascentMeters: Double)
/** One line of the list under a route: Apple's sentence, below it [note] (stations, or how far to walk), before it the departure of a train or bus. */
data class RouteStepDetail(val instruction: String, val note: String? = null, val departure: String? = null)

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
    val eta = (if (route.arrivesAtMs > 0) Instant.ofEpochMilli(route.arrivesAtMs).atZone(ZoneId.systemDefault()).toLocalTime() else LocalTime.now().plusSeconds(route.seconds))
        .format(DateTimeFormatter.ofPattern("h:mm a"))
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(bg).clickable(enabled = interactive, onClick = onSelect).padding(18.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                BasicText(durationText(route.seconds), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 26.sp, fontWeight = FontWeight.Bold, color = foreground))
                BasicText("$eta ETA · ${DistanceUnits.format(route.meters.toDouble())}", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = secondary))
                if (active) {
                    val elevation = route.elevation
                    val climb = elevation?.let { ((it.ascentMeters * if (DistanceUnits.imperial()) 3.28084 else 1.0).roundToInt()).toString() + if (DistanceUnits.imperial()) " ft climb" else " m climb" }
                    BasicText(climb ?: "Elevation unavailable", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = secondary))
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
                val title = listOfNotNull(step.departure, step.instruction).joinToString(" · ")
                BasicText(title, Modifier.padding(top = 8.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = foreground))
                step.note?.let { BasicText(it, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 14.sp, color = secondary)) }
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
