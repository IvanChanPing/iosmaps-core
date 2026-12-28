package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.ui.composed
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.zIndex
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.runtime.rememberCoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlin.math.roundToInt
import androidx.compose.ui.layout.positionInRoot
import androidx.compose.runtime.DisposableEffect
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.layout
import androidx.compose.animation.core.animate
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.unit.Velocity
import androidx.compose.ui.draw.clipToBounds
import android.content.Intent
import android.graphics.BitmapFactory
import android.location.Location
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.widget.Toast
import androidx.compose.material.icons.outlined.Delete
import androidx.compose.material.icons.outlined.IosShare
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.gestures.AnchoredDraggableState
import androidx.compose.foundation.gestures.AnchoredDraggableDefaults
import androidx.compose.foundation.gestures.DraggableAnchors
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.anchoredDraggable
import androidx.compose.foundation.gestures.animateTo
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.key
import androidx.compose.runtime.getValue
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject
import java.util.Locale
import java.util.concurrent.Executors

/**
 * IosChrome — the iOS 26 floating chrome the user asked for on 2026-11-29 from the YouTube
 * recording ("How to view apple map in 3D", @NVGTechOfficial), screenshots in this session:
 *
 * - [glass]: the "liquid glass" material on every floating surface. LIMIT (researched 2026-11-29):
 *   real refraction (Kyant backdrop) must sample what is behind the glass, but Google's MapView draws
 *   into a SurfaceView, which no Compose/RenderNode layer can sample, and Google documents no
 *   TextureView mode (Mapbox and HERE have one; Google does not). So this is the glass LOOK only:
 *   translucent white body, a lit top sheen and a light-to-dark rim. No backdrop blur/refraction.
 * - [MapModesPanel]: floating panel, inset from both sides and the bottom (it does NOT run edge to
 *   edge), all four corners round, centred "Map Modes" title, X circle top-right, four square
 *   tiles with labels, selected tile ringed blue; dragging it up expands it to show the
 *   Traffic / Labels switches in a rounded group; dragging down collapses, then dismisses.
 * - Place card ([PlaceHeader], [PlaceBody], [PlaceActionPill]): share circle left, centred name +
 *   category, X circle right; three action buttons (Directions filled, Call, Website tinted);
 *   Hours / rating / Distance row; photo strip; floating "+ ☆ …" pill at the bottom. Scrolled down
 *   (card at its small height) only the header row shows.
 *
 * Value sources: strings from rea/strings_en.json where they exist ("Map Modes", "Directions",
 * "Call", "Website", "Hours", "Distance", "Explore", "Driving", "Transit", "Satellite").
 * "Traffic", "Labels", "Closed" are NOT in that file — taken from the recording. Every size,
 * colour and corner in [ChromeGlass] is read off the recording frames, not REA — fix-up queue.
 * Data: Google Places API (New) details + photo media (contract read 2026-11-29 with curl:
 * nationalPhoneNumber, websiteUri, currentOpeningHours.openNow, rating, userRatingCount,
 * photos[].name; photo media 302 → image/jpeg). Diagnostics: DiagLog (imelog/iosmaps-map).
 */
internal object ChromeGlass {
    val fill = 0.80f                          // white body alpha over the map (recording: map faintly visible)
    // [C1] 2026-11-30 map blur OFF (user: "disable the blur for now because it's just making things worse").
    // false = panels are the plain translucent white body (fill alpha) + shadow, no GlassBackdrop snapshots at all;
    // MainActivity.snapshotGlassBackdrop/trackGlass return immediately. true = the old snapshot blur comes back unchanged.
    const val mapBlur = false
    val blurFill = 0.30f                      // white body alpha when the blurred map (GlassBackdrop) is drawn underneath
    const val blurFadeMs = 150                // blurred backdrop fade in/out (camera idle / moving)
    val rimTop = Color.White.copy(alpha = 0.95f)
    val rimBottom = Color.Black.copy(alpha = 0.10f)
    val rimWidth = 0.75.dp
    val panelCorner = 32.dp                   // Map Modes panel + place card (same as Decided.cardCorner)
    val panelInset = 8.dp                     // gap to the screen sides and bottom (recording)
    val circleButton = 44.dp                  // share / X circles
    // Dark mode (user 2026-12-04 iOS dark screenshots): grey fills get stronger on the dark panel; dark values matched by eye.
    val circleFill get() = if (MapsAppearance.night) Color(0x3D767680) else Color(0x1F767680)
    // Purpose/Invocation: PlaceHeader Share/X use filled circles from the supplied Golden Gate reference.
    // Contract: opaque palette-derived fill; shared circleFill remains unchanged for other screens.
    // Visual: white by day, existing dark tint over the dark panel by night; no backdrop shows through.
    // Verification: reference/source and PSI checks; device appearance awaits an authorized build.
    val placeHeaderButtonFill get() = if (MapsAppearance.night) circleFill.compositeOver(MapsAppearance.panel) else MapsAppearance.panel
    val tileCorner = 12.dp
    val modeTileCorner = 10.dp                // iOS MapViewModeGridButtonView setCornerRadius:10 (REA Maps 24B156, ev ui-mm-tile-init)
    val tileRing = 2.5.dp
    val tileGap = 10.dp
    val actionHeight = 53.dp                  // iPhone card, simulator 2026-12-05
    val actionCorner = 20.dp
    val blue = Color(0xFF0088FF)              // = Verified.userLocationTint
    val teal = Color(0xFF34C3D6)              // selected map-mode tile ring (recording)
    val blueTint = Color(0x260088FF)
    val green = Color(0xFF34C759)
    val red = Color(0xFFFF3B30)
    val gray = Color(0xFF8E8E93)
    val photoHeight = 175.dp                  // iPhone card: square pictures, 10 pt apart
    val photoCorner = 26.dp
    val pillHeight = 44.dp
    const val animMs = 250
    val modeDismissTravel = 24.dp // existing further-down dismissal distance, no longer an expand/collapse trigger
    const val photoCount = 5
}

internal object ChromeText {
    const val mapModes = "Map Modes"          // [Map Mode Picker] Map Modes
    const val traffic = "Traffic"             // recording (not in strings_en.json)
    const val labels = "Labels"               // recording (not in strings_en.json)
    const val directions = "Directions"       // [Route Planning] Directions Title
    const val call = "Call"                   // Call
    const val website = "Website"             // Publishers_Website_Action_Row
    const val hours = "Hours"                 // Hours [Placecard]
    const val open = "Open"                   // Open [Ridesharing]
    const val closed = "Closed"               // recording counterpart of Open (not in strings_en.json)
    const val distance = "Distance"           // [Library Places] Distance
    const val order = "Order"                 // iOS 4th place action (user screenshots 2026-12-05)
    const val accepts = "Accepts"             // iOS ribbon RibbonItemTypeAcceptsPayments title (sim 09_place_tartine)
}

/** Purpose/Visual: shared day/night panel body, optional sheen and rim, using the existing glass geometry.
 * Invocation: home controls, Directions, Map Modes and place cards call glass.
 * Contract: MapsAppearance supplies the neutral body; shadows and decorative/image colors retain their roles.
 * Verification: source/syntax checks; phone rendering pending. */
internal fun Modifier.glass(shape: Shape, fill: Float = ChromeGlass.fill): Modifier =
    // floatingShadow — every floating surface casts a soft shadow onto the map (user 2026-11-29)
    this.shadow(16.dp, shape, clip = false, ambientColor = Color.Black.copy(alpha = 0.22f), spotColor = Color.Black.copy(alpha = 0.38f)) // more visible (user 2026-11-30)
        .clip(shape)
        // [C1] blur off: plain translucent body (the pre-blur look). Flip ChromeGlass.mapBlur to bring the blur back.
        .then(if (ChromeGlass.mapBlur) Modifier.blurredMapBehind(fill) else Modifier.background(MapsAppearance.panel.copy(alpha = fill)))
        .then(
            if (DevFlags.liquidGlass) Modifier
                .background(Brush.verticalGradient(listOf(Color.White.copy(alpha = 0.35f), Color.Transparent)))
                .border(ChromeGlass.rimWidth, Brush.verticalGradient(listOf(ChromeGlass.rimTop, ChromeGlass.rimBottom)), shape)
            else Modifier, // plain transparent: just the translucent body + shadow
        )

/**
 * blurredMapBehind — frosted-glass body: this surface's own slice of the blurred map snapshot (GlassBackdrop) drawn
 * under a translucent white layer (ChromeGlass.blurFill when the blur is showing, else [fill]). Surfaces asked for a
 * near-opaque fill (e.g. Directions 0.97) keep that fill. Blur fades out while the camera moves.
 */
private fun Modifier.blurredMapBehind(fill: Float): Modifier = composed {
    var topLeft by remember { mutableStateOf(Offset.Zero) }
    val img = GlassBackdrop.image
    val show by animateFloatAsState(if (GlassBackdrop.shown && img != null) 1f else 0f, tween(ChromeGlass.blurFadeMs), label = "glassBlur")
    val bodyAlpha = if (fill == ChromeGlass.fill) fill + (ChromeGlass.blurFill - fill) * show else fill
    this.onGloballyPositioned { topLeft = it.boundsInWindow().topLeft }
        .drawBehind {
            if (img != null && show > 0f) {
                // screen point P (map-local) -> snapshot point S = c + (P - c - shift) / k  (follows pans + zoom)
                val d = GlassBackdrop.DOWNSCALE.toFloat(); val k = GlassBackdrop.zoomScale.coerceAtLeast(0.05f)
                val cx = img.width * d / 2f; val cy = img.height * d / 2f
                val px = topLeft.x - GlassBackdrop.mapOrigin.x; val py = topLeft.y - GlassBackdrop.mapOrigin.y
                val sxF = (cx + (px - cx - GlassBackdrop.shift.x) / k) / d; val syF = (cy + (py - cy - GlassBackdrop.shift.y) / k) / d
                val sw = (size.width / k / d).toInt().coerceIn(1, img.width)
                val sh = (size.height / k / d).toInt().coerceIn(1, img.height)
                val sx = sxF.toInt().coerceIn(0, img.width - sw)
                val sy = syF.toInt().coerceIn(0, img.height - sh)
                drawImage(img, IntOffset(sx, sy), IntSize(sw, sh), IntOffset.Zero, IntSize(size.width.toInt(), size.height.toInt()),
                    alpha = show, filterQuality = FilterQuality.Low)
            }
            drawRect(MapsAppearance.panel.copy(alpha = bodyAlpha))
        }
}

private val title17 get() = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center)

/** Purpose: draw the existing circular action with a caller-owned background.
 * Invocation: PlaceHeader opts into an opaque fill; MapModes and Directions retain the default.
 * Contract: fill affects only background pixels; dimensions, icon tint, shadow, semantics and click remain unchanged.
 * Visual: filled place-header Share/X circles; existing translucent circles elsewhere.
 * Verification: caller/source and PSI checks; no device rendering claim. */
@Composable
internal fun CircleIconButton(icon: Int, description: String, onClick: () -> Unit, iconHeight: androidx.compose.ui.unit.Dp = 15.dp, size: androidx.compose.ui.unit.Dp = ChromeGlass.circleButton, fill: Color = ChromeGlass.circleFill) {
    Box(
        // circleGlassButton — caller-selected fill with the existing thin light ring.
        Modifier.size(size)
            .shadow(6.dp, CircleShape, clip = false, ambientColor = Color.Black.copy(alpha = 0.20f), spotColor = Color.Black.copy(alpha = 0.32f)) // more visible (user 2026-11-30)
            .clip(CircleShape).background(fill)
            .border(1.dp, Color.White.copy(alpha = if (MapsAppearance.night) 0.12f else 0.7f), CircleShape).clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Image(painterResource(icon), contentDescription = description, modifier = Modifier.height(iconHeight), colorFilter = ColorFilter.tint(MapsAppearance.foreground.copy(alpha = 0.56f)))
    }
}

// ───────────────────────────── Map Modes ─────────────────────────────

/** Tile label as in the recording (UK build says "Public Transport" for Transit). */
private fun modeLabel(mode: MapMode) = if (mode == MapMode.Transit) "Public Transport" else mode.title

/**
 * mapModeThumb — drawn stand-ins for Apple's tile pictures (recording): blue map with white blocks and
 * a dark diagonal road (Explore), white road with an orange route (Driving), white transit curves
 * (Public Transport), pale aerial texture (Satellite).
 */
private fun DrawScope.drawMapThumb(mode: MapMode) {
    val w = size.width; val h = size.height
    if (mode == MapMode.Satellite) {
        drawRect(Color(0xFFEDE8DC))
        val r = java.util.Random(7)
        repeat(40) {
            drawCircle(Color(0xFF6B5E4A).copy(alpha = 0.2f + r.nextFloat() * 0.4f), radius = w * (0.01f + r.nextFloat() * 0.03f),
                center = Offset(w * r.nextFloat(), h * r.nextFloat()))
        }
        return
    }
    drawRect(Brush.linearGradient(listOf(Color(0xFF8CCBF2), Color(0xFF4A9FE0)), start = Offset.Zero, end = Offset(w, h)))
    listOf(0.58f to 0.14f, 0.74f to 0.34f, 0.18f to 0.64f).forEach { (x, y) ->
        drawRoundRect(Color.White.copy(alpha = 0.55f), topLeft = Offset(w * x, h * y), size = Size(w * 0.16f, h * 0.12f), cornerRadius = CornerRadius(w * 0.03f))
    }
    when (mode) {
        MapMode.Explore -> drawLine(Color(0xFF2C3E57), Offset(-w * 0.1f, h * 0.95f), Offset(w * 0.75f, -h * 0.1f), strokeWidth = w * 0.16f)
        MapMode.Driving -> {
            drawLine(Color.White, Offset(w * 0.12f, h * 1.1f), Offset(w * 0.68f, -h * 0.1f), strokeWidth = w * 0.16f)
            drawLine(Color(0xFFFF8A3D), Offset(w * 0.12f, h * 1.1f), Offset(w * 0.68f, -h * 0.1f), strokeWidth = w * 0.06f)
        }
        else -> {
            val stroke = Stroke(width = w * 0.05f)
            drawPath(Path().apply { moveTo(0f, h * 0.8f); quadraticTo(w * 0.5f, h * 0.4f, w, h * 0.12f) }, Color.White, style = stroke)
            drawPath(Path().apply { moveTo(w * 0.3f, h); quadraticTo(w * 0.42f, h * 0.45f, w * 0.92f, 0f) }, Color.White, style = stroke)
        }
    }
}

/** iOS Map Modes tile art from Maps.app Assets.car (mswitch-<mode>-<light|dark>@3x, decoded by codex-review car_unpacker).
 * Satellite: the Assets.car copy decodes corrupt (LZFSE block seam), so mswitch_satellite is a RECREATION from real iOS
 * satellite imagery (gspe11 style 7, z18, rotated 32 deg, 486x342 like the original). Light/dark follows MapsAppearance.night. */
private fun modeArt(mode: MapMode): Int? = mapModeArtFor(mode)

/** mapModeArtCache — the 7 Map Modes tile pictures (486x342 PNGs) decoded ONCE on a background thread at app start
 * (MainActivity.onCreate -> preload). Why: phone trace 2026-12-06 14:34, frame t=25.67 s (Map Modes open) took 33 ms,
 * 7 ms of it decoding these PNGs inside composition through painterResource on the main thread. Same density
 * scaling as painterResource (BitmapFactory.decodeResource). If the preload has not finished, the tile falls back
 * to painterResource, so nothing changes visually. Log "perf: mapModeArt preloaded n=..". Phone-unverified. */
internal object MapModeArt {
    private val cache = java.util.concurrent.ConcurrentHashMap<Int, ImageBitmap>()
    private val ids = intArrayOf(
        R.drawable.mswitch_explore_light, R.drawable.mswitch_explore_dark, R.drawable.mswitch_driving_light,
        R.drawable.mswitch_driving_dark, R.drawable.mswitch_transit_light, R.drawable.mswitch_transit_dark, R.drawable.mswitch_satellite,
    )
    fun get(id: Int): ImageBitmap? = cache[id]
    fun preload(res: android.content.res.Resources) {
        Thread({
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND)
            val t0 = System.nanoTime()
            ids.forEach { id -> if (!cache.containsKey(id)) runCatching { BitmapFactory.decodeResource(res, id) }.getOrNull()?.let { cache[id] = it.asImageBitmap() } }
            DiagLog.post("perf: mapModeArt preloaded n=${cache.size} ms=${(System.nanoTime() - t0) / 1_000_000}")
        }, "MapModeArtPreload").apply { isDaemon = true }.start()
    }
}

private fun mapModeArtFor(mode: MapMode): Int? = when (mode) {
    MapMode.Explore -> if (MapsAppearance.night) R.drawable.mswitch_explore_dark else R.drawable.mswitch_explore_light
    MapMode.Driving -> if (MapsAppearance.night) R.drawable.mswitch_driving_dark else R.drawable.mswitch_driving_light
    MapMode.Transit -> if (MapsAppearance.night) R.drawable.mswitch_transit_dark else R.drawable.mswitch_transit_light
    MapMode.Satellite -> R.drawable.mswitch_satellite
}

private enum class MapModesDetent { Collapsed, Expanded, Dismissed }

/**
 * Purpose: make Map Modes height follow the finger instead of toggling after a fixed drag threshold.
 * Invocation: vertical panel drag or grabber tap; Close and settled pull-down dismissal call onClose.
 * Contract: Foundation owns drag/fling interruption, with explicit tween. Layout measures header/footer
 * first and details once; measured anchors initialize before offset reads. Zero-room details omit Expanded.
 * Visual: unchanged tiles, title, switches, credit, padding and glass; details reveal continuously under clip.
 * The selected teal tile ring fades over 200 ms using explicit tween; tile size and selection callback are unchanged.
 * Accessibility: the four labelled tiles form one single-selection radio group; ring state and selected semantics
 * share the same selected argument. The drawn thumbnails are decorative. TalkBack interaction remains unverified.
 * Verification: Foundation contracts and source/syntax review; touch, fling, resize and dismissal pending.
 */
@Composable
internal fun MapModesPanel(
    selected: MapMode,
    onSelect: (MapMode) -> Unit,
    traffic: Boolean,
    onTraffic: (Boolean) -> Unit,
    labels: Boolean,
    onLabels: (Boolean) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier,
) {
    val scope = rememberCoroutineScope()
    val dismissPx = with(LocalDensity.current) { ChromeGlass.modeDismissTravel.toPx() }
    val state = remember {
        AnchoredDraggableState(MapModesDetent.Collapsed, DraggableAnchors { MapModesDetent.Collapsed at 0f })
    }
    val fling = AnchoredDraggableDefaults.flingBehavior(
        state = state,
        positionalThreshold = { distance -> if (distance <= dismissPx) distance else distance / 2f },
        animationSpec = tween(ChromeGlass.animMs, easing = FastOutSlowInEasing),
    )
    LaunchedEffect(state.settledValue) {
        if (state.settledValue == MapModesDetent.Dismissed) onClose()
    }
    Layout(
        modifier = modifier
            .offset { IntOffset(0, state.requireOffset().coerceAtLeast(0f).toInt()) }
            .glass(RoundedCornerShape(ChromeGlass.panelCorner), fill = 0.88f)
            .anchoredDraggable(state, Orientation.Vertical, flingBehavior = fling)
            .padding(16.dp),
        content = {
        Column {
        // mapModesGrabber — small grey capsule at the top; tap toggles the Traffic/Labels section
        Box(Modifier.fillMaxWidth().height(10.dp).clickable {
            val target = if (state.targetValue == MapModesDetent.Expanded) MapModesDetent.Collapsed else MapModesDetent.Expanded
            if (!state.anchors.positionOf(target).isNaN()) scope.launch {
                DiagLog.post("map modes grabber expanded=${target == MapModesDetent.Expanded}")
                state.animateTo(target, tween(ChromeGlass.animMs, easing = FastOutSlowInEasing))
            }
        }) {
            SheetGrabber(Modifier.align(Alignment.TopCenter).offset(y = (-10).dp))
        }
        Box(Modifier.fillMaxWidth()) {
            BasicText(ChromeText.mapModes, Modifier.align(Alignment.Center), style = title17)
            Box(Modifier.align(Alignment.CenterEnd)) { CircleIconButton(R.drawable.sf_xmark, "Close", onClose) }
        }
        Spacer(Modifier.height(12.dp))
        Row(Modifier.fillMaxWidth().selectableGroup(), horizontalArrangement = Arrangement.spacedBy(ChromeGlass.tileGap)) {
            MapMode.entries.forEach { mode ->
                val on = mode == selected
                val ring by animateColorAsState(if (on) ChromeGlass.teal else Color.Transparent,
                    tween(200, easing = FastOutSlowInEasing), label = "mapModeRing")
                // mapModeTileInset (user 2026-12-04 "ani the inset"): selected picture shrinks inside the blue ring with a tween;
                // iOS video frames for this moment are an edit cut, so the duration is tunable (LiveTune.modeTileInsetMs).
                // mapModeTileSel (user 2026-12-04 "blue ring must shrink along with the button"): one tween shrinks the
                // selected button (picture + its blue border) by modeTileSelInset; deselect grows it back.
                val tileSel by animateFloatAsState(if (on && LiveTune.iosModeTileBorder) 1f else 0f,
                    tween(LiveTune.modeTileInsetMs, easing = FastOutSlowInEasing), label = "mapModeTileSel")
                val tileInset = (LiveTune.modeTileSelInset * tileSel).dp
                Column(Modifier.weight(1f).selectable(selected = on, role = Role.RadioButton) { onSelect(mode) }, horizontalAlignment = Alignment.CenterHorizontally) {
                    // mapModeTile — square picture, thin white rim; selected = teal outer ring (recording)
                    Box(
                        Modifier.fillMaxWidth().aspectRatio(1f)
                            // iOS MapViewModeGridButtonView._updateBorder (REA Maps 24B156, ev ui-mm-border): no animation —
                            // selected = borderWidth 2 systemBlue on the tile layer (corner 10). Frame-by-frame of the user's iOS
                            // video (2026-12-04): the selected picture sits INSET inside the ring (~2pt gap), unselected pictures
                            // fill the frame; dark-mode hairline reads light. Flag off = previous teal ring + white rim.
                            .then(if (LiveTune.iosModeTileBorder) Modifier
                                    // user 2026-12-04: no extra ring — the button's own blue border shrinks WITH the button
                                    // (inset applied first, border + clip on the shrunk box).
                                    .padding(tileInset)
                                    .border(if (on) 2.dp else androidx.compose.ui.unit.Dp.Hairline,
                                        if (on) ChromeGlass.blue else if (MapsAppearance.night) Color.White.copy(alpha = 0.15f) else Color.Black.copy(alpha = 0.05f),
                                        RoundedCornerShape(ChromeGlass.modeTileCorner))
                                    .clip(RoundedCornerShape(ChromeGlass.modeTileCorner))
                                else Modifier
                                    .border(ChromeGlass.tileRing, ring, RoundedCornerShape(ChromeGlass.modeTileCorner + 3.dp))
                                    .padding(3.dp)
                                    .clip(RoundedCornerShape(ChromeGlass.modeTileCorner)))
                            .drawBehind { if (modeArt(mode) == null) drawMapThumb(mode) }
                            .then(if (LiveTune.iosModeTileBorder) Modifier
                                else Modifier.border(1.5.dp, Color.White.copy(alpha = if (MapsAppearance.night) 0.15f else 0.9f), RoundedCornerShape(ChromeGlass.modeTileCorner))),
                    ) {
                        // mapModeArt — the real iOS tile picture (Maps.app Assets.car mswitch-*@3x, 162x114 pt), light/dark by appearance
                        modeArt(mode)?.let { id ->
                            MapModeArt.get(id)?.let { Image(it, contentDescription = null, modifier = Modifier.matchParentSize(), contentScale = ContentScale.Crop) }
                                ?: Image(painterResource(id), contentDescription = null, modifier = Modifier.matchParentSize(), contentScale = ContentScale.Crop)
                        }
                    }
                    Spacer(Modifier.height(6.dp))
                    BasicText(modeLabel(mode), style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center))
                }
            }
        }
        }
        Layout(modifier = Modifier.fillMaxWidth().clipToBounds(), content = {
            Column {
            Spacer(Modifier.height(16.dp))
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(ChromeGlass.tileCorner)).background(ExtrasProvisional.groupColor)) {
                SwitchRow(ChromeText.traffic, traffic, onTraffic)
                Box(Modifier.fillMaxWidth().padding(start = 16.dp).height(0.5.dp).background(Color(0x1F000000)))
                SwitchRow(ChromeText.labels, labels, onLabels)
            }
            }
        }) { measurables, constraints ->
            val details = measurables.single().measure(constraints.copy(minHeight = 0))
            val anchors = DraggableAnchors {
                MapModesDetent.Collapsed at 0f
                if (details.height > 0) MapModesDetent.Expanded at -details.height.toFloat()
                MapModesDetent.Dismissed at dismissPx
            }
            val target = if (details.height == 0 && state.targetValue == MapModesDetent.Expanded) MapModesDetent.Collapsed else state.targetValue
            state.updateAnchors(anchors, newTarget = target)
            val height = (-state.requireOffset()).toInt().coerceIn(0, details.height)
            layout(details.width, height) { if (height > 0) details.placeRelative(0, 0) }
        }
        Column {
        // mapDataCredit — small grey line at the bottom, the words of iPhone Maps (recording): the map is Apple's.
        Spacer(Modifier.height(12.dp))
        BasicText("© OpenStreetMap and other data providers", Modifier.fillMaxWidth(), style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 11.sp, textAlign = TextAlign.Center))
        }
        },
    ) { measurables, constraints ->
        val loose = constraints.copy(minHeight = 0)
        val header = measurables[0].measure(loose)
        val footer = measurables[2].measure(loose.copy(maxHeight = (constraints.maxHeight - header.height).coerceAtLeast(0)))
        val details = measurables[1].measure(loose.copy(maxHeight = (constraints.maxHeight - header.height - footer.height).coerceAtLeast(0)))
        val height = (header.height + details.height + footer.height).coerceIn(constraints.minHeight, constraints.maxHeight)
        layout(maxOf(header.width, details.width, footer.width), height) {
            header.placeRelative(0, 0)
            details.placeRelative(0, header.height)
            footer.placeRelative(0, header.height + details.height)
        }
    }
}

/** Purpose: expose the existing Traffic/Labels row as one labelled, checked accessibility switch.
 * Invocation: MapModesPanel. Contract: Foundation toggleable owns input/state semantics and calls onChange once;
 * IosSwitch remains decorative, so it creates no second focus target or action.
 * Visual: existing 48 dp row, text and animated track/thumb unchanged.
 * Verification: source modifier/caller review; Android compilation and TalkBack interaction pending. */
@Composable
private fun SwitchRow(title: String, on: Boolean, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().height(48.dp).toggleable(value = on, role = Role.Switch, onValueChange = onChange).padding(horizontal = 16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        BasicText(title, Modifier.weight(1f), style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = 17.sp))
        IosSwitch(on)
    }
}

/** iOS-style switch, 51×31 track, 27 thumb; tween only (no physics). */
@Composable
private fun IosSwitch(on: Boolean) {
    val x by animateDpAsState(if (on) 22.dp else 2.dp, tween(200, easing = FastOutSlowInEasing), label = "switchThumb")
    val track by animateColorAsState(if (on) ChromeGlass.green else Color(0x29787880), tween(200, easing = FastOutSlowInEasing), label = "switchTrack")
    Box(Modifier.size(51.dp, 31.dp).clip(CircleShape).background(track)) {
        Box(Modifier.offset(x = x, y = 2.dp).size(27.dp).clip(CircleShape).background(Color.White))
    }
}

// ───────────────────────────── Place card ─────────────────────────────

data class PlaceDetails(
    val phone: String?, val website: String?, val openNow: Boolean?,
    val rating: Double?, val ratingCount: Int?, val photoNames: List<String>, val ratingSource: String = "Google",
)

enum class PlaceLoadState { Loading, Ready, Failed }
data class PlacePhotoSlot(val name: String, val state: PlaceLoadState = PlaceLoadState.Loading,
    val image: ImageBitmap? = null, val attempt: Int = 0)

/**
 * Purpose: retain details and ordered photo slots, with explicit failure/retry instead of endless placeholders.
 * Invocation: PlaceBody load, Retry details/photo and Reload photos actions.
 * Contract: one serial worker per place generation performs HTTP/decode; main owns observable state. Generation and slot-attempt
 * checks discard stale replies. Duplicate active/successful loads are skipped; failed details may retry.
 * Replacement interrupts the old worker and drops queued retries without delaying the new place. Active HTTP
 * interruption is best-effort and still uses existing network timeouts; generation guards remain authoritative.
 * Slots are allocated in response order before downloads, capped by existing photoCount; success never appends.
 * Visual: fixed photo rectangles retain their positions through loading, image and failure states.
 * Verification: source review; Android compilation, real photo failures and rendered order remain unverified.
 */
object PlaceDetailsStore {
    private val main = Handler(Looper.getMainLooper())
    private var worker = Executors.newSingleThreadExecutor()
    @Volatile private var gen = 0
    var forId by mutableStateOf<String?>(null); private set
    var details by mutableStateOf<PlaceDetails?>(null); private set
    /** Purpose: retain the donor card's matched Apple sections alongside Google details.
     * Invocation: PlaceBody -> load(place); Reload photos retains an existing match.
     * Contract: background full-search lookup; publication checks place ID and Apple-request generation.
     * Loading and failed lookups remain visible with an Apple-only Retry action.
     * Visual: Details/About/Ratings/Good to Know and available venue sections below Google photos.
     * Verification: donor source and Kotlin PSI; Android type checking and rendered UI not exercised. */
    var ios by mutableStateOf<com.example.applemaps.map.Place?>(null); private set
    var iosState by mutableStateOf(PlaceLoadState.Loading); private set
    private var iosGeneration = 0
    private var iosLoadedAt = 0L
    private const val TRANSIT_TTL_MS = 30_000L // departure feeds must renew while their card stays open
    var state by mutableStateOf(PlaceLoadState.Loading); private set
    val photos = mutableStateListOf<PlacePhotoSlot>()
    /** Every photo name Google returned (row shows the first photoCount; PhotoGrid loads the rest on "More"). */
    var photoNames by mutableStateOf<List<String>>(emptyList()); private set

    /** Purpose: load both existing Google details and the donor's additional Apple sections.
     * Invocation: both PlaceBody layouts, details Retry and Reload photos.
     * Contract: Google worker/generation guards stay intact; Apple lookup runs off-main,
     * keeps successful/in-flight same-place data during photo reload; loading/failure has visible recovery.
     * Verification: Kotlin PSI and source integration checks; no Android build/UI claim. */
    fun load(id: String, force: Boolean = false, place: PlaceResult? = null) {
        if (id == forId && (state == PlaceLoadState.Loading || (!force && state == PlaceLoadState.Ready))) {
            place?.let { refreshTransit(it) }; return
        }
        if (isCoordinateId(id)) { // Mark My Location / street address: nothing to look up (no Google ID, no Apple match) -> plain card, no error rows
            ++gen; forId = id; details = null; photos.clear(); photoNames = emptyList(); state = PlaceLoadState.Ready
            iosGeneration++; ios = null; iosState = PlaceLoadState.Ready
            DiagLog.post("place details skipped: coordinates only"); return
        }
        val g = ++gen
        worker.shutdownNow()
        worker = Executors.newSingleThreadExecutor()
        val keepIos = id == forId && (ios != null || iosState == PlaceLoadState.Loading)
        forId = id; details = null; photos.clear(); photoNames = emptyList(); state = PlaceLoadState.Loading
        if (!keepIos) {
            iosGeneration++ // invalidate replies for an earlier selection, including A -> B -> A
            ios = null
            if (place != null) loadIos(place) else iosState = PlaceLoadState.Failed
        }
        // An app without a Google key (this one) fills the top of the card from Apple's answer too (owner 2026-12-24 "No phot").
        if (!PlaceSearch.hasGoogleKey) { if (iosState != PlaceLoadState.Loading) showApple(id); return }
        worker.execute {
            if (g != gen) return@execute
            // airport-list places carry an Apple id: find the matching Google place first; no match = no Google details (not an error)
            // Apple search results (item 11) also carry no Google id: same name + coordinates match as airport rows.
            val airportRow = isAirportRowId(id) || AppleSearch.muidOf(id) != null
            val googleId = if (airportRow) place?.let { PlaceSearch.resolveGoogleId(it.name, it.lat, it.lon) } else id
            val d = googleId?.let { PlaceSearch.fetchDetails(it) }?.let(::parse)
            DiagLog.post("place details ok=${d != null} phone=${d?.phone != null} web=${d?.website != null} open=${d?.openNow} photos=${d?.photoNames?.size}")
            val names = d?.photoNames?.take(ChromeGlass.photoCount).orEmpty()
            main.post {
                if (g != gen || id != forId) return@post
                details = d; state = if (d == null && !(airportRow && googleId == null)) PlaceLoadState.Failed else PlaceLoadState.Ready
                photoNames = d?.photoNames.orEmpty()
                photos.addAll(names.map { PlacePhotoSlot(it) })
            }
            names.forEachIndexed { index, name ->
                if (g != gen) return@execute
                loadPhoto(g, index, name, 0)
            }
        }
    }

    /** Purpose: recover missing Apple sections independently of Google details/photos.
     * Invocation: blue Retry row beneath the photo strip. Contract: current failed place only;
     * duplicate loading taps are ignored. Verification: source/PSI; phone click path pending. */
    fun retryIos(place: PlaceResult) {
        if (forId != place.id || iosState != PlaceLoadState.Failed) return
        loadIos(place)
    }

    /** Existing place-card lifecycle calls this while visible and on reopen. Rust owns TTL admission;
     * the same generation-guarded worker updates departures and retains already loaded photos. */
    fun refreshTransit(place: PlaceResult) {
        if (forId != place.id || isCoordinateId(place.id)) return
        if (com.iosmaps.core.SmallIssues.expired(iosLoadedAt, android.os.SystemClock.elapsedRealtime(),
                TRANSIT_TTL_MS, iosState == PlaceLoadState.Loading)) loadIos(place)
    }

    /** Purpose: run the canonical web data lookup without blocking or restarting Google/photo work.
     * Invocation: initial selection and retryIos. Contract: only this request generation and place
     * may publish; ready/failure is decided after the full network attempt completes.
     * Visual: Loading place information, then rich sections or a blue Retry row.
     * Verification: real web data plus source/PSI; Android UI acceptance pending. */
    private fun loadIos(place: PlaceResult) {
        val request = ++iosGeneration
        if (forId != place.id || ios == null) iosLoadedAt = 0L
        iosState = PlaceLoadState.Loading
        Thread {
            val result = PlaceCardData.load(place)
            main.post {
                if (request != iosGeneration || forId != place.id) return@post
                ios = result
                iosLoadedAt = if (result != null) android.os.SystemClock.elapsedRealtime() else 0L
                iosState = if (result != null) PlaceLoadState.Ready else PlaceLoadState.Failed
                if (!PlaceSearch.hasGoogleKey) showApple(place.id)
            }
        }.start()
    }

    /** Main thread: Call, Website, Hours, rating and photos of [id] from Apple's answer ([ios]), for an app without a Google key.
     * No answer: the row under the photos offers Retry (PlaceIosStatus), so the top shows no second one. */
    private fun showApple(id: String) {
        val a = ios
        details = a?.let { PlaceDetails(it.phone, it.website, it.open, it.rating, it.ratingCount, it.photoUrls, it.ratingSource ?: "Ratings") }
        state = PlaceLoadState.Ready
        DiagLog.post("place details apple ok=${a != null} phone=${a?.phone != null} web=${a?.website != null} open=${a?.open} photos=${a?.photoUrls?.size}")
        val refreshedNames = a?.photoUrls.orEmpty()
        if (refreshedNames == photoNames && photos.isNotEmpty()) return // transit refresh retains image identity/zoom
        photoNames = refreshedNames
        photos.clear()
        val names = photoNames.take(ChromeGlass.photoCount)
        photos.addAll(names.map { PlacePhotoSlot(it) })
        val g = gen
        worker.execute { names.forEachIndexed { index, name -> if (g != gen || id != forId) return@execute; loadPhoto(g, index, name, 0) } }
    }

    /** loadAllPhotos — "More" tile (user 2026-12-05 "clicking more opens a grid"): append slots for the photo names
     * beyond the row's first photoCount and download them on the same serial worker (same generation/slot guards as
     * load). No-op when already appended or details not ready. Log "place photos load rest n=..". */
    fun loadAllPhotos(id: String) {
        if (id != forId) return
        val start = photos.size
        val rest = photoNames.drop(start)
        if (rest.isEmpty()) return
        photos.addAll(rest.map { PlacePhotoSlot(it) })
        DiagLog.post("place photos load rest n=${rest.size} from=$start")
        val g = gen
        worker.execute { rest.forEachIndexed { i, name -> if (g != gen) return@execute; loadPhoto(g, start + i, name, 0) } }
    }

    /** Purpose: retry only a failed slot without moving its neighbours. Invocation: slot Retry.
     * Contract: main-thread loading transition suppresses duplicate taps; captured generation/attempt guard completion.
     * Verification: source state/ordering review; real failure and stale-response acceptance pending. */
    fun retryPhoto(id: String, index: Int) {
        if (id != forId) return
        val slot = photos.getOrNull(index)?.takeIf { it.state == PlaceLoadState.Failed } ?: return
        val next = slot.copy(state = PlaceLoadState.Loading, attempt = slot.attempt + 1)
        photos[index] = next
        val g = gen
        worker.execute { if (g == gen) loadPhoto(g, index, next.name, next.attempt) }
    }

    /** Purpose: decode off-main and publish into its original slot. Invocation: serial initial/retry worker.
     * Contract: main Handler ordering creates slots before completions; no worker reads mutable slot state.
     * Verification: source generation/name/attempt checks; Android bitmap/runtime acceptance pending. */
    private fun loadPhoto(g: Int, index: Int, name: String, attempt: Int) {
        val bytes = PlaceSearch.photoBytes(name)
        val bmp = bytes?.let { BitmapFactory.decodeByteArray(it, 0, it.size) }
        if (bmp == null) DiagLog.post("place photo decode failed bytes=${bytes?.size}")
        val image = bmp?.asImageBitmap()
        main.post {
            if (g != gen) return@post
            val slot = photos.getOrNull(index) ?: return@post
            if (slot.name != name || slot.attempt != attempt) return@post
            photos[index] = slot.copy(state = if (image == null) PlaceLoadState.Failed else PlaceLoadState.Ready, image = image)
        }
    }

    private fun parse(o: JSONObject): PlaceDetails {
        val arr = o.optJSONArray("photos")
        val names = (0 until (arr?.length() ?: 0)).mapNotNull { arr?.optJSONObject(it)?.optString("name")?.takeIf { n -> n.isNotEmpty() } }
        val open = o.optJSONObject("currentOpeningHours")?.takeIf { it.has("openNow") }?.optBoolean("openNow")
            ?: o.optJSONObject("regularOpeningHours")?.takeIf { it.has("openNow") }?.optBoolean("openNow")
        return PlaceDetails(
            phone = o.optString("nationalPhoneNumber").takeIf { it.isNotEmpty() },
            website = o.optString("websiteUri").takeIf { it.isNotEmpty() },
            openNow = open,
            rating = if (o.has("rating")) o.optDouble("rating") else null,
            ratingCount = if (o.has("userRatingCount")) o.optInt("userRatingCount") else null,
            photoNames = names,
        )
    }
}

/**
 * Purpose: convert a retained detent position to measured body pixels without writing size into composition.
 * Invocation: PlaceCard measure updates the two bounds; main-thread gestures read them afterward.
 * Contract: position 0/1/2 means header/medium/full, including coincident or zero-size bounds.
 * Verification: source boundary review; device resize/gesture acceptance pending.
 */
private class PlaceCardGeometry {
    var mediumPx = 0f
    var fullPx = 0f
    fun height(position: Float): Float = if (position <= 1f) mediumPx * position.coerceAtLeast(0f)
        else mediumPx + (fullPx - mediumPx) * (position - 1f).coerceAtMost(1f)
    fun position(height: Float): Float = when {
        height <= mediumPx && mediumPx > 0f -> height / mediumPx
        fullPx > mediumPx -> 1f + (height - mediumPx) / (fullPx - mediumPx)
        height > 0f -> 1f
        else -> 0f
    }
}

/**
 * placeCard — the whole floating place card (recording): glass, round corners (a capsule when collapsed),
 * grabber on top, [PlaceHeader]; expanded shows [PlaceBody] (scrolls) with the "+ ☆ …" pill floating at
 * its bottom. Drag the card down → header only ("this when scroll"); drag up → expanded again.
 */
@Composable
internal fun PlaceCard(
    place: PlaceResult,
    onClose: () -> Unit,
    entryReady: Boolean,
    mediumCardHeight: androidx.compose.ui.unit.Dp,
    fullCardHeight: androidx.compose.ui.unit.Dp,
    modifier: Modifier,
) {
    // Follows the finger (user 2026-11-29: "can only swipe"): body height tracks every drag delta on the header
    // and, via nested scroll, on the body; release settles to header-only / medium / full with a tween.
    val density = LocalDensity.current
    val scope = rememberCoroutineScope()
    // [C8a/B08] Purpose: measure header then body in one Layout pass, without size-to-composition feedback.
    // Invocation: parent constraints and layout-phase detent reads. Contract: caller excludes outer bottom
    // insets once; each child is measured once. Detent position survives size changes; gestures read current
    // plain geometry. Visual: normal-size text/hitboxes, no forced body minimum or scaled content.
    // Verification: source/syntax only; small-window, large-text and live resize acceptance pending.
    val geometry = remember(place.id) { PlaceCardGeometry() }
    var bodyPosition by remember(place.id) { mutableFloatStateOf(1f) }
    var lastDy by remember { mutableFloatStateOf(0f) }
    var moved by remember { mutableStateOf(false) }
    var settleJob by remember { mutableStateOf<Job?>(null) }
    // [C9b/B07] Purpose: hold the action pill until entry, direct/nested dragging and settle all finish.
    // Contract: epoch protects the busy flag from cancelled older settles; ScrollState covers body fling.
    // Visual: existing pill fades in only at rest and loses click actions immediately on motion/exit.
    // Invocation: parent transition, header gestures and body scroll. Verification: syntax; real motion pending.
    var dragging by remember { mutableStateOf(false) }
    var settling by remember { mutableStateOf(false) }
    var settleEpoch by remember { mutableStateOf(0L) }
    val bodyStates = rememberSaveableStateHolder()
    val bodyExpanded by remember(place.id) { derivedStateOf { bodyPosition > 0f } }
    // Purpose/Invocation: separate-card mode uses the same progressive header as HomeCard.
    // Contract: the measured header still owns all detent budgets; this state only positions source pixels
    // and the decorative effect. Source underlap and top padding cancel at rest. The outer card clips both;
    // the body must not clip away the pixels behind the header. Gesture/settle and pill owners stay unchanged.
    // Visual: same resting content, filled controls, and continuously increasing upward blur in both modes.
    // Verification: PSI and exact measurement/gesture diff checks; runtime scroll/drag acceptance pending.
    val hazeState = rememberHeaderBlurSources()
    var headerHeightPx by remember { mutableStateOf(0) }
    var bodyScrollRef by remember(place.id) { mutableStateOf<androidx.compose.foundation.lazy.LazyListState?>(null) }
    val blurHeader = LiveTune.placeBlurHeader
    val headerDp = with(density) { headerHeightPx.toDp() }
    fun cancelSettle() {
        settleEpoch++
        settleJob?.cancel(); settleJob = null; settling = false
    }
    LaunchedEffect(place.id) {
        cancelSettle(); moved = false; dragging = false
    }
    fun dragBy(dy: Float): Float {
        cancelSettle(); lastDy = dy
        val old = geometry.height(bodyPosition)
        val next = (old - dy).coerceIn(0f, geometry.fullPx)
        if (next != old) { bodyPosition = geometry.position(next); moved = true }
        return old - next
    }
    fun settle() {
        val epoch = ++settleEpoch
        settleJob?.cancel()
        moved = false
        settling = true
        val stops = listOf(0f, geometry.mediumPx, geometry.fullPx)
        val bodyPx = geometry.height(bodyPosition)
        val target = (if (lastDy < 0f) stops.indexOfFirst { it >= bodyPx - 1f }.let { if (it < 0) 2 else it }
            else stops.indexOfLast { it <= bodyPx + 1f }.coerceAtLeast(0)).toFloat()
        DiagLog.post("place card settle body=${(geometry.height(target) / density.density).toInt()}dp")
        settleJob = scope.launch {
            try {
                animate(bodyPosition, target, animationSpec = tween(ChromeGlass.animMs, easing = FastOutSlowInEasing)) { v, _ -> bodyPosition = v }
            } finally {
                if (epoch == settleEpoch) { settling = false; settleJob = null }
            }
        }
    }
    val conn = remember(place.id) {
        object : NestedScrollConnection {
            override fun onPreScroll(available: Offset, source: NestedScrollSource): Offset =
                if (source == NestedScrollSource.UserInput && available.y < 0f && geometry.height(bodyPosition) < geometry.fullPx) Offset(0f, dragBy(available.y)) else Offset.Zero
            override fun onPostScroll(consumed: Offset, available: Offset, source: NestedScrollSource): Offset =
                if (source == NestedScrollSource.UserInput && available.y > 0f) Offset(0f, dragBy(available.y)) else Offset.Zero
            override suspend fun onPreFling(available: Velocity): Velocity =
                if (moved) { settle(); available } else Velocity.Zero
        }
    }
    Layout(modifier = modifier.heightIn(max = fullCardHeight).glass(RoundedCornerShape(36.dp)).background(sheetPanel), content = {
        Box(
            Modifier.fillMaxWidth().zIndex(1f).onSizeChanged { headerHeightPx = it.height }.pointerInput(place.id) {
                detectVerticalDragGestures(
                    onDragStart = { dragging = true; cancelSettle() },
                    onDragEnd = { dragging = false; settle() },
                    onDragCancel = { dragging = false; settle() },
                ) { change, dy -> change.consume(); dragBy(dy) }
            },
        ) {
            PlaceHeaderBackdrop(blurHeader && bodyExpanded, hazeState, { headerHeightPx }, { bodyScrollRef })
            PlaceHeader(place, onClose)
            SheetGrabber(Modifier.align(Alignment.TopCenter))
        }
        // Purpose: retain separate scroll positions for each visited place in this card owner.
        // Invocation: place-ID switch; native provider restores saved body state without a transition.
        // Contract: provider adds no layout node; body remains the second measured child, including at zero
        // height. Header/gesture owner unchanged. Visual: A→B→A restores A rather than inheriting B's scroll.
        // Verification: source/SDK contract/syntax; real switching/collapse/recreation acceptance pending.
        bodyStates.SaveableStateProvider(place.id) {
        val bodyScroll = androidx.compose.foundation.lazy.rememberLazyListState()
        SideEffect { bodyScrollRef = bodyScroll }
        // Pill stays while the body scrolls (user 2026-12-05 "I don't want it to hide while scroll"); was also gated on scroll.
        val actionsReady = entryReady && bodyExpanded && !dragging && !moved && !settling
        Box(Modifier.fillMaxWidth().then(if (blurHeader) Modifier else Modifier.clipToBounds()).nestedScroll(conn)) {
            val user = PlaceSearch.userProvider()
            androidx.compose.foundation.lazy.LazyColumn(state = bodyScroll,
                contentPadding = PaddingValues(top = if (blurHeader) headerDp else 0.dp),
                modifier = Modifier.layout { measurable, constraints ->
                    val extra = if (blurHeader) headerHeightPx else 0
                    val child = measurable.measure(constraints.copy(minHeight = constraints.minHeight + extra,
                        maxHeight = if (constraints.hasBoundedHeight) constraints.maxHeight + extra else constraints.maxHeight))
                    layout(child.width, (child.height - extra).coerceAtLeast(0)) { child.placeRelative(0, -extra) }
                }.then(if (blurHeader) Modifier.headerBlurSource(hazeState) else Modifier),
            ) { placeBodyItems(place, user) } // same body, drawn under the unchanged header when scrolling
            androidx.compose.animation.AnimatedVisibility(
                visible = actionsReady,
                modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = 12.dp),
                enter = fadeIn(tween(ChromeGlass.animMs / 2)),
                exit = fadeOut(tween(ChromeGlass.animMs / 4)),
                label = "separatePlaceActionPill",
            ) { PlaceActionPill(Modifier, place = place, enabled = actionsReady) }
        }
        }
    }) { measurables, constraints ->
        val header = measurables[0].measure(constraints.copy(minHeight = 0))
        geometry.fullPx = (constraints.maxHeight - header.height).coerceAtLeast(0).toFloat()
        geometry.mediumPx = (mediumCardHeight.toPx() - header.height).coerceIn(0f, geometry.fullPx)
        val bodyHeight = geometry.height(bodyPosition).toInt().coerceIn(0, geometry.fullPx.toInt())
        val body = measurables[1].measure(constraints.copy(minHeight = bodyHeight, maxHeight = bodyHeight))
        val height = (header.height + body.height).coerceIn(constraints.minHeight, constraints.maxHeight)
        layout(maxOf(header.width, body.width), height) {
            header.placeRelative(0, 0)
            if (bodyHeight > 0) body.placeRelative(0, header.height)
        }
    }
}

/** Root-space vertical band of the place card's photo row (PlaceBodyTop), -1 when not composed. The pinned header uses it
 * to turn its title white while photos pass under it (iOS, sim T5 #2946-2956). */
internal object PlacePhotoBand { var top by mutableFloatStateOf(-1f); var bottom by mutableFloatStateOf(-1f) }

/** Header row: share circle · name/category · X circle. Also the whole card at its small height.
 * Contract: Share delegates to PlaceActions, the same chooser/text used by More. Existing visual geometry unchanged.
 * Purpose/Invocation: PlaceHeader gives only its Share/X controls opaque palette fills, independent of backdrop blur.
 * Visual: filled white circles in day mode, dark neutral circles at night; original sizes, icons and text.
 * Verification: source delegation and PSI reviewed; real Android appearance/chooser acceptance pending. */
@Composable
internal fun PlaceHeader(place: PlaceResult, onClose: () -> Unit, titleAlpha: () -> Float = { 1f }, light: Boolean = false) {
    val context = LocalContext.current
    Row(
        Modifier.fillMaxWidth().padding(start = 6.dp, end = 6.dp, top = 5.dp, bottom = 5.dp), // thin like the search bar (user 2026-11-29); grabber overlays the top edge
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CircleIconButton(R.drawable.sf_square_and_arrow_up, "Share", {
            PlaceActions.share(context, place)
        }, iconHeight = 16.dp, size = 36.dp, fill = ChromeGlass.placeHeaderButtonFill)
        Column(Modifier.weight(1f).padding(horizontal = 8.dp).graphicsLayer { alpha = titleAlpha() }, horizontalAlignment = Alignment.CenterHorizontally) {
            // placeHeaderTitle — iOS MUPlaceHeaderView title = UIFontTextStyleTitle3 (20 pt) weight Bold; secondary = Footnote (13 pt) Semibold
            // (REA MapsUI 24B156: _setupSubviews/_labelHeights, ev card-hdr-*). iOS also grows the title x(1+0.4*expansion) — not ported (header measured once).
            BasicText(place.name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = title17.copy(fontSize = LiveTune.placeTitleSize.sp, fontWeight = FontWeight.Bold).let { if (light) it.copy(color = Color.White) else it })
            // "Ice Cream Shop · Bedford Stuyvesant, Brooklyn" once Apple's answer is there
            listOfNotNull(place.type, PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }?.locality?.takeIf { it.isNotBlank() }).joinToString(" · ").takeIf { it.isNotEmpty() }?.let {
                BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, color = if (light) Color.White.copy(alpha = 0.85f) else ChromeGlass.gray, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center))
            }
        }
        CircleIconButton(R.drawable.sf_xmark, "Close", { DiagLog.post("place close"); onClose() }, iconHeight = 13.dp, size = 36.dp, fill = ChromeGlass.placeHeaderButtonFill)
    }
}

/** PlaceLargeTitle — iOS full-open header (user Tartine screenshots 2026-12-05 frame 2, sim DETAILS T4): with the card fully
 * open the name moves to its own line under Share/X at a larger size and the subtitle becomes "Category · Area ›".
 * Built as the first body row whose height and alpha follow [expansion] (0 = medium, 1 = large) in layout/draw only;
 * the pinned header title fades opposite (MainScreen), and returns when this row scrolls under it. LiveTune.placeLargeTitle*. */
@Composable
internal fun PlaceLargeTitle(place: PlaceResult, expansion: () -> Float) {
    val ios = PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }
    val category = ios?.category?.takeIf { it.isNotBlank() } ?: place.type
    val sub = listOfNotNull(category, ios?.locality?.takeIf { it.isNotBlank() }).joinToString(" · ")
    Column(
        Modifier.fillMaxWidth()
            .layout { m, c ->
                val p = m.measure(c); val h = (p.height * expansion().coerceIn(0f, 1f)).roundToInt()
                layout(p.width, h) { p.placeRelative(0, 0) }
            }
            .graphicsLayer { alpha = expansion().coerceIn(0f, 1f); clip = true }
            .padding(horizontal = 20.dp).padding(bottom = 12.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        BasicText(place.name, maxLines = 2, overflow = TextOverflow.Ellipsis,
            style = title17.copy(fontSize = LiveTune.placeLargeTitleSize.sp, fontWeight = FontWeight.Bold))
        if (sub.isNotEmpty()) BasicText(sub + if (ios?.locality.isNullOrBlank()) "" else " ›", maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, textAlign = TextAlign.Center))
    }
}

/** Purpose: selected-place actions, details recovery and fixed ordered photo slots.
 * Invocation: both card bodies; userLocation supplies existing distance display.
 * Contract: all actions target the displayed place id; slot keys include id/index/name, never completion order.
 * Visual: grey fixed-size loading rectangles, photos or blue Retry text in place; details failure has a retry row.
 * Reload photos explicitly refreshes metadata when photo names expire; empty results say No photos available.
 * Verification: source review only; Android compilation and real rendered loading/failure/retry remain pending. */
@Composable
internal fun PlaceBody(place: PlaceResult, userLocation: Pair<Double, Double>?) {
    Column(Modifier.fillMaxWidth()) {
        PlaceBodyTop(place, userLocation)
        val ios = PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }
        // Card background = sheetPanel (light grey like the iPhone's since 2026-12-28, "compare with the images from actual iOS"), drawn by the card.
        if (ios != null) {
            ios.transit?.let { t -> Box(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp)) { TransitDeparturesSection(t, place.lat to place.lon, place) } }
            if (LiveTune.airportGrid) ios.airportDetails?.let { a -> AirportCategoryGrid(a) }
            Spacer(Modifier.height(PlaceSheetTune.sectionGapDp.dp))
            ApplePlaceSections(ios, onDirections = { DiagLog.post("place directions (address)"); Directions.open(place) })
        } else PlaceIosStatus(place)
        Spacer(Modifier.height(ChromeGlass.pillHeight + 32.dp)) // room for the floating pill
    }
}

/** placeBodyItems — the same place body as PlaceBody, as LazyColumn items: only sections on screen are composed and
 * measured (Codex lag review 2026-12-05 item 1). Used by the in-sheet card (MainScreen) and the separate card (PlaceCard). */
internal fun androidx.compose.foundation.lazy.LazyListScope.placeBodyItems(place: PlaceResult, userLocation: Pair<Double, Double>?) {
    // Purpose/Invocation: all lazy place cards (including dismissal) compose actions, info and photos independently.
    // Contract: stable section keys; PlaceDetailsStore's same-ID load guard retains data. Marks keep their canonical body.
    // Visual: same order and the original 16dp gaps inside each section. Verification: PSI/source; perf: top/measure spans.
    if (isMarkedId(place.id)) item(key = "markedTop", contentType = "markedTop") { PlaceBodyTop(place, userLocation) }
    else {
        item(key = "actions", contentType = "placeActions") { PlaceBodyTop(place, userLocation, PlaceTopSection.Actions) }
        item(key = "info", contentType = "placeInfo") { PlaceBodyTop(place, userLocation, PlaceTopSection.Info) }
        // iOS station card: Departures sits above the photos (sim simrc-2381/2383)
        PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }?.transit?.let { t ->
            item(key = "transit") { Box(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp)) { TransitDeparturesSection(t, place.lat to place.lon, place) } }
        }
        // iOS airport card: round category icons sit above the photos (sim simrc-3001)
        PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id && LiveTune.airportGrid }?.airportDetails?.let { a ->
            item(key = "airportGrid") { AirportCategoryGrid(a) }
        }
        item(key = "photos", contentType = "placePhotos") { PlaceBodyTop(place, userLocation, PlaceTopSection.Photos) }
    }
    val ios = PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }
    if (ios != null) {
        val sections = applePlaceSectionList(ios) { DiagLog.post("place directions (address)"); Directions.open(place) }
        item(key = "iosGap") { Spacer(Modifier.height(PlaceSheetTune.sectionGapDp.dp)) }
        sections.forEachIndexed { i, (key, content) ->
            item(key = "ios:$key") {
                Box(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp).padding(top = if (i > 0) PlaceSheetTune.sectionGapDp.dp else 0.dp)) { content() }
            }
        }
    } else item(key = "iosStatus") { PlaceIosStatus(place) }
    item(key = "pillRoom") { Spacer(Modifier.height(ChromeGlass.pillHeight + 32.dp + navigationBarHeight())) }
}

/** The body runs to the bottom of the screen, under the navigation buttons; the last row must still scroll clear of them. */
@Composable
internal fun navigationBarHeight(): androidx.compose.ui.unit.Dp = androidx.compose.foundation.layout.WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()

/** Apple information status row — grey while loading; blue Retry on a completed unsuccessful lookup. */
@Composable
private fun PlaceIosStatus(place: PlaceResult) {
    if (isMarkedId(place.id)) return // coordinate cards never request business sections or show their loading/error rows
    val iosState = if (PlaceDetailsStore.forId == place.id) PlaceDetailsStore.iosState else PlaceLoadState.Loading
    when (iosState) {
        PlaceLoadState.Loading -> BasicText("Loading place information…", Modifier.fillMaxWidth().padding(16.dp),
            style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 15.sp))
        PlaceLoadState.Failed -> BasicText("Place information couldn't load. Retry",
            Modifier.fillMaxWidth().clickable(role = Role.Button) { PlaceDetailsStore.retryIos(place) }.padding(16.dp),
            style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.blue, fontSize = 15.sp))
        PlaceLoadState.Ready -> Unit
    }
}

/** Who a photo is from: Google's photo names start with "places/"; Apple's answer names the provider per picture address. */
private fun photoSource(name: String): String? = if (name.startsWith("places/")) "Google"
    else PlaceDetailsStore.ios?.photoAlbums?.firstNotNullOfOrNull { album -> album.photos.firstOrNull { it.url == name }?.provider }

/** Top of the place body: Directions/Call/Website, Hours/rating/Distance, photos, Reload photos. */
private enum class PlaceTopSection { Actions, Info, Photos }
@Composable
private fun PlaceBodyTop(place: PlaceResult, userLocation: Pair<Double, Double>?, section: PlaceTopSection? = null) {
    val composeTrace = remember(place.id, section) { longArrayOf(System.nanoTime(), 0L) }
    androidx.compose.runtime.SideEffect { if (composeTrace[1] == 0L) {
        composeTrace[1] = 1L
        DiagLog.post("perf: place top ${section ?: "marked/all"} compose=${(System.nanoTime() - composeTrace[0]) / 1e6}ms")
    } }
    val context = LocalContext.current
    // Purpose/Invocation: both existing card layouts render coordinate-only marks through this top-body owner.
    // Contract: reuse details short-circuit, ETA, Directions, share and favourites; no POI hours/photos for a mark.
    // Visual: address, distance/drive time and explicit Pin/Share/Remove. Verification: source/PSI; device pending.
    if (isMarkedId(place.id)) {
        LaunchedEffect(place.id) { PlaceDetailsStore.load(place.id, place = place) }
        MarkedLocationBody(place, userLocation)
        return
    }
    // Purpose/Invocation: both existing card layouts request the donor's extra Apple sections here.
    // Contract: Google actions/photos remain; loading/failure has visible Apple-only recovery.
    // Visual: white rounded platters on existing glass, below photos; no grey backdrop.
    // Verification: source/PSI only; runtime appearance not exercised.
    LaunchedEffect(place.id) { PlaceDetailsStore.load(place.id, place = place) }
    val d = PlaceDetailsStore.details.takeIf { PlaceDetailsStore.forId == place.id }
    val detailState = if (PlaceDetailsStore.forId == place.id) PlaceDetailsStore.state else PlaceLoadState.Loading
    fun open(intent: Intent, what: String) = try {
        context.startActivity(intent); DiagLog.post("place $what")
    } catch (e: Exception) {
        DiagLog.post("place $what failed: ${e.javaClass.simpleName}")
        Toast.makeText(context, "No app can open this", Toast.LENGTH_SHORT).show()
    }
    Column(Modifier.fillMaxWidth().perfLayout("place top ${section ?: "all"}")) {
        if (section == null || section == PlaceTopSection.Actions) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            // iOS: the Directions label becomes the drive time ("5 min") once known (PlaceEta, user screenshots 2026-12-05).
            if (userLocation != null) LaunchedEffect(place.id) { PlaceEta.request(place, userLocation) }
            val eta = PlaceEta.seconds[place.id]?.takeIf { LiveTune.directionsEta }
            ActionButton(R.drawable.sf_car_fill, eta?.let(::durationText) ?: ChromeText.directions, primary = true, enabled = true, Modifier.weight(1f)) {
                // iOS Directions sheet first (Directions.kt); its GO buttons start turn-by-turn on the same map (MainActivity.startNavigation).
                DiagLog.post("place directions"); Directions.open(place)
            }
            ActionButton(R.drawable.sf_phone_fill, ChromeText.call, primary = false, enabled = d?.phone != null, Modifier.weight(1f)) {
                d?.phone?.let { open(Intent(Intent.ACTION_DIAL, Uri.parse("tel:" + it.filter { c -> c.isDigit() || c == '+' })), "call") }
            }
            ActionButton(R.drawable.sf_safari_fill, ChromeText.website, primary = false, enabled = d?.website != null, Modifier.weight(1f)) {
                d?.website?.let { open(Intent(Intent.ACTION_VIEW, Uri.parse(it)), "website") }
            }
            // iOS 4th action "Order" for businesses (user Tartine screenshots 2026-12-05; sim DETAILS) from Apple's ORDER
            // place action. LiveTune.orderInTopRow (the Apple actions section then skips its own Order).
            val orderUrl = if (LiveTune.orderInTopRow) PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }
                ?.placeActions?.firstOrNull { it.kind == com.example.applemaps.map.PlaceActionKind.ORDER }?.url else null
            if (orderUrl != null) ActionButton(R.drawable.ic_takeoutbag_and_cup_and_straw_fill, ChromeText.order, primary = false, enabled = true, Modifier.weight(1f)) {
                open(Intent(Intent.ACTION_VIEW, Uri.parse(orderUrl)), "order")
            }
        }
        Spacer(Modifier.height(20.dp))
        if (detailState == PlaceLoadState.Failed) {
            BasicText("Details couldn't load. Retry", Modifier.fillMaxWidth().clickable(role = Role.Button) { PlaceDetailsStore.load(place.id, place = place) }.padding(16.dp),
                style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.blue, fontSize = 15.sp))
        }
        }
        if (section == null || section == PlaceTopSection.Info) {
        // As on iPhone a cell without a value is left out; dashes only while the details load.
        Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp), horizontalArrangement = Arrangement.SpaceEvenly) {
            val loading = detailState == PlaceLoadState.Loading
            if (d?.openNow != null || loading) InfoCell(ChromeText.hours, when (d?.openNow) { true -> ChromeText.open; false -> ChromeText.closed; null -> "–" },
                when (d?.openNow) { true -> ChromeGlass.green; false -> ChromeGlass.red; null -> ChromeGlass.gray }, Modifier)
            // iOS ribbon rating cell (sim 12_place_ggbridge_card: title "2 Ratings", value "👍 100%"): Apple's own Overall rating
            // category when the iOS lookup has one; otherwise the Google rating as before. LiveTune.appleRatingCell.
            val overall = if (LiveTune.appleRatingCell) PlaceDetailsStore.ios.takeIf { PlaceDetailsStore.forId == place.id }
                ?.ratingCategories?.let { cats -> cats.firstOrNull { it.title.equals("Overall", true) } ?: cats.firstOrNull() } else null
            if (overall != null) {
                val n = overall.count
                InfoCell(if (n != null) "$n ${if (n == 1) "Rating" else "Ratings"}" else "Ratings", "${(overall.score * 100).roundToInt()}%",
                    MapsAppearance.foreground, Modifier,
                    leading = { Image(painterResource(R.drawable.ic_hand_thumbsup_fill), null, Modifier.size(14.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground)) })
            } else if (d?.rating != null || loading) {
                val ratingLabel = (d?.ratingSource ?: if (PlaceSearch.hasGoogleKey) "Google" else "Ratings") + (d?.ratingCount?.let { " (${compactCount(it)})" } ?: "")
                InfoCell(ratingLabel, d?.rating?.let { "★ " + String.format(Locale.US, "%.1f", it) } ?: "–", MapsAppearance.foreground, Modifier)
            }
            // iOS ribbon "Accepts" cell (sim 09_place_tartine_expanded tree: RibbonItemTypeAcceptsPayments, title "Accepts",
            // value "Accepts Apple Pay" = Apple Pay logo) when Apple's amenities list Apple Pay. LiveTune.acceptsCell.
            val accepts = PlaceDetailsStore.ios.takeIf { LiveTune.acceptsCell && PlaceDetailsStore.forId == place.id }
            if (accepts != null && (accepts.acceptsApplePay || accepts.acceptsContactless)) {
                InfoCell(ChromeText.accepts, "", MapsAppearance.foreground, Modifier, leading = {
                    if (accepts.acceptsApplePay) Image(painterResource(R.drawable.gtk_applepay), "Apple Pay", Modifier.height(20.dp).width(24.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
                    if (accepts.acceptsContactless) Image(painterResource(R.drawable.gtk_nfcoval), "Contactless", Modifier.height(20.dp).width(24.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
                })
            }
            if (userLocation != null) InfoCell(ChromeText.distance, remember(place.id, place.lat, place.lon, userLocation) { userLocation?.let { formatDistance(it, place) } ?: "–" }, MapsAppearance.foreground, Modifier, leading = if (LiveTune.distanceRouteGlyph && userLocation != null) ({ RouteGlyph(MapsAppearance.foreground) }) else null)
        }
        Spacer(Modifier.height(20.dp))
        }
        if (section == null || section == PlaceTopSection.Photos) {
        // photoViewer (user 2026-12-04 "make photos click and zoom"): tap a loaded photo -> PhotoViewer.kt
        var viewerStart by remember(place.id) { mutableStateOf<Int?>(null) }
        var gridOpen by remember(place.id) { mutableStateOf(false) }
        DisposableEffect(place.id) { onDispose { PlacePhotoBand.top = -1f; PlacePhotoBand.bottom = -1f } }
        Row(
            Modifier.fillMaxWidth().onGloballyPositioned { val y = it.positionInRoot().y; PlacePhotoBand.top = y; PlacePhotoBand.bottom = y + it.size.height }
                .horizontalScroll(rememberScrollState()).padding(horizontal = 16.dp),
            horizontalArrangement = Arrangement.spacedBy(PlaceSheetTune.tileGapDp.dp),
        ) {
            val shown = PlaceDetailsStore.photos.takeIf { PlaceDetailsStore.forId == place.id }.orEmpty().take(ChromeGlass.photoCount)
            shown.forEachIndexed { index, slot ->
                key(place.id, index, slot.name) {
                    val bounds = Modifier.height(ChromeGlass.photoHeight).width(ChromeGlass.photoHeight).clip(RoundedCornerShape(ChromeGlass.photoCorner))
                    Box(bounds.background(ExtrasProvisional.groupColor), contentAlignment = Alignment.Center) {
                        when (slot.state) {
                            PlaceLoadState.Ready -> slot.image?.let { Image(it, "Photo ${index + 1} of ${place.name}", contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize().clickable(role = Role.Image) { viewerStart = index }) }
                            PlaceLoadState.Loading -> BasicText("Loading photo…", style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 13.sp))
                            PlaceLoadState.Failed -> Box(Modifier.matchParentSize().clickable(role = Role.Button) { PlaceDetailsStore.retryPhoto(place.id, index) }, contentAlignment = Alignment.Center) {
                                BasicText("Photo couldn't load\nRetry", style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.blue, fontSize = 13.sp, textAlign = TextAlign.Center))
                            }
                        }
                        if (slot.state == PlaceLoadState.Ready) PhotoSourceBadge(photoSource(slot.name))
                    }
                }
            }
            repeat(if (detailState == PlaceLoadState.Loading) 2 else 0) {
                Box(Modifier.height(ChromeGlass.photoHeight).width(ChromeGlass.photoHeight).clip(RoundedCornerShape(ChromeGlass.photoCorner)).background(ExtrasProvisional.groupColor))
            }
            // photoMoreTile — last tile of the row opens PhotoGrid (user 2026-12-05). Its look is NOT captured in the iOS sim
            // dumps (off-screen in every run): grey tile + blue "More" is a placeholder. LiveTune.photoMoreTile.
            if (LiveTune.photoMoreTile && detailState == PlaceLoadState.Ready && shown.isNotEmpty()) {
                Box(Modifier.height(ChromeGlass.photoHeight).width(ChromeGlass.photoHeight * LiveTune.photoMoreTileWidth)
                    .clip(RoundedCornerShape(ChromeGlass.photoCorner)).background(ExtrasProvisional.groupColor)
                    .clickable(role = Role.Button) { DiagLog.post("place photos more"); PlaceDetailsStore.loadAllPhotos(place.id); gridOpen = true },
                    contentAlignment = Alignment.Center) {
                    BasicText("More", style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.blue, fontSize = 15.sp, fontWeight = FontWeight.SemiBold))
                }
            }
            if (detailState == PlaceLoadState.Ready && shown.isEmpty() && !isCoordinateId(place.id)) {
                BasicText("No photos available", style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 13.sp))
            }
        }
        if (gridOpen) PhotoGrid(PlaceDetailsStore.photos.takeIf { PlaceDetailsStore.forId == place.id }.orEmpty(), place.name) { gridOpen = false }
        viewerStart?.let { tapped ->
            val all = PlaceDetailsStore.photos.takeIf { PlaceDetailsStore.forId == place.id }.orEmpty()
            val loaded = all.mapIndexedNotNull { i, s -> s.image?.takeIf { s.state == PlaceLoadState.Ready }?.let { i to it } }
            if (loaded.isEmpty()) viewerStart = null
            else PhotoViewer(loaded.map { it.second }, loaded.map { all[it.first].name }, loaded.indexOfFirst { it.first == tapped }.coerceAtLeast(0), place.name) { viewerStart = null }
        }
        if (PlaceDetailsStore.forId == place.id && PlaceDetailsStore.photos.any { it.state == PlaceLoadState.Failed }) {
            BasicText("Reload photos", Modifier.fillMaxWidth().clickable(role = Role.Button) { PlaceDetailsStore.load(place.id, force = true, place = place) }.padding(16.dp),
                style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.blue, fontSize = 15.sp))
        }
        }
    }
}

/** Purpose: coordinate-place content inside the existing place card, without fake business information.
 * Invocation: PlaceBodyTop for marked IDs in both card layouts. Contract: all actions use this displayed record;
 * location reads are cached, ETA/network stay in PlaceEta's worker, saves use FavouritePlaces unchanged.
 * Visual: street address (coordinates on failure), distance, drive time, blue Directions and Pin/Share/Remove rows.
 * Long-press hint explains relocation; no-fix/loading/ETA-failure text is explicit. LiveTune owns new UI dimensions.
 * Verification: source/PSI and caller review; real provider, Sharesheet and UI interactions not run. */
@Composable
private fun MarkedLocationBody(place: PlaceResult, userLocation: Pair<Double, Double>?) {
    val context = LocalContext.current
    val atLocation = userLocation?.let { it.first == place.lat && it.second == place.lon } == true
    LaunchedEffect(place.id, userLocation) { if (userLocation != null && !atLocation) PlaceEta.request(place, userLocation) }
    val eta = PlaceEta.seconds[place.id]?.takeIf { LiveTune.directionsEta }
    val driveTime = if (atLocation || eta == 0L) "0 min" else eta?.let(::durationText)
    val pinned = FavouritePlaces.contains(place.id)
    Column(Modifier.fillMaxWidth().padding(horizontal = LiveTune.platterSideMargin.dp),
        verticalArrangement = Arrangement.spacedBy(LiveTune.markedCardGapDp.dp)) {
        BasicText("Address", style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.secondary, fontSize = LiveTune.platterLabelSize.sp))
        BasicText(place.address?.takeIf { it.isNotBlank() } ?: PlaceSearch.markedCoordinates(place.lat, place.lon),
            style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = LiveTune.platterBodySize.sp))
        Row(Modifier.fillMaxWidth()) {
            InfoCell(ChromeText.distance, userLocation?.let { formatDistance(it, place) } ?: "Location unavailable", MapsAppearance.foreground, Modifier.weight(1f))
            InfoCell("Drive time", driveTime ?: if (userLocation == null) "Location unavailable" else if (PlaceEta.loading[place.id] == true) "Calculating…" else "Unavailable",
                MapsAppearance.foreground, Modifier.weight(1f))
        }
        ActionButton(R.drawable.sf_car_fill, driveTime?.let { "Directions · $it" } ?: ChromeText.directions,
            primary = true, enabled = true, Modifier.fillMaxWidth()) {
            DiagLog.post("mark: directions"); Directions.open(place)
        }
        IosGridButton(androidx.compose.material.icons.Icons.Outlined.PushPin, if (pinned) "Unpin" else "Pin") {
            FavouritePlaces.toggle(context, place); DiagLog.post("mark: pin saved=${!pinned}")
        }
        IosGridButton(androidx.compose.material.icons.Icons.Outlined.IosShare, "Share") { PlaceActions.share(context, place) }
        IosGridButton(androidx.compose.material.icons.Icons.Outlined.Delete, "Remove") { PlaceSearch.removeMarked(place.id) }
        BasicText("Touch and hold the map to move this pin", style = TextStyle(fontFamily = MapsTypography.family,
            color = MapsAppearance.secondary, fontSize = LiveTune.platterLabelSize.sp))
    }
}

@Composable
private fun ActionButton(icon: Int, label: String, primary: Boolean, enabled: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val content = if (primary) Color.White else if (enabled) ChromeGlass.blue else Color(0xFFB0B0B5)
    Column(
        modifier.height(ChromeGlass.actionHeight).clip(RoundedCornerShape(ChromeGlass.actionCorner))
            .background(if (primary) ChromeGlass.blue else ChromeGlass.blueTint)
            .clickable(enabled = enabled, onClick = onClick)
            .padding(vertical = 8.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        val a = 1f
        Image(painterResource(icon), contentDescription = null, modifier = Modifier.height(18.dp), colorFilter = ColorFilter.tint(content.copy(alpha = a)))
        Spacer(Modifier.height(4.dp))
        BasicText(label, style = TextStyle(fontFamily = MapsTypography.family, color = content.copy(alpha = a), fontSize = 13.sp, fontWeight = FontWeight.SemiBold))
    }
}

@Composable
private fun InfoCell(caption: String, value: String, valueColor: Color, modifier: Modifier, leading: (@Composable () -> Unit)? = null) {
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        BasicText(caption, maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, color = ChromeGlass.gray, fontSize = 13.sp, fontWeight = FontWeight.Medium, textAlign = TextAlign.Center))
        Spacer(Modifier.height(2.dp))
        Row(verticalAlignment = Alignment.CenterVertically) {
            leading?.let { it(); Spacer(Modifier.width(3.dp)) }
            BasicText(value, style = TextStyle(fontFamily = MapsTypography.family, color = valueColor, fontSize = 17.sp, fontWeight = FontWeight.Medium, textAlign = TextAlign.Center))
        }
    }
}

/** RouteGlyph — the small "dot -> S-curve -> dot" icon iOS puts before the Distance value (sim screen 12_place_ggbridge_card,
 * RibbonItemTypeDistance value "￼ 4.5 mi" = attachment glyph + text; user 2026-12-05). Static (not a bearing arrow).
 * Geometry matched by eye to the 3x sim crop; size/stroke are LiveTune hooks. */
@Composable
private fun RouteGlyph(color: Color) {
    val sz = LiveTune.distanceGlyphDp
    androidx.compose.foundation.Canvas(Modifier.size(sz.dp)) {
        val w = size.width; val r = w * 0.14f
        val a = Offset(w * 0.18f, w * 0.18f); val b = Offset(w * 0.82f, w * 0.82f)
        val p = Path().apply { moveTo(a.x, a.y); cubicTo(w * 0.18f, w * 0.62f, w * 0.82f, w * 0.38f, b.x, b.y) }
        drawPath(p, color, style = Stroke(width = w * 0.12f))
        drawCircle(color, r, a); drawCircle(color, r, b)
    }
}

/** Purpose/Visual: floating "+ ☆ …" capsule; Favourite toggles a filled blue star and persistent local record.
 * Invocation: both card modes pass their displayed place and readiness. Add opens collections; More opens real place actions.
 * Contract: ID-based FavouritePlaces owner; retain outgoing place for drawing, but disable actions after close.
 * Verification: source/caller/syntax review; real persistence/restart and UI acceptance pending. */
@Composable
internal fun PlaceActionPill(modifier: Modifier, place: PlaceResult?, enabled: Boolean = true) {
    val context = LocalContext.current
    var retainedPlace by remember { mutableStateOf(place) }
    SideEffect { if (place != null) retainedPlace = place }
    val shownPlace = place ?: retainedPlace
    val favourite = shownPlace?.let { FavouritePlaces.contains(it.id) } == true
    Row(modifier.height(ChromeGlass.pillHeight).glass(CircleShape, fill = 0.9f).padding(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        listOf(R.drawable.sf_plus to "Add", (if (favourite) R.drawable.sf_star_fill else R.drawable.sf_star) to (if (favourite) "Remove favourite" else "Favourite"), R.drawable.sf_ellipsis to "More").forEach { (icon, what) ->
            Box(
                Modifier.size(ChromeGlass.pillHeight).clip(CircleShape).clickable(enabled = enabled && place != null) {
                    if (what == "Favourite" || what == "Remove favourite") place?.let { FavouritePlaces.toggle(context, it) }
                    else if (what == "Add") place?.let(PlaceCollections::beginAdd)
                    else if (what == "More") place?.let(PlaceActions::open)
                },
                contentAlignment = Alignment.Center,
            ) {
                Image(painterResource(icon), contentDescription = what, modifier = Modifier.height(if (icon == R.drawable.sf_ellipsis) 4.dp else 18.dp),
                    colorFilter = ColorFilter.tint(if (icon == R.drawable.sf_star_fill) ChromeGlass.blue else MapsAppearance.foreground.copy(alpha = 0.7f)))
            }
        }
    }
}

private fun compactCount(n: Int): String = when {
    n >= 1_000_000 -> String.format(Locale.US, "%.1fM", n / 1_000_000.0)
    n >= 1_000 -> String.format(Locale.US, "%.1fK", n / 1_000.0)
    else -> n.toString()
}

/** Purpose: format place distance with the same unit/rounding policy as Directions.
 * Invocation: PlaceBody distance cell. Contract: existing Android geodesic calculation returns meters;
 * DistanceUnits owns conversion and locale formatting. No location-service lookup.
 * Visual: existing distance cell, localized numbers. Verification: source/syntax; device UI pending. */
internal fun formatDistance(from: Pair<Double, Double>, to: PlaceResult): String {
    val r = FloatArray(1)
    Location.distanceBetween(from.first, from.second, to.lat, to.lon, r)
    return DistanceUnits.format(r[0].toDouble())
}
