package com.iosmaps.rea

import androidx.lifecycle.repeatOnLifecycle

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.example.applemaps.map.TransitDeparture
import com.example.applemaps.map.TransitDetails
import com.example.applemaps.map.TransitDirection
import com.example.applemaps.map.TransitGroup
import com.example.applemaps.map.TransitIncident
import com.example.applemaps.map.TransitShield
import com.example.applemaps.map.TripStop
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale

/**
 * TransitDepartures — iOS transit station screens (user 2026-12-07 "Transit", look from Codex sim captures
 * simrc-2379/2381/2383 station card, 2397/2399 line sheet, 2403 Advisories; NOTES.md maps-ui-20261206).
 *  - transitDeparturesSection: card section "Departures": one white box per line ("6 Train") with its round line badge,
 *    rows "Downtown to Brooklyn Bridge–City Hall   Now, 6 min ((·" (countdown + green live-signal icon), or one row
 *    "Service resumes 1:00 AM" / "Service resumes tomorrow" when nothing leaves in Apple's countdown window; then
 *    "Transit information provided by <operator>" (operator in blue).
 *  - transitLineSheet: tap a row -> bottom sheet with badge + "6 Train" + direction, "Upcoming Departures" + "Every 9 min",
 *    sideways time chips ("4 min" + live icon over "On-time" green / "Delays" red), yellow incidents banner -> Advisories.
 *    Then "Stops" (TripStops): the way of the chosen train, from a request of its own (IosPlaceSearch.tripStops).
 *  - transitAdvisoriesSheet: "3 Advisories" full sheet, one white card per alert (yellow ! badge, title, "Last updated:
 *    12/06/2026, 1:44 AM", full text with links in blue).
 * Data: Place.transit (ApplePlaceClient.parseTransit). Countdowns tick every 15 s from the device clock; the data itself
 * is not refreshed while the card stays open (Apple ttl 30 s) — reopen the card for fresh times.
 * Logs (auto-uploaded DiagLog): "transit card groups=..", "transit line open ..", "transit advisories open ..".
 * Verification: compile only; on-device look and the Google-station -> Apple-station match are UNVERIFIED.
 */

private val TransitText get() = if (MapsAppearance.night) Color.White else Color(0xFF1D1D1F)
private val TransitMuted get() = MapsAppearance.secondary
private val TransitLink = Color(0xFF007AFF)
private val TransitLive = Color(0xFF34C759)
private val TransitDelay = Color(0xFFFF3B30)
private val TransitTile get() = if (MapsAppearance.night) Color.White.copy(alpha = 0.08f) else Color.White.copy(alpha = LiveTune.platterTileAlpha)
private val TransitSheetFill get() = if (MapsAppearance.night) Color(0xFF1C1C1E) else Color(0xFFF2F2F7)

private fun ts(size: Float, color: Color = TransitText, weight: FontWeight = FontWeight.Normal) =
    TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color, fontWeight = weight)

/** Departures still ahead (missed by under 30 s still count), soonest first. */
private fun upcoming(d: TransitDirection, now: Long) = d.departures.filter { !it.canceled && it.timeMs >= now - 30_000 }

/** iOS countdown text: "Now, 6 min" / "7, 15 min" / "Now" (first two departures). */
private fun countdown(deps: List<TransitDeparture>, now: Long): String {
    val mins = deps.take(2).map { ((it.timeMs - now) / 60_000).coerceAtLeast(0) }
    if (mins.isEmpty()) return ""
    val parts = mins.map { if (it < 1) "Now" else it.toString() }
    return if (mins.last() < 1) parts.joinToString(", ") else parts.joinToString(", ") + " min"
}

private fun liveColor(d: TransitDeparture?): Color? = when (d?.status) {
    "ON_TIME" -> TransitLive
    "DELAYS", "DELAYED" -> TransitDelay
    else -> if (d?.liveMs != null) TransitLive else null
}

/** "Service resumes 1:00 AM" (same day) / "Service resumes tomorrow" (later day), in the station's time zone. */
private fun resumesText(t: TransitDetails, group: TransitGroup, now: Long): String? {
    val next = group.directions.flatMap { upcoming(it, now) }.minOfOrNull { it.timeMs } ?: return null
    val zone = runCatching { ZoneId.of(t.timezone) }.getOrDefault(ZoneId.systemDefault())
    val at = Instant.ofEpochMilli(next).atZone(zone)
    val today = Instant.ofEpochMilli(now).atZone(zone).toLocalDate()
    return if (at.toLocalDate() == today) "Service resumes " + at.format(DateTimeFormatter.ofPattern("h:mm a", Locale.US))
    else "Service resumes tomorrow"
}

@Composable
internal fun rememberNow(): Long {
    val now by produceState(System.currentTimeMillis()) { while (true) { delay(15_000); value = System.currentTimeMillis() } }
    return now
}

/** transitLineBadge — round coloured line badge with the white line letter/number; express lines are a diamond (6 Express). */
@Composable
internal fun TransitBadge(shield: TransitShield?, sizeDp: Float) {
    if (shield == null) return
    val fill = shield.color?.let { Color(it) } ?: Color(0xFF8E8E93)
    Box(Modifier.size(sizeDp.dp), contentAlignment = Alignment.Center) {
        if (shield.express) Box(Modifier.size((sizeDp * 0.74f).dp).rotate(45f).clip(RoundedCornerShape((sizeDp * 0.08f).dp)).background(fill))
        else Box(Modifier.size(sizeDp.dp).clip(CircleShape).background(fill))
        BasicText(shield.text, style = ts(sizeDp * 0.6f, Color.White, FontWeight.Bold))
    }
}

/** liveSignalIcon — small dot with two arcs opening up-right (iOS "dot.radiowaves.up.forward"): green live / red delayed. */
@Composable
internal fun LiveIcon(color: Color, sizeDp: Float) {
    Canvas(Modifier.size(sizeDp.dp)) {
        val w = size.width
        val c = Offset(w * 0.22f, w * 0.78f)
        drawCircle(color, radius = w * 0.1f, center = c)
        val stroke = Stroke(width = w * 0.11f, cap = StrokeCap.Round)
        for (r in listOf(0.38f, 0.66f)) {
            val rad = w * r
            drawArc(color, startAngle = -90f, sweepAngle = 90f, useCenter = false,
                topLeft = Offset(c.x - rad, c.y - rad), size = Size(rad * 2, rad * 2), style = stroke)
        }
    }
}

/** transitDeparturesSection — "Departures" title, one white box per line, provider credit; rows open the line sheet.
 * While the selected card is STARTED, the existing store refetches expired departures without replacing its photos.
 * Rust TTL and Kotlin syntax checked; actual feed renewal and line-sheet rendering need Android runtime checks. */
@Composable
internal fun TransitDeparturesSection(t: TransitDetails, station: Pair<Double, Double>, place: PlaceResult) {
    val now = rememberNow()
    val owner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    // The existing countdown is a view clock, not a feed refresh. Stop polling when this card leaves composition.
    LaunchedEffect(place.id, owner) {
        owner.lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
            while (true) { PlaceDetailsStore.refreshTransit(place); delay(30_000) }
        }
    }
    var openLine by remember(place.id) { mutableStateOf<Pair<TransitGroup, TransitDirection>?>(null) }
    LaunchedEffect(t) { DiagLog.post("transit card groups=${t.groups.size} dirs=${t.groups.sumOf { it.directions.size }} incidents=${t.incidents.size} window=${t.windowSec}") }
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(LiveTune.transitBoxGap.dp)) {
        BasicText("Departures", Modifier.padding(top = 10.dp, bottom = 2.dp), style = ts(LiveTune.platterTitleSize, weight = FontWeight.SemiBold))
        t.groups.forEach { g ->
            // transitLineBox — white rounded box: badge + "6 Train" header, then direction rows
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(LiveTune.platterCorner.dp)).background(TransitTile)
                .padding(horizontal = LiveTune.transitBoxPadH.dp, vertical = LiveTune.transitBoxPadV.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    TransitBadge(g.shield, LiveTune.transitBadgeDp)
                    Spacer(Modifier.width(8.dp))
                    BasicText(g.title, style = ts(LiveTune.transitHeaderSize, weight = FontWeight.SemiBold))
                }
                val window = now + t.windowSec * 1000
                val live = g.directions.filter { d -> upcoming(d, now).any { it.timeMs <= window } }
                if (live.isEmpty()) {
                    resumesText(t, g, now)?.let { BasicText(it, Modifier.padding(top = LiveTune.transitRowGap.dp), style = ts(LiveTune.transitRowSize)) }
                } else live.forEach { d ->
                    val deps = upcoming(d, now)
                    // transitDirectionRow — "Downtown to …" on the left, "Now, 6 min" + live icon on the right
                    Row(Modifier.fillMaxWidth().clickable { openLine = g to d; DiagLog.post("transit line open \"${g.title}\" \"${d.name}\"") }
                        .padding(top = LiveTune.transitRowGap.dp), verticalAlignment = Alignment.Top) {
                        BasicText(d.name, Modifier.weight(1f), style = ts(LiveTune.transitRowSize))
                        Spacer(Modifier.width(12.dp))
                        BasicText(countdown(deps, now), style = ts(LiveTune.transitRowSize))
                        liveColor(deps.firstOrNull())?.let { Spacer(Modifier.width(3.dp)); LiveIcon(it, LiveTune.transitLiveDp) }
                    }
                }
            }
        }
        t.provider?.let { p ->
            // transitProviderCredit — small grey "Transit information provided by" + operator name in blue
            BasicText(buildAnnotatedString {
                append("Transit information provided by ")
                withStyle(SpanStyle(color = TransitLink)) { append(p) }
            }, Modifier.padding(horizontal = 4.dp), style = ts(LiveTune.transitCreditSize, TransitMuted))
        }
    }
    openLine?.let { (group, row) ->   // the same row in the newest data, so that a refresh does not close the card
        val (g, d) = t.groups.firstNotNullOfOrNull { g -> g.directions.firstOrNull { it.lineMuid == row.lineMuid && it.stopId == row.stopId && it.name == row.name }?.let { g to it } } ?: (group to row)
        TransitLineSheet(t, g, d, station) { openLine = null }
    }
}

/** Shared bottom sheet frame: no platform dim, slides up (tween), tap outside / back closes. */
@Composable
internal fun TransitSheet(fullHeight: Boolean, onDismiss: () -> Unit, content: @Composable ColumnScope.(close: () -> Unit) -> Unit) {
    val anim = remember { Animatable(0f) }
    val scope = rememberCoroutineScope()
    var closing by remember { mutableStateOf(false) }
    val close: () -> Unit = { if (!closing) { closing = true; scope.launch { anim.animateTo(0f, tween(LiveTune.transitSheetCloseMs, easing = FastOutSlowInEasing)); onDismiss() } } }
    LaunchedEffect(Unit) { anim.animateTo(1f, tween(LiveTune.transitSheetOpenMs, easing = FastOutSlowInEasing)) }
    Dialog(onDismissRequest = close, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        // iOS line/advisory sheets leave the map undimmed (sim 2397/2403); same window setup as PlaceSetupSheet
        val window = (androidx.compose.ui.platform.LocalView.current.parent as? androidx.compose.ui.window.DialogWindowProvider)?.window
        SideEffect { window?.run { setDimAmount(0f); clearFlags(android.view.WindowManager.LayoutParams.FLAG_DIM_BEHIND); setWindowAnimations(0) } }
        Box(Modifier.fillMaxSize().clickable(interactionSource = null, indication = null, onClick = close), contentAlignment = Alignment.BottomCenter) {
            Column(Modifier.fillMaxWidth().then(if (fullHeight) Modifier.fillMaxHeight() else Modifier).statusBarsPadding().padding(top = 11.dp)
                .graphicsLayer { translationY = (1f - anim.value) * size.height }
                .clip(RoundedCornerShape(topStart = LiveTune.transitSheetCorner.dp, topEnd = LiveTune.transitSheetCorner.dp))
                .background(TransitSheetFill).clickable(interactionSource = null, indication = null) {}
                .navigationBarsPadding().padding(bottom = 16.dp)) { content(close) }
        }
    }
}

/** sheetCloseButton — grey round X at the top right. */
@Composable
internal fun CloseX(onClose: () -> Unit) {
    Box(Modifier.size(32.dp).clip(CircleShape).background(MapsAppearance.foreground.copy(alpha = 0.08f)).clickable(onClick = onClose),
        contentAlignment = Alignment.Center) { BasicText("✕", style = ts(15f, TransitMuted, FontWeight.SemiBold)) }
}

/** transitLineSheet — the iOS line card for one direction (see file header). */
@Composable
internal fun TransitLineSheet(t: TransitDetails, g: TransitGroup, d: TransitDirection, station: Pair<Double, Double>, fullHeight: Boolean = false /* true over another page */, onDismiss: () -> Unit) {
    val now = rememberNow()
    // Selected departure: the tapped chip, else the next one leaving (iOS). Its live train shows on the map (LiveTrain).
    val deps = upcoming(d, now)
    var picked by remember { mutableStateOf<TransitDeparture?>(null) }
    val selected = picked?.let { p -> deps.firstOrNull { it == p || p.tripId != null && it.tripId == p.tripId } } ?: deps.firstOrNull()
    LaunchedEffect(selected?.tripId) { LiveTrain.trip = selected?.tripId?.let { LiveTrain.Trip(it, d.shield ?: g.shield, station) } }
    DisposableEffect(Unit) { onDispose { LiveTrain.trip = null } }
    var stops by remember { mutableStateOf<List<TripStop>>(emptyList()) }
    LaunchedEffect(selected?.tripId) {
        val trip = selected?.tripId; val stop = d.stopId
        stops = if (trip == null || stop == null) emptyList() else kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
            runCatching { com.example.applemaps.map.IosPlaceSearch.tripStops(trip, stop) }.onFailure { DiagLog.post("transit stops failed ${it.javaClass.simpleName} ${it.message}") }.getOrDefault(emptyList()) }
        DiagLog.post("transit stops trip=$trip stop=${stop != null} n=${stops.size} here=${stops.indexOfFirst { it.id == stop }}")
    }
    DisposableEffect(d.lineMuid) { MapLine.sheet(d.lineMuid); onDispose { MapLine.sheet(null) } }   // Transit map: this line in colour, the others grey
    var showAdvisories by remember { mutableStateOf(false) }
    val incidents = t.incidents.filter { d.lineMuid in it.lineMuids }.ifEmpty { t.incidents.filter { it.lineMuids.isEmpty() } }
    TransitSheet(fullHeight, onDismiss) { close ->
        // lineSheetHeader — big badge, "6 Train" bold, direction underneath, X at right
        Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 18.dp), verticalAlignment = Alignment.Top) {
            TransitBadge(d.shield ?: g.shield, 40f)
            Spacer(Modifier.width(10.dp))
            Column(Modifier.weight(1f)) {
                BasicText(g.title, style = ts(22f, weight = FontWeight.Bold))
                BasicText(d.name, style = ts(15f, TransitMuted))
            }
            CloseX(close)
        }
        Column(Modifier.fillMaxWidth().weight(1f, fill = fullHeight).verticalScroll(rememberScrollState())) {
        Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            BasicText("Upcoming Departures", Modifier.weight(1f), style = ts(20f, weight = FontWeight.SemiBold))
            d.frequency?.let { BasicText(it, style = ts(15f, TransitMuted)) }
        }
        // departureChips — sideways rounded chips: "4 min" + live icon over a coloured status word; selected chip shaded
        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            deps.forEach { dep ->
                val mins = ((dep.timeMs - now) / 60_000).coerceAtLeast(0)
                Column(Modifier.clip(RoundedCornerShape(12.dp)).background(if (dep == selected) MapsAppearance.foreground.copy(alpha = 0.09f) else TransitTile)
                    .clickable { picked = dep; DiagLog.post("transit departure pick trip=${dep.tripId}") }
                    .padding(horizontal = 14.dp, vertical = 8.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        BasicText(if (mins < 1) "Now" else "$mins min", style = ts(17f, weight = FontWeight.SemiBold))
                        liveColor(dep)?.let { Spacer(Modifier.width(3.dp)); LiveIcon(it, 12f) }
                    }
                    val word = dep.statusText ?: if (dep.liveMs == null) "Scheduled" else null
                    word?.let { BasicText(it, style = ts(13f, liveColor(dep) ?: TransitMuted)) }
                }
            }
        }
        if (incidents.isNotEmpty()) {
            // incidentsBanner — pale yellow rounded row: yellow warning badge, "Multiple incidents" / alert title, "33m ago"
            Row(Modifier.fillMaxWidth().padding(16.dp).clip(RoundedCornerShape(14.dp))
                .background(Color(0xFFFFCC00).copy(alpha = if (MapsAppearance.night) 0.18f else 0.16f))
                .clickable { showAdvisories = true; DiagLog.post("transit advisories open n=${incidents.size}") }
                .padding(14.dp), verticalAlignment = Alignment.CenterVertically) {
                WarningBadge(22f)
                Spacer(Modifier.width(10.dp))
                BasicText(if (incidents.size > 1) "Multiple incidents" else incidents[0].title, Modifier.weight(1f), style = ts(15f, weight = FontWeight.SemiBold))
                incidents.mapNotNull { it.updatedMs }.maxOrNull()?.let { BasicText(ago(it, now), style = ts(13f, TransitMuted)) }
            }
        }
        TripStops(stops, d, g, t.timezone)
        }
    }
    if (showAdvisories) TransitAdvisoriesSheet(incidents) { showAdvisories = false }
}

/** tripStops — "Stops" of the line card, as on the iPhone (simulator picture tr2-more, 2026-12-30): "14 previous stops", the stop before this station
 * in grey, this station with the train's disc, the next one, "10 additional stops"; each with its time and the other lines there. "More" or a tap on
 * a dotted row shows them all. OURS: "Less" folds them again; what the iPhone's More opens was not seen. Nothing when Apple sends no stops. */
@Composable
private fun TripStops(stops: List<TripStop>, d: TransitDirection, g: TransitGroup, timezone: String) {
    if (stops.isEmpty()) return
    var all by remember { mutableStateOf(false) }
    val clock = remember(timezone) { DateTimeFormatter.ofPattern("h:mm a", Locale.US).withZone(runCatching { ZoneId.of(timezone) }.getOrDefault(ZoneId.systemDefault())) }
    val here = stops.indexOfFirst { it.id == d.stopId }
    val first = if (here < 0) 0 else (here - 1).coerceAtLeast(0)                     // the rows that always show; all of them when this station is not among them
    val last = if (here < 0) stops.lastIndex else (here + 1).coerceAtMost(stops.lastIndex)
    val color = (d.shield ?: g.shield)?.color?.let { Color(it) } ?: Color(0xFF8E8E93)
    val passed = TransitMuted.copy(alpha = 0.45f)
    val tram = androidx.compose.ui.res.painterResource(com.iosmaps.core.R.drawable.sf_tram_fill)
    Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText("Stops", Modifier.weight(1f), style = ts(20f, weight = FontWeight.SemiBold))
        if (first > 0 || last < stops.lastIndex) BasicText(if (all) "Less" else "More", Modifier.clickable { all = !all }.padding(start = 12.dp), style = ts(16f, TransitLink))
    }
    Column(Modifier.padding(horizontal = 16.dp).fillMaxWidth().clip(RoundedCornerShape(LiveTune.platterCorner.dp)).background(if (MapsAppearance.night) Color(0xFF2C2C2E) else Color.White).padding(horizontal = 16.dp, vertical = 8.dp)) {
        @Composable fun stop(i: Int) {
            val s = stops[i]; val before = i < here; val line = if (before) passed else color
            RideRow(line, if (i == here) RideMark.Here else RideMark.Stop, above = if (i == 0) Color.Transparent else if (i <= here) passed else line,
                below = if (i == stops.lastIndex) Color.Transparent else line, icon = tram.takeIf { g.title.contains("train", ignoreCase = true) }) {
                Row(Modifier.fillMaxWidth().padding(bottom = if (s.shields.isEmpty()) 8.dp else 0.dp)) {
                    BasicText(s.name, Modifier.weight(1f), style = ts(17f, if (before) TransitMuted else TransitText, if (before) FontWeight.Normal else FontWeight.SemiBold))
                    s.timeMs?.let { BasicText(clock.format(Instant.ofEpochMilli(it)), Modifier.padding(start = 8.dp), style = ts(16f, if (before) TransitMuted else TransitText)) }
                }
                if (s.shields.isNotEmpty()) Row(Modifier.padding(top = 4.dp, bottom = 8.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) { s.shields.forEach { TransitBadge(it, 14f) } }
            }
        }
        @Composable fun folded(n: Int, word: String) = Unfold(!all && n > 0) {
            RideRow(passed, RideMark.Dots) { BasicText("$n $word ${if (n == 1) "stop" else "stops"}", Modifier.fillMaxWidth().clickable { all = true }.padding(vertical = 4.dp), style = ts(17f, TransitMuted)) }
        }
        folded(first, "previous")
        if (first > 0) Unfold(all) { Column { for (i in 0 until first) stop(i) } }
        for (i in first..last) stop(i)
        if (last < stops.lastIndex) Unfold(all) { Column { for (i in last + 1..stops.lastIndex) stop(i) } }
        folded(stops.lastIndex - last, "additional")
    }
}

private fun ago(ms: Long, now: Long): String {
    val m = ((now - ms) / 60_000).coerceAtLeast(0)
    return when { m < 60 -> "${m}m ago"; m < 48 * 60 -> "${m / 60}h ago"; else -> "${m / 1440}d ago" }
}

/** warningBadge — yellow circle with a black "!" (iOS incident glyph stand-in). */
@Composable
internal fun WarningBadge(sizeDp: Float) {
    Box(Modifier.size(sizeDp.dp).clip(CircleShape).background(Color(0xFFFFCC00)), contentAlignment = Alignment.Center) {
        BasicText("!", style = ts(sizeDp * 0.62f, Color.Black, FontWeight.Bold))
    }
}

/** transitAdvisoriesSheet — "N Advisories" with one white card per alert (see file header). */
@Composable
internal fun TransitAdvisoriesSheet(incidents: List<TransitIncident>, onDismiss: () -> Unit) {
    val uri = LocalUriHandler.current
    val fmt = remember { DateTimeFormatter.ofPattern("MM/dd/yyyy, h:mm a", Locale.US).withZone(ZoneId.systemDefault()) }
    TransitSheet(fullHeight = true, onDismiss = onDismiss) { close ->
        Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 18.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            BasicText(if (incidents.size == 1) "1 Advisory" else "${incidents.size} Advisories", Modifier.weight(1f), style = ts(28f, weight = FontWeight.Bold))
            CloseX(close)
        }
        Column(Modifier.fillMaxWidth().weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            incidents.forEach { inc ->
                // advisoryCard — white rounded card: badge + bold title + grey "Last updated", then the full text
                Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(if (MapsAppearance.night) Color(0xFF2C2C2E) else Color.White).padding(14.dp)) {
                    Row(verticalAlignment = Alignment.Top) {
                        WarningBadge(28f)
                        Spacer(Modifier.width(12.dp))
                        Column {
                            BasicText(inc.title, style = ts(17f, weight = FontWeight.SemiBold))
                            inc.updatedMs?.let { BasicText("Last updated: " + fmt.format(Instant.ofEpochMilli(it)), style = ts(14f, TransitMuted)) }
                        }
                    }
                    val body = inc.details ?: inc.message
                    body?.let { text ->
                        val url = Regex("""https?://\S+""").find(text)?.value
                        BasicText(buildAnnotatedString {
                            if (url == null) append(text) else {
                                append(text.substringBefore(url)); withStyle(SpanStyle(color = TransitLink)) { append(url) }; append(text.substringAfter(url))
                            }
                        }, Modifier.padding(top = 10.dp).then(if (url != null) Modifier.clickable { runCatching { uri.openUri(url) } } else Modifier),
                            style = ts(17f).copy(lineHeight = 22.sp))
                    }
                }
            }
        }
    }
}

/**
 * MapLine — the train or bus line highlighted on the Transit map (owner list item 9; iOS TransitLogic::setSelectedLines). Main thread.
 * A tap within 10 points of a track selects a line (iOS), the nearest first; the others on the same track are badges on the card (OURS: which
 * line iOS takes there is not known). The station's line sheet highlights its own line while it is open.
 * Logs: core "map line tap", "transit line select". Verification: host check of the hit test; the look on a phone is UNVERIFIED.
 */
internal object MapLine {
    data class Line(val muid: Long, val color: Int, val badge: String, val name: String, val system: String)

    /** Lines on the tapped track, nearest first; empty = no card. */
    var lines by mutableStateOf<List<Line>>(emptyList()); private set
    var picked by mutableStateOf<Line?>(null); private set
    private var ofSheet: Long? = null

    private fun rows(bytes: ByteArray?) = bytes?.toString(Charsets.UTF_8)?.lines().orEmpty().mapNotNull { row ->
        val f = row.split('\t')
        if (f.size != 5) null else Line(f[0].toULong().toLong(), f[1].toLong().toInt(), f[2], f[3], f[4])
    }

    fun tap(x: Float, y: Float): Boolean {
        val hit = rows(com.iosmaps.core.NativeCore.transitLinesAt(x, y))
        if (hit.isEmpty()) { close(); return false }
        return open(hit)
    }

    /** A badge under a stop's name ("M15"): that line is drawn on the map and its card opens, in place of an open place card. */
    fun tapBadge(x: Float, y: Float): Boolean {
        val hit = rows(com.iosmaps.core.NativeCore.transitBadgeAt(x, y))
        if (hit.isEmpty()) return false
        if (PlaceSearch.selectedId != null) PlaceSearch.deselect()
        return open(hit)
    }

    private fun open(hit: List<Line>): Boolean {
        MapIncident.close()
        lines = hit
        pick(hit[0])
        return true
    }

    fun pick(line: Line) { picked = line; show() }

    fun close() { if (picked != null) { lines = emptyList(); picked = null; show() } }

    /** Invocation: TransitLineSheet, with Apple's line id while it is open, then null. */
    fun sheet(lineMuid: String?) { ofSheet = lineMuid?.toULongOrNull()?.toLong(); show() }

    private fun show() { com.iosmaps.core.NativeCore.selectTransitLine(ofSheet ?: picked?.muid ?: 0L) }
}

/** A line's badge: its colour with its letter or number, round, wider for longer texts; a plain dot of its colour without one. */
@Composable
internal fun LineMark(line: MapLine.Line, sizeDp: Float) {
    val fill = Color(line.color)
    if (line.badge.isBlank()) Box(Modifier.size(sizeDp.dp), contentAlignment = Alignment.Center) { Box(Modifier.size((sizeDp * 0.55f).dp).clip(CircleShape).background(fill)) }
    else Box(Modifier.height(sizeDp.dp).widthIn(min = sizeDp.dp).clip(CircleShape).background(fill).padding(horizontal = if (line.badge.length > 1) (sizeDp * 0.25f).dp else 0.dp), contentAlignment = Alignment.Center) {
        val light = 0.299f * fill.red + 0.587f * fill.green + 0.114f * fill.blue > 0.72f
        BasicText(line.badge, style = ts(sizeDp * if (line.badge.length > 2) 0.45f else 0.6f, if (light) Color.Black else Color.White, FontWeight.Bold), maxLines = 1)
    }
}

/** mapCard — frame of a small card at the bottom of the map: slides in and out (tween), Back closes it; the map above stays free to move.
 *  [item] null = closed; the last one is still drawn while the card slides away. */
@Composable
private fun <T : Any> MapCard(item: T?, modifier: Modifier, onClose: () -> Unit, content: @Composable ColumnScope.(T) -> Unit) {
    var last by remember { mutableStateOf<T?>(null) }
    val anim = remember { Animatable(0f) }
    LaunchedEffect(item) {
        if (item != null) { last = item; anim.animateTo(1f, tween(LiveTune.transitSheetOpenMs, easing = FastOutSlowInEasing)) }
        else { anim.animateTo(0f, tween(LiveTune.transitSheetCloseMs, easing = FastOutSlowInEasing)); last = null }
    }
    // A place card or directions take the card's room.
    LaunchedEffect(PlaceSearch.selectedId, Directions.place) { if (PlaceSearch.selectedId != null || Directions.place != null) onClose() }
    androidx.activity.compose.BackHandler(enabled = item != null, onBack = onClose)
    val shown = last ?: return
    Column(modifier.fillMaxWidth().graphicsLayer { translationY = (1f - anim.value) * size.height }
        .clip(RoundedCornerShape(topStart = LiveTune.transitSheetCorner.dp, topEnd = LiveTune.transitSheetCorner.dp))
        .background(TransitSheetFill).clickable(interactionSource = null, indication = null) {}
        .navigationBarsPadding().padding(start = 16.dp, end = 16.dp, top = 18.dp, bottom = 16.dp)) { content(shown) }
}

/** mapLineCard — the tapped line at the bottom of the Transit map: badge, name, operator, X. */
@Composable
internal fun MapLineCard(modifier: Modifier) = MapCard(MapLine.picked?.let { it to MapLine.lines }, modifier, MapLine::close) { (shown, row) ->
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        LineMark(shown, 40f)
        Spacer(Modifier.width(10.dp))
        Column(Modifier.weight(1f)) {
            val title = shown.name.ifBlank { listOf(shown.badge, shown.system).filter(String::isNotBlank).joinToString(" ") }.ifBlank { "Line" }
            BasicText(title, style = ts(22f, weight = FontWeight.Bold))
            if (shown.name.isNotBlank() && shown.system.isNotBlank()) BasicText(shown.system, style = ts(15f, TransitMuted))
        }
        CloseX { MapLine.close() }
    }
    // sameTrackLines — the other lines on this track; a tap moves the highlight
    if (row.size > 1) Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        row.forEach { l ->
            Box(Modifier.clip(RoundedCornerShape(12.dp)).background(if (l == shown) MapsAppearance.foreground.copy(alpha = 0.09f) else TransitTile)
                .clickable { MapLine.pick(l) }.padding(8.dp)) { LineMark(l, 28f) }
        }
    }
}

/**
 * MapIncident — the accident, roadwork or closure whose icon was tapped on the map (owner list item 8). Main thread.
 * What the card says is read from iOS 24B156 (Maps.app configureHeaderView / configureDetailsView:withTrafficIncidentFeature: 0x1004f22e8,
 * 0x1004f261c): icon, title, street, X; below them Apple's details and "Last updated: .. at ..", only when there are details.
 * OURS: the titles (iOS takes them from a framework we do not read; the words are those of Maps.app's own report screens where it has them),
 * the sizes, and details that only repeat the street are not written twice.
 * Logs: core "map incident tap". Verification: host check of the texts; the look on a phone is UNVERIFIED.
 */
internal object MapIncident {
    data class Incident(val kind: Int, val changedMs: Long, val street: String, val info: String)

    var shown by mutableStateOf<Incident?>(null); private set

    fun tap(x: Float, y: Float): Boolean {
        val f = com.iosmaps.core.NativeCore.incidentAt(x, y)?.toString(Charsets.UTF_8)?.split('\t')
        if (f == null || f.size != 4) { close(); return false }
        MapLine.close()
        shown = Incident(f[0].toInt(), f[1].toLong(), f[2], f[3])
        return true
    }

    fun close() { shown = null }

    fun title(kind: Int) = when (kind) {
        1 -> "Crash"; 2 -> "Construction"; 3 -> "Road Closure"; 4 -> "Event"; 6 -> "Lane Closure"; 7 -> "Ramp Closure"; else -> "Hazard"
    }
}

/** incidentIcon — the icon of the map, from the same picture (assets/traffic-incidents.webp: cells of 114 pixels, the largest icons in the last row). */
@Composable
internal fun IncidentIcon(kind: Int, sizeDp: Float) {
    val assets = androidx.compose.ui.platform.LocalContext.current.assets
    val picture by produceState<androidx.compose.ui.graphics.ImageBitmap?>(null, kind) {
        value = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
            val sheet = assets.open("traffic-incidents.webp").use(android.graphics.BitmapFactory::decodeStream) ?: return@withContext null
            val column = when (kind) { 1 -> 0; 2 -> 1; 3, 7 -> 3; else -> 2 }
            android.graphics.Bitmap.createBitmap(sheet, column * 114 + 18, 3 * 114 + 18, 78, 78).asImageBitmap()   // the icon without the room for its shadow
        }
    }
    Box(Modifier.size(sizeDp.dp)) { picture?.let { androidx.compose.foundation.Image(it, MapIncident.title(kind), Modifier.fillMaxSize()) } }
}

/** mapIncidentCard — the tapped traffic icon at the bottom of the map: icon, what it is, street, X, details, last update. */
@Composable
internal fun MapIncidentCard(modifier: Modifier) = MapCard(MapIncident.shown, modifier, MapIncident::close) { i ->
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        IncidentIcon(i.kind, 36f)
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            BasicText(MapIncident.title(i.kind), style = ts(22f, weight = FontWeight.Bold))
            if (i.street.isNotBlank()) BasicText(i.street, style = ts(15f, TransitMuted))
        }
        CloseX { MapIncident.close() }
    }
    if (i.info.isNotBlank()) Column(Modifier.fillMaxWidth().padding(top = 14.dp)) {
        if (i.info != i.street) BasicText(i.info, style = ts(17f))
        if (i.changedMs > 0) {
            // As iOS (Maps.app 0x100340780, 0x100340810): short date with "today" and "yesterday" in words, short time
            val at = java.util.Date(i.changedMs)
            val date = android.icu.text.DateFormat.getDateInstance(android.icu.text.DateFormat.RELATIVE_SHORT).format(at)
            val time = android.text.format.DateFormat.getTimeFormat(androidx.compose.ui.platform.LocalContext.current).format(at)
            BasicText("Last updated: $date at $time", Modifier.padding(top = 2.dp), style = ts(14f, TransitMuted))
        }
    }
}
