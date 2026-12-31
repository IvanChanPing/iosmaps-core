package com.iosmaps.rea

import com.iosmaps.core.R
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.res.painterResource
import androidx.compose.foundation.Image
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
data class RouteElevation(val samples: List<Double>, val ascentMeters: Double, /** heights the chart spans at least, so that a flat way looks flat */ val low: Double = 0.0, val high: Double = 0.0)

/** Purpose: add the original Walk/Cycle blue selected card, real climb chart and expandable step details.
 * Invocation: RouteRow, walk and cycle only; public transport has its own card (TransitRoutes.kt).
 * Contract: profile absence is explicit, never a made-up flat chart or bike-lane claim. The words for the climb are
 * Apple's when it sends any ("Gentle hill"), else the climb in feet or metres. Small chart at the left as on the iPhone.
 * Visual: blue selected/appearance-colored alternate cards, contrasting chart, green GO only for Walk/Cycle.
 * Verification: source comparison and syntax only; actual Compose layout/input remains unverified. */
@Composable
internal fun ModeRouteCard(route: RouteOption, selected: Boolean, interactive: Boolean, onSelect: () -> Unit, onAdvisories: () -> Unit, onGo: () -> Unit) {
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
                val climb = route.elevation?.let { ((it.ascentMeters * if (DistanceUnits.imperial()) 3.28084 else 1.0).roundToInt()).toString() + if (DistanceUnits.imperial()) " ft climb" else " m climb" }
                BasicText(route.hills.ifBlank { climb ?: "Elevation unavailable" }, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = secondary))
            }
            Box(Modifier.size(36.dp).clip(CircleShape).clickable(enabled = interactive, role = Role.Button) { expanded = !expanded }, contentAlignment = Alignment.Center) {
                BasicText(if (expanded) "−" else "ⓘ", style = TextStyle(fontSize = 22.sp, color = foreground))
            }
            if (selected) {
                Spacer(Modifier.width(8.dp))
                Box(Modifier.size(64.dp, 48.dp).clip(RoundedCornerShape(12.dp)).background(Color(0xFF34C759)).clickable(enabled = interactive, role = Role.Button, onClick = onGo), contentAlignment = Alignment.Center) {
                    BasicText("GO", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 19.sp, fontWeight = FontWeight.Bold, color = Color.White))
                }
            }
        }
        route.elevation?.let { profile ->
            Spacer(Modifier.height(10.dp))
            RouteElevationChart(profile, secondary, Modifier.size(76.dp, 24.dp))
        }
        RouteNotices(route, secondary, if (selected) Color.White else Color(0xFF007AFF)) { if (interactive) onAdvisories() }
        Unfold(expanded) {
            Column(Modifier.padding(top = 10.dp)) {
                if (route.steps.isEmpty()) BasicText("Route details unavailable", style = TextStyle(fontSize = 15.sp, color = secondary))
                route.steps.forEach { BasicText(it, Modifier.padding(top = 8.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = foreground)) }
            }
        }
    }
}

/** routeNotices: what Apple says about this route, one row each as on the iPhone: green $ (tolls, congestion charge), blue bicycle (bike lanes), yellow ! (warnings).
 * "More" opens the texts behind it. Without such rows, but with warnings: their name or number. */
@Composable
internal fun RouteNotices(route: RouteOption, color: Color, link: Color, onAdvisories: () -> Unit) {
    val rows = route.notices.ifEmpty { if (route.warnings.isEmpty()) emptyList() else listOf(RouteNotice(if (route.warnings.size == 1) route.warnings[0].title else "${route.warnings.size} advisories", 0, true)) }
    rows.forEach { n ->
        val words = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = color)
        Row(Modifier.padding(top = 8.dp).then(if (n.more) Modifier.clickable(role = Role.Button, onClick = onAdvisories) else Modifier), verticalAlignment = Alignment.CenterVertically) {
            when (n.kind) {
                3 -> Box(Modifier.size(18.dp).clip(CircleShape).background(MONEY), contentAlignment = Alignment.Center) { BasicText("$", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 12.sp, fontWeight = FontWeight.Bold, color = Color.White)) }
                6 -> { val onBlue = link == Color.White   // the selected card is blue itself
                    Box(Modifier.size(18.dp).clip(CircleShape).background(if (onBlue) Color.White else Color(0xFF0A84FF)), contentAlignment = Alignment.Center) { Image(painterResource(R.drawable.sf_bicycle), null, Modifier.width(13.dp), colorFilter = ColorFilter.tint(if (onBlue) Color(0xFF007AFF) else Color.White)) } }
                else -> WarningBadge(18f)
            }
            BasicText(n.text, Modifier.weight(1f, fill = false).padding(start = 8.dp), style = words)
            if (n.more) BasicText("More", Modifier.padding(start = 5.dp), style = words.copy(fontWeight = FontWeight.SemiBold, color = link))
        }
    }
}
private val MONEY = Color(0xFF2FA866)

/** Purpose/Visual: first-repository elevation trace, line and translucent fill below it.
 * Invocation: Walk/Cycle cards with real samples. Contract: requires finite data; normalizes only chart
 * scale, preserving actual samples and flat terrain. No networking or animation loop in composition.
 * Verification: source parity with reference ElevationChart; rendering pending. */
@Composable
private fun RouteElevationChart(profile: RouteElevation, color: Color, modifier: Modifier) {
    val samples = profile.samples
    if (samples.size < 2 || samples.any { !it.isFinite() }) return
    Canvas(modifier) {
        val given = profile.high > profile.low
        val min = if (given) minOf(samples.min(), profile.low) else samples.min(); val range = ((if (given) maxOf(samples.max(), profile.high) else samples.max()) - min).coerceAtLeast(1.0)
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
