package com.iosmaps.core.nav

import android.content.Context
import android.content.Intent
import android.text.format.DateFormat
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.Easing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.InlineTextContent
import androidx.compose.foundation.text.appendInlineContent
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.layout
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.Placeholder
import androidx.compose.ui.text.PlaceholderVerticalAlign
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import com.iosmaps.core.NativeCore
import com.iosmaps.rea.DiagLog
import com.iosmaps.rea.flyover.FlyoverRules
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import java.util.Locale
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.math.roundToLong

/**
 * NavScreen — the iOS turn-by-turn screen of a live trip, drawn in Compose over the map. Port of the test app's
 * IosNavView.java (iOS 26 Maps navigation look; values REA-read from Maps.app / MapsDesign 24B156 or marked STAND-IN there).
 * Shown by ReaActivity while NavTrip has an active trip (Directions GO); "End Route" ends it.
 *
 *  maneuverSign   — dark glass card at the top (radius 38): turn arrow 48x58 left, distance (28 bold white) over the road /
 *                   iOS sign text (28 medium light grey, route shields inline), lane arrows, grey grabber; tap or pull down
 *                   = step list, swipe sideways = preview other steps for 5 s (Steps trips: next / previous step).
 *  reroutingSign  — spinner + "Rerouting…" in the sign while a new route comes.
 *  thenSign       — "Then" row under the sign with the next arrow when the next turn is <= 300 m after this one.
 *  stepList       — the sign grows to almost the screen bottom with every step as its own rounded sign; up-chevron folds.
 *  phasePill      — dark pill over the sign: "Locating" / "Getting directions to X…" / "Precise Location: Off".
 *  buttonColumn   — three 60 dp see-through white circles on the right: Overview (route <-> turn-by-turn glyph),
 *                   Audio (speaker; opens Voice Controls; long press = settings card), Map (layers; opens the Map card).
 *  compass / recenter — round buttons on the left once the map no longer follows the car.
 *  roadPill       — white pill with the current road in blue, above the tray.
 *  etaTray        — bottom glass card: arrival time / minutes / distance; tap or drag up = destination row, Add Stop,
 *                   Voice Controls (Steps: Details) and the red "End Route" capsule. Arrival: title + "<d> to <dest>".
 *  failCard       — "Directions Not Available" + reason + Try Again / End Route.
 *  voiceSheet / mapSheet / settingsCard / detailsSheet — as in the test app; stopSearchSheet / stopPlaceCard: NavStops.kt.
 * Motion: tweens with the iOS curves (UIKit ease-in-out 0.42/0/0.58/1; MapsDesign critically-damped curves played as fixed
 * easing — no physics animation). Logging: DiagLog "iosnav ...". Status: compile-only on CI; phone look and taps UNVERIFIED.
 */

private val EASE = CubicBezierEasing(0.42f, 0f, 0.58f, 1f)
/** Critically damped x(t) = 1 - (1 + w t) e^(-w t) normalised to 1 at d seconds, used as a fixed easing curve. */
private class Crit(private val w: Double, private val d: Double) : Easing {
    private val end = 1 - (1 + w * d) * exp(-w * d)
    override fun transform(fraction: Float): Float { val t = d * fraction; return ((1 - (1 + w * t) * exp(-w * t)) / end).toFloat() }
}
private val CARD = Crit(Math.sqrt(1000.0 / 3.0), 0.5058237870785645); private const val CARD_MS = 506
private val SIGN = Crit(2 * Math.PI / 0.5, 0.735); private const val SIGN_MS = 735
private const val ANIM_MS = 250
private const val ENTER_MS = 450
private val SYSTEM_BLUE = Color(0xFF007AFF)
private val RED = Color(0xFFFF3B30)

private fun tune(k: String, d: Double) = FlyoverRules.dbl(k, d)

/** pt -> sp that follows the phone font size, clamped 0.85x..1.35x so iOS's fixed rows still fit (test app label()). */
@Composable
internal fun pt(v: Float): TextUnit {
    val fs = LocalDensity.current.fontScale
    return (v * fs.coerceIn(0.85f, 1.35f) / fs).sp
}

@Composable
internal fun T(text: String, size: Float, color: Color, weight: FontWeight = FontWeight.Normal, modifier: Modifier = Modifier,
              maxLines: Int = 1, align: TextAlign? = null) {
    BasicText(text, modifier, maxLines = maxLines, overflow = TextOverflow.Ellipsis,
        style = TextStyle(fontFamily = com.iosmaps.rea.MapsTypography.family, fontSize = pt(size), fontWeight = weight, color = color,
            textAlign = align ?: TextAlign.Unspecified))
}

private fun metric(ctx: Context) = NavTrip.isMetric(ctx)

/** Sign distance (test app formatDistance): whole units from NAV_WHOLE_UNITS_FROM (10). */
internal fun formatDistance(ctx: Context, m: Double): String {
    val whole = tune("NAV_WHOLE_UNITS_FROM", 10.0)
    if (metric(ctx)) return if (m < 1000) "${max(10, (m / 10).roundToInt() * 10)} m"
        else if (m / 1000 >= whole) "${(m / 1000).roundToInt()} km" else String.format(Locale.US, "%.1f km", m / 1000)
    val feet = m * 3.28084
    if (feet < 1000) return "${max(50, (feet / 50).roundToInt() * 50)} ft"
    val mi = m / 1609.344
    return if (mi >= whole) "${mi.roundToInt()} mi" else String.format(Locale.US, "%.1f mi", mi)
}

/** Steps / Details distances as iOS writes them: '30 ft', '110 ft', '1.4 mi'. */
private fun listDistance(ctx: Context, m: Double): String {
    if (metric(ctx)) return if (m < 1000) "${(m / 10).roundToInt() * 10} m" else String.format(Locale.US, "%.1f km", m / 1000)
    val feet = m * 3.28084
    return if (feet < 1000) "${(feet / 10).roundToInt() * 10} ft" else String.format(Locale.US, "%.1f mi", m / 1609.344)
}

private fun minutesText(sec: Int): String {
    val m = max(1L, (sec / 60.0).roundToLong())
    return if (m < 60) "$m min" else "${m / 60} hr" + if (m % 60 == 0L) "" else " ${m % 60} min"
}

private fun failReasonText(r: String): String = when {
    r == "precise" -> "To get turn-by-turn directions, allow this app to use your precise location."
    r.startsWith("HTTP") -> "The route server answered $r. Try again in a moment."
    r.contains("Unknown") || r.contains("Connect") || r.contains("imeout") || r.contains("Socket") || r.contains("resolve") ->
        "There’s a problem with the network. Wait a few moments, and try again."
    else -> r
}

private fun instruction(arrow: String, road: String) = when (arrow) {
    "right" -> "Turn right onto $road"; "left" -> "Turn left onto $road"
    "merge_right", "merge_left" -> "Merge onto $road"
    "exit_right" -> "Take the exit on the right, $road"; "exit_left" -> "Take the exit on the left, $road"
    "uturn_rhd0", "uturn_side1" -> "Make a U-turn"; "arrival" -> "Arriving at your destination"
    "start" -> "Start on $road"; else -> "Continue on $road"
}

@Composable
fun NavScreen(onEnd: () -> Unit) {
    val ctx = LocalContext.current
    val s = NavTrip.state.collectAsState().value ?: return
    val model = NavTrip.model.collectAsState().value
    val prefs = remember { ctx.getSharedPreferences(NavTrip.SETTINGS, Context.MODE_PRIVATE) }
    val night = (LocalConfiguration.current.uiMode and android.content.res.Configuration.UI_MODE_NIGHT_MASK) ==
        android.content.res.Configuration.UI_MODE_NIGHT_YES
    val dens = LocalDensity.current
    val scope = rememberCoroutineScope()
    LaunchedEffect(Unit) { NavArrows.load(ctx.assets); NavMapLayer.init(ctx); NavMapLayer.flat = !prefs.getBoolean("nav3D", true) }
    LaunchedEffect(night) { NavMapLayer.setNight(night) }
    LaunchedEffect(s, model) { NavMapLayer.update(s, model) }
    DisposableEffect(Unit) { onDispose { NavMapLayer.clear(); MapGlass.clear(); NavStops.close() } }

    // ---- per-frame: map bearing for the compass, puck arrow and route width (NavMapLayer.onFrame) ----
    var glassIos by remember { mutableStateOf(prefs.getBoolean("navGlassIos", false)) }
    var bearing by remember { mutableDoubleStateOf(0.0) }
    LaunchedEffect(Unit) {
        while (true) withFrameNanos {
            val cam = NativeCore.mapCamera()
            NavMapLayer.onFrame(cam)
            MapGlass.publish(if (glassIos) tune("NAV_GLASS_SATURATION", 1.6).toFloat() else 1f)   // test app: iOS Glass = stronger map colours
            if (cam.size > 4) bearing = kotlin.math.round(cam[4] * 4) / 4   // quarter degrees: turns too small to see draw nothing (heat, 2026-12-25)
        }
    }
    var following by remember { mutableStateOf(true) }
    DisposableEffect(Unit) {
        NavMapLayer.onFollowChanged = { following = NavMapLayer.following }
        onDispose { NavMapLayer.onFollowChanged = null }
    }

    // ---- UI state ----
    var listExpanded by remember { mutableStateOf(false) }
    var previewStep by remember { mutableIntStateOf(-1) }
    var stepsIdx by remember { mutableIntStateOf(0) }
    var overviewMode by remember { mutableStateOf(false) }
    var voiceOpen by remember { mutableStateOf(false) }
    var mapOpen by remember { mutableStateOf(false) }
    var settingsOpen by remember { mutableStateOf(false) }
    var detailsOpen by remember { mutableStateOf(false) }
    var voiceLevel by remember { mutableIntStateOf(prefs.getInt(NavTrip.KEY_VOICE_LEVEL, 0).coerceIn(0, 2)) }
    var volume by remember { mutableIntStateOf(prefs.getInt(NavTrip.KEY_VOICE_VOLUME, 1).let { if (it in 0..2) it else 1 }) }
    var threeD by remember { mutableStateOf(prefs.getBoolean("nav3D", true)) }
    var satellite by remember { mutableStateOf(prefs.getBoolean("navSatellite", false)) }
    val tray = remember { Animatable(0f) }   // 0 closed .. 1 open (rows shown)
    val enter = remember { Animatable(0f) }
    LaunchedEffect(s.trip) {
        enter.snapTo(0f); enter.animateTo(1f, tween(ENTER_MS, easing = EASE)); tray.snapTo(0f)
        listExpanded = false; previewStep = -1; stepsIdx = 0; overviewMode = false; NavStops.close()
        DiagLog.post("iosnav live start dest=${s.destName} phase=${s.phase}")
    }
    LaunchedEffect(previewStep) { if (previewStep >= 0) { delay(5000); previewStep = -1 } }

    // ---- derived trip values ----
    val route = model?.route
    val steps = route?.steps.orEmpty()
    val st = s.status
    val liveStep = (st?.optInt("step") ?: 0).coerceIn(0, max(0, steps.size - 1))
    val shownStep = when { s.stepsOnly -> stepsIdx.coerceIn(0, max(0, steps.size - 1)); previewStep >= 0 -> previewStep; else -> liveStep }
    val toManeuver = st?.optDouble("toManeuver", 0.0) ?: 0.0
    val rerouting = s.phase == "REROUTING"
    val arrived = s.phase == "ARRIVED" || s.atStop
    val failed = s.phase == "FAILED"
    val gpsQuiet = s.lastFixMs > 0 && System.currentTimeMillis() - s.lastFixMs >= tune("NAV_LOCATING_AFTER_S", 10.0) * 1000
    val precise = s.json.optBoolean("precise", true)
    val step = steps.getOrNull(shownStep)
    // live iOS sign event for the current distance (lowest rank, then smallest window; NAV_SERVER_SIGNS)
    val sign: NavModel.SignEvent? = if (step != null && !s.stepsOnly && previewStep < 0 && !rerouting && !arrived &&
        arrowFor(step.maneuver) != "start" && tune("NAV_SERVER_SIGNS", 1.0) > 0) {
        step.signs.filter { e -> e.detail.isNotEmpty() && ((e.start == 0 && e.end == 0) || (toManeuver <= e.start && toManeuver >= e.end)) }
            .minWithOrNull(compareBy<NavModel.SignEvent> { it.rank }.thenBy { it.start - it.end })
    } else null
    val arrowKind = when { arrived && !s.stepsOnly -> "arrival"; sign != null && sign.arrow.isNotEmpty() -> arrowFor(sign.arrow)
        step != null -> arrowFor(step.maneuver); else -> "proceed" }
    val roadText = when { arrived && !s.stepsOnly -> "Arrived"; step == null -> s.destName
        s.stepsOnly && step.sign.isNotEmpty() -> step.sign
        arrowKind == "start" -> "Start on ${roadFor(step)}"; else -> roadFor(step) }
    val shownMeters = when { previewStep >= 0 || s.stepsOnly -> step?.distanceMeters ?: 0.0
        sign?.title == "{valid_distance}" -> max(0.0, toManeuver - sign.end); else -> toManeuver }
    val distanceText = if (s.stepsOnly) listDistance(ctx, shownMeters) else formatDistance(ctx, shownMeters)
    val hideDistance = arrowKind == "start" || (sign != null && sign.title == null) || (arrived && !s.stepsOnly)
    // lanes: live = the set whose window holds the distance; preview = the step's main set
    val laneSet: NavModel.LaneSet? = when {
        step == null || rerouting || arrived || s.stepsOnly -> null
        previewStep >= 0 -> step.lanes.lastOrNull { it.type == "LANE_MANEUVER" } ?: step.lanes.firstOrNull()
        else -> step.lanes.firstOrNull { toManeuver <= it.start && toManeuver >= it.end && it.lanes.isNotEmpty() }
    }
    val next = steps.getOrNull(liveStep + 1)
    val thenShown = !rerouting && !s.stepsOnly && !arrived && next != null && next.distanceMeters <= 300 && previewStep < 0
    val roadPillText = when { steps.isEmpty() -> ""; liveStep == 0 -> roadFor(steps[0]); else -> roadFor(steps[liveStep - 1]) }
    val pill: String? = when {
        !precise -> "Precise Location: Off"
        s.phase == "LOCATING" -> "Locating"
        s.phase == "LOADING" -> "Getting directions to ${s.destName}" + if (s.transport == 0 && prefs.getBoolean(NavTrip.KEY_AVOID_TOLLS, false)) " avoiding tolls…" else "…"
        (s.phase == "GUIDING" || rerouting) && gpsQuiet -> "Locating"
        else -> null
    }
    val parking = !s.atStop && route?.steps?.any { it.maneuver.contains("ARRIVE_END_OF_NAVIGATION") } == true
    val arrivalSub = if (st != null) {
        val d = if (parking) hav(st.optDouble("lat"), st.optDouble("lng"), s.json.optDouble("destLat"), s.json.optDouble("destLng"))
            else st.optDouble("remaining", 0.0)
        if (s.atStop) s.goal.name else formatDistance(ctx, d) + " to " + s.destName
    } else s.destName
    val showArrival = arrived && !s.stepsOnly
    LaunchedEffect(showArrival) { if (showArrival) { listExpanded = false; DiagLog.post("iosnav arrival tray \"$arrivalSub\"") } }

    // ---- colours (night: dark cards; iOS Glass switch: stronger tints) ----
    val label = if (night) Color.White else Color.Black
    val secondary = if (night) Color(0x99EBEBF5) else Color(0x993C3C43)
    val signGlass = Color(0xFF141414).copy(alpha = (if (glassIos) tune("NAV_SIGN_TINT_ALPHA", 0.70) else tune("NAV_BUTTON_GLASS_ALPHA", 0.6)).toFloat().coerceIn(0f, 1f))
    val signFill = if (s.stepsOnly) Color(0xFF141414) else signGlass
    val trayFill = if (night) Color(0xFF1C1C1E) else Color.White.copy(alpha = (if (glassIos) tune("NAV_TRAY_GLASS_ALPHA", 0.55) else tune("NAV_BUTTON_GLASS_ALPHA", 0.6)).toFloat().coerceIn(0f, 1f))
    val buttonFill = if (night) Color(0xFF2C2C2E) else Color.White.copy(alpha = tune("NAV_BUTTON_GLASS_ALPHA", if (glassIos) 0.7 else 0.6).toFloat())
    val cardFill = if (night) Color(0xFF1C1C1E) else Color.White
    val glassCard = if (night) Color(0xFF1C1C1E) else Color(0xE6FFFFFF)
    val ink = label.toArgbInt()
    val anySheet = voiceOpen || mapOpen || settingsOpen || detailsOpen
    // Apple had no route through the new stop: the trip goes on as before, and this says so
    var failuresSeen by remember(s.trip) { mutableIntStateOf(s.stopFailures) }
    LaunchedEffect(s.stopFailures) { if (s.stopFailures > failuresSeen) { failuresSeen = s.stopFailures; Toast.makeText(ctx, "The stop could not be changed. No route was found.", Toast.LENGTH_LONG).show() } }

    // Back closes an open card or the turn list first; with nothing open it ends the trip, as "End Route" does (owner 2026-12-24).
    BackHandler {
        when { detailsOpen -> detailsOpen = false; mapOpen -> mapOpen = false; voiceOpen -> voiceOpen = false
            settingsOpen -> settingsOpen = false; listExpanded -> listExpanded = false
            else -> { DiagLog.post("iosnav back ends the trip"); NavTrip.end("back pressed"); onEnd() } }
    }

    // chrome insets for the follow camera: below the sign, above the road pill (or tray)
    var signBottom by remember { mutableFloatStateOf(0f) }
    var viewBottom by remember { mutableFloatStateOf(0f) }
    LaunchedEffect(signBottom, viewBottom) { NavMapLayer.setChromeInsets(signBottom, viewBottom) }

    Box(Modifier.fillMaxSize()) {
        // mapDim — black layer over the map (under the nav views) while the tray is open (0.14) or a card is up (0.2)
        val dim = max(tray.value * tune("NAV_DIM_TRAY", 0.14).toFloat(), if (voiceOpen || mapOpen) tune("NAV_DIM_VOICE", 0.2).toFloat() else 0f)
        if (dim > 0.002f) Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = dim)))

        // ================= maneuverSign stack (top) =================
        AnimatedVisibility(!showArrival, Modifier.align(Alignment.TopCenter), enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            Column(Modifier.fillMaxWidth().statusBarsPadding().padding(8.dp)
                .graphicsLayer { translationY = -(1 - enter.value) * (size.height + 40.dp.toPx()) }
                .onGloballyPositioned { if (!listExpanded) signBottom = it.boundsInRoot().bottom }
                .glassShadow(6.dp, RoundedCornerShape(38.dp)).mapGlass(38.dp, !s.stepsOnly, glassFade())) {
                val bottomRound = if (thenShown || listExpanded) 0.dp else 38.dp
                Column(Modifier.fillMaxWidth()
                    .clip(RoundedCornerShape(38.dp, 38.dp, bottomRound, bottomRound)).background(signFill)
                    .pointerInput(s.stepsOnly, steps.size, listExpanded) {
                        var dx = 0f; var dy = 0f
                        detectDragGestures(onDragStart = { dx = 0f; dy = 0f }, onDragEnd = {
                            if (abs(dx) < abs(dy)) { if ((dy > 0) != listExpanded) listExpanded = !listExpanded }
                            else if (abs(dx) > 24.dp.toPx() && steps.isNotEmpty()) {
                                val dir = if (dx < 0) 1 else -1
                                if (s.stepsOnly) { stepsIdx = (stepsIdx + dir).coerceIn(0, steps.size - 1); NavMapLayer.frameStep(stepsIdx); DiagLog.post("iosnav steps go $stepsIdx/${steps.size}") }
                                else { val from = if (previewStep >= 0) previewStep else liveStep; val to = (from + dir).coerceIn(0, steps.size - 1)
                                    previewStep = if (to == liveStep) -1 else to; DiagLog.post("iosnav sign swipe to step=$to") }
                            }
                        }) { ch, d -> ch.consume(); dx += d.x; dy += d.y }
                    }
                    .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { listExpanded = !listExpanded }
                    .semantics { contentDescription = if (listExpanded) "Collapse route steps" else "Expand route steps" }
                    .padding(start = 24.dp, end = 24.dp, top = 24.dp, bottom = 10.dp)) {
                    if (rerouting && !s.stepsOnly) {
                        // reroutingSign — 30 dp spinner + "Rerouting…" 30 pt medium white
                        Row(Modifier.fillMaxWidth().height(58.dp), verticalAlignment = Alignment.CenterVertically) {
                            CircularProgressIndicator(Modifier.size(30.dp), color = Color.White, strokeWidth = 3.dp)
                            Spacer(Modifier.width(16.dp))
                            T("Rerouting…", 30f, Color.White, FontWeight.Medium)
                        }
                    } else {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            ArrowGlyph(arrowKind, 58f, 0xFFFFFFFF.toInt(), Modifier.size(48.dp, 58.dp))
                            Column(Modifier.weight(1f).padding(start = 16.dp)) {
                                if (!hideDistance) T(distanceText, 28f, Color.White, FontWeight.Bold)
                                SignText(if (sign != null && !arrived) sign else null, roadText)
                            }
                            // routeShield — blue badge with the route number (US-/I-/CA-/SR-) at the sign's top-right
                            val m = Regex("\\b(?:US|I|CA|SR)-(\\d+)").find(roadText)
                            if (m != null && (sign == null || sign.shields.isEmpty()))
                                Box(Modifier.align(Alignment.Top).clip(RoundedCornerShape(8.dp)).background(Color(0xFF1E5BC6)).padding(horizontal = 7.dp, vertical = 3.dp)) {
                                    T(m.groupValues[1], 15f, Color.White, FontWeight.Bold)
                                }
                        }
                        if (laneSet != null && laneSet.lanes.isNotEmpty())
                            Box(Modifier.fillMaxWidth().padding(top = 16.dp), contentAlignment = Alignment.Center) {
                                LaneStrip(laneSet.lanes.map { if (it.arrows.isEmpty()) "straight" else laneArrow(it.arrows[0]) }, laneSet.lanes.map { it.ok }, 0xFFFFFFFF.toInt())
                            }
                    }
                    if (s.stepsOnly && steps.isNotEmpty()) {
                        // stepsDots — one 8 dp dot per step, current white, others grey
                        Row(Modifier.fillMaxWidth().padding(top = 14.dp).height(16.dp), horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically) {
                            steps.indices.forEach { i -> Box(Modifier.padding(horizontal = 4.5.dp).size(8.dp).clip(CircleShape).background(if (i == stepsIdx) Color.White else Color(0x66FFFFFF))) }
                        }
                    }
                    // signGrabber — 36 x 5 grey capsule at the bottom of the sign
                    if (!s.stepsOnly) Box(Modifier.padding(top = 14.dp).align(Alignment.CenterHorizontally).size(36.dp, 5.dp).alpha(if (listExpanded) 0f else 1f)
                        .clip(RoundedCornerShape(2.5.dp)).background(Color(0xFF828386)))
                }
                // thenSign — next arrow + "Then" at 64 %, under the sign
                AnimatedVisibility(thenShown, enter = fadeIn(tween(SIGN_MS, easing = SIGN)) + scaleIn(tween(SIGN_MS, easing = SIGN), 0.5f) + expandVertically(tween(SIGN_MS, easing = SIGN)),
                    exit = fadeOut(tween(SIGN_MS, easing = SIGN)) + scaleOut(tween(SIGN_MS, easing = SIGN), 0.5f) + shrinkVertically(tween(SIGN_MS, easing = SIGN))) {
                    val r = if (listExpanded) 0.dp else 38.dp
                    Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(0.dp, 0.dp, r, r))
                        .background(signFill).background(Color(0x14FFFFFF)).padding(start = 26.dp, end = 26.dp, top = 2.dp, bottom = 6.dp),
                        verticalAlignment = Alignment.CenterVertically) {
                        ArrowGlyph(next?.let { arrowFor(it.maneuver) } ?: "straight", 56f, 0xA3FFFFFF.toInt(), Modifier.size(56.dp))
                        Spacer(Modifier.width(18.dp))
                        T("Then", 22f, Color.White.copy(alpha = 0.64f), FontWeight.Medium)
                    }
                }
                // stepList — every step as its own rounded sign; completed ones at 0.33; chevron folds
                AnimatedVisibility(listExpanded, enter = expandVertically(tween(SIGN_MS, easing = SIGN)), exit = shrinkVertically(tween(SIGN_MS, easing = SIGN))) {
                    val h = LocalConfiguration.current.screenHeightDp.dp
                    Column(Modifier.fillMaxWidth().height(max(120f, (h.value - 260f)).dp)
                        .clip(RoundedCornerShape(0.dp, 0.dp, 38.dp, 38.dp)).background(signFill).padding(horizontal = 24.dp)) {
                        LazyColumn(Modifier.weight(1f)) {
                            itemsIndexed(steps) { i, d ->
                                Row(Modifier.fillMaxWidth().padding(top = 8.dp).alpha(if (i < liveStep) 0.33f else 1f).clip(RoundedCornerShape(38.dp))
                                    .background(signGlass).padding(horizontal = 24.dp, vertical = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                                    ArrowGlyph(arrowFor(d.maneuver), 58f, 0xFFFFFFFF.toInt(), Modifier.size(48.dp, 58.dp))
                                    T(formatDistance(ctx, d.distanceMeters) + "\n" + roadFor(d), 24f, Color.White, FontWeight.Medium, Modifier.padding(start = 16.dp), maxLines = 3)
                                }
                            }
                        }
                        // up-chevron (52 x 10 pt) folds the list back
                        Box(Modifier.fillMaxWidth().height(62.dp).clickable { listExpanded = false }.semantics { contentDescription = "Collapse route steps" }, contentAlignment = Alignment.Center) {
                            androidx.compose.foundation.Canvas(Modifier.size(56.dp, 14.dp)) {
                                val p = androidx.compose.ui.graphics.Path().apply { moveTo(2.dp.toPx(), size.height - 2.dp.toPx()); lineTo(size.width / 2, 2.dp.toPx()); lineTo(size.width - 2.dp.toPx(), size.height - 2.dp.toPx()) }
                                drawPath(p, Color(0xFF828386), style = androidx.compose.ui.graphics.drawscope.Stroke(4.dp.toPx(), cap = androidx.compose.ui.graphics.StrokeCap.Round, join = androidx.compose.ui.graphics.StrokeJoin.Round))
                            }
                        }
                    }
                }
            }
        }

        // ================= phasePill =================
        AnimatedVisibility(pill != null && !showArrival, Modifier.align(Alignment.TopCenter).statusBarsPadding().padding(top = 2.dp),
            enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            Box(Modifier.shadow(8.dp, RoundedCornerShape(20.dp)).clip(RoundedCornerShape(20.dp)).background(Color(0xF0060A12)).padding(horizontal = 16.dp, vertical = 8.dp)) {
                T(pill ?: "", 15f, Color.White, FontWeight.Medium)
            }
        }

        // ================= buttonColumn (right) + compass / recenter (left) =================
        val sideTop = with(dens) { signBottom.toDp() }
        val buttonsVisible = !s.stepsOnly && !listExpanded && !showArrival
        AnimatedVisibility(buttonsVisible, Modifier.align(Alignment.TopEnd).padding(top = sideTop, end = 16.dp),
            enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            val shown = glassFade(); val fade = { shown() * enter.value }
            Column(Modifier.alpha(enter.value), horizontalAlignment = Alignment.CenterHorizontally) {
                RoundButton(if (overviewMode) "tbt" else "route", if (overviewMode) "Turn-by-Turn Mode" else "Overview Mode", buttonFill, ink, Modifier.padding(top = 10.dp), fade = fade) {
                    overviewMode = !overviewMode
                    if (overviewMode) NavMapLayer.overview() else NavMapLayer.recenter()
                    DiagLog.post("iosnav " + if (overviewMode) "overview mode" else "turn-by-turn mode")
                }
                RoundButton("audio$voiceLevel", arrayOf("All Voice Guidance", "Alerts Only", "No Voice Guidance")[voiceLevel], buttonFill, ink, Modifier.padding(top = 10.dp),
                    onLong = { settingsOpen = true; DiagLog.post("iosnav settings open") }, fade = fade) { mapOpen = false; voiceOpen = !voiceOpen }
                RoundButton("layers", "Map", buttonFill, ink, Modifier.padding(top = tune("NAV_MAP_BUTTON_GAP_PT", 10.0).dp), size = tune("NAV_MAP_BUTTON_SIZE_PT", 60.0).dp, fade = fade) {
                    voiceOpen = false; mapOpen = !mapOpen
                }
            }
        }
        AnimatedVisibility(!following && !s.stepsOnly && !showArrival, Modifier.align(Alignment.TopStart).padding(top = sideTop + 12.dp, start = 16.dp),
            enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            Box(Modifier.size(60.dp).glassShadow(4.dp, CircleShape).clip(CircleShape).mapGlass(30.dp, !night, glassFade()).background(buttonFill)
                .clickable { DiagLog.post("iosnav compass tapped -> north up"); NavMapLayer.northUp() }
                .semantics { contentDescription = "Compass, heading ${(((bearing % 360) + 360) % 360).roundToInt()} degrees" }) {
                CompassGlyph(bearing, ink, Modifier.fillMaxSize())
            }
        }

        // ================= bottom: road pill, recenter, tray =================
        Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().navigationBarsPadding()
            .graphicsLayer { translationY = (1 - enter.value) * size.height }) {
            Box(Modifier.fillMaxWidth()) {
                androidx.compose.animation.AnimatedVisibility(!following && !overviewMode && !showArrival, Modifier.align(Alignment.BottomStart).padding(start = 16.dp, bottom = tune("NAV_RECENTER_TRAY_GAP_PT", 16.3).dp),
                    enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
                    RoundButton("recenter", "Recenter", buttonFill, ink, Modifier, fade = glassFade()) {
                        if (s.stepsOnly) NavMapLayer.frameStep(stepsIdx) else NavMapLayer.recenter()
                    }
                }
                // roadPill — white rounded pill with the current road in bold blue
                if (!s.stepsOnly && !showArrival && !listExpanded && roadPillText.isNotEmpty())
                    Box(Modifier.align(Alignment.BottomCenter).padding(bottom = tune("NAV_ROAD_TRAY_GAP_PT", 30.0).dp)
                        .onGloballyPositioned { viewBottom = it.boundsInRoot().top }
                        .shadow(4.dp, RoundedCornerShape(14.dp)).clip(RoundedCornerShape(14.dp)).background(if (night) Color(0xFF1C1C1E) else Color.White)
                        .padding(horizontal = 14.dp, vertical = 7.dp)) { T(roadPillText, 20f, Color(0xFF1766DF), FontWeight.Bold) }
            }
            TrafficAlertCard(s.alert.takeIf { !showArrival && !s.stepsOnly }, trayFill, label, secondary)
            // etaTray
            AnimatedVisibility(!listExpanded, enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
                Column(Modifier.fillMaxWidth().padding(start = 17.dp, end = 17.dp, bottom = tune("NAV_TRAY_BOTTOM_PT", 8.0).dp)
                    .onGloballyPositioned { if (s.stepsOnly || showArrival || roadPillText.isEmpty()) viewBottom = it.boundsInRoot().top }
                    .glassShadow(8.dp, RoundedCornerShape(40.dp)).clip(RoundedCornerShape(40.dp)).mapGlass(40.dp, !night, glassFade()).background(trayFill).padding(vertical = 6.dp)) {
                    var dragStartFrac = 0f
                    Column(Modifier.fillMaxWidth()
                        .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, enabled = !showArrival) {
                            val open = tray.targetValue < 0.5f
                            scope.launch { tray.animateTo(if (open) 1f else 0f, tween(CARD_MS, easing = CARD)) }
                            DiagLog.post("iosnav tray " + if (open) "expanded" else "collapsed")
                        }
                        .pointerInput(showArrival) {
                            if (showArrival) return@pointerInput
                            var v = 0f
                            detectVerticalDragGestures(onDragStart = { dragStartFrac = tray.value; v = 0f }, onDragEnd = {
                                val open = v < -800 * dens.density || (v <= 800 * dens.density && tray.value > 0.5f)
                                scope.launch { tray.animateTo(if (open) 1f else 0f, tween(CARD_MS, easing = CARD)) }
                                DiagLog.post("iosnav tray drag -> " + if (open) "expanded" else "collapsed")
                            }) { ch, dy ->
                                ch.consume(); v = dy * 60f
                                scope.launch { tray.snapTo((tray.value - dy / (300 * dens.density)).coerceIn(0f, 1f)) }
                            }
                        }) {
                        if (showArrival) {
                            // arrivalBox — bold title + grey "<distance> to <destination>"
                            Column(Modifier.fillMaxWidth().padding(top = 16.dp, bottom = 4.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                                T(if (parking) "Parking" else "Arrived", 26f, label, FontWeight.Bold)
                                T(arrivalSub, 20f, secondary)
                            }
                        } else {
                            Box(Modifier.align(Alignment.CenterHorizontally).padding(bottom = 10.dp).size(36.dp, 5.dp).clip(RoundedCornerShape(2.5.dp)).background(Color(0x4D3C3C43)))
                            if (s.stepsOnly && route != null) {
                                // stepsHeader — "To <destination>" bold + route time grey
                                Column(Modifier.fillMaxWidth().padding(start = 12.5.dp, end = 16.dp, bottom = 12.dp)) {
                                    T("To ${s.destName}", 26f, label, FontWeight.Bold); T(minutesText(route.expectedTimeSec), 22f, secondary)
                                }
                            } else Metrics(s, st, rerouting, label, secondary)
                        }
                    }
                    // trayRows — revealed by the tray fraction (always fully shown at arrival: only End Route)
                    val frac = if (showArrival) 1f else tray.value
                    if (frac > 0f) Column(Modifier.fillMaxWidth().layout { m, c ->
                        val p = m.measure(c.copy(minHeight = 0, maxHeight = androidx.compose.ui.unit.Constraints.Infinity))
                        val h = (p.height * frac).roundToInt()
                        layout(p.width, h) { p.place(0, 0) }
                    }.clip(RoundedCornerShape(0.dp)).alpha(if (showArrival) 1f else 0.3f + 0.7f * frac).padding(start = 6.4.dp, end = 6.4.dp, top = 6.dp, bottom = 10.dp)) {
                        if (!showArrival) {
                            TrayGroup(night) {
                                // stopRows — blue circle with the stop's number, name, red circle with a minus that takes it out
                                s.stops.forEachIndexed { i, stop ->
                                    TrayRow({ Box(Modifier.size(38.dp).clip(CircleShape).background(SYSTEM_BLUE), contentAlignment = Alignment.Center) { T("${i + 1}", 18f, Color.White, FontWeight.Bold) } }, stop.name, label, {
                                        Box(Modifier.padding(horizontal = 16.dp).size(28.dp).clip(CircleShape).background(RED).clickable { NavTrip.removeStop(i) }.semantics { contentDescription = "Remove ${stop.name}" }, contentAlignment = Alignment.Center) { T("–", 18f, Color.White, FontWeight.Bold) }
                                    }) {}
                                }
                                TrayRow({ Box(Modifier.size(38.dp).clip(CircleShape).background(Color(0xFF6E6FD8)), contentAlignment = Alignment.Center) { T("★", 20f, Color.White, FontWeight.Bold) } }, s.destName, label) { DiagLog.post("iosnav tray destination row") }
                            }
                            if (s.stepsOnly) {
                                Spacer(Modifier.height(10.6.dp))
                                TrayGroup(night) { TrayRow({ NavGlyph("list", 0xFF8E8E93.toInt(), Modifier.size(38.dp)) }, "Details", label) { detailsOpen = true; DiagLog.post("iosnav details open") } }
                            } else {
                                Spacer(Modifier.height(10.6.dp))
                                TrayGroup(night) {
                                    TrayRow({ Box(Modifier.size(38.dp), contentAlignment = Alignment.Center) { T("+", 34f, SYSTEM_BLUE, FontWeight.Light) } }, "Add Stop", label) { scope.launch { tray.animateTo(0f, tween(CARD_MS, easing = CARD)) }; NavStops.show() }
                                    Box(Modifier.fillMaxWidth().padding(start = 64.3.dp, end = 15.dp).height(0.5.dp).background(Color(0x26000000)))
                                    TrayRow({ NavGlyph("audio0", 0xFF8E8E93.toInt(), Modifier.size(38.dp)) }, "Voice Controls", label) { mapOpen = false; voiceOpen = true }
                                }
                            }
                        }
                        // continueButton — at a stop: blue capsule, drives on to the next one; leaving the stop does the same by itself
                        if (s.atStop) Box(Modifier.padding(top = 12.dp).fillMaxWidth().height(60.dp).clip(RoundedCornerShape(30.dp)).background(SYSTEM_BLUE)
                            .clickable { NavTrip.nextStop() }, contentAlignment = Alignment.Center) { T("Continue", 22f, Color.White, FontWeight.Bold) }
                        // endRouteButton — full-width red capsule "End Route", 60 dp, white bold
                        Box(Modifier.padding(top = 19.6.dp).fillMaxWidth().height(60.dp).clip(RoundedCornerShape(30.dp)).background(RED)
                            .clickable { DiagLog.post("iosnav end tapped"); NavTrip.end("end route tapped"); onEnd() }, contentAlignment = Alignment.Center) {
                            T("End Route", 22f, Color.White, FontWeight.Bold)
                        }
                    }
                }
            }
        }

        // ================= failCard =================
        AnimatedVisibility(failed, Modifier.align(Alignment.Center).padding(horizontal = 24.dp), enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            Column(Modifier.shadow(12.dp, RoundedCornerShape(30.dp)).clip(RoundedCornerShape(30.dp)).background(cardFill).padding(start = 22.dp, end = 22.dp, top = 22.dp, bottom = 6.dp)) {
                T("Directions Not Available", 22f, label, FontWeight.Bold)
                T(failReasonText(s.failReason), 17f, secondary, maxLines = 4)
                Row(Modifier.fillMaxWidth()) {
                    Box(Modifier.weight(1f).height(56.dp).clickable { DiagLog.post("iosnav fail card Try Again"); NavTrip.retry() }, contentAlignment = Alignment.Center) { T("Try Again", 17f, SYSTEM_BLUE, FontWeight.Medium) }
                    Box(Modifier.weight(1f).height(56.dp).clickable { DiagLog.post("iosnav fail card End Route"); NavTrip.end("fail card"); onEnd() }, contentAlignment = Alignment.Center) { T("End Route", 17f, RED, FontWeight.Medium) }
                }
            }
        }

        // ================= stop search and the chosen place (NavStops.kt) =================
        if (NavStops.open) Box(Modifier.fillMaxSize().background(Color(0x33000000)).clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { NavStops.close() })
        AnimatedVisibility(NavStops.open, Modifier.align(Alignment.BottomCenter), enter = slideInVertically(tween(CARD_MS, easing = CARD)) { it }, exit = slideOutVertically(tween(CARD_MS, easing = CARD)) { it }) {
            StopSearchSheet(night, label, secondary)
        }
        var shownPlace by remember { mutableStateOf<com.iosmaps.rea.PlaceResult?>(null) }   // stays while the card slides out
        NavStops.place?.let { shownPlace = it }
        AnimatedVisibility(NavStops.place != null, Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(8.dp),
            enter = slideInVertically(tween(CARD_MS, easing = CARD)) { it }, exit = slideOutVertically(tween(CARD_MS, easing = CARD)) { it + 40 }) {
            shownPlace?.let { StopPlaceCard(it, night, label, secondary, ctx) }
        }

        // ================= voiceSheet =================
        if (voiceOpen) Box(Modifier.fillMaxSize().clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { voiceOpen = false })
        var voiceBump by remember { mutableIntStateOf(0) }
        LaunchedEffect(voiceOpen, voiceBump) {
            val ms = (1000 * tune("NAV_VOICE_SHEET_AUTOCLOSE_S", 4.0)).roundToLong()
            if (voiceOpen && ms > 0) { delay(ms); voiceOpen = false; DiagLog.post("iosnav voice controls close reason=auto") }
        }
        AnimatedVisibility(voiceOpen, Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(8.dp),
            enter = slideInVertically(tween(CARD_MS, easing = CARD)) { it }, exit = slideOutVertically(tween(CARD_MS, easing = CARD)) { it + 40 }) {
            Column(Modifier.fillMaxWidth().glassShadow(12.dp, RoundedCornerShape(44.dp)).clip(RoundedCornerShape(44.dp)).mapGlass(44.dp, !night).background(glassCard)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { voiceBump++ }
                .padding(start = 15.4.dp, end = 15.4.dp, top = 22.dp, bottom = 14.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    T("Voice Controls", 30f, label, FontWeight.Bold, Modifier.weight(1f).padding(start = 12.dp))
                    CloseX(42.2.dp, Color(0x1F767680), label) { voiceOpen = false }
                }
                Segments(listOf("audio2" to "Muted", "audio1" to "Alerts Only", "audio0" to "Unmuted"), intArrayOf(2, 1, 0).indexOf(voiceLevel), night, label, secondary) { i ->
                    voiceLevel = intArrayOf(2, 1, 0)[i]; prefs.edit().putInt(NavTrip.KEY_VOICE_LEVEL, voiceLevel).apply(); NavTrip.pushSettings(); voiceBump++
                    DiagLog.post("iosnav voice level=$voiceLevel")
                }
                T("Volume", 20f, label, FontWeight.Bold, Modifier.padding(start = 4.dp, top = 28.dp, bottom = 12.dp))
                TrayGroup(night) {
                    listOf("wave2" to "Louder", "wave1" to "Normal", "wave0" to "Softer").forEachIndexed { i, (g, name) ->
                        val choice = 2 - i; val on = choice == volume
                        if (i > 0) Box(Modifier.fillMaxWidth().padding(start = 64.3.dp, end = 15.dp).height(0.5.dp).background(Color(0x26000000)))
                        TrayRow({ Box(Modifier.size(38.dp).clip(CircleShape).background(if (on) SYSTEM_BLUE else Color(0x14000000))) { NavGlyph(g, if (on) 0xFFFFFFFF.toInt() else 0xFF8E8E93.toInt(), Modifier.fillMaxSize()) } },
                            name, label, trailing = { if (on) T("✓", 22f, SYSTEM_BLUE, FontWeight.Bold, Modifier.padding(end = 20.dp)) }) {
                            volume = choice; prefs.edit().putInt(NavTrip.KEY_VOICE_VOLUME, choice).apply(); voiceBump++
                            DiagLog.post("iosnav voice volume=$name")
                        }
                    }
                }
                // NOT iOS: keeps the settings card reachable (test app 2026-12-05)
                Box(Modifier.fillMaxWidth().padding(top = 8.dp).height(40.dp).clickable { voiceOpen = false; settingsOpen = true }, contentAlignment = Alignment.Center) { T("More Settings", 15f, SYSTEM_BLUE) }
            }
        }

        // ================= mapSheet =================
        if (mapOpen) Box(Modifier.fillMaxSize().clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { mapOpen = false })
        var mapBump by remember { mutableIntStateOf(0) }
        LaunchedEffect(mapOpen, mapBump) {
            val ms = (1000 * tune("NAV_MAP_SHEET_AUTOCLOSE_S", 6.0)).roundToLong()
            if (mapOpen && ms > 0) { delay(ms); mapOpen = false; DiagLog.post("iosnav map close reason=auto") }
        }
        AnimatedVisibility(mapOpen, Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(tune("NAV_MAP_CARD_MARGIN_PT", 8.0).dp),
            enter = slideInVertically(tween(tune("NAV_MAP_CARD_MS", CARD_MS.toDouble()).toInt(), easing = CARD)) { it },
            exit = slideOutVertically(tween(tune("NAV_MAP_CARD_MS", CARD_MS.toDouble()).toInt(), easing = CARD)) { it + 40 }) {
            val rad = tune("NAV_MAP_CARD_RADIUS_PT", 44.0).dp
            Column(Modifier.fillMaxWidth().glassShadow(12.dp, RoundedCornerShape(rad)).clip(RoundedCornerShape(rad)).mapGlass(rad, !night).background(glassCard)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { mapBump++ }
                .padding(start = 15.4.dp, end = 15.4.dp, top = 22.dp, bottom = 14.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    T("Map", 30f, label, FontWeight.Bold, Modifier.weight(1f).padding(start = 12.dp))
                    CloseX(42.2.dp, Color(0x1F767680), label) { mapOpen = false }
                }
                Segments(listOf("mapstd" to "Standard", "globe" to "Satellite"), if (satellite) 1 else 0, night, label, secondary) { i ->
                    satellite = i == 1; prefs.edit().putBoolean("navSatellite", satellite).apply(); NativeCore.setSatellite(satellite); mapBump++
                    DiagLog.post("iosnav map style=" + if (satellite) "Satellite" else "Standard")
                }
                Spacer(Modifier.height(28.dp))
                TrayGroup(night) {
                    SwitchRow("cube", "3D Map", threeD, label) {
                        threeD = !threeD; prefs.edit().putBoolean("nav3D", threeD).apply(); NativeCore.setBuildings3d(threeD)
                        NavMapLayer.flat = !threeD; NavMapLayer.recenter(); mapBump++; DiagLog.post("iosnav map 3D=$threeD")
                    }
                    // trafficRow — green switch: live traffic on the roads. iOS has it always on in a drive, without a switch (the switch is ours, owner 2026-12-25).
                    if (s.transport != 1) {
                        var traffic by remember { mutableStateOf(prefs.getBoolean(NavTrip.KEY_TRAFFIC, true)) }
                        SwitchRow("lights", "Show Traffic", traffic, label) {
                            traffic = !traffic; prefs.edit().putBoolean(NavTrip.KEY_TRAFFIC, traffic).apply(); NativeCore.setTraffic(traffic)
                            mapBump++; DiagLog.post("iosnav map traffic=$traffic")
                        }
                    }
                    // navColorsRow — green switch: Apple's navigation colours on the map; off = the normal map colours. Same value as in Preferences.
                    var navColors by remember { mutableStateOf(prefs.getBoolean(NavTrip.KEY_NAV_COLORS, true)) }
                    SwitchRow("mapstd", "Navigation Colors", navColors, label) {
                        navColors = !navColors; prefs.edit().putBoolean(NavTrip.KEY_NAV_COLORS, navColors).apply(); NativeCore.setNavColours(navColors)
                        mapBump++; DiagLog.post("iosnav map colors=$navColors")
                    }
                    SwitchRow("glass", "iOS Glass", glassIos, label) {
                        glassIos = !glassIos; prefs.edit().putBoolean("navGlassIos", glassIos).apply(); mapBump++; DiagLog.post("iosnav glass ios=$glassIos")
                    }
                }
            }
        }

        // ================= settingsCard =================
        if (settingsOpen) Box(Modifier.fillMaxSize().clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { settingsOpen = false })
        AnimatedVisibility(settingsOpen, Modifier.align(Alignment.Center).padding(horizontal = 24.dp), enter = fadeIn(tween(ANIM_MS, easing = EASE)), exit = fadeOut(tween(ANIM_MS, easing = EASE))) {
            SettingsCard(prefs, cardFill, label, onClose = { settingsOpen = false; DiagLog.post("iosnav settings close reason=x") },
                onVoiceLevel = { voiceLevel = it }, onVolume = { volume = it })
        }

        // ================= detailsSheet (Steps trips) =================
        if (detailsOpen) Box(Modifier.fillMaxSize().background(Color(0x33000000)).clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) { detailsOpen = false })
        AnimatedVisibility(detailsOpen && route != null, Modifier.align(Alignment.BottomCenter), enter = slideInVertically(tween(CARD_MS, easing = CARD)) { it / 3 } + fadeIn(tween(CARD_MS, easing = CARD)),
            exit = slideOutVertically(tween(CARD_MS, easing = CARD)) { it / 3 } + fadeOut(tween(CARD_MS, easing = CARD))) {
            if (route != null) DetailsSheet(ctx, s, route, night, label, secondary) { detailsOpen = false }
        }
    }
}

private fun Color.toArgbInt(): Int = (alpha * 255).roundToInt() shl 24 or ((red * 255).roundToInt() shl 16) or ((green * 255).roundToInt() shl 8) or (blue * 255).roundToInt()

/** Sign text: iOS sign event detail with {tokens} as drawn shields (unknown tokens dropped), else the road text. */
@Composable
private fun SignText(ev: NavModel.SignEvent?, fallback: String) {
    val style = TextStyle(fontFamily = com.iosmaps.rea.MapsTypography.family, fontSize = pt(28f), fontWeight = FontWeight.Medium, color = Color(0xFFC2C2C4))
    if (ev == null) { BasicText(fallback, maxLines = 2, overflow = TextOverflow.Ellipsis, style = style); return }
    val inline = HashMap<String, InlineTextContent>()
    val text = buildAnnotatedString {
        var at = 0
        for (m in Regex("\\{[A-Za-z0-9_]+\\}").findAll(ev.detail)) {
            append(ev.detail.substring(at, m.range.first))
            val sh = ev.shields[m.value]
            if (sh != null && sh.first.isNotEmpty()) {
                val id = "sh${inline.size}"
                val w = (maxOf(0.95f, 0.55f * 0.6f * sh.first.length + 0.4f) + 0.3f) * 1.2f
                inline[id] = InlineTextContent(Placeholder(w.em, 1.2.em, PlaceholderVerticalAlign.TextCenter)) { ShieldGlyph(sh.first, sh.second, Modifier.fillMaxSize()) }
                appendInlineContent(id, sh.first)
            }
            at = m.range.last + 1
        }
        append(ev.detail.substring(at))
    }
    BasicText(text, maxLines = 2, overflow = TextOverflow.Ellipsis, style = style, inlineContent = inline)
}

/** etaTray metrics — arrival time / minutes / km|mi (28 pt semibold over 17 pt grey); rerouting = blank grey bars. */
@Composable
private fun Metrics(s: NavTrip.State, st: org.json.JSONObject?, blank: Boolean, label: Color, secondary: Color) {
    val ctx = LocalContext.current
    val km = NavTrip.isMetric(ctx)
    val sec = st?.optDouble("remainingSec", 0.0) ?: 0.0
    val rem = st?.optDouble("remaining", 0.0) ?: 0.0
    val have = st != null && s.routeVersion > 0
    val eta = System.currentTimeMillis() + sec.roundToLong() * 1000L
    val values = if (!have) listOf("–", "–", "–") else listOf(
        DateFormat.format(if (DateFormat.is24HourFormat(ctx)) "H:mm" else "h:mm", eta).toString(),
        max(1L, (sec / 60).toLong()).toString(),
        String.format(Locale.US, "%.1f", rem / if (km) 1000.0 else 1609.344))
    Row(Modifier.fillMaxWidth().height(80.dp).padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        listOf("arrival", "min", if (km) "km" else "mi").forEachIndexed { i, unit ->
            Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally) {
                val a = remember { Animatable(1f) }
                LaunchedEffect(values[i]) { a.snapTo(0.4f); a.animateTo(1f, tween(330, easing = EASE)) }
                Box(contentAlignment = Alignment.Center) {
                    T(values[i], 28f, if (blank) Color.Transparent else label, FontWeight.SemiBold, Modifier.alpha(a.value))
                    if (blank) Box(Modifier.size(58.dp, 24.dp).clip(RoundedCornerShape(8.dp)).background(Color.Black.copy(alpha = tune("NAV_ETA_BLANK_ALPHA", 0.07).toFloat())))
                }
                T(unit, 17f, secondary, FontWeight.SemiBold)
            }
        }
    }
}

/** The fade of the AnimatedVisibility around a glass piece, for the blur the map draws behind it (same time and curve as the fades here). */
@Composable
private fun androidx.compose.animation.AnimatedVisibilityScope.glassFade(): () -> Float {
    val a = transition.animateFloat({ tween(ANIM_MS, easing = EASE) }, label = "glass") { if (it == androidx.compose.animation.EnterExitState.Visible) 1f else 0f }
    return { a.value }
}

@OptIn(androidx.compose.foundation.ExperimentalFoundationApi::class)
@Composable
private fun RoundButton(kind: String, desc: String, fill: Color, ink: Int, modifier: Modifier, size: Dp = 60.dp, onLong: (() -> Unit)? = null, fade: () -> Float = { 1f }, onClick: () -> Unit) {
    Box(modifier.size(size).glassShadow(tune("NAV_BUTTON_SHADOW_DP", 4.0).dp, CircleShape).clip(CircleShape).mapGlass(size / 2, fill.alpha < 1f, fade).background(fill)
        .combinedClickable(onLongClick = onLong, onClick = { DiagLog.post("iosnav button $desc"); onClick() })
        .semantics { contentDescription = desc }) {
        NavGlyph(kind, ink, Modifier.fillMaxSize(), holeInk = if (ink == 0xFF000000.toInt()) 0xFFFFFFFF.toInt() else 0xFF2C2C2E.toInt())
    }
}

@Composable
internal fun CloseX(size: Dp, fill: Color, ink: Color, onClick: () -> Unit) {
    Box(Modifier.size(size).clip(CircleShape).background(fill).clickable(onClick = onClick).semantics { contentDescription = "Close" }, contentAlignment = Alignment.Center) {
        T("✕", if (size > 36.dp) 24f else 14f, ink, FontWeight.Bold)
    }
}

/** Rounded grouped-list background (expanded tray, Voice Controls, Map card). STAND-IN fill/radius. */
@Composable
private fun TrayGroup(night: Boolean, content: @Composable () -> Unit) {
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(32.6.dp)).background(if (night) Color(0x1FFFFFFF) else Color(0x0F000000))) { content() }
}

/** One iOS 'NavigationCell' row (65.3 pt): 38 pt icon 12.6 pt in, title 20 pt 13.7 pt after it. */
@Composable
private fun TrayRow(icon: @Composable () -> Unit, title: String, label: Color, trailing: @Composable () -> Unit = {}, onTap: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(65.3.dp).clickable { DiagLog.post("iosnav row $title"); onTap() }.padding(start = 12.6.dp), verticalAlignment = Alignment.CenterVertically) {
        icon()
        T(title, 20f, label, modifier = Modifier.weight(1f).padding(start = 13.7.dp))
        trailing()
    }
}

/** Grey capsule with white chosen segment (icon 76.8 pt tall) and captions under it (Voice Controls / Map). */
@Composable
private fun Segments(items: List<Pair<String, String>>, chosen: Int, night: Boolean, label: Color, secondary: Color, onPick: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth().padding(top = 15.4.dp).clip(RoundedCornerShape(42.dp)).background(Color(0x14000000)).padding(3.8.dp),
        horizontalArrangement = Arrangement.spacedBy(3.5.dp)) {
        items.forEachIndexed { i, (g, name) ->
            val on = i == chosen
            Box(Modifier.weight(1f).height(76.8.dp).clip(RoundedCornerShape(38.4.dp)).background(if (on) (if (night) Color(0xFF3A3A3C) else Color.White) else Color.Transparent)
                .clickable { onPick(i) }.semantics { contentDescription = name }) {
                NavGlyph(g, if (on) label.toArgbInt() else 0xFF8E8E93.toInt(), Modifier.fillMaxSize())
            }
        }
    }
    Row(Modifier.fillMaxWidth().padding(top = 10.dp)) {
        items.forEachIndexed { i, (_, name) -> T(name, 17f, if (i == chosen) label else secondary, FontWeight.Medium, Modifier.weight(1f), align = TextAlign.Center) }
    }
}

/** Map-card switch row: icon well, label, green/grey track with a white knob sliding 200 ms ease-in-out. */
@Composable
private fun SwitchRow(glyph: String, title: String, on: Boolean, label: Color, onTap: () -> Unit) {
    val knob = remember { Animatable(if (on) 1f else 0f) }
    LaunchedEffect(on) { knob.animateTo(if (on) 1f else 0f, tween(tune("NAV_MAP_SWITCH_MS", 200.0).toInt(), easing = EASE)) }
    Row(Modifier.fillMaxWidth().height(65.3.dp).clickable(onClick = onTap).semantics { contentDescription = "$title, " + if (on) "on" else "off" }
        .padding(start = 12.6.dp, end = 20.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(38.dp).clip(CircleShape).background(Color(0x14000000))) { NavGlyph(glyph, 0xFF8E8E93.toInt(), Modifier.fillMaxSize()) }
        T(title, 20f, label, modifier = Modifier.weight(1f).padding(start = 13.7.dp))
        Box(Modifier.size(51.dp, 31.dp).clip(RoundedCornerShape(15.5.dp)).background(if (on) Color(0xFF34C759) else Color(0x29787880))) {
            Box(Modifier.offset(x = 2.dp + 20.dp * knob.value, y = 2.dp).size(27.dp).shadow(2.dp, CircleShape).clip(CircleShape).background(Color.White))
        }
    }
}

/**
 * trafficAlertCard — Apple's traffic alert during a drive (owner 2026-12-24): white rounded card right above the arrival tray. Left the incident's
 * icon (the one on the map), then a bold title ("Crash Ahead") over a grey line ("I-95 N · 2.1 mi", the distance counts down), X at the right. A faster
 * route has two capsules below: grey "No", green "Yes" (drives it). The thin bar at the bottom runs out in the time Apple gives (20 s), then the card
 * goes by itself, which means "No". Off switch: "Traffic Alerts" in Voice & Settings and in Preferences. [alert] = NavTrip.State.alert.
 * Status: compile-only; phone UNVERIFIED.
 */
@Composable
private fun TrafficAlertCard(alert: org.json.JSONObject?, fill: Color, label: Color, secondary: Color) {
    val ctx = LocalContext.current
    var last by remember { mutableStateOf<org.json.JSONObject?>(null) }   // stays for the way out
    if (alert != null) last = alert
    AnimatedVisibility(alert != null, enter = slideInVertically(tween(CARD_MS, easing = CARD)) { it } + fadeIn(tween(ANIM_MS, easing = EASE)),
        exit = slideOutVertically(tween(ANIM_MS, easing = EASE)) { it } + fadeOut(tween(ANIM_MS, easing = EASE))) {
        val a = last ?: return@AnimatedVisibility
        val key = a.optString("key"); val seconds = a.optInt("seconds", 20).coerceAtLeast(1)
        val bar = remember(key) { Animatable((1f - (System.currentTimeMillis() - a.optLong("sinceMs")) / (seconds * 1000f)).coerceIn(0f, 1f)) }
        LaunchedEffect(key) { DiagLog.post("iosnav alert card ${a.optString("style")}"); bar.animateTo(0f, tween((bar.value * seconds * 1000).toInt(), easing = androidx.compose.animation.core.LinearEasing)) }
        fun answer(yes: Boolean) { DiagLog.post("iosnav alert answer yes=$yes"); NavTrip.answerAlert(yes) }
        Column(Modifier.fillMaxWidth().padding(start = 17.dp, end = 17.dp, bottom = 8.dp).glassShadow(8.dp, RoundedCornerShape(28.dp)).clip(RoundedCornerShape(28.dp)).mapGlass(28.dp, fill.alpha < 1f, glassFade()).background(fill)
            .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {}) {
            Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 12.dp, top = 14.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                if (a.optInt("kind") > 0) Box(Modifier.padding(end = 12.dp)) { com.iosmaps.rea.IncidentIcon(a.optInt("kind"), 40f) }
                Column(Modifier.weight(1f)) {
                    T(a.optString("title"), 20f, label, FontWeight.Bold, maxLines = 2)
                    val line = a.optString("subtitle").replace("{distance}", formatDistance(ctx, a.optDouble("metres", 0.0)))
                    if (line.isNotEmpty()) T(line, 17f, secondary, maxLines = 2)
                }
                CloseX(32.dp, Color(0x1F767680), label) { answer(false) }
            }
            val buttons = a.optJSONArray("buttons")
            if (buttons != null && buttons.length() > 0) Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 14.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                for (i in 0 until buttons.length()) {
                    val yes = buttons.getJSONArray(i).optBoolean(1)
                    Box(Modifier.weight(1f).height(48.dp).clip(CircleShape).background(if (yes) Color(0xFF34C759) else Color(0x1F767680)).clickable { answer(yes) }, contentAlignment = Alignment.Center) {
                        T(buttons.getJSONArray(i).optString(0), 18f, if (yes) Color.White else label, FontWeight.SemiBold)
                    }
                }
            }
            Box(Modifier.fillMaxWidth(bar.value).height(3.dp).background(SYSTEM_BLUE))
        }
    }
}

/** settingsCard — "Voice & Settings": traffic alerts, avoid tolls / highways / live traffic, distances, voice, spoken voice, volume, wake. */
@Composable
private fun SettingsCard(prefs: android.content.SharedPreferences, fill: Color, label: Color, onClose: () -> Unit, onVoiceLevel: (Int) -> Unit, onVolume: (Int) -> Unit) {
    var tick by remember { mutableIntStateOf(0) }
    val maxH = (LocalConfiguration.current.screenHeightDp * 0.6f).dp
    Column(Modifier.shadow(10.dp, RoundedCornerShape(14.dp)).clip(RoundedCornerShape(14.dp)).background(fill)
        .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {}.padding(16.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(bottom = 6.dp)) {
            T("Voice & Settings", 20f, label, FontWeight.Bold, Modifier.weight(1f))
            CloseX(30.dp, Color(0xFFE5E5EA), Color(0xFF8E8E93), onClose)
        }
        Column(Modifier.heightIn(max = maxH).verticalScroll(rememberScrollState())) {
            key(tick) {
                fun toggle(key: String, def: Boolean) { prefs.edit().putBoolean(key, !prefs.getBoolean(key, def)).apply(); NavTrip.pushSettings(); tick++ }
                SettingRow("Traffic Alerts", if (prefs.getBoolean(NavTrip.KEY_TRAFFIC_ALERTS, true)) "On" else "Off", label) { toggle(NavTrip.KEY_TRAFFIC_ALERTS, true) }
                SettingRow("Avoid Tolls", if (prefs.getBoolean(NavTrip.KEY_AVOID_TOLLS, false)) "On" else "Off", label) { toggle(NavTrip.KEY_AVOID_TOLLS, false) }
                SettingRow("Avoid Highways", if (prefs.getBoolean(NavTrip.KEY_AVOID_HIGHWAYS, false)) "On" else "Off", label) { toggle(NavTrip.KEY_AVOID_HIGHWAYS, false) }
                SettingRow("Ignore Live Traffic", if (prefs.getBoolean("NavigationDirectionsIgnoreLiveTraffic", false)) "On" else "Off", label) { toggle("NavigationDirectionsIgnoreLiveTraffic", false) }
                val units = arrayOf("FromLocale", "Metric", "Imperial")
                ChoiceRow("Distances", listOf("Region default", "Kilometres", "Miles"), units.indexOf(prefs.getString(NavTrip.KEY_DISTANCE_UNITS, "FromLocale") ?: "FromLocale").coerceAtLeast(0), label) {
                    prefs.edit().putString(NavTrip.KEY_DISTANCE_UNITS, units[it]).apply(); NavTrip.pushSettings(); tick++
                }
                ChoiceRow("Voice", listOf("All Voice Guidance", "Alerts Only", "No Voice Guidance"), prefs.getInt(NavTrip.KEY_VOICE_LEVEL, 0).coerceIn(0, 2), label) {
                    prefs.edit().putInt(NavTrip.KEY_VOICE_LEVEL, it).apply(); NavTrip.pushSettings(); onVoiceLevel(it); tick++
                }
                val names = NavVoice.CHOICES.map { c -> if (c == NavVoice.GOOGLE) "Google (phone)" else if (c == NavVoice.GOOGLE_ONLINE) c else c + if (NavVoice.hasRelay()) "" else " (no token: Google plays)" }
                ChoiceRow("Spoken Voice", names, NavVoice.CHOICES.indexOf(prefs.getString(NavTrip.KEY_SPOKEN_VOICE, NavVoice.CHOICES[0]) ?: "").coerceAtLeast(0), label) {
                    prefs.edit().putString(NavTrip.KEY_SPOKEN_VOICE, NavVoice.CHOICES[it]).apply(); tick++
                }
                ChoiceRow("Voice Volume", listOf("Softer Volume", "Normal Volume", "Louder Volume"), prefs.getInt(NavTrip.KEY_VOICE_VOLUME, 1).let { if (it in 0..2) it else 1 }, label) {
                    prefs.edit().putInt(NavTrip.KEY_VOICE_VOLUME, it).apply(); onVolume(it); tick++
                }
                SettingRow("Directions Wake Device", if (prefs.getBoolean(NavTrip.KEY_WAKE_DEVICE, true)) "On" else "Off", label) { toggle(NavTrip.KEY_WAKE_DEVICE, true) }
                SettingRow("Directions on Radio", if (prefs.getBoolean("SpokenGuidanceUseHFP", false)) "On" else "Off", label) { toggle("SpokenGuidanceUseHFP", false) }
                SettingRow("Directions Pause Spoken Audio", if (prefs.getBoolean("SpokenGuidancePauseSpokenAudio", true)) "On" else "Off", label) { toggle("SpokenGuidancePauseSpokenAudio", true) }
            }
        }
    }
}

@Composable
private fun SettingRow(name: String, value: String, label: Color, onTap: () -> Unit) {
    Row(Modifier.fillMaxWidth().clickable { onTap(); DiagLog.post("iosnav setting $name") }.padding(vertical = 10.dp)) {
        T(name, 17f, label, modifier = Modifier.weight(1f)); T(value, 17f, SYSTEM_BLUE)
    }
}

@Composable
private fun ChoiceRow(name: String, options: List<String>, current: Int, label: Color, onPick: (Int) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth().clickable { open = true }.padding(vertical = 10.dp)) {
        T(name, 17f, label, modifier = Modifier.weight(1f))
        Box {
            T(options.getOrElse(current) { "" }, 17f, SYSTEM_BLUE)
            DropdownMenu(open, { open = false }) {
                options.forEachIndexed { i, o ->
                    DropdownMenuItem(text = { Text((if (i == current) "✓ " else "") + o) }, onClick = { open = false; onPick(i); DiagLog.post("iosnav setting $name=$o") })
                }
            }
        }
    }
}

/** detailsSheet — "Details" + X; My Location, every step (arrow, distance bold, sentence grey), destination; Report / Share. */
@Composable
private fun DetailsSheet(ctx: Context, s: NavTrip.State, route: NavModel.Route, night: Boolean, label: Color, secondary: Color, onClose: () -> Unit) {
    Column(Modifier.fillMaxWidth().padding(top = 70.dp).clip(RoundedCornerShape(38.dp, 38.dp, 0.dp, 0.dp))
        .background(if (night) Color(0xFF1C1C1E) else Color(0xFFF2F2F7)).padding(start = 16.dp, end = 16.dp, top = 20.dp)) {
        Row(Modifier.padding(start = 4.dp, bottom = 18.dp), verticalAlignment = Alignment.CenterVertically) {
            T("Details", 34f, label, FontWeight.Bold, Modifier.weight(1f))
            CloseX(44.dp, if (night) Color(0xFF2C2C2E) else Color(0x14000000), label, onClose)
        }
        val ink = label.toArgbInt()
        LazyColumn(Modifier.fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(if (night) Color(0xFF2C2C2E) else Color.White)) {
            item { DetailsRow({ Box(Modifier.size(30.dp).clip(CircleShape).background(SYSTEM_BLUE)) { NavGlyph("recenter", 0xFFFFFFFF.toInt(), Modifier.fillMaxSize()) } }, "My Location", null, label, secondary, night) }
            itemsIndexed(route.steps) { _, r ->
                val arrow = arrowFor(r.maneuver)
                DetailsRow({ ArrowGlyph(arrow, 30f, ink, Modifier.size(30.dp)) }, listDistance(ctx, r.distanceMeters),
                    r.list.ifEmpty { r.sign.ifEmpty { instruction(arrow, roadFor(r)) } }, label, secondary, night)
            }
            item { DetailsRow({ NavGlyph("pin", ink, Modifier.size(30.dp)) }, s.destName, null, label, secondary, night) }
            item {
                Row(Modifier.fillMaxWidth().padding(16.dp)) {
                    T("Report an Issue", 20f, Color(0xFF0A84FF), modifier = Modifier.weight(1f).clickable {
                        DiagLog.post("iosnav details report tapped"); Toast.makeText(ctx, "Reports aren't sent from this app", Toast.LENGTH_SHORT).show()
                    })
                    T("Share", 20f, Color(0xFF0A84FF), modifier = Modifier.clickable {
                        val b = StringBuilder("Directions to ").append(s.destName).append('\n')
                        for (r in route.steps) b.append(listDistance(ctx, r.distanceMeters)).append(" — ").append(r.list.ifEmpty { r.sign }).append('\n')
                        ctx.startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, b.toString()), "Share")
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                        DiagLog.post("iosnav details share")
                    })
                }
            }
        }
    }
}

@Composable
private fun DetailsRow(icon: @Composable () -> Unit, title: String, second: String?, label: Color, secondary: Color, night: Boolean) {
    Column {
        Row(Modifier.fillMaxWidth().padding(start = 14.dp, end = 16.dp, top = 14.dp, bottom = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            icon()
            Column(Modifier.weight(1f).padding(start = 28.dp)) {
                T(title, 20f, label, FontWeight.Bold)
                if (second != null) T(second, 20f, secondary, maxLines = 3)
            }
        }
        Box(Modifier.fillMaxWidth().padding(start = 72.dp).height(0.5.dp).background(if (night) Color(0x33FFFFFF) else Color(0x26000000)))
    }
}
