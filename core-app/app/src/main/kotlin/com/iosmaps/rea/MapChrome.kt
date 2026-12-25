package com.iosmaps.rea

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.log10
import kotlin.math.pow
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.draw.drawBehind
import androidx.compose.runtime.snapshotFlow

/**
 * MapChrome — the remaining main-screen map controls from the REA checklist (journal "MAIN-SCREEN ITEM
 * CHECKLIST"), driven by the Google map until the Apple map works.
 *
 * REA-VERIFIED (Maps sha ffd33e78…, codex-review/evidence):
 * - FloatingControlsOverlay::_leadingBottomAlignedControls (rea-bottom-leading-controls.json) builds the
 *   LEFT bottom-aligned stack in this order: 0x20 venue/floor, 0x800 compass, 8 pitch ("pitchControls"),
 *   0x8000 floating profile. Ordinary default mask 0x82b ⇒ compass + pitch (venue only in venues,
 *   profile not in the ordinary mask) → [LeadingMapControls].
 * - _desiredFloatingControlsForCurrentState clears bit 8 (pitch) only when _testing_hidePitchButton is set.
 * - Compass = MapKit MKCompassButton (LookAroundContainerViewController ivar _floatingCompassButton;
 *   IOSBasedChromeViewController _refreshCompassButton). Apple docs: shows the map heading, tap turns the
 *   map north-up, visibility can be always or only when the heading changes.
 * - Pitch = Maps.MapsPitchButton (delegate mapsPitchButtonDidTapToggle:, _internal_isPitchButtonAllowedForMapView:,
 *   _wasBelowMinPitchZoom). Strings "2D mode" / "3D mode" (rea/strings_en.json).
 * - Recenter = Maps.IOSRecenterButtonOverlay (IOSChromeViewController ivar, delegate protocol), created
 *   post-map on phone, initially hidden; string "Recenter".
 * - Search Here = Maps.RedoSearchChromeOverlay (RedoSearchContainerViewController, bottomConstraint,
 *   setHidden:animated:, alpha); strings "Search here" [Button Title], "No results found in this area."
 * - Scale = Maps.MapScaleChromeOverlay wrapping MapKit MKScaleView (topConstraint, scaleVisibility,
 *   status-banner avoidance). Apple docs: visible always or only while the map scale changes.
 * NOT YET RESOLVED (REA session unavailable 2026-11-29 — Codex is repairing Claude's session): the value
 * Maps passes to setScaleVisibility:/compass visibility (used here: "only while changing", Apple's other
 * option), MapsPitchButton's artwork (used here: the "2D"/"3D" text), minimum pitch zoom, the Recenter
 * activation rule (used here: shown after the user pans away while the map was following the location),
 * all geometry. Every such value is in [ChromeProvisional].
 * Diagnostics: DiagLog (imelog/iosmaps-map) on every tap. Status: source + syntax check only.
 */

/** Live Google-map camera facts the chrome needs; written by MainActivity on the main thread. */
object MapChromeState {
    var bearing by mutableStateOf(0f)
    var tilt by mutableStateOf(0f)
    var zoom by mutableStateOf(0f)
    var latitude by mutableStateOf(0.0)
    var longitude by mutableStateOf(0.0) // Look Around opens at the map centre when no place is selected
    /** Bumped on every camera move; the scale bar shows while it keeps changing. */
    var zoomTick by mutableStateOf(0)
    var showRecenter by mutableStateOf(false)
    var showSearchHere by mutableStateOf(false)
    /** Google indoor maps (MainActivity OnIndoorStateChangeListener): focused building's level short names (top floor
     * first as Google lists them), the active index, and the action that activates a level. Empty = no building focused. */
    var indoorLevels by mutableStateOf<List<String>>(emptyList())
    var indoorActive by mutableStateOf(-1)
    var onIndoorLevel: (Int) -> Unit = {}
    /** "Browse JFK" pill text while a place opened from an airport list is shown; tap opens the airport card. */
    var browseVenue by mutableStateOf<String?>(null)
    var onBrowseVenue: () -> Unit = {}
    /** 3D buildings layer on/off — the 2D/3D button's job (user 2026-11-29). */
    var buildings by mutableStateOf(true)
    /** True where Apple marks the view centre as a detailed (3D) city - iOS shows its 3D button only there. */
    var daVinciHere by mutableStateOf(true)

    var onCompassTap: () -> Unit = {}
    var onPitchTap: () -> Unit = {}
    var onPitchLongPress: () -> Unit = {} // hold the 3D button: all logging/tracing on/off (MainActivity)
    var onRecenterTap: () -> Unit = {}
}

/** Not REA-resolved yet; each value is a placeholder until traced. */
internal object ChromeProvisional {
    const val minPitchZoom = 15f            // _wasBelowMinPitchZoom threshold unresolved
    const val pitchedTilt = 45f             // 3D tilt the toggle applies
    const val scaleHideDelayMs = 1500L      // "only while the scale changes" linger
    const val fadeMs = 250
    val stackGap = 8.dp                     // same gap as the trailing stack (MapsUiSpacing 8)
    val scaleMaxWidth = 100.dp
    val pillHeight = 36.dp
    val pillPadH = 16.dp
    const val pillTextSp = 15
}

/** ChromeStrings — exact English strings from rea/strings_en.json (Localizable). */
internal object ChromeStrings {
    const val recenter = "Recenter"                         // Recenter
    const val searchHere = "Search here"                    // Search Here [Button Title]
    const val searchHereEmpty = "No results found in this area." // Search Here Error [Button Title]
    const val mode2d = "2D mode"                            // 2D mode
    const val mode3d = "3D mode"                            // 3D mode
}

/**
 * leadingMapControls — white 48-pt circles stacked bottom-LEFT above the card, REA order:
 * compass (only while the map is rotated) then the 2D/3D pitch button (only at/above the pitch zoom).
 * Purpose/Contract: observe only the compass visibility threshold in composition, not every bearing tick.
 * MainScreen's enabled flag gates hidden group actions; each exiting control also drops input/semantics immediately.
 * Invocation: MainScreen's leading stack. Verification: source/syntax only; rendered transition pending.
 */
@Composable
internal fun LeadingMapControls(buttonSize: androidx.compose.ui.unit.Dp, modifier: Modifier, pitchAllowed: Boolean = true, enabled: Boolean = true) {
    val showCompass by remember { derivedStateOf { kotlin.math.abs(normalizedBearing(MapChromeState.bearing)) > 0.5f } }
    // 2D/3D button (user 2026-11-29 "add back the 3d 2d button"; 2026-12-21 "Do what iOS does"): shown where Apple marks a
    // detailed 3D city at the view (iOS sim: no 3D button at Rehoboth, bit1 0), and always while 3D is on so it can be undone.
    val showPitch = pitchAllowed && (MapChromeState.daVinciHere || MapChromeState.buildings)
    Column(modifier, verticalArrangement = Arrangement.spacedBy(ChromeProvisional.stackGap)) {
        AnimatedVisibility(showCompass, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
            CompassButton(buttonSize, enabled && showCompass)
        }
        // floorButton — iOS level button above 3D (sim simrc-2960/4065: round frosted circle with the floor number "3")
        AnimatedVisibility(MapChromeState.indoorLevels.isNotEmpty(), enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
            FloorButton(buttonSize, enabled)
        }
        AnimatedVisibility(showPitch, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
            PitchButton(buttonSize, enabled && showPitch)
        }
    }
}

private fun normalizedBearing(b: Float): Float = ((b % 360f) + 540f) % 360f - 180f

/**
 * Purpose/Visual: white compass circle with red north/grey south needles and N, rotated against map heading.
 * Invocation: LeadingMapControls; tap keeps the existing north-up callback.
 * Contract: read bearing inside the graphics layer so camera ticks update rotation without composing content.
 * Existing size, center pivot, fade and click bounds are preserved. No extra animator or snapshot.
 * Accessibility: the parent is a labelled north-reset button; decorative N/needles are excluded from semantics.
 * Hidden/exiting state disables clicks and clears semantics without changing the outgoing drawing.
 * Verification: SDK phase contract and syntax review; real heading/fade/tap acceptance pending.
 */
@Composable
private fun CompassButton(size: androidx.compose.ui.unit.Dp, enabled: Boolean) {
    Box(
        Modifier.size(size).glass(CircleShape) /* glass + shadow */
            .then(if (enabled) Modifier else Modifier.clearAndSetSemantics {})
            .semantics { contentDescription = "Reset map north" }
            .clickable(enabled = enabled, role = Role.Button) { DiagLog.post("compass tap bearing=${MapChromeState.bearing}"); MapChromeState.onCompassTap() },
        contentAlignment = Alignment.Center,
    ) {
        Box(Modifier.size(size).clearAndSetSemantics {}.graphicsLayer { rotationZ = -MapChromeState.bearing }, contentAlignment = Alignment.TopCenter) {
            Canvas(Modifier.size(size)) {
                val c = Offset(this.size.width / 2, this.size.height / 2)
                val r = this.size.minDimension * 0.30f
                val w = r * 0.28f
                val north = Path().apply { moveTo(c.x, c.y - r); lineTo(c.x - w, c.y); lineTo(c.x + w, c.y); close() }
                val south = Path().apply { moveTo(c.x, c.y + r); lineTo(c.x - w, c.y); lineTo(c.x + w, c.y); close() }
                drawPath(north, Color(0xFFFF3B30))
                drawPath(south, Color(0xFF8E8E93))
            }
            BasicText("N", Modifier.padding(top = 1.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 9.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
        }
    }
}

/** Purpose/Visual: existing glass 2D/3D circle and artwork; action switches the building layer off/on.
 * Invocation: LeadingMapControls. Contract: one button action uses the existing buildings callback; no layer change here.
 * Hidden/exiting state clears semantics and disables clicks, retaining its fade content.
 * Verification: source semantics review; Android/TalkBack and actual building behavior remain unverified. */
@OptIn(androidx.compose.foundation.ExperimentalFoundationApi::class)
@Composable
private fun PitchButton(size: androidx.compose.ui.unit.Dp, enabled: Boolean) {
    val pitched = MapChromeState.buildings // "2D" = buildings on, tap to flatten
    Box(
        Modifier.size(size).glass(CircleShape) /* glass + shadow */
            .then(if (enabled) Modifier else Modifier.clearAndSetSemantics {})
            .semantics {
                contentDescription = pitchAccessibility(pitched)
                stateDescription = if (pitched) ChromeStrings.mode3d else ChromeStrings.mode2d
            }
            .combinedClickable(enabled = enabled, role = Role.Button, onLongClick = { MapChromeState.onPitchLongPress() }) { MapChromeState.onPitchTap() }, // tap = 3D + raised buildings; hold = logging on/off
        contentAlignment = Alignment.Center,
    ) {
        // Accessibility labels are the original strings; the visible text is provisional artwork.
        BasicText(if (pitched) "2D" else "3D", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.foreground.copy(alpha = 0.56f)))
    }
}

/** floorButton — round frosted circle showing the active floor's short name (iOS "3"); tap opens a frosted capsule
 * listing every floor (Google IndoorBuilding levels), the active one in blue; tapping a floor activates it and closes.
 * The open-list look is not captured in the iOS sim frames (provisional). Log "indoor level tap". */
@Composable
private fun FloorButton(size: androidx.compose.ui.unit.Dp, enabled: Boolean) {
    var open by remember { mutableStateOf(false) }
    val levels = MapChromeState.indoorLevels
    val active = MapChromeState.indoorActive
    val label = { t: String, on: Boolean -> TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, fontWeight = FontWeight.SemiBold,
        color = if (on) Color(0xFF0088FF) else MapsAppearance.foreground.copy(alpha = 0.7f)) }
    if (open && levels.isNotEmpty()) {
        Column(Modifier.width(size).glass(RoundedCornerShape(size / 2)).padding(vertical = 4.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            levels.forEachIndexed { i, name ->
                Box(Modifier.size(size).clickable(enabled = enabled, role = Role.Button) {
                    DiagLog.post("indoor level tap $i '$name'"); MapChromeState.onIndoorLevel(i); open = false
                }, contentAlignment = Alignment.Center) { BasicText(name, style = label(name, i == active)) }
            }
        }
    } else {
        Box(Modifier.size(size).glass(CircleShape).clickable(enabled = enabled, role = Role.Button) { open = true; DiagLog.post("indoor picker open n=${levels.size}") },
            contentAlignment = Alignment.Center) { BasicText(levels.getOrNull(active) ?: levels.firstOrNull() ?: "", style = label("", false)) }
    }
}

/** browseVenuePill — "Browse JFK" capsule above the card (sim simrc-4065/4148) while a place opened from an airport list is shown. */
@Composable
internal fun BrowseVenuePill(modifier: Modifier) {
    val text = MapChromeState.browseVenue
    AnimatedVisibility(text != null && isAirportRowId(PlaceSearch.selectedId), modifier, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
        ChromePill(text ?: "", MapsAppearance.foreground) { DiagLog.post("browse venue tap '$text'"); MapChromeState.onBrowseVenue() }
    }
}

/** Accessibility text for the pitch button (original strings). */
internal fun pitchAccessibility(pitched: Boolean) = if (pitched) ChromeStrings.mode2d else ChromeStrings.mode3d

/** chromePill — white capsule with one line of text (used by Recenter and Search Here). */
@Composable
private fun ChromePill(text: String, tint: Color, onClick: () -> Unit) {
    Box(
        Modifier.height(ChromeProvisional.pillHeight).glass(RoundedCornerShape(ChromeProvisional.pillHeight / 2))
            .clickable(onClick = onClick).padding(horizontal = ChromeProvisional.pillPadH),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(text, style = TextStyle(fontFamily = MapsTypography.family, fontSize = ChromeProvisional.pillTextSp.sp, fontWeight = FontWeight.SemiBold, color = tint))
    }
}

/** recenterPill — "Recenter" capsule centred above the card; shown after panning away from the followed location. */
@Composable
internal fun RecenterPill(modifier: Modifier) {
    AnimatedVisibility(MapChromeState.showRecenter, modifier, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
        ChromePill(ChromeStrings.recenter, Color(0xFF0088FF)) {
            DiagLog.post("recenter tap"); MapChromeState.showRecenter = false; MapChromeState.onRecenterTap()
        }
    }
}

/** searchHerePill — "Search here" capsule centred above the card; shown when the map moved away from shown results. */
@Composable
internal fun SearchHerePill(modifier: Modifier) {
    AnimatedVisibility(MapChromeState.showSearchHere, modifier, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
        ChromePill(ChromeStrings.searchHere, Color(0xFF0088FF)) {
            DiagLog.post("search here tap"); MapChromeState.showSearchHere = false; PlaceSearch.searchHere()
        }
    }
}

/**
 * mapScaleBar — thin black bar with end ticks and a distance label, top of the screen; shown while the
 * zoom changes and for [ChromeProvisional.scaleHideDelayMs] after. Metres per dp = 156543.03392·cos(lat)/2^zoom
 * (Web-Mercator, 256-dp world at zoom 0). Invocation: map chrome. Contract: DistanceUnits supplies the
 * same imperial choice as route/place text; existing 1/2/5 sizing and scale geometry are unchanged.
 * [onPhotos] (satellite view): white with a dark edge, readable on the night side and on snow (owner 2026-12-25; the look is OURS).
 * Verification: source/syntax review; real locale/zoom acceptance pending.
 */
@Composable
internal fun MapScaleBar(modifier: Modifier, onPhotos: Boolean) {
    var visible by remember { mutableStateOf(false) }
    // Shown from the first zoom change until the zoom has rested for scaleHideDelayMs. While it is shown it only looks four times a second:
    // restarting a timer with every picture was part of the heat (owner 2026-12-25).
    LaunchedEffect(Unit) {
        var seen = 0
        while (true) {
            snapshotFlow { MapChromeState.zoomTick }.first { it != seen }
            visible = true
            var rest = 0L
            while (rest < ChromeProvisional.scaleHideDelayMs) {
                seen = MapChromeState.zoomTick
                delay(250)
                rest = if (seen == MapChromeState.zoomTick) rest + 250 else 0
            }
            visible = false
        }
    }
    val metresPerDp = { 156543.03392 * cos(MapChromeState.latitude * PI / 180.0) / 2.0.pow(MapChromeState.zoom.toDouble()) }
    val imperial = DistanceUnits.imperial()
    AnimatedVisibility(visible, modifier, enter = fadeIn(tween(ChromeProvisional.fadeMs)), exit = fadeOut(tween(ChromeProvisional.fadeMs))) {
        // Read in here only: a hidden bar must not follow the camera.
        // label + nice metres change only when the 1/2/5 bucket changes, so this scope recomposes per bucket, not per frame
        val nice by remember(imperial) { derivedStateOf { niceDistance(metresPerDp() * ChromeProvisional.scaleMaxWidth.value, imperial) } }
        val valid by remember { derivedStateOf { metresPerDp().let { it.isFinite() && it > 0 } } }
        if (!valid) return@AnimatedVisibility
        val (label, metres) = nice
        val ink = if (onPhotos) Color.White else MapsAppearance.foreground
        // The bar's length in whole pixels, so a zoom too small to see draws nothing. Only drawn and shifted, never laid out: a new width in
        // layout made Compose record the whole home screen again with every picture.
        val density = androidx.compose.ui.platform.LocalDensity.current
        val length by remember(metres, density) { derivedStateOf {
            with(density) { kotlin.math.round((metres / metresPerDp()).toFloat().coerceIn(1f, ChromeProvisional.scaleMaxWidth.value).dp.toPx()) }
        } }
        // scaleBar — distance label over a thin bar with end ticks, centred at the top of the map; a layer of its own.
        Column(Modifier.width(ChromeProvisional.scaleMaxWidth).graphicsLayer { translationX = (size.width - length) / 2 }) {
            BasicText(label, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 11.sp, fontWeight = FontWeight.SemiBold, color = ink,
                shadow = if (onPhotos) Shadow(Color.Black.copy(alpha = 0.8f), blurRadius = 6f) else null))
            Spacer(Modifier.height(2.dp))
            Spacer(Modifier.width(ChromeProvisional.scaleMaxWidth).height(6.dp).graphicsLayer().drawBehind {
                val t = 2.dp.toPx()
                fun bar(color: Color, edge: Float) {
                    drawRect(color, Offset(-edge, size.height - t - edge), Size(length + 2 * edge, t + 2 * edge))
                    drawRect(color, Offset(-edge, -edge), Size(t + 2 * edge, size.height + 2 * edge))
                    drawRect(color, Offset(length - t - edge, -edge), Size(t + 2 * edge, size.height + 2 * edge))
                }
                if (onPhotos) bar(Color.Black.copy(alpha = 0.35f), 1.dp.toPx())
                bar(ink, 0f)
            })
        }
    }
}

/** Largest 1/2/5×10ⁿ distance ≤ max, as (label, metres). */
private fun niceDistance(maxMetres: Double, imperial: Boolean): Pair<String, Double> {
    // Heckbert "nice number" (floor variant): p = 10^floor(log10 v) so 1·p <= v always, also for v < 1
    // (the old loop started at p = 1 and crashed for 0.19–0.99 mi: NoSuchElementException, 2026-11-29 phone trace).
    fun nice(v: Double): Double { val p = 10.0.pow(floor(log10(v))); val f = v / p; return (if (f >= 5) 5.0 else if (f >= 2) 2.0 else 1.0) * p }
    if (!(maxMetres > 0) || !maxMetres.isFinite()) return "" to 0.0
    return if (imperial) {
        val feet = maxMetres / 0.3048
        if (feet < 1000) nice(feet).let { "${it.toInt()} ft" to it * 0.3048 }
        else nice(feet / 5280).let { (if (it >= 1) "${it.toInt()} mi" else "${"%.1f".format(it)} mi") to it * 1609.344 }
    } else {
        if (maxMetres < 1000) nice(maxMetres).let { "${it.toInt()} m" to it }
        else nice(maxMetres / 1000).let { "${it.toInt()} km" to it * 1000 }
    }
}
