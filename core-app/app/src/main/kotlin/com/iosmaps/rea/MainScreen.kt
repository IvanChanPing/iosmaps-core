package com.iosmaps.rea

import com.iosmaps.core.nav.glassShadow
import com.iosmaps.core.nav.mapGlass
import com.iosmaps.core.R

import androidx.compose.runtime.snapshotFlow
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.flow.first
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.heightIn
import androidx.compose.ui.zIndex
import androidx.compose.ui.layout.positionInRoot
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.Crossfade
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.Easing
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.MutableTransitionState
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.layout.layout
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.Role
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.AnchoredDraggableDefaults
import androidx.compose.foundation.gestures.AnchoredDraggableState
import androidx.compose.foundation.gestures.DraggableAnchors
import androidx.compose.foundation.gestures.anchoredDraggable
import androidx.compose.foundation.gestures.animateTo
import androidx.compose.foundation.rememberScrollState
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalFocusManager
import kotlin.math.PI
import kotlin.math.exp
import kotlin.math.floor
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.Job
import kotlinx.coroutines.ensureActive
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.DragInteraction
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.offset
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.sp
import androidx.compose.ui.unit.lerp
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.imePadding
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInWindow
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.geometry.Rect

/**
 * MainScreen — iOS Maps main screen with basic behaviour (card drag/detents, search field,
 * Map Modes picker, location button). No advanced features.
 *
 * Layout (back to front): full-bleed map ([mapLayer]) → floating controls stacked bottom-trailing
 * above the card (map-mode, user-location) → home card at the medium detent holding the search
 * header (search field + profile button) and the Places section with its always-present Add tile.
 *
 * Value sources: REA-verified values live in [Verified] / [MapsUiSpacing] with the journal checklist
 * ID (H01…C02) they close. Every value REA has NOT yet resolved is in [Provisional] — that object is
 * the fix-up queue; replace each entry as its REA trace lands, never add guesses elsewhere.
 * Icons are the ORIGINAL CoreGlyphs raster previews (weight 4 cache; controls request weight 5 —
 * open obligation in codex-review/main-screen-original-symbols.json).
 * Screenshot layout (default since 2026-11-29): floating capsule search bar above the nav bar, binoculars
 * bottom-left and the map/location pill bottom-right just above it, liquid-glass look (IosChrome.glass),
 * place card when a result is selected, floating Map Modes panel with Traffic/Labels (IosChrome).
 * Status: source only, not compiled, not rendered anywhere yet. Diagnostics: DiagLog (imelog/iosmaps-map).
 */

/** REA-verified values (logical points used 1:1 as dp). See docs/IOSMAPS_REA_JOURNAL.md checklist. */
private object Verified {
    const val mediumDetentFraction = 0.44999998807907104 // H01 floor(windowHeight*0.45), EnableHalfHeightChromeCards default true
    val searchFieldCorner = 10.dp                        // H02 rea-main-search-insets
    val headerVerticalInset = 16.dp                      // H02 rea-searchbar-inset-constants
    const val placeholder = "Maps"                       // H04 user 2026-11-29: "change to just say maps" (REA loc key AppleMaps = "Apple Maps")
    val placeholderColor get() = MapsAppearance.foreground.copy(alpha = 0.40f) // H04 SearchBarPlaceHolderColorKey (light)
    val profileButton = 44.dp                            // H05 rea-search-view-load, radius 22
    val profileContentInset = 3.dp                       // H05
    val profileSymbol = 36.dp                            // H05 person.crop.circle 36pt
    val systemGray = Color(0xFF8E8E93)                   // H05 logged-out tint systemGray
    const val placesTitle = "Places"                     // H06 [Proactive Tray] Places Section
    val sectionTitleSize = 15.sp                         // H06 system15Semibold (phone)
    val sectionFirstTopMargin = 1.dp                     // H06 compact first section
    val sectionBottomMargin = 10.dp                      // H06 phone
    const val addTitle = "Add"                           // H08 [Proactive Tray] Add Pin
    val sectionLaterTopMargin = 26.dp                    // H06 later sections, phone (rea-header-top-margin)
    const val recentsTitle = "Recents"                   // H09 [Proactive Tray] Recents Section
    const val recentsEmptyTitle = "Nothing Here Yet"     // H09 Empty State Title [Recents]
    const val recentsEmptyBody = "As you view places, routes, or guides, this space will fill up." // H09 Empty State Description [Recents]
    const val guidesTitle = "Your Guides"                // H10 [Proactive Tray] Guides Section
    const val mapModesTitle = "Map Modes"                // C01 [Map Mode Picker] Map Modes
    val controlSymbolPoint = 18.dp                       // C01/C02 FloatingControlsOverlay._pointSize
    val controlTint get() = MapsAppearance.foreground.copy(alpha = 0.56f)    // C01 FloatingControlsTintColor (light)
    val userLocationTint = Color(0xFF0088FF)             // C02 FloatingControlsUserLocationTintColor (light)
    val controlEdgeInset = 16.dp                         // C01 FUN_1000e663c: idiom==5(Mac) ? 8 : 16 (phone 16)
    // H01 ContainerViewController.topEdgePadding (phone) = statusBarHeight + FUN_1000e663c (16): top gap of the large card.
    val pinnedColumnsBySize = intArrayOf(3, 4, 5, 6, 7, 8) // H07 MapsDesign ColumnViews.Home.pinnedViewConfig per ContainerSize
}

/**
 * Branch decisions taken so the screen can be assembled (Claude 2026-11-29). Each is a real code
 * branch; only the runtime selector is not yet read. Revisit if REA shows the other branch.
 */
private object Decided {
    // UIKit _UISolariumEnabled = featureBit && v != 6 → iOS 27 default design. MapsTheme then gives
    // card radius 32 and button radius 24; FloatingControlsOverlay._buttonSize = 2 × radius = 48.
    val cardCorner = 32.dp
    val controlButton = 48.dp
    // FloatingControlsOverlay._alignStackToBottom (scene-style helper on phone): bottom-aligned branch →
    // trailing stack bottom == overlay layout-guide bottom (constant 0), top >= guide.top + 2 × edge inset.
    val controlsAboveCard = 0.dp
    // Compact phone ContainerSize taken as index 1 of pinnedColumnsBySize (4 columns).
    const val pinnedColumnIndex = 1
}

/**
 * SwiftUI `Animation.default` (iOS 17+) per Apple docs (documentation/swiftui/animation/default JSON):
 * response 0.55 s, dampingFraction 1.0 (critically damped, no overshoot), blendDuration 0.
 * Used by the pinned-places row bodies (HomePinnedItemCarouselRow / HomePinnedItemShelfView call
 * SwiftUI Animation.default — REA rea-home-pinned-carousel-body / rea-home-pinned-shelf-body).
 * Reproduced as a tween whose easing IS the critically damped curve x(t)=1-(1+ωt)e^(-ωt), ω=2π/0.55,
 * normalised over 808 ms (99.9 % settled) — no physics spec.
 */
/** Search close (user 2026-12-04 "pill should not pop away when search closes"): keeps the search body (chips + Recents)
 * on screen while the keyboard drops and the card lowers, instead of swapping to the home list the moment search ends.
 * Set in collapse(), cleared when that collapse's card animation finishes or a new search cancels it. */
internal object SearchCloseHold { var active by mutableStateOf(false) }
/** SearchFocusRequest — bump [tick] to put the cursor in the search field (keyboard up) from outside SearchHeader.
 * Used by the Places tiles (Home/Work "Add", "+ Add"): before, they only set a flag + raised the sheet, so nothing
 * visible happened (user 2026-12-05 "these do nothing"). */
internal object SearchFocusRequest { var tick by mutableStateOf(0) }
// DBG/search-trace (user 2026-12-04 "zero dropped frames"): first 2 search opens per process record a 2.5 s method sample
// (MethodTrace -> box /vol-upload) to find what fills the ~18 ms FrameMetrics draw phase. Remove once the lag is fixed.

internal object SwiftUiDefaultMotion {
    private const val omega = 2.0 * PI / 0.55
    const val durationMs = 808
    private const val endSeconds = durationMs / 1000.0
    private val norm = 1.0 - (1.0 + omega * endSeconds) * exp(-omega * endSeconds)
    val easing = Easing { fraction ->
        val t = fraction.toDouble() * endSeconds
        ((1.0 - (1.0 + omega * t) * exp(-omega * t)) / norm).toFloat()
    }
}

/** NOT yet resolved by REA. Each line is a TODO-REA item; keep the checklist ID when replacing. */
private object Provisional {
    val cardSideInset = 0.dp          // H01 candidate ContainerViewController.edgePadding=22 (styles 0/1/4/6) — not yet tied to card frame
    val cardColor get() = MapsAppearance.panel       // H01 card material unresolved (glass comes last)
    val searchFieldHeight = 36.dp     // H02 UIKit searchFieldHeight — external selector trace in progress
    val searchFieldColor get() = ChromeGlass.circleFill // H02 field background owner unresolved
    val placeholderSize = 17.sp       // H04 UIKit search font metrics unresolved
    val magnifier = 17.dp             // H03 UIKit search glyph caller/size unconfirmed
    val profileGap = 8.dp             // H02 "accessory width + 8" applied as gap between field and button
    val controlColor get() = MapsAppearance.panel    // C01 background material unresolved (glass comes last)
    val controlTrailingInset = Verified.controlEdgeInset // C01 stack trailing == layout-guide trailing; guide inset unresolved
    val pinnedGap = 8.dp              // H07 column gap unresolved (PinnedTile body stores 12.0 first field — role unconfirmed)
    val addTileColor get() = ChromeGlass.circleFill // H08 tile icon comes from addPinnedStyleAttributes — image unresolved
    val addTitleSize = 13.sp          // H08 tile title font unresolved
    val addSymbolSize = 18.dp        // H08 presentation choice; original GEO feature-icon configuration remains unresolved
    const val detentAnimMs = 300      // H01 detent transition timing unresolved
    const val keyboardCloseWaitMs = 350L // preserve existing IME-first close cap; timeout is not proof of IME completion
    val emptyTitleSize = 15.sp        // H09 empty-state fonts unresolved
    val emptyBodySize = 13.sp         // H09
    val scrimColor = Color(0x33000000) // C01 picker presentation unresolved
    val pickerTitleSize = 17.sp       // C01 picker title font unresolved
    val pickerIcon = 24.dp            // C01 picker icon size unresolved
}

/** C01 map modes. Icons = FloatingControlsOverlay._mapModeButtonImageNameForCurrentMapType names; titles = loc strings. */
enum class MapMode(val icon: Int, val title: String) {
    Explore(R.drawable.sf_map_fill, "Explore"),
    Driving(R.drawable.sf_car_fill, "Driving"),
    Transit(R.drawable.sf_tram_fill, "Transit"),
    Satellite(R.drawable.sf_globe_americas_fill, "Satellite"),
}

/** C02 user-location button states 0/1/2 → location / location.fill / location.north.line.fill (rea-user-location-button). */
enum class LocationState(val icon: Int) {
    Off(R.drawable.sf_location),
    Following(R.drawable.sf_location_fill),
    Heading(R.drawable.sf_location_north_line_fill),
}

/**
 * Basic behaviour only (user 2026-11-29: no advanced features):
 * - card has small, medium and large layouts; Compose owns drag/fling with an explicit tween;
 * - floating controls fade as the card grows: alpha = 1 − progress (IOSChromeViewController
 *   _updateOverlayVisibilityWithCurrentContainerStyle:progress:);
 * - tapping the search field expands the card and opens the keyboard; Back collapses;
 * - map-mode button opens the "Map Modes" picker; location button is handled by the caller.
 * Purpose: include the search-only small card in the main-screen composition.
 * Invocation: MainActivity hosts this screen; dragging the home card down reaches the small layout.
 * Contract: REA rea-main-height-for-layout (ev_e064e1e8dcfa71175e1d021d2cd903dab3546d8aff000deb712f4f3c02621f72)
 * defines small height as measured header height plus bottomSafeOffset. Android navigation-bar
 * insets supply the host safe offset. Until the header is measured, the existing medium layout
 * remains the lower bound. Container changes clamp all heights; no negative range or zero division.
 * AnchoredDraggableState owns position and animation interruption. The nested-scroll connection
 * expands the card before upward body scrolling and collapses it only after downward body scrolling
 * is exhausted. Header drags and body flings share the same Foundation 1.10.0 fling behavior.
 * Visual: the small card retains search/profile above the system navigation area; controls track
 * its top edge using placement offset, keeping their measurement independent of card height.
 * Medium and large retain the home sections. Initial presentation remains medium.
 * Verification: source geometry and Kotlin syntax only; original gesture thresholds, Android
 * type correctness, rendered safe-area equivalence and exact iOS motion remain unverified.
 * Picker motion: the existing Map Modes panel slides from/to its own height while its backdrop
 * fades. AnimatedVisibility owns both lifetimes so dismiss/select/Back can finish their exit.
 * This uses the existing provisional tween timing, not an asserted original Maps transition.
 */
@Composable
fun MainScreen(
    mapMode: MapMode,
    locationState: LocationState,
    onMapModeSelected: (MapMode) -> Unit,
    onLocationTap: () -> Unit,
    weather: WeatherNow? = null, // HomeExtras weather badge data (null = badge hidden)
    onMapBottomInset: (Float) -> Unit = {}, // MapChrome: card height (dp) the map pads so Google's logo stays visible
    onDirectionsBounds: (Rect?) -> Unit = {},
    onMapLeadingBounds: (Rect) -> Unit = {},
    onInteractionIdle: (Boolean) -> Unit = {},
    trafficOn: Boolean = false,             // Map Modes panel Traffic switch
    labelsOn: Boolean = true,               // Map Modes panel Labels switch
    onTrafficChange: (Boolean) -> Unit = {},
    onLabelsChange: (Boolean) -> Unit = {},
    mapLayer: @Composable () -> Unit,
) {
    val scope = rememberCoroutineScope()
    val density = LocalDensity.current
    val statusBarTop = WindowInsets.statusBars.asPaddingValues().calculateTopPadding()
    val bottomSafeOffset = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
    val dbgWindow = (LocalContext.current as? android.app.Activity)?.window // DBG/frame search-expand trace
    val focus = LocalFocusManager.current
    // [C6b/B05] Purpose: Directions owns input through its exit, not just while logically open.
    // Contract: explicit open state plus transition lifetime; hidden home content stays composed but unplaced.
    // Invocation: open/Close/Back. Visual: home returns only after the slide completes, with retained state.
    // Verification: source/syntax review; real touch, focus and accessibility acceptance pending.
    val directionsVisibility = remember { MutableTransitionState(false) }
    val directionsOpen = Directions.place != null
    // Purpose: report settled panel obstruction in window coordinates without per-frame camera updates.
    // Invocation: panel placement and transition completion; null restores home padding only after exit.
    // Contract: retain coordinates, not animated bounds state; attached/idle checks guard measurement.
    // Verification: source review; real resize/IME/entry/exit acceptance pending.
    val directionsCoordinates = remember { arrayOfNulls<LayoutCoordinates>(1) }
    LaunchedEffect(directionsOpen, directionsVisibility.isIdle) {
        if (directionsVisibility.isIdle) {
            if (!directionsOpen && !directionsVisibility.currentState) onDirectionsBounds(null)
            else if (directionsOpen && directionsVisibility.currentState) {
                directionsCoordinates[0]?.takeIf { it.isAttached }?.let { onDirectionsBounds(it.boundsInWindow()) }
            }
        }
    }
    SideEffect { directionsVisibility.targetState = directionsOpen }
    val homeEnabled = !directionsOpen && !directionsVisibility.currentState && !directionsVisibility.targetState && directionsVisibility.isIdle
    LaunchedEffect(directionsOpen) { focus.clearFocus(force = true) }
    var query by remember { mutableStateOf("") }
    var searching by remember { mutableStateOf(false) }
    var modePickerOpen by remember { mutableStateOf(false) }
    var measuredHeaderHeightPx by remember { mutableStateOf<Int?>(null) }
    // Keyboard-close waiting reads the live inset in snapshotFlow, not in screen composition on every
    // keyboard animation frame. Layout still uses imePadding. Source-checked; visual jitter unverified.
    val imeInsets = WindowInsets.ime

    BoxWithConstraints(Modifier.fillMaxSize()) {
        mapLayer()
        CollectionPickerHost() // independent of action-pill exit/keyboard-driven sheet geometry
        PlaceMoreHost() // same stable host lifetime for Share/Copy/membership actions
        val large = (maxHeight.value - (statusBarTop.value + Verified.controlEdgeInset.value)).coerceAtLeast(0f) // topEdgePadding
        val preferredMedium = floor(maxHeight.value * Verified.mediumDetentFraction).toFloat().coerceIn(0f, large)
        val small = measuredHeaderHeightPx?.let { headerPx ->
            (headerPx / density.density + (if (DevFlags.screenshotLayout) 0f else bottomSafeOffset.value)).coerceIn(0f, large)
        } ?: preferredMedium
        val medium = preferredMedium.coerceIn(small, large)
        // placeCardMediumTop — publish where the Medium detent's top sits on screen, so the airport category sheet (its own
        // Dialog window) opens at exactly the same height (AirportCategorySheet sheetHeightMatch, user 2026-12-08).
        val geometryRoot = androidx.compose.ui.platform.LocalView.current.rootView
        Box(Modifier.fillMaxSize().onGloballyPositioned { c ->
            val loc = IntArray(2); geometryRoot.getLocationOnScreen(loc)
            AirportSheetAnchor.mediumTopScreenPx = loc[1] + c.positionInWindow().y + c.size.height - medium * density.density
        })
        val anchors = DraggableAnchors {
            HomeCardDetent.Small at -small * density.density
            HomeCardDetent.Medium at -medium * density.density
            HomeCardDetent.Large at -large * density.density
        }
        // DevFlags.screenshotLayout (HomeExtras.kt): rest at Small like the iOS recording, else Medium.
        val restDetent = if (DevFlags.screenshotLayout) HomeCardDetent.Small else HomeCardDetent.Medium
        val cardState = remember { AnchoredDraggableState(restDetent, anchors) }
        SideEffect { cardState.updateAnchors(anchors, newTarget = cardState.targetValue) }
        val cardFlingBehavior = AnchoredDraggableDefaults.flingBehavior(
            state = cardState,
            animationSpec = tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing),
        )
        // [C7/B04] Purpose: a newer user intent cancels only the keyboard-delayed close job.
        // Invocation: search/selection, direct drag Start and nested user scroll. Contract: main-thread
        // generation + Job cancellation; raw deltas/flings/anchors remain Foundation-owned, with no new coordinator.
        // Visual: preserve keyboard-first close and existing tween; no old close after reopening/dragging.
        // Verification: source/syntax only; close/reopen/drag races and IME timing need device acceptance.
        var pendingClose by remember { mutableStateOf<Job?>(null) }
        var closeGeneration by remember { mutableStateOf(0L) }
        // Purpose/Invocation: tap and focus share a synchronous pending target before trace/animation launch.
        // Contract: one generation owns completion; drag, close, Directions or a newer target cancels it.
        // Visual: existing detents and tween; focused collapsed fields can still reopen. Verification: PSI/source.
        var pendingSettleTarget by remember { mutableStateOf<HomeCardDetent?>(null) }
        var settleGeneration by remember { mutableStateOf(0L) }
        var settleJob by remember { mutableStateOf<Job?>(null) }
        fun cancelPendingClose() {
            val pending = pendingClose ?: return
            closeGeneration++
            pendingClose = null
            pending.cancel()
            SearchCloseHold.active = false
        }
        fun cancelCardRequest() {
            settleGeneration++
            pendingSettleTarget = null
            settleJob?.cancel(); settleJob = null
            cancelPendingClose()
        }
        val cardInteractions = remember { MutableInteractionSource() }
        var cardDragging by remember { mutableStateOf(false) }
        var bodyScrolling by remember { mutableStateOf(false) }
        // Purpose/Invocation: report a settled browse interval to the Activity's Navigator warm-up gate.
        // Contract: snapshot reads observe IME, drag/settle, body fling and panel ownership; disposal closes the gate.
        // Visual: no animation or input behavior changes. Verification: PSI/source; perf: warm-up spans on next phone run.
        LaunchedEffect(cardState, density, onInteractionIdle) {
            snapshotFlow {
                !searching && query.isBlank() && !SearchCloseHold.active && !modePickerOpen &&
                    PlaceSearch.selectedId == null && PlaceSearch.status == null && Directions.place == null && directionsVisibility.isIdle &&
                    imeInsets.getBottom(density) == 0 && !cardDragging && !bodyScrolling && pendingClose == null && pendingSettleTarget == null &&
                    !cardState.isAnimationRunning && cardState.targetValue == cardState.settledValue &&
                    cardState.offset == cardState.anchors.positionOf(cardState.settledValue)
            }.collect { onInteractionIdle(it) }
        }
        DisposableEffect(Unit) { onDispose { onInteractionIdle(false) } }
        LaunchedEffect(cardInteractions) {
            try {
                cardInteractions.interactions.collect {
                    when (it) {
                        is DragInteraction.Start -> { cardDragging = true; cancelCardRequest() }
                        is DragInteraction.Stop, is DragInteraction.Cancel -> cardDragging = false
                    }
                }
            } finally { cardDragging = false }
        }
        LaunchedEffect(directionsOpen) { if (directionsOpen) cancelCardRequest() }
        val cardNestedScroll = rememberHomeCardNestedScroll(cardState, cardFlingBehavior, ::cancelCardRequest)
        // [C8c/B08] Read the moving offset only inside the frame, placement or drawing phase.
        fun visibleHeight() = (-cardState.requireOffset() / density.density).coerceIn(small, large)
        // DBG/drag (2026-11-29 "can only swipe, can't drag"): card height every 8 dp + whether a settle animation runs.
        LaunchedEffect(cardState) {
            snapshotFlow { (-cardState.offset / density.density / 8f).toInt() }
                .collect { DiagLog.post("DBG/drag card h=${it * 8}dp anim=${cardState.isAnimationRunning}"); JankTrace.frameState("card", if (cardState.isAnimationRunning) "settle" else "drag") }
        }
        LaunchedEffect(searching) { if (searching) JankTrace.state("search", "open") else JankTrace.clear("search") } // DBG/jankstats
        // Screenshot layout: progress runs over the whole rise (floating bar → full sheet) so the inset/sides close as it grows.
        val progressFrom = if (DevFlags.screenshotLayout) small else medium
        fun cardProgress() = if (large > progressFrom) ((visibleHeight() - progressFrom) / (large - progressFrom)).coerceIn(0f, 1f) else 0f
        // Purpose: fully transparent controls must not own touch, keyboard or accessibility actions.
        // Invocation: all three floating control groups as the home sheet reaches full height.
        // Contract: derive only the threshold in composition; keep measured space but skip hidden placement,
        // clear semantics and disable leaf actions. Existing placement/alpha animation reads stay deferred.
        // Visual: unchanged fade/position; no new visibility animation. Runtime input/focus acceptance pending.
        val controlsVisible by remember(cardState, density.density, small, large, progressFrom) {
            derivedStateOf { cardProgress() < 1f }
        }
        val controlsVisibility = Modifier.then(if (controlsVisible) Modifier else Modifier.clearAndSetSemantics {})
            .layout { measurable, constraints ->
                val control = measurable.measure(constraints)
                layout(control.width, control.height) { if (controlsVisible) control.place(0, 0) }
            }
        fun settle(target: HomeCardDetent, onAccepted: (() -> Unit)? = null) {
            val replacingClose = pendingClose != null
            cancelPendingClose()
            if (pendingSettleTarget == target) return
            val alreadyAnimating = !replacingClose && cardState.targetValue == target && cardState.isAnimationRunning
            if (alreadyAnimating && onAccepted == null) return
            val generation = ++settleGeneration
            settleJob?.cancel()
            pendingSettleTarget = target
            onAccepted?.invoke() // tracing starts only AFTER acquisition, before coroutine dispatch
            DiagLog.post("card settle target=${target.name}")
            settleJob = scope.launch {
                try {
                    // A field tap can join a drag/fling already heading Large: accept search once without restarting motion.
                    if (alreadyAnimating) snapshotFlow { cardState.isAnimationRunning }.first { !it }
                    else cardState.animateTo(target, tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing))
                }
                finally {
                    if (generation == settleGeneration) { pendingSettleTarget = null; settleJob = null }
                }
            }
        }
        DisposableEffect(Unit) {
            PlaceSearch.onResultsListed = {
                val t = when (LiveTune.searchResultsDetent) { "medium" -> HomeCardDetent.Medium; "small" -> HomeCardDetent.Small; else -> null }
                DiagLog.post("search results listed -> sheet ${t?.name ?: "stay"}")
                if (t != null) { focus.clearFocus(); settle(t) }
            }
            // Place X back to results: results stay, sheet goes down to the search bar (user 2026-12-05 option 1).
            PlaceSearch.onBackToResults = {
                val t = when (LiveTune.placeBackDetent) { "medium" -> HomeCardDetent.Medium; "small" -> HomeCardDetent.Small; else -> null }
                DiagLog.post("place X back -> sheet ${t?.name ?: "stay"}")
                if (t != null) settle(t)
            }
            onDispose { PlaceSearch.onResultsListed = {}; PlaceSearch.onBackToResults = {} }
        }
        fun collapse(to: HomeCardDetent = restDetent) {
            cancelCardRequest()
            HomeWorkPlaces.cancelChoosing() // explicit Close/Back abandons the picker; clear() below invalidates its requests
            val generation = ++closeGeneration
            SearchCloseHold.active = true
            searching = false; query = ""; focus.clearFocus(); PlaceSearch.clear()
            // Keyboard down first, THEN the sheet (user 2026-11-29: overlapping animations lag). Max wait 350 ms.
            pendingClose = scope.launch {
                try {
                    withTimeoutOrNull(Provisional.keyboardCloseWaitMs) { snapshotFlow { imeInsets.getBottom(density) }.first { it == 0 } }
                    ensureActive()
                    if (generation != closeGeneration) return@launch
                    DiagLog.post("card settle target=${to.name} (after keyboard)")
                    cardState.animateTo(to, tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing))
                } finally {
                    if (generation == closeGeneration) { pendingClose = null; SearchCloseHold.active = false }
                }
            }
        }
        LaunchedEffect(DevFlags.screenshotLayout) { if (!searching) settle(restDetent) }
        // PlaceSearch: typing → suggestions after a 300 ms pause (skipped once results are on screen).
        LaunchedEffect(query) {
            delay(300)
            if (query.isNotBlank() && PlaceSearch.results.isEmpty()) PlaceSearch.autocomplete(query)
        }
        // Picking a result: keyboard down, card back to medium so the map pin is visible.
        // Map bottom padding follows the card's resting height (Large reports Medium: the map is hidden behind it).
        // Map padding only once the sheet has SETTLED (not at every threshold crossed mid-drag). Hypothesis 2026-11-29:
        // mid-drag googleMap.setPadding re-lays-out the map and drops frames ("can only swipe, can't drag").
        LaunchedEffect(cardState.settledValue, small, medium, DevFlags.screenshotLayout, PlaceSearch.selectedId) {
            val h = when (cardState.settledValue) { HomeCardDetent.Small -> small; else -> medium }
            onMapBottomInset(h + if (DevFlags.screenshotLayout) ExtrasProvisional.floatingInset.value + bottomSafeOffset.value else 0f)
        }
        LaunchedEffect(PlaceSearch.selectedId) {
            if (PlaceSearch.selectedId != null) {
                focus.clearFocus(); searching = false
                // in-sheet mode: the sheet becomes the place card at medium; separate mode: sheet back to the bar
                settle(if (DevFlags.placeInSheet) HomeCardDetent.Medium else restDetent)
            }
        }

        LaunchedEffect(cardState.targetValue, pendingSettleTarget) {
            if (cardState.targetValue != HomeCardDetent.Large && pendingSettleTarget != HomeCardDetent.Large) {
                searching = false
                focus.clearFocus()
            }
        }
        // A tap on the empty map lowers the place card to its title bar (owner 2026-12-28: minimize, not close); the place and its pin stay. X closes.
        SideEffect {
            PlaceSearch.minimizeCard = {
                if (PlaceSearch.selectedId != null && cardState.targetValue != HomeCardDetent.Small) {
                    DiagLog.post("map tap minimizes place card")
                    settle(HomeCardDetent.Small)
                }
            }
        }
        DisposableEffect(Unit) { onDispose { PlaceSearch.minimizeCard = {} } }
        BackHandler(enabled = modePickerOpen || searching || PlaceSearch.selectedId != null || cardState.targetValue == HomeCardDetent.Large) {
            if (modePickerOpen) modePickerOpen = false
            else if (AirportCategoryReturn.tryReturn(PlaceSearch.selectedId)) Unit // opened from an airport list -> back to that list
            else if (DevFlags.placeInSheet && PlaceSearch.selectedId != null) PlaceSearch.deselect() // back to results (previous build)
            else collapse()
        }

        val shot = DevFlags.screenshotLayout
        val aboveCard = if (shot) ExtrasProvisional.controlsGap else Decided.controlsAboveCard
        // Chrome (binoculars, right pill, pills) follows whichever card is on top: bar/sheet or the place card.
        val shownPlace = if (DevFlags.placeInSheet) null else PlaceSearch.selectedPlace // separate-card mode only
        var placeCardPx by remember { mutableStateOf(0) }
        // Purpose/Contract: chrome follows both cards through layout-phase reads, including measured place
        // height. No placeCardPx read during composition. Visual: preserve existing offsets and alpha curve.
        // Invocation: offset/graphicsLayer lambdas below. Verification: source/syntax; runtime profiling pending.
        fun chromeBase(): Dp {
            val progress = cardProgress()
            val floatInset = if (shot) ExtrasProvisional.floatingInset * (1f - progress) else 0.dp
            val navLift = if (shot) bottomSafeOffset * (1f - progress) else 0.dp
            val placeTop = if (shownPlace != null) with(density) { placeCardPx.toDp() } + ExtrasProvisional.floatingInset + bottomSafeOffset else 0.dp
            return maxOf(visibleHeight().dp + floatInset + navLift, placeTop)
        }

        // While the floor list is open the other floating buttons are hidden (iOS setNonFloorPickerControlsVisible, default timing 0.25 s).
        val othersAlpha by animateFloatAsState(if (MapFloors.open) 0f else 1f, tween(250), label = "floorListOthers")
        FloatingControls(
            mapMode = mapMode,
            locationState = locationState,
            onMapModeTap = { modePickerOpen = true; DiagLog.post("map-mode picker open") },
            onLocationTap = onLocationTap,
            enabled = controlsVisible && !MapFloors.open,
            modifier = Modifier
                .align(Alignment.BottomEnd)
                .then(controlsVisibility)
                .padding(end = Provisional.controlTrailingInset)
                .offset { IntOffset(0, (-(chromeBase() + aboveCard)).roundToPx()) }
                .graphicsLayer { alpha = (1f - cardProgress()) * othersAlpha; clip = alpha < 1f },
        )

        // lookAroundButton — white 48-pt circle with binoculars, bottom-left above the card (HomeExtras).
        LookAroundButton(
            Modifier
                .align(Alignment.BottomStart)
                .then(controlsVisibility)
                // Purpose: measure the actual leading control column for SDK logo clearance.
                // Invocation: layout changes; window bounds share the Directions/MapView conversion contract.
                // Verification: source geometry only; rendered logo clearance remains pending.
                .onGloballyPositioned { onMapLeadingBounds(it.boundsInWindow()) }
                .padding(start = Verified.controlEdgeInset)
                .offset { IntOffset(0, (-(chromeBase() + aboveCard)).roundToPx()) }
                .graphicsLayer { alpha = (1f - cardProgress()) * othersAlpha; clip = alpha < 1f },
            enabled = controlsVisible && !MapFloors.open,
        )
        // leadingMapControls — compass + 2D/3D, bottom-LEFT stack above the Look Around button (REA order).
        LeadingMapControls(
            Decided.controlButton,
            pitchAllowed = true, // 2D/3D (buildings) button in both layouts
            enabled = controlsVisible && !MapFloors.open,
            modifier = Modifier
                .align(Alignment.BottomStart)
                .then(controlsVisibility)
                .padding(start = Verified.controlEdgeInset)
                .offset { IntOffset(0, (-(chromeBase() + aboveCard + ExtrasProvisional.lookAroundButton + ChromeProvisional.stackGap)).roundToPx()) }
                .graphicsLayer { alpha = (1f - cardProgress()) * othersAlpha; clip = alpha < 1f },
        )
        // floorList — opened from the floor button: x circle + list of floors in the place of the leading buttons (MapFloors.kt).
        FloorList(
            Decided.controlButton,
            Modifier
                .align(Alignment.BottomStart)
                .then(controlsVisibility)
                .padding(start = Verified.controlEdgeInset)
                .offset { IntOffset(0, (-(chromeBase() + aboveCard)).roundToPx()) }
                .graphicsLayer { alpha = 1f - cardProgress() },
        )
        // searchHerePill / recenterPill — white capsules centred just above the card.
        Column(
            Modifier
                .align(Alignment.BottomCenter)
                .offset { IntOffset(0, (-(chromeBase() + Verified.controlEdgeInset)).roundToPx()) }
                .graphicsLayer { alpha = 1f - cardProgress(); clip = alpha < 1f },
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(ChromeProvisional.stackGap),
        ) {
            // Search Here / Recenter pills removed (user 2026-11-30). Search Here back (user 2026-12-05 "search this area"),
            // shown after a pan while results are on the map; LiveTune.searchHerePill=false hides it again.
            if (LiveTune.searchHerePill) SearchHerePill(Modifier)
            BrowseVenuePill(Modifier) // "Browse JFK" while a place from an airport list is shown
        }
        // mapScaleBar — top centre, shown while zooming (MKScaleView in MapScaleChromeOverlay, topConstraint).
        MapScaleBar(
            Modifier
                .align(Alignment.TopCenter)
                .padding(top = statusBarTop + Verified.controlEdgeInset),
            onPhotos = mapMode == MapMode.Satellite,
        )
        // weatherBadge — small white rounded box top-left: condition icon + temperature, AQI + dot below.
        WeatherBadge(
            weather,
            Modifier
                .align(Alignment.TopStart)
                .padding(start = Verified.controlEdgeInset, top = statusBarTop + Verified.controlEdgeInset)
                .graphicsLayer { alpha = 1f - cardProgress(); clip = alpha < 1f },
        )

        // dirOverCard — iOS: Directions opened from a place card is a sheet stacked ABOVE the place card, whose top stays
        // visible behind it at every card height (sim 2026-12-05 anim_G_*_dir_small/medium/full/open). So while Directions
        // is open or animating and a place is selected, the home card (holding the place card) stays PLACED but takes no
        // touches (consumed in the Initial pass) and stays out of accessibility. No place selected -> old behaviour
        // (card unplaced). LiveTune.dirOverCard=false restores the old behaviour everywhere.
        val dirPeek = LiveTune.dirOverCard && !homeEnabled && PlaceSearch.selectedId != null
        // Only its top shows behind Directions: its lower edge goes up to that of the Directions sheet, or a strip of it sticks out below.
        val peekLift by animateFloatAsState(if (directionsOpen && dirPeek) 1f else 0f, tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing), label = "peekLift")
        Layout(
            modifier = Modifier.align(Alignment.BottomCenter)
                .then(if (homeEnabled) Modifier else Modifier.clearAndSetSemantics {})
                .then(if (dirPeek) Modifier.pointerInput(Unit) {
                    awaitPointerEventScope { while (true) awaitPointerEvent(PointerEventPass.Initial).changes.forEach { it.consume() } }
                } else Modifier),
            content = {
        HomeCardFrame(
            heightProvider = ::visibleHeight,
            progressProvider = ::cardProgress,
            risen = { cardState.progress(HomeCardDetent.Medium, HomeCardDetent.Large) },
            small = small,
            medium = medium,
            geometrySettled = {
                measuredHeaderHeightPx != null && !cardDragging && pendingClose == null && pendingSettleTarget == null &&
                    !cardState.isAnimationRunning && cardState.targetValue == cardState.settledValue &&
                    cardState.offset == cardState.anchors.positionOf(cardState.settledValue)
            },
            shot = shot,
            headerMeasured = measuredHeaderHeightPx != null,
            enabled = homeEnabled,
            query = query,
            searching = searching,
            onClose = { if (homeEnabled) collapse(HomeCardDetent.Medium) },   // X of the search: down to half, as on the iPhone (seen there 2026-12-28)
            bottomSafeOffset = bottomSafeOffset,
            onHeaderMeasured = { measuredHeaderHeightPx = it },
            onBodyScrolling = { bodyScrolling = it },
            // [C9b/B07] Direct drag, close wait and settle are distinct busy states; body scrolling is gated in HomeCard.
            pillReady = homeEnabled && !cardDragging && pendingClose == null && pendingSettleTarget == null && !cardState.isAnimationRunning &&
                cardState.targetValue == cardState.settledValue && cardState.settledValue != HomeCardDetent.Small,
            onQueryChange = {
                if (!homeEnabled) return@HomeCardFrame
                cancelPendingClose()
                // Editing the text after a search drops the old results/pins so suggestions show again.
                // Answers still on their way for the old text are dropped too; the suggestions stay up until the new ones are there.
                if (it != query) { if (PlaceSearch.results.isNotEmpty()) PlaceSearch.clear() else PlaceSearch.dropPending() }
                query = it
            },
            onSearchFocused = {
                if (!homeEnabled) return@HomeCardFrame
                cancelPendingClose()
                SuggestedPlacesStore.load() // no-op when already prefetched (PlacesRow); else start now, not after the sheet opens
                // also when already "searching" but the sheet was pushed down (user 2026-11-29: bar could not be reopened)
                if (!searching || cardState.targetValue != HomeCardDetent.Large) {
                    settle(HomeCardDetent.Large) {
                        searching = true
                        DiagLog.post("perf: search open accepted once")
                        dbgWindow?.let { FrameTrace.start(it, "search", 2500) }
                    }
                }
            },
            modifier = Modifier
                .then(if (homeEnabled) Modifier.nestedScroll(cardNestedScroll) else Modifier)
                .anchoredDraggable(
                    state = cardState,
                    enabled = homeEnabled,
                    interactionSource = cardInteractions,
                    orientation = Orientation.Vertical,
                    flingBehavior = cardFlingBehavior,
                ),
        )
            },
        ) { measurables, constraints ->
            val card = measurables.single().measure(constraints)
            layout(card.width, card.height) {
                if (homeEnabled || dirPeek) {
                    val under = (ChromeGlass.panelInset + bottomSafeOffset) * (1f - cardState.progress(HomeCardDetent.Medium, HomeCardDetent.Large)) -
                        (ExtrasProvisional.floatingInset + bottomSafeOffset) * (1f - cardProgress())
                    card.place(0, if (shot) -(under.coerceAtLeast(0.dp) * peekLift).roundToPx() else 0)
                }
            }
        }

        // directionsPanel — full presentation survives logical close until AnimatedVisibility disposes exit.
        // Purpose/Contract: retain rows without delaying request cancellation; reopened sessions win disposal.
        // Invocation: Close/Back below. Visual: unchanged slide, populated content. Verification: syntax only.
        val directionsPresentation = Directions.presentation()
        BackHandler(enabled = Directions.place != null) { Directions.close() }
        AnimatedVisibility(
            visibleState = directionsVisibility,
            modifier = Modifier.align(Alignment.BottomCenter).zIndex(2f),
            enter = slideInVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            exit = slideOutVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            label = "directions",
        ) {
            DisposableEffect(Unit) { onDispose { Directions.releaseClosedPresentation() } }
            directionsPresentation?.let { p -> DbgCompose("directions") {
                DirectionsPanel(
                    presentation = p,
                    interactive = directionsOpen,
                    modifier = Modifier.onGloballyPositioned {
                        directionsCoordinates[0] = it
                        if (directionsOpen && directionsVisibility.isIdle && directionsVisibility.currentState) onDirectionsBounds(it.boundsInWindow())
                    }.fillMaxWidth()
                        .padding(horizontal = ChromeGlass.panelInset)
                        .padding(bottom = ChromeGlass.panelInset + bottomSafeOffset)
                        .heightIn(max = maxHeight * 0.6f),
                ) }
            }
        }
        // addStopSheet — iOS "Add Stop" search sheet slides up over Directions like search (user 2026-12-01).
        AnimatedVisibility(
            visible = directionsOpen && Directions.addingStop,
            modifier = Modifier.align(Alignment.BottomCenter).zIndex(3f),
            enter = slideInVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            exit = slideOutVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            label = "addStop",
        ) {
            AddStopSheet(Modifier.fillMaxWidth().padding(horizontal = ChromeGlass.panelInset).padding(bottom = ChromeGlass.panelInset + bottomSafeOffset).height(maxHeight * 0.9f))
        }
        // lookAroundWindow — full-screen Look Around that grows out of the binoculars circle (LookAroundViewer.kt).
        Box(Modifier.fillMaxSize().zIndex(5f)) { LookAroundOverlay() }
        // placeCard — floating glass card, slides up from the bottom OVER the collapsed search bar; slides down on X.
        var lastPlace by remember { mutableStateOf<PlaceResult?>(null) }
        if (shownPlace != null) lastPlace = shownPlace
        val placeVisibility = remember { MutableTransitionState(false) }
        SideEffect { placeVisibility.targetState = shownPlace != null }
        AnimatedVisibility(
            visibleState = placeVisibility,
            modifier = Modifier.align(Alignment.BottomCenter),
            enter = slideInVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            exit = slideOutVertically(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)) { it },
            label = "placeCard",
        ) {
            lastPlace?.let { p -> DbgCompose("placeCard") {
                PlaceCard(
                    place = p,
                    onClose = { DiagLog.post("place close"); collapse() },
                    entryReady = homeEnabled && shownPlace != null && placeVisibility.isIdle && placeVisibility.currentState && placeVisibility.targetState,
                    // [C8a/B08] Total card budgets exclude the actual outer bottom insets once;
                    // PlaceCard subtracts its measured header and constrains the remaining body to zero or more.
                    mediumCardHeight = (medium.dp - ExtrasProvisional.floatingInset - bottomSafeOffset).coerceAtLeast(0.dp),
                    fullCardHeight = (large.dp - ExtrasProvisional.floatingInset - bottomSafeOffset).coerceAtLeast(0.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = ExtrasProvisional.floatingInset)
                        .padding(bottom = ExtrasProvisional.floatingInset + bottomSafeOffset)
                        .onSizeChanged { placeCardPx = it.height },
                ) }
            }
        }

        // airportCategorySheet — "<Category> at JFK" list (AirportCategorySheet.kt), drawn here above the place card in the same
        // window so map taps outside it reach the map (it used to be a full-screen Dialog that swallowed the first tap).
        AirportSheetHost.request?.let { (d, c) -> androidx.compose.runtime.key(d, c.label) { AirportCategorySheet(d, c) { AirportSheetHost.request = null } } }

        AnimatedVisibility(
            visible = modePickerOpen,
            modifier = Modifier.fillMaxSize(),
            enter = fadeIn(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)),
            exit = fadeOut(tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing)),
            label = "mapModesOverlay",
        ) {
            Box(Modifier.fillMaxSize()) {
                Box(
                    Modifier
                        .fillMaxSize()
                        .pointerInput(Unit) { detectTapGestures { modePickerOpen = false } },
                )
                // mapModesPanel — floating glass panel inset from both sides and the bottom (not edge to edge).
                MapModesPanel(
                    selected = mapMode,
                    // Picking a mode keeps the panel open (recording: the blue ring moves, the panel stays).
                    onSelect = { DiagLog.post("map mode -> ${it.name}"); onMapModeSelected(it) },
                    traffic = trafficOn, onTraffic = { DiagLog.post("traffic -> $it"); onTrafficChange(it) },
                    labels = labelsOn, onLabels = { DiagLog.post("labels -> $it"); onLabelsChange(it) },
                    onClose = { modePickerOpen = false; DiagLog.post("map modes close") },
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .padding(horizontal = ChromeGlass.panelInset)
                        .padding(bottom = ChromeGlass.panelInset + bottomSafeOffset)
                        .animateEnterExit(
                            enter = slideInVertically(
                                animationSpec = tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing),
                                initialOffsetY = { it },
                            ),
                            exit = slideOutVertically(
                                animationSpec = tween(Provisional.detentAnimMs, easing = FastOutSlowInEasing),
                                targetOffsetY = { it },
                            ),
                        ),
                )
            }
        }
    }
}

/** floatingControlsStack — two 48-pt white circles stacked bottom-right above the card: map mode, then user location.
 * Contract: enabled is shared by both layouts and disables both leaf actions when the owner is hidden.
 * Invocation: MainScreen visibility threshold. Verification: source wiring only; runtime focus/touch pending. */
@Composable
private fun FloatingControls(
    mapMode: MapMode,
    locationState: LocationState,
    onMapModeTap: () -> Unit,
    onLocationTap: () -> Unit,
    modifier: Modifier,
    enabled: Boolean = true,
) {
    if (DevFlags.screenshotLayout) {
        // floatingControlsPill — screenshot layout: ONE tall white capsule, map mode on top, location below,
        // thin divider between (recording). Geometry not REA-traced.
        Column(
            modifier.glass(RoundedCornerShape(Decided.controlButton / 2)), // liquid-glass look (IosChrome)
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            ControlButton(mapMode.icon, Verified.controlTint, onMapModeTap, "Map modes: ${mapMode.title}", Color.Transparent, enabled)
            Box(Modifier.width(ExtrasProvisional.pillDividerWidth).height(0.5.dp).background(ExtrasProvisional.dividerColor))
            ControlButton(locationState.icon, Verified.userLocationTint, onLocationTap, "Center on your location", Color.Transparent, enabled)
        }
        return
    }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(MapsUiSpacing.discreetListRowSpacingPoints.dp)) {
        ControlButton(mapMode.icon, Verified.controlTint, onMapModeTap, "Map modes: ${mapMode.title}", enabled = enabled)
        ControlButton(locationState.icon, Verified.userLocationTint, onLocationTap, "Center on your location", enabled = enabled)
    }
}

/** Purpose: name map-mode/location actions for accessibility in both existing control layouts.
 * Invocation: FloatingControls. Contract: one labelled parent button owns the action; crossfading images remain
 * decorative, so outgoing icons do not create duplicate announcements. Callback and dimensions are unchanged.
 * The owning group's enabled flag disables input when fully hidden, including keyboard activation.
 * Visual: original circular icon or capsule cell and 220 ms crossfade retained.
 * Verification: source/caller review; Android compilation and TalkBack/keyboard acceptance pending. */
@Composable
private fun ControlButton(icon: Int, tint: Color, onClick: () -> Unit, label: String, background: Color = Provisional.controlColor, enabled: Boolean = true) {
    Box(
        Modifier.size(Decided.controlButton).clip(CircleShape).background(background)
            .semantics { contentDescription = label }.clickable(enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        // Icon swaps (map mode, location state) crossfade instead of jumping (user 2026-11-30 "animate the icons").
        Crossfade(targetState = icon, animationSpec = tween(220), label = "controlIcon") { i ->
            Image(
                painterResource(i), contentDescription = null,
                modifier = Modifier.height(Verified.controlSymbolPoint),
                colorFilter = ColorFilter.tint(tint),
            )
        }
    }
}

/**
 * Purpose: isolate real per-frame sheet sizing/shape reads from MainScreen and its unrelated content.
 * Invocation: MainScreen passes live height/progress providers and unchanged data/action callbacks.
 * Contract: the shell reads moving geometry in layout/draw and passes its actual constraints to the body.
 * Native measurement follows every available-size change; targetValue never substitutes a detent-sized body.
 * The shell consumes its actual bottom spacing before keyboard padding; input stays on the moving shell.
 * Visual: same capsule-to-full-sheet shape, inset, grabber clearance, fill and safe-area interpolation.
 * Verification: exact formula/caller review and syntax checks; frame-time and rendered equivalence pending.
 */
@Composable
private fun HomeCardFrame(
    heightProvider: () -> Float,
    progressProvider: () -> Float,
    risen: () -> Float,
    small: Float,
    medium: Float,
    geometrySettled: () -> Boolean,
    shot: Boolean,
    headerMeasured: Boolean,
    enabled: Boolean,
    query: String,
    searching: Boolean,
    onClose: () -> Unit,
    bottomSafeOffset: Dp,
    onHeaderMeasured: (Int) -> Unit,
    onBodyScrolling: (Boolean) -> Unit,
    pillReady: Boolean,
    onQueryChange: (String) -> Unit,
    onSearchFocused: () -> Unit,
    modifier: Modifier,
) {
    // Codex lag review 2026-12-05 item 2: the moving height/progress are read ONLY in layout/layer/draw lambdas
    // (liveFrame / liveCardSurface / liveBottomPad / liveHeight), so dragging the card no longer recomposes it.
    // Same formulas as before; showContent flips only when the height crosses the small detent (derivedStateOf).
    val toMedium = { if (medium > small) ((heightProvider() - small) / (medium - small)).coerceIn(0f, 1f) else 1f }
    val topCorner = { if (shot) lerp((small / 2f).dp, Decided.cardCorner, toMedium()) else Decided.cardCorner }
    // homeCardRoundBottom (user 2026-12-05 + iOS sim screens 02_main / 13_place_ggbridge_expanded): iOS rounds the bottom
    // corners at every height, same as the top. Equal corners = a simple round rect -> Android's fast clip + shadow path
    // at every drag position (the old shrinking bottom radius used a path outline between detents). false = old look.
    val bottomCorner = { if (LiveTune.homeCardRoundBottom) topCorner() else if (shot) topCorner() * (1f - progressProvider()) else 0.dp }
    val floatInset = { if (shot) ExtrasProvisional.floatingInset * (1f - progressProvider()) else 0.dp }
    val navLift = { if (shot) bottomSafeOffset * (1f - progressProvider()) else 0.dp }
    val aboveSmall by remember(heightProvider, small) { androidx.compose.runtime.derivedStateOf { heightProvider() > small } }
    // Purpose/Invocation: startup measures the real search/place header before activating any lazy body.
    // Contract: header is always composed; retained bodies survive later Small transitions. No guessed header height.
    // Visual: unchanged measured capsule and subsequent expansion. Verification: PSI/source, startup timing pending.
    LaunchedEffect(headerMeasured) { DiagLog.post("perf: body startup headerMeasured=$headerMeasured") }
    HomeCard(
        enabled = enabled, query = query, searching = searching, onClose = onClose,
        topCorner = topCorner, bottomCorner = bottomCorner,
        glassFill = if (shot) ({ ChromeGlass.fill + (1f - ChromeGlass.fill) * progressProvider() }) else null,
        bottomSafeOffset = { if (shot) bottomSafeOffset * progressProvider() else bottomSafeOffset },
        onHeaderMeasured = onHeaderMeasured, onBodyScrolling = onBodyScrolling, pillReady = pillReady,
        headroom = { if (shot) (LiveTune.cardHeadroomDp * toMedium()).dp else 0.dp },
        geometrySettled = geometrySettled,
        expansion = progressProvider, risen = risen,
        showContent = headerMeasured && aboveSmall,
        onQueryChange = onQueryChange, onSearchFocused = onSearchFocused,
        modifier = Modifier.fillMaxWidth()
            .padding(horizontal = Provisional.cardSideInset)
            .liveFrame(floatInset, navLift, heightProvider)
            .then(modifier),
    )
}

/**
 * Purpose: homeCard keeps its measured search/profile header while its body changes visibility.
 * Invocation: HomeCardFrame supplies the card height, bottom safe offset and small-layout visibility.
 * Contract: report only the header's pixel height, excluding the safe offset; the parent adds that
 * offset once. The shell consumes its actual outer and inner bottom padding before imePadding,
 * avoiding double counting while the keyboard is open. The body follows the remaining parent constraints;
 * preserve composed body/scroll state while hidden, without changing text scale or settled styling.
 * MainScreen retains this composition but unplaces it while Directions occludes it; enabled=false
 * disables its search text/gesture entry, with parent-owned drag, nested-scroll and semantics gating.
 * Visual: white bottom card with existing top corners; search stays above the navigation area when
 * collapsed, with Places/Recents/Guides below it when expanded.
 * Verification: source/syntax checks only; app compilation and rendered layout remain unverified.
 */
@Composable
private fun HomeCard(
    enabled: Boolean,
    query: String,
    searching: Boolean,
    onClose: () -> Unit,
    topCorner: () -> Dp,
    bottomCorner: () -> Dp,
    glassFill: (() -> Float)?, // null = opaque REA card; else glass body alpha (read in draw)
    bottomSafeOffset: () -> Dp,
    onHeaderMeasured: (Int) -> Unit,
    onBodyScrolling: (Boolean) -> Unit,
    headroom: () -> Dp,
    geometrySettled: () -> Boolean,
    expansion: () -> Float = { 0f },
    risen: () -> Float = { 0f }, // 0 up to half open, 1 = pulled all the way up (expansion already counts from the search bar)
    pillReady: Boolean,
    showContent: Boolean,
    onQueryChange: (String) -> Unit,
    onSearchFocused: () -> Unit,
    modifier: Modifier,
) {
    val selectedPlace = if (DevFlags.placeInSheet) PlaceSearch.selectedPlace else null
    val bodyStates = rememberSaveableStateHolder()
    // Purpose: retain the exact place header/list owner through Close/Back instead of rebuilding an overlay.
    // Invocation: logical selection clears; destination is composed underneath the existing keyed presentation.
    // Contract: one retained place, same lazy state/Haze owner; the keyed effect cancels on reselection.
    // Only successful completion may release it; cancellation never disposes a newer selection.
    // Visual: original placeSwapIn/Out tween, fill and normal-size content. Verification: PSI/source only.
    val slideOn = LiveTune.placeSwapFade
    var retainedPlace by remember { mutableStateOf(selectedPlace) }
    var previousSelection by remember { mutableStateOf<String?>(null) }
    val presentY = remember { androidx.compose.animation.core.Animatable(if (selectedPlace != null && slideOn) 1f else 0f) }
    val leaveY = remember { androidx.compose.animation.core.Animatable(0f) }
    val currentSelection = androidx.compose.runtime.rememberUpdatedState(selectedPlace)
    SideEffect { if (selectedPlace != null) retainedPlace = selectedPlace }
    LaunchedEffect(selectedPlace?.id, slideOn) {
        val wasSelected = previousSelection != null
        previousSelection = selectedPlace?.id
        if (selectedPlace != null) {
            leaveY.snapTo(0f)
            if (slideOn && !wasSelected) {
                presentY.snapTo(1f)
                DiagLog.post("perf: place retained present ${selectedPlace.id}")
                presentY.animateTo(0f, tween(LiveTune.placeSwapInMs, easing = FastOutSlowInEasing))
            } else presentY.snapTo(0f)
        } else if (retainedPlace != null) {
            presentY.snapTo(0f); leaveY.snapTo(0f)
            DiagLog.post("perf: place retained exit ${retainedPlace?.id}")
            if (slideOn) leaveY.animateTo(1f, tween(LiveTune.placeSwapOutMs, easing = FastOutSlowInEasing))
            ensureActive()
            if (currentSelection.value == null) {
                retainedPlace = null
                DiagLog.post("perf: place retained exit complete")
            }
        }
    }
    val presentations = if (selectedPlace != null) listOf(selectedPlace)
        else if (slideOn && retainedPlace != null) listOf(null, retainedPlace) else listOf(null)
    // Purpose/Invocation: one shell clips and shadows both retained place and restored destination.
    // Contract: only this owner draws halo/elevation; outgoing content keeps its original fill/alpha.
    // Visual: same moving rounded card and outside glow. Verification: PSI/source; pixel comparison pending.
    LaunchedEffect(Unit) { DiagLog.post("perf: card shared shell active") }
    // hidden (not removed) while an airport category sheet covers it, like iOS (AirportCategoryReturn.sheetOpen)
    // placeCardGlass: the map blurred behind the place card (owner 2026-12-31), 1 = fully. It comes and goes with the place's own fade, and gives way
    // to the solid card as that is pulled up; the search page stays as it was. While it shows, the card has ONE thin layer of colour (placeFill).
    val placeHere = { if (selectedPlace != null) 1f - presentY.value else if (retainedPlace != null) 1f - leaveY.value else 0f }
    val glassed = glassFill != null && LiveTune.placeGlass
    val placeGlass = { if (!glassed || AirportCategoryReturn.sheetOpen) 0f else (placeHere() * (1f - risen())).coerceIn(0f, 1f) }
    val placeFill = { val solid = glassFill?.invoke()?.coerceIn(0f, 1f) ?: 1f; if (glassed) solid + (LiveTune.placeGlassFill - solid) * placeGlass() else solid }
    val shellFill: (() -> Float)? = if (glassFill == null) null else ({ glassFill() * (1f - placeGlass()) })
    if (glassed && (selectedPlace != null || retainedPlace != null)) com.iosmaps.core.nav.MapGlassFollows()
    Box(modifier.graphicsLayer { alpha = if (AirportCategoryReturn.sheetOpen) 0f else 1f }.mapGlass(topCorner, placeGlass).liveCardSurface(topCorner, bottomCorner, shellFill, geometrySettled, placeGlass)) {
    presentations.forEach { place ->
    androidx.compose.runtime.key(place?.id ?: "browse") {
    val outgoing = place != null && selectedPlace == null
    val interactive = enabled && !outgoing
    val contentAlpha = {
        if (place != null && !outgoing) {
            if (slideOn && previousSelection == null) 0f else 1f - presentY.value
        } else 1f
    }
    val hazeState = rememberHeaderBlurSources()
    var headerBoxPx by remember { mutableStateOf(0) }
    var headerRootTop by remember { mutableStateOf(0f) }
    // photos under the pinned header -> white title (iOS sim T5). Flips rarely: derivedStateOf keeps recomposition to the flip.
    val overPhotos by remember { androidx.compose.runtime.derivedStateOf {
        val t = PlacePhotoBand.top; val b = PlacePhotoBand.bottom; val hb = headerRootTop + headerBoxPx
        LiveTune.placeHeaderLightOverPhotos && t >= 0f && t < hb && b > headerRootTop + headerBoxPx * 0.5f
    } }
    val blurHeader = place != null && LiveTune.placeBlurHeader
    // place large title (PlaceLargeTitle): the pinned header title fades out as the card opens fully, unless the big title
    // has scrolled under the header. List state is read in the draw lambda only.
    var placeListRef by remember { mutableStateOf<androidx.compose.foundation.lazy.LazyListState?>(null) }
    // Flips once per scroll-under, so derivedStateOf keeps recomposition to the flip (white title only over photos once scrolled).
    val listScrolled by remember { androidx.compose.runtime.derivedStateOf {
        placeListRef?.let { it.firstVisibleItemIndex > 0 || it.firstVisibleItemScrollOffset > 0 } ?: false
    } }
    val headerTitleAlpha = {
        val l = placeListRef
        if (!LiveTune.placeLargeTitle || (l != null && (l.firstVisibleItemIndex > 0 || l.firstVisibleItemScrollOffset > 0))) 1f
        else 1f - expansion().coerceIn(0f, 1f)
    }
    val bodyKey = when {
        place != null -> "place:${place.id}"
        query.isNotBlank() -> "results"
        (searching || SearchCloseHold.active) && DevFlags.screenshotLayout -> "suggestions"
        else -> "home"
    }
    Column(
        Modifier.fillMaxSize()
            .graphicsLayer { alpha = if (outgoing) 1f - leaveY.value else 1f }
            .then(if (interactive) Modifier else Modifier.clearAndSetSemantics {}
                .focusProperties { canFocus = false }.pointerInput(Unit) {
                    awaitPointerEventScope { while (true) awaitPointerEvent(PointerEventPass.Initial).changes.forEach { it.consume() } }
                })
            .drawBehind {
                // A place has the iPhone card's light grey under its white tiles; the search page keeps the plain sheet.
                if (place != null) drawRect(sheetPanel.copy(alpha = placeFill()))
                else if (outgoing) drawRect(if (glassFill != null) MapsAppearance.panel.copy(alpha = glassFill()) else Provisional.cardColor)
            }
            .liveBottomPad(if (place != null) NoBottomPad else bottomSafeOffset), // the place body runs to the screen edge, its pill is lifted below
    ) {
        // Purpose/Invocation: both card modes share PlaceHeaderBackdrop below their existing sharp controls.
        // Contract: matchParentSize children never enlarge headerBoxPx/onHeaderMeasured or the list's top padding.
        // Only the effect's inner bounds grow; the card shell still clips its corners. No effect input/semantics.
        // Visual: list -> extended frost -> core-only solid rest cover -> title/share/close/grabber.
        // Verification: source/PSI and unchanged foreground/list geometry; device scroll/tap acceptance pending.
        // Header touch area: keep the underlapping lazy body out of this gesture's hit chain.
        // Observe without consuming: the existing shell anchoredDraggable owns drag/slop/fling,
        // while child Share/Close/search controls retain taps. No body-scroll-position gate.
        // Only the interactive presentation participates; lifecycle follows pointerInput disposal.
        // Verification: Compose hit-test contract and syntax; device drag/tap acceptance pending.
        Box(Modifier.zIndex(1f).onSizeChanged { headerBoxPx = it.height }.onGloballyPositioned { headerRootTop = it.positionInRoot().y }
            .then(if (interactive) Modifier.pointerInput(Unit) {
                awaitPointerEventScope { while (true) awaitPointerEvent() }
            } else Modifier)) {
            PlaceHeaderBackdrop(blurHeader, hazeState, { headerBoxPx }, { placeListRef }, placeGlass)
            // headroom sits OUTSIDE the measured header, so the small detent (= header height) stays the thin bar.
            Column {
                Spacer(Modifier.liveHeight(headroom))
                Box(Modifier.onSizeChanged {
                    if (!outgoing) onHeaderMeasured(it.height)
                }.graphicsLayer { alpha = contentAlpha() }) {
                    // X stays while there is text/results, so a picked result can be cleared after the keyboard closes.
                    // X on the place closes the whole search (user 2026-12-05 "it should close after X on place"; was: back to results).
                    if (place != null) PlaceHeader(place, onClose = {
                        // X goes back to where the place came from (user 2026-12-05): a search's results list, or home when the
                        // place was opened directly (map POI, Places tile, favourite star). LiveTune.placeXBack=false = always close.
                        if (interactive) {
                            if (AirportCategoryReturn.tryReturn(place.id)) Unit // opened from an airport list -> back to that list
                            else if (LiveTune.placeXBack && !PlaceSearch.openedDirect) { DiagLog.post("place X -> back to results"); PlaceSearch.deselect(); PlaceSearch.onBackToResults() }
                            else { DiagLog.post("place X -> close search"); onClose() }
                        }
                    // Retained but unplaced photos keep their last coordinates; they must not whiten the collapsed title.
                    }, titleAlpha = headerTitleAlpha, light = blurHeader && showContent && overPhotos && listScrolled) // share · name/category · X
                    else SearchHeader(query, searching || query.isNotEmpty(), onQueryChange, onSearchFocused, onClose, interactive)
                }
            }
            SheetGrabber(Modifier.align(Alignment.TopCenter)) // grab line on the top edge; gains clearance as headroom grows (HomeExtras)
        }
        // HomeListRootController section order: FeatureDiscovery, Suggestions, Favorites(Places), Recents,
        // Collections(Your Guides), CuratedCollections, Footer. FeatureDiscovery/Suggestions/CuratedCollections
        // need data or flags and are not shown on a fresh install here; Footer content is unresolved.
        // Purpose: keep independent body scroll positions without replacing the search/header owner.
        // Invocation: body kind/place changes. Contract: native SaveableStateHolder restores by stable
        // string key; the body remains composed but unplaced at Small after its first real expansion.
        // Visual: returning to a body restores its scroll; pill still waits for that body's drag/fling.
        // Verification: API/source/syntax only; real switches/recreation and both card modes pending.
        bodyStates.SaveableStateProvider(bodyKey) {
        val placeListState = androidx.compose.foundation.lazy.rememberLazyListState() // in-sheet place body (lazy, Codex item 1)
        val history = rememberRecentHistoryActions {
            if (!((searching || SearchCloseHold.active) && DevFlags.screenshotLayout)) onSearchFocused()
            onQueryChange(it); PlaceSearch.search(it)
        }
        LaunchedEffect(placeListState, interactive) {
            if (interactive) snapshotFlow { placeListState.isScrollInProgress }.collect(onBodyScrolling)
        }
        DisposableEffect(interactive) { onDispose { if (interactive) onBodyScrolling(false) } }
        val actionsReady = interactive && pillReady && !placeListState.isScrollInProgress
        var bodyActivated by remember { mutableStateOf(false) }
        SideEffect { if (showContent) bodyActivated = true }
        LaunchedEffect(showContent, bodyActivated) {
            if (!showContent && bodyActivated) DiagLog.post("perf: body retained at Small $bodyKey")
        }
        if (showContent || bodyActivated) {
            Box(Modifier.fillMaxWidth().weight(1f)
                .then(if (showContent) Modifier else Modifier.clearAndSetSemantics {}.focusProperties { canFocus = false })
                .retainedBody(showContent)
                .imePadding().graphicsLayer { alpha = contentAlpha() }) { // native bounds include real IME changes
            if (place != null) {
                val user = PlaceSearch.userProvider()
                SideEffect { placeListRef = placeListState }
                val headerDp = with(androidx.compose.ui.platform.LocalDensity.current) { headerBoxPx.toDp() }
                androidx.compose.foundation.lazy.LazyColumn(state = placeListState,
                    contentPadding = PaddingValues(top = if (blurHeader) headerDp else 0.dp),
                    modifier = Modifier.layout { m, c ->
                        val e = if (blurHeader) headerDp.roundToPx() else 0
                        val p = m.measure(c.copy(minHeight = c.minHeight + e, maxHeight = if (c.hasBoundedHeight) c.maxHeight + e else c.maxHeight))
                        layout(p.width, (p.height - e).coerceAtLeast(0)) { p.placeRelative(0, -e) }
                    }.then(if (blurHeader) Modifier.headerBlurSource(hazeState) else Modifier)) {
                    if (LiveTune.placeLargeTitle) item(key = "largeTitle") { PlaceLargeTitle(place, expansion) }
                    placeBodyItems(place, user)
                } // actions, Hours/rating/Distance, photos, iOS sections (IosChrome)
            } else if (query.isNotBlank()) {
                DbgCompose("searchResults") { SearchResultsList(placeListState) } // bounded viewport, never nested in verticalScroll
            } else Crossfade( // searchContentFade — Places page <-> suggestions page crossfade (user 2026-12-06: "no fade between work/home and suggestions")
                targetState = (searching || SearchCloseHold.active) && DevFlags.screenshotLayout,
                animationSpec = tween(LiveTune.searchContentFadeMs, easing = FastOutSlowInEasing), label = "searchContent",
            ) { suggest ->
                // The page being shown owns placeListState; the page fading out gets its own state so one state never drives two lists.
                val fadingState = androidx.compose.foundation.lazy.rememberLazyListState()
                val shown = suggest == ((searching || SearchCloseHold.active) && DevFlags.screenshotLayout)
                androidx.compose.foundation.lazy.LazyColumn(state = if (shown) placeListState else fadingState) {
                if (suggest) {
                    SearchSuggestions(onPick = { onQueryChange(it); PlaceSearch.search(it) }, history = history)
                } else {
                    // Places card removed (user 2026-11-29: does not want it; iOS recording shows none).
                    if (LiveTune.iosRestingSheet) {
                        // iOS resting sheet (sim 02_main, user 2026-12-05): "Places ›" round tiles (Home/Work/favourites/Add),
                        // then Your Guides. Recents + Find Nearby appear only after tapping the field (suggestions branch above).
                        item(key = "places") { PlacesRow(onSearchFocused) { SectionTitle("Places ›", first = true) } }
                    } else {
                        item(key = "favourites") { FavouritesSection() }
                        RecentsSection(history)
                    }
                    item(key = "guidesTitle") { SectionTitle(Verified.guidesTitle, first = false) }
                    item(key = "guides") { CollectionsList() }
                    if (LiveTune.iosRestingSheet && LiveTune.restingFooter) item(key = "restingFooter") { RestingFooter() } // Share My Location + Terms (sim 2026-12-05)
                }
            }
            }
            // placeActionPill — floating "+ ☆ …" glass capsule at the bottom of the in-sheet place card.
            // placeActionPill fades in AFTER the sheet finishes expanding (user 2026-11-30), fades out when it moves again.
            androidx.compose.animation.AnimatedVisibility( // FQ: inside Column the ColumnScope overload would win
                visible = place != null && interactive && pillReady, // stays while the body scrolls (user 2026-12-05 "I don't want it to hide while scroll"); hides only while the sheet moves
                modifier = Modifier.align(Alignment.BottomCenter).offset { IntOffset(0, -bottomSafeOffset().roundToPx()) }.padding(bottom = 12.dp),
                enter = fadeIn(tween(Provisional.detentAnimMs / 2)),
                exit = fadeOut(tween(Provisional.detentAnimMs / 4)),
                label = "placeActionPill",
            ) { PlaceActionPill(Modifier, place = place, enabled = actionsReady) }
            }
        }
        }
    }
    }
    }
    }
}

/**
 * Purpose/Visual: H02–H05 search field with magnifier, Apple Maps placeholder and 44-point profile.
 * Invocation: HomeCard's fixed header; profile tap opens the Night/Day/Auto appearance menu.
 * Contract: editable text and placeholder use MapsTypography's original font with existing sizes
 * and colors; the profile image and search icon retain their original asset bindings.
 * Avatar/X alone crossfade over 200 ms; only the current enabled accessory owns touch/semantics.
 * Profile long press retains the developer layout toggle; its menu dismisses when search/ownership changes.
 * Verification: original font glyph masks and source syntax checked; Android/IME appearance open.
 */
@OptIn(androidx.compose.foundation.ExperimentalFoundationApi::class)
@Composable
private fun SearchHeader(query: String, searching: Boolean, onQueryChange: (String) -> Unit, onSearchFocused: () -> Unit, onClose: () -> Unit, enabled: Boolean) {
    // Contract: enabled follows the home-card input owner; disabled text cannot focus/edit/submit,
    // and rekeying the tap handler cancels an in-flight field gesture. Appearance stays unchanged.
    val context = LocalContext.current
    val focusManager = LocalFocusManager.current
    var appearanceMenu by remember { mutableStateOf(false) }
    val fieldFocus = remember { androidx.compose.ui.focus.FocusRequester() }
    val keyboard = androidx.compose.ui.platform.LocalSoftwareKeyboardController.current
    // Purpose/Invocation: Home/Work/Add start a fresh focused search, including when the field already owns focus.
    // Contract: consume once only when enabled; query edits preserve HomeWorkPlaces.assigning. No request is replayed
    // when the header re-enters composition after opening a place card. Visual: existing field, cursor and IME.
    // Verification: source/parser checks; real keyboard/focus acceptance awaits an authorized build.
    LaunchedEffect(SearchFocusRequest.tick, enabled) {
        if (SearchFocusRequest.tick > 0 && enabled) {
            SearchFocusRequest.tick = 0
            onQueryChange("")
            DiagLog.post("search focus requested")
            runCatching { fieldFocus.requestFocus(); keyboard?.show() }
                .onFailure { DiagLog.post("places search focus failed: ${it.javaClass.simpleName}") }
        }
    }
    LaunchedEffect(enabled, searching) { if (!enabled || searching) appearanceMenu = false }
    if (appearanceMenu && enabled && !searching) ProfileSheet { appearanceMenu = false } // iOS profile sheet (ProfileSheet.kt, 2026-12-05)
    Row(
        Modifier
            .fillMaxWidth()
            .then(if (DevFlags.screenshotLayout) Modifier.padding(start = 6.dp, end = 6.dp, top = 5.dp, bottom = 5.dp) // bar: thin (36 field + 5+5 = 46 dp, user 2026-11-29 "thin enough"); grabber overlays the top edge, adds no height
                  else Modifier.padding(horizontal = MapsUiSpacing.cardHeaderHorizontalControlPaddingPoints.dp)
                      .padding(top = MapsUiSpacing.cardHeaderTopPaddingPoints.dp, bottom = Verified.headerVerticalInset)),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Row(
            Modifier
                .weight(1f)
                .height(if (DevFlags.screenshotLayout) 36.dp else Provisional.searchFieldHeight)
                .clip(if (DevFlags.screenshotLayout) CircleShape else RoundedCornerShape(Verified.searchFieldCorner)) // capsule field (recording)
                .background(Provisional.searchFieldColor)
                .padding(horizontal = if (DevFlags.screenshotLayout) 12.dp else 8.dp)
                // tap (not drag) on the field → onSearchFocused even when focus never left it
                .pointerInput(enabled) {
                    if (enabled) awaitEachGesture {
                        val down = awaitFirstDown(pass = PointerEventPass.Initial)
                        val up = waitForUpOrCancellation(pass = PointerEventPass.Initial)
                        if (up != null && (up.position - down.position).getDistance() < viewConfiguration.touchSlop) onSearchFocused()
                    }
                },
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Image(
                painterResource(R.drawable.sf_magnifyingglass), contentDescription = null,
                modifier = Modifier.height(Provisional.magnifier),
                colorFilter = ColorFilter.tint(Verified.placeholderColor),
            )
            Spacer(Modifier.width(6.dp))
            BasicTextField(
                value = query,
                enabled = enabled,
                onValueChange = onQueryChange,
                singleLine = true,
                textStyle = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = Provisional.placeholderSize),
                modifier = Modifier.weight(1f).focusRequester(fieldFocus).onFocusChanged { if (it.isFocused) onSearchFocused() },
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = {
                    if (enabled) {
                        DiagLog.post("search submit"); RecentSearches.add(context, query); PlaceSearch.search(query); focusManager.clearFocus()
                    }
                }),
                decorationBox = { inner ->
                    Box(contentAlignment = Alignment.CenterStart) {
                        if (query.isEmpty()) {
                            BasicText(
                                if (OfflineMaps.usingOffline) "Search Offline Maps" else Verified.placeholder,
                                style = TextStyle(fontFamily = MapsTypography.family, color = Verified.placeholderColor, fontSize = Provisional.placeholderSize),
                            )
                        }
                        inner()
                    }
                },
            )
            Spacer(Modifier.width(6.dp))
            // searchFieldClear — small grey filled circle with a white x inside the field, shown while there is text.
            // iOS (REA Maps 24B156 SearchViewController textFieldShouldClear: 0x1005731dc): clears the query, autocomplete
            // and results/pins, then searchBarBecomeFirstResponder -> keyboard stays up. Mic kept (iOS mic-vs-clear swap unverified).
            if (query.isNotEmpty()) {
                Box(
                    Modifier.size(18.dp).clip(CircleShape).background(Verified.placeholderColor)
                        .semantics { contentDescription = "Clear text" }
                        .clickable(enabled = enabled, role = Role.Button) {
                            DiagLog.post("search field clear (x)")
                            PlaceSearch.clear(); onQueryChange("")
                            runCatching { fieldFocus.requestFocus() }; onSearchFocused()
                        },
                    contentAlignment = Alignment.Center,
                ) { Image(painterResource(R.drawable.sf_xmark), contentDescription = null, modifier = Modifier.height(7.dp), colorFilter = ColorFilter.tint(Color.White)) }
                Spacer(Modifier.width(6.dp))
            }
            SearchMicButton(onText = onQueryChange) // searchFieldMic — grey microphone at the field's right end (HomeExtras)
        }
        Spacer(Modifier.width(Provisional.profileGap))
        // searchAccessoryFade — existing avatar and X share the right-hand slot; no body is duplicated.
        Crossfade(targetState = searching, animationSpec = tween(200, easing = FastOutSlowInEasing), label = "searchAccessory") { showClose ->
        val active = enabled && showClose == searching
        Box(Modifier.then(if (active) Modifier else Modifier.clearAndSetSemantics {})) {
        if (showClose) SearchCloseButton(onClose, enabled = active) else Box(
            // avatarCircle — 40 circle at the bar's right end in the screenshot layout (44 REA button otherwise)
            Modifier.size(if (DevFlags.screenshotLayout) 36.dp else Verified.profileButton).clip(CircleShape)
                // Developer toggle: long-press the profile button to switch REA <-> screenshot layout.
                .semantics { contentDescription = "Appearance: ${MapsAppearance.mode.label}" }
                .combinedClickable(enabled = active, role = Role.Button,
                    onLongClick = { DevFlags.toggle(context) }, onClick = { appearanceMenu = true })
                .padding(Verified.profileContentInset),
            contentAlignment = Alignment.Center,
        ) {
            Image(
                painterResource(R.drawable.sf_person_crop_circle), contentDescription = null,
                modifier = Modifier.size(if (DevFlags.screenshotLayout) 30.dp else Verified.profileSymbol),
                colorFilter = ColorFilter.tint(Verified.systemGray),
            )
        }
        }
        }
    }
}

/**
 * Purpose/Visual: section heading in the original font's semibold variation at the existing15sp.
 * Invocation: Places, Recents and Your Guides; first/later spacing stays1/26 with bottom10 points.
 * Contract: presentation-only heading; MapsTypography selects the bundled family without changing
 * the source-derived margins or text. Verification: source/font checks only, no rendered comparison.
 */
@Composable
private fun SectionTitle(text: String, first: Boolean) {
    val textInset = (MapsUiSpacing.contentHorizontalPaddingPoints + MapsUiSpacing.sectionHeaderHorizontalPaddingPoints).dp
    BasicText(
        text,
        modifier = Modifier.padding(
            start = textInset,
            top = if (first) Verified.sectionFirstTopMargin else Verified.sectionLaterTopMargin,
            bottom = Verified.sectionBottomMargin,
        ),
        style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = Verified.sectionTitleSize, fontWeight = FontWeight.SemiBold),
    )
}

/**
 * Purpose: H06 Places heading and H07/H08 row, including its always-present Add item.
 * Invocation: HomeCard's existing body; no Add action or data feature is attached.
 * Contract: reuse the original CoreGlyphs plus rendition (identifier1829, weight4, dimension2=1,
 * scale3; original-coreglyphs/previews/91681-plus.png), copied unchanged as sf_plus.png.
 * This prototype glyph binding is not proof of GEO addPinnedStyleAttributes' final rendering.
 * Visual: the existing circular Add tile now contains a centered blue plus above its Add label;
 * column geometry, material and symbol size retain their explicitly provisional values.
 * Verification: resource byte identity and source syntax checks; rendered fidelity remains open.
 */
@Composable
private fun PlacesSection() {
    SectionTitle(Verified.placesTitle, first = true)
    BoxWithConstraints(
        Modifier
            .fillMaxWidth()
            .padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)
            .animateContentSize(tween(SwiftUiDefaultMotion.durationMs, easing = SwiftUiDefaultMotion.easing)),
    ) {
        val columns = Verified.pinnedColumnsBySize[Decided.pinnedColumnIndex]
        val tile = (maxWidth - Provisional.pinnedGap * (columns - 1)) / columns
        Column(Modifier.width(tile), horizontalAlignment = Alignment.CenterHorizontally) {
            Box(
                Modifier.size(tile).clip(CircleShape).background(Provisional.addTileColor),
                contentAlignment = Alignment.Center,
            ) {
                Image(
                    painterResource(R.drawable.sf_plus), contentDescription = null,
                    modifier = Modifier.size(Provisional.addSymbolSize),
                    colorFilter = ColorFilter.tint(Verified.userLocationTint),
                )
            }
            Spacer(Modifier.height(4.dp))
            BasicText(Verified.addTitle, style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = Provisional.addTitleSize))
        }
    }
}

/**
 * Purpose/Visual: H09 Recents heading and Nothing Here Yet empty state in the recovered font.
 * Invocation: HomeCard body. Contract: keep existing strings, sizes and provisional visibility;
 * the title uses semibold and description regular. Nonempty history uses shared ID-aware More/Remove/Clear actions.
 * Verification: source/font checks only; original empty-state eligibility and device layout open.
 */
private fun androidx.compose.foundation.lazy.LazyListScope.RecentsSection(history: RecentHistoryActions) {
    item(key = "recentsTitle") { SectionTitle(Verified.recentsTitle, first = true) } // first section now that Places is gone
    // Saved searches/places (RecentSearches) — same rounded group as the search state (user 2026-11-29:
    // recents showed only after tapping the bar). Empty state only when nothing is saved yet.
    if (RecentSearches.items.isNotEmpty()) {
        RecentHistoryGroup(history)
        return
    }
    item(key = "recentsEmpty") {
    Column(
        Modifier.fillMaxWidth().padding(horizontal = MapsUiSpacing.textHorizontalPaddingPoints.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        BasicText(Verified.recentsEmptyTitle, style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground, fontSize = Provisional.emptyTitleSize, fontWeight = FontWeight.SemiBold))
        Spacer(Modifier.height(4.dp))
        BasicText(Verified.recentsEmptyBody, style = TextStyle(fontFamily = MapsTypography.family, color = Verified.systemGray, fontSize = Provisional.emptyBodySize))
    }
    }
}

/** Purpose/Visual: nonempty Favourites list above Recents, showing saved names and addresses.
 * Invocation: home body; each row reopens the exact saved place ID through existing PlaceSearch.openPlaceId.
 * Contract: the persisted FavouritePlaces owner drives rows; duplicate display names never choose a different ID.
 * Verification: source/caller/syntax review; real navigation and restart persistence pending. */
@Composable
private fun FavouritesSection() {
    if (FavouritePlaces.items.isEmpty()) return
    SectionTitle("Favourites", first = true)
    Column(Modifier.fillMaxWidth().padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)
        .clip(RoundedCornerShape(ChromeGlass.tileCorner)).background(MapsAppearance.panel)) {
        FavouritePlaces.items.forEach { place ->
            androidx.compose.runtime.key(place.id) {
            Column(Modifier.fillMaxWidth().clickable(role = Role.Button) { PlaceSearch.openPlaceId(place.id) }.padding(12.dp)) {
                BasicText(place.name, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
                place.address?.let { BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 13.sp, color = Verified.systemGray)) }
            }
            }
        }
    }
}

/** bottomOffscreenRoundShape — uniform-radius round rect whose bottom edge lies [radius] below the view, so the visible part
 * is rounded on top and square at the bottom while staying a SIMPLE round rect (fast Outline.setRoundRect clip + shadow). */
internal class BottomOffscreenRoundShape(private val radius: androidx.compose.ui.unit.Dp) : androidx.compose.ui.graphics.Shape {
    override fun createOutline(size: androidx.compose.ui.geometry.Size, layoutDirection: androidx.compose.ui.unit.LayoutDirection,
                               density: androidx.compose.ui.unit.Density): androidx.compose.ui.graphics.Outline {
        val r = with(density) { radius.toPx() }
        return androidx.compose.ui.graphics.Outline.Rounded(
            androidx.compose.ui.geometry.RoundRect(0f, 0f, size.width, size.height + r, androidx.compose.ui.geometry.CornerRadius(r)))
    }
    override fun equals(other: Any?) = other is BottomOffscreenRoundShape && other.radius == radius
    override fun hashCode() = radius.hashCode()
}

// ── Live (layout/layer/draw-phase) card geometry — Codex lag review 2026-12-05 item 2 ──
/** homeCardShape — top-rounded card; simple offscreen-bottom round rect when the bottom corners are square. */
private fun homeCardShape(top: Dp, bottom: Dp): androidx.compose.ui.graphics.Shape =
    if (LiveTune.homeCardSimpleOutline && bottom == 0.dp) BottomOffscreenRoundShape(top)
    else RoundedCornerShape(topStart = top, topEnd = top, bottomStart = bottom, bottomEnd = bottom)

/** Purpose/Invocation: HomeCard's single shell owns clipping, elevation, halo and fill for all presentations.
 * Contract: the owning anchored sheet reports settlement explicitly; cached masks may be reused during motion.
 * Visual: original glass/opaque fill and rounded outline; liquid-glass keeps its existing renderer.
 * Verification: PSI/source only; rendered equivalence and frame cost pending. */
private fun Modifier.liveCardSurface(top: () -> Dp, bottom: () -> Dp, fill: (() -> Float)?, settled: () -> Boolean, glass: () -> Float = { 0f } /* how much of the blurred map shows */): Modifier {
    if (fill != null && (DevFlags.liquidGlass || ChromeGlass.mapBlur)) return this.cardTopHalo(top, bottom, settled).glass(homeCardShape(top(), bottom()), fill())
    // Over the blurred map the shadow is drawn outside the card only: Android's own shows through as a lighter rectangle (see glassShadow).
    return (if (fill != null) this.cardTopHalo(top, bottom, settled).glassShadow(16.dp, glass) { homeCardShape(top(), bottom()) } else this).graphicsLayer {
        shape = homeCardShape(top(), bottom())
        clip = true
        if (fill != null) {
            val solid = 1f - glass()
            shadowElevation = if (solid > 0f) 16.dp.toPx() else 0f
            ambientShadowColor = Color.Black.copy(alpha = 0.22f * solid)
            spotShadowColor = Color.Black.copy(alpha = 0.38f * solid)
        }
    }.then(if (fill != null) Modifier.drawBehind { drawRect(MapsAppearance.panel.copy(alpha = fill())) } else Modifier.background(Provisional.cardColor))
}

/** cardTopHalo — soft grey glow around the floating sheet's rounded top edge, like iOS (sim 2026-12-05, iPhone 17 Pro Max
 * light 001_F_tartine_card + review/shadow_crop_full: a diffuse grey band ~20-30 px at 3x (~7-10 pt) fading upward onto
 * the map, no hard line, stronger around the rounded top corners). Drawn as the card's own top-rounded outline, blurred
 * with BlurMaskFilter, clipped to OUTSIDE the card (clipOutPath) so the see-through body is never darkened; the existing
 * elevation shadow stays. Android 9+ only (BlurMaskFilter blurs on a hardware canvas from API 28); Android 8 keeps the
 * elevation shadow alone. Strength/size hooks: LiveTune.cardTopHalo / cardHaloBlurDp / cardHaloAlpha. Look on a phone
 * not checked yet (unbuilt). */
private object CardHalo {
    // Purpose/Invocation: the shared card shell reuses a software-rasterized outside-only blur during resizing.
    // Contract: exact float radii/blur key the mask, never quantized; stretch only straight spans beyond blur support.
    // Short capsules use an exact-size mask. Cache lookup comes first; allocation requires explicit sheet settlement.
    // An uncached moving geometry uses the existing direct draw; repeated draw calls never imply settlement.
    // Visual: same BlurMaskFilter, outside clipping and alpha; existing elevation stays. Verification: PSI/source;
    // perf: mask-prepare and draw samples expose remaining changing-radius work, GPU/pixel comparison pending.
    private data class Key(val top: Float, val bottom: Float, val blur: Float, val guard: Int, val width: Int, val height: Int)
    private class Mask(val bitmap: android.graphics.Bitmap, val pad: Int, val left: Int, val top: Int, val bottom: Int, val stretch: Boolean)
    private val masks = object : LinkedHashMap<Key, Mask>(16, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Key, Mask>?) = size > LiveTune.cardHaloCacheEntries.coerceAtLeast(1)
    }
    private val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG or android.graphics.Paint.FILTER_BITMAP_FLAG)
    private val source = android.graphics.Rect()
    private val target = android.graphics.RectF()
    private var frames = 0
    private var drawNanos = 0L
    private var maxDrawNanos = 0L
    private var cacheHits = 0
    private var directDraws = 0
    private val directPaint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
    private var directBlur = -1f
    private val directPath = android.graphics.Path()

    fun draw(canvas: android.graphics.Canvas, width: Float, height: Float, r: Float, b: Float, blur: Float, alpha: Float, settled: Boolean) {
        val started = System.nanoTime()
        val guard = kotlin.math.ceil(blur * LiveTune.cardHaloGuardBlurs.coerceAtLeast(1f)).toInt()
        val left = kotlin.math.ceil(maxOf(r, b) + guard).toInt()
        val top = kotlin.math.ceil(r + guard).toInt()
        val bottom = kotlin.math.ceil(b + guard).toInt()
        val outlineHeight = height + if (b > 0f) 0f else r
        val stretch = width >= left * 2 + 1 && outlineHeight >= top + bottom + 1
        val key = Key(r, b, blur, guard, if (stretch) 0 else width.toInt(), if (stretch) 0 else outlineHeight.toInt())
        val cached = masks[key]
        if (cached == null && !settled) {
            directDraws++
            if (blur != directBlur) { directPaint.maskFilter = android.graphics.BlurMaskFilter(blur, android.graphics.BlurMaskFilter.Blur.NORMAL); directBlur = blur }
            directPaint.color = android.graphics.Color.argb((alpha * 255f).toInt().coerceIn(0, 255), 0, 0, 0)
            directPath.reset()
            directPath.addRoundRect(0f, 0f, width, outlineHeight, floatArrayOf(r, r, r, r, b, b, b, b), android.graphics.Path.Direction.CW)
            canvas.save(); canvas.clipOutPath(directPath); canvas.drawPath(directPath, directPaint); canvas.restore()
            sample(started)
            return
        }
        if (cached != null) cacheHits++
        val mask = cached ?: masks.getOrPut(key) {
            val prepareStarted = System.nanoTime()
            val w = if (stretch) left * 2 + 1 else width.toInt().coerceAtLeast(1)
            val h = if (stretch) top + bottom + 1 else kotlin.math.ceil(outlineHeight).toInt().coerceAtLeast(1)
            val bitmap = android.graphics.Bitmap.createBitmap(w + guard * 2, h + guard * 2, android.graphics.Bitmap.Config.ARGB_8888)
                .apply { density = android.graphics.Bitmap.DENSITY_NONE } // mask coordinates are physical pixels on every draw path
            val path = android.graphics.Path().apply {
                addRoundRect(guard.toFloat(), guard.toFloat(), guard + w.toFloat(), guard + h.toFloat(),
                    floatArrayOf(r, r, r, r, b, b, b, b), android.graphics.Path.Direction.CW)
            }
            val raster = android.graphics.Canvas(bitmap)
            raster.clipOutPath(path)
            raster.drawPath(path, android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
                color = android.graphics.Color.BLACK
                maskFilter = android.graphics.BlurMaskFilter(blur, android.graphics.BlurMaskFilter.Blur.NORMAL)
            })
            DiagLog.post("perf: halo mask prepare=${(System.nanoTime() - prepareStarted) / 1e6}ms size=${bitmap.width}x${bitmap.height} stretch=$stretch")
            Mask(bitmap, guard, left, top, bottom, stretch)
        }
        paint.alpha = (alpha * 255f).toInt().coerceIn(0, 255)
        if (!mask.stretch) canvas.drawBitmap(mask.bitmap, -mask.pad.toFloat(), -mask.pad.toFloat(), paint)
        else {
            // Nine-slice the already blurred pixels: corners remain at 1:1, only uniform straight spans stretch.
            for (row in 0..2) for (col in 0..2) {
                val sx0 = when (col) { 0 -> 0; 1 -> mask.pad + mask.left; else -> mask.bitmap.width - mask.pad - mask.left }
                val sx1 = when (col) { 0 -> mask.pad + mask.left; 1 -> mask.bitmap.width - mask.pad - mask.left; else -> mask.bitmap.width }
                val sy0 = when (row) { 0 -> 0; 1 -> mask.pad + mask.top; else -> mask.bitmap.height - mask.pad - mask.bottom }
                val sy1 = when (row) { 0 -> mask.pad + mask.top; 1 -> mask.bitmap.height - mask.pad - mask.bottom; else -> mask.bitmap.height }
                source.set(sx0, sy0, sx1, sy1)
                target.set(when (col) { 0 -> -mask.pad.toFloat(); 1 -> mask.left.toFloat(); else -> width - mask.left },
                    when (row) { 0 -> -mask.pad.toFloat(); 1 -> mask.top.toFloat(); else -> outlineHeight - mask.bottom },
                    when (col) { 0 -> mask.left.toFloat(); 1 -> width - mask.left; else -> width + mask.pad },
                    when (row) { 0 -> mask.top.toFloat(); 1 -> outlineHeight - mask.bottom; else -> outlineHeight + mask.pad })
                canvas.drawBitmap(mask.bitmap, source, target, paint)
            }
        }
        sample(started)
    }

    private fun sample(started: Long) {
        val elapsed = System.nanoTime() - started
        frames++; drawNanos += elapsed; maxDrawNanos = maxOf(maxDrawNanos, elapsed)
        if (frames >= LiveTune.perfDrawSampleFrames.coerceAtLeast(1)) {
            DiagLog.post("perf: halo draw frames=$frames avg=${drawNanos / frames / 1e6}ms max=${maxDrawNanos / 1e6}ms masks=${masks.size} hits=$cacheHits movingDirect=$directDraws")
            frames = 0; drawNanos = 0; maxDrawNanos = 0; cacheHits = 0; directDraws = 0
        }
    }
}
private fun Modifier.cardTopHalo(top: () -> Dp, bottom: () -> Dp, settled: () -> Boolean): Modifier =
    if (!LiveTune.cardTopHalo || android.os.Build.VERSION.SDK_INT < 28) this
    else this.drawBehind {
        val blur = LiveTune.cardHaloBlurDp.dp.toPx()
        if (blur <= 0f) return@drawBehind
        val r = top().toPx()
        val b = bottom().toPx() // floating card with round bottom corners: outline follows them; square bottom = runs off-screen
        drawIntoCanvas {
            CardHalo.draw(it.nativeCanvas, size.width, size.height, r, b, blur, LiveTune.cardHaloAlpha, settled())
        }
    }

/** Purpose/Invocation: CPU measure spans for the lazy search/place owners and bounded header blur.
 * Contract: logs only above existing LiveTune.slowMsgMs; values are not GPU duration. Visual: transparent layout pass.
 * Verification: PSI/source; timings automatically export through DiagLog on the next phone run. */
internal fun Modifier.perfLayout(label: String): Modifier = this.layout { measurable, constraints ->
    val started = System.nanoTime()
    val child = measurable.measure(constraints)
    val ms = (System.nanoTime() - started) / 1e6
    if (ms >= LiveTune.slowMsgMs) DiagLog.post("perf: $label measure=${ms}ms size=${child.width}x${child.height}")
    layout(child.width, child.height) { child.placeRelative(0, 0) }
}

/** Purpose: expose the measured shell's consumed bottom padding through native WindowInsets.
 * Invocation: liveFrame and liveBottomPad; getBottom reads the existing layout-phase provider.
 * Contract: consume each actual outer/inner inset once before imePadding, with no composition state write.
 * Visual: existing keyboard clearance and safe-area spacing. Verification: PSI/source; device IME pending. */
private class LiveBottomInsets(private val bottom: () -> Dp) : WindowInsets {
    override fun getLeft(density: androidx.compose.ui.unit.Density, layoutDirection: androidx.compose.ui.unit.LayoutDirection) = 0
    override fun getTop(density: androidx.compose.ui.unit.Density) = 0
    override fun getRight(density: androidx.compose.ui.unit.Density, layoutDirection: androidx.compose.ui.unit.LayoutDirection) = 0
    override fun getBottom(density: androidx.compose.ui.unit.Density) = with(density) { bottom().roundToPx() }
}

/** Purpose: reserve the shell's live inner bottom padding without changing its visual formula.
 * Invocation: HomeCard's retained content column before body imePadding.
 * Contract: read/consume the actual layout-phase inset once and measure the child once in the remaining bounds.
 * Visual: original safe-area spacing at rest and during resizing. Verification: PSI/source; device IME pending. */
private fun Modifier.liveBottomPad(bottom: () -> Dp): Modifier =
    this.layout { m, c ->
        val b = bottom().roundToPx()
        val p = m.measure(c.offset(vertical = -b))
        layout(p.width, (p.height + b).coerceIn(c.minHeight, c.maxHeight)) { p.place(0, 0) }
    }.consumeWindowInsets(LiveBottomInsets(bottom))

private val NoBottomPad: () -> Dp = { 0.dp }

/** = Spacer height read in layout. */
private fun Modifier.liveHeight(h: () -> Dp): Modifier =
    this.layout { _, c -> layout(c.minWidth, h().roundToPx().coerceAtLeast(0)) {} }

/** Purpose: size the moving shell from its live height/inset providers and forward those bounded constraints.
 * Invocation: HomeCardFrame for home, search and selected-place presentations.
 * Contract: keep existing pixel rounding/height cap; consume outer bottom spacing once before descendant IME padding.
 * Visual: original continuous shell width/height and placement. Verification: PSI/source; phone resize pending. */
private fun Modifier.liveFrame(inset: () -> Dp, lift: () -> Dp, height: () -> Float): Modifier =
    this.consumeWindowInsets(LiveBottomInsets { inset() + lift() }).layout { m, c ->
        val side = inset().roundToPx()
        val bottom = (inset() + lift()).roundToPx()
        val maxInner = if (c.hasBoundedHeight) (c.maxHeight - bottom).coerceAtLeast(0) else Int.MAX_VALUE
        val h = height().dp.roundToPx().coerceIn(0, maxInner)
        val w = (c.maxWidth - 2 * side).coerceAtLeast(0)
        val p = m.measure(androidx.compose.ui.unit.Constraints.fixed(w, h))
        layout(c.maxWidth, h + bottom) { p.place(side, 0) }
    }

/** Purpose: retain a visited body's composition while letting Compose measure its real available size.
 * Invocation: HomeCard's home, suggestions, results and place bodies during drag, settle, IME and dismissal.
 * Contract: measure once with unchanged incoming constraints; do not place a collapsed body at Small.
 * Native lazy layout, keyboard padding and the existing shell own sizing, scrolling and clipping.
 * Visual: existing settled geometry and styling; no target-detent resize, scaling or intermediate cutoff.
 * Verification: PSI/source checks; physical drag, IME and frame-time acceptance require a rebuilt app. */
private fun Modifier.retainedBody(visible: Boolean): Modifier =
    this.layout { measurable, constraints ->
        val child = measurable.measure(constraints)
        layout(child.width, child.height) {
            if (visible && child.height > 0) child.placeRelative(0, 0)
        }
    }
