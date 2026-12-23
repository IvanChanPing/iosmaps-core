package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.foundation.gestures.AnchoredDraggableDefaults
import androidx.compose.foundation.gestures.AnchoredDraggableState
import androidx.compose.foundation.gestures.DraggableAnchors
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.anchoredDraggable
import androidx.compose.foundation.gestures.animateTo
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.layout.layout
import androidx.compose.ui.platform.LocalDensity
import kotlin.math.floor
import kotlin.math.roundToInt
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.layout.positionInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import com.example.applemaps.map.AirportBrowseCategory
import com.example.applemaps.map.AirportDetails
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * AirportCategorySheet — the iOS "<Category> at JFK" list sheet (sim simrc-4062 Terminals, 4083 Check-Ins, 4034 Bag Claims;
 * frames airport-frames/C_terminals_tap + G/H in tracker-bridge/static/maps-ui-20261206).
 *  - Opens when a round icon of AirportCategoryGrid is tapped (only with LiveTune.airportSheet=true; default false until the
 *    iOS data source exists). Slides up OVER the place card (no dim) to the compact height (top at 56 % of the screen in
 *    frame C), grabber drag up = full height, drag down / X / Back = slides down and closes. Non-modal: map taps outside the card reach
 *    the map; a grey dot tapped there selects that place and the list slides away (X/Back on that place returns to the list).
 *  - categorySheetHeader: round category icon (same gradient + glyph as the grid), bold "<Category> at <code>", white round X.
 *  - categoryRow: name (17 sp), grey subtitle ("Airport Terminal · JFK Terminal 5" / "Baggage Carousel · JFK Terminal 1,
 *    Level 1"), rating line ("★ 3.6 (958) Yelp") or "No Reviews", 64 dp rounded photo at the right or a grey placeholder square
 *    with the category glyph; thin divider under each row.
 *  - alphabetIndex: blue A..Z # down the right edge when the list is alphabetic and long (Check-Ins, Food, Shops ...).
 *  - terminalFilterBar: "All" + one chip per terminal at the bottom for building-split categories (subCategoryType BUILDINGS).
 * Data: AirportCategorySource.load (background). iOS gets these lists from a venue-scoped search that maps.apple.com does
 * not offer; the request is being reverse-engineered from iOS GeoServices (journal claude-review/airport/AIRPORT_JOURNAL.md,
 * Codex brief codex-venue/brief.md). Until a source is installed the sheet stays on "Loading…" and logs "airport sheet: no source".
 * Logs (auto-uploaded DiagLog): "airport sheet open/close/rows/filter".
 * Verification: compile only; nothing of this sheet has been seen on a device.
 */

/** One list row as iOS draws it. */
internal data class AirportCategoryRow(
    val name: String,
    val subtitle: String,
    val rating: String?,          // "★ 3.6 (958) Yelp"; null -> "No Reviews"
    val photoUrl: String?,
    val terminal: String?,        // building name for the filter bar, e.g. "Terminal 1"
    val lat: Double? = null, val lon: Double? = null,   // PLACE_INFO center: where it physically is (row tap flies there)
    val id: String? = null, val category: String? = null,
)

/** airportListReturn — iOS keeps the category list under a place opened from it; closing that place's card shows the
 * list again (sim H_close_T1_back_list). Here: the row tap remembers the airport + category; the opened place's X or
 * Back reopens the airport card and the same list sheet (AirportCategoryGrid watches [reopen]). Log "airport list return". */
internal object AirportCategoryReturn {
    private var airport: PlaceResult? = null; private var cat: AirportBrowseCategory? = null; private var openedId: String? = null
    var reopen by mutableStateOf<AirportBrowseCategory?>(null)
    // true while a category sheet is on screen: MainScreen hides the place card behind it (iOS frames C/D: only the map
    // shows through the list, the airport card is gone — user 2026-12-08 "in iOS you can't see the place card through it")
    var sheetOpen by mutableStateOf(false)
    fun remember(airportPlace: PlaceResult?, category: AirportBrowseCategory, placeId: String?, code: String? = null) {
        airport = airportPlace; cat = category; openedId = placeId
        // "Browse JFK" pill on the map while that place is shown; tap opens the airport card (its category grid)
        MapChromeState.browseVenue = "Browse ${code ?: airportPlace?.name ?: ""}".trim()
        MapChromeState.onBrowseVenue = { airport?.let { a -> airport = null; openedId = null; PlaceSearch.openPlace(a) } }
    }
    /** true when [currentId] is the place opened from a list: reopens the airport card + list instead of closing. */
    fun tryReturn(currentId: String?): Boolean {
        val a = airport ?: return false
        if (currentId == null || currentId != openedId) return false
        DiagLog.post("airport list return -> ${a.name} / ${cat?.label}")
        airport = null; openedId = null; reopen = cat
        PlaceSearch.openPlace(a); return true
    }
}

/** The pluggable data source (filled once the iOS venue request is known). Null = no source / failed. */
internal object AirportCategorySource {
    @Volatile var loader: ((AirportDetails, AirportBrowseCategory) -> List<AirportCategoryRow>?)? = AirportVenueSearch::load
    fun load(d: AirportDetails, c: AirportBrowseCategory): List<AirportCategoryRow>? = loader?.invoke(d, c)
}

/** Values copied from the main place card (MainScreen, private there): Verified.mediumDetentFraction 0.45 (H01 floor(windowHeight*0.45)),
 * large = height - (status bar + Verified.controlEdgeInset 16 dp), Decided.cardCorner 32 dp, Provisional.detentAnimMs 300. */
/** Screen-pixel Y of the place card's Medium-detent top, written by MainScreen on every layout; NaN until known. */
internal object AirportSheetAnchor { @Volatile var mediumTopScreenPx = Float.NaN }

/** airportSheetHost — which category list is open (airport details + category); MainScreen draws AirportCategorySheet for it
 * above the place card. AirportCategoryGrid (in the airport card) sets it; the sheet's dismiss clears it. */
internal object AirportSheetHost { var request by mutableStateOf<Pair<AirportDetails, AirportBrowseCategory>?>(null) }

private object CategoryCard {
    const val mediumFraction = 0.44999998807907104
    const val detentMs = 300
    val topInset = 16.dp
    val corner = 32.dp
}

private val SheetText get() = if (MapsAppearance.night) Color.White else Color(0xFF1D1D1F)
private val SheetMuted get() = MapsAppearance.secondary
private val SheetFill get() = if (MapsAppearance.night) Color(0xFF1C1C1E) else Color(0xFFF2F2F7)
private val SheetLine get() = MapsAppearance.divider
private val SheetLink = Color(0xFF007AFF)

private fun st(size: Float, color: Color = SheetText, weight: FontWeight = FontWeight.Normal) =
    TextStyle(fontFamily = MapsTypography.family, fontSize = size.sp, color = color, fontWeight = weight)

@Composable
internal fun AirportCategorySheet(d: AirportDetails, cat: AirportBrowseCategory, onDismiss: () -> Unit) {
    val style = airportCatStyle(cat.label)
    val scope = rememberCoroutineScope()
    val density = LocalDensity.current
    // categorySheetFrame — same mechanics as the main place card (MainScreen): AnchoredDraggableState with Small(=off screen,
    // closes the sheet) / Medium / Large anchors, the whole card is the drag handle (anchoredDraggable), the list hands its
    // scroll to the card first (rememberHomeCardNestedScroll), and every settle is the card's 300 ms FastOutSlowIn tween.
    val anim = tween<Float>(CategoryCard.detentMs, easing = FastOutSlowInEasing)
    val state = remember { AnchoredDraggableState(HomeCardDetent.Small, DraggableAnchors { HomeCardDetent.Small at 0f }) }
    val fling = AnchoredDraggableDefaults.flingBehavior(state = state, animationSpec = anim)
    val nested = rememberHomeCardNestedScroll(state, fling) {}
    var opened by remember { mutableStateOf(false) }
    var closing by remember { mutableStateOf(false) }
    // sheetHeightMatch — Medium opens at the SAME screen height as the place card's Medium (user 2026-12-08: "should sit at
    // same height as place card"). Shared in screen pixels: the place card publishes its Medium top (AirportSheetAnchor)
    // (AirportSheetAnchor, published by MainScreen) and compared with this box's screen bottom.
    var boxBottomScreen by remember { mutableStateOf(Float.NaN) }
    var anchorsReady by remember { mutableStateOf(false) }
    val close: () -> Unit = {
        if (!closing) { closing = true; DiagLog.post("airport sheet close ${cat.label}")
            scope.launch { state.animateTo(HomeCardDetent.Small, anim); onDismiss() } }
    }
    // dragged or flung all the way down -> closed, like dismissing a card
    LaunchedEffect(state) {
        snapshotFlow { state.settledValue }.collect {
            if (opened && it == HomeCardDetent.Small && !closing) { closing = true; DiagLog.post("airport sheet dragged closed ${cat.label}"); onDismiss() }
        }
    }

    var rows by remember(cat) { mutableStateOf<List<AirportCategoryRow>?>(null) }
    var noData by remember(cat) { mutableStateOf(false) }   // load failed or returned nothing -> "No Data" (user 2026-12-08)
    LaunchedEffect(cat) {
        val r = withContext(Dispatchers.IO) { runCatching { AirportCategorySource.load(d, cat) }.getOrNull() }
        if (r.isNullOrEmpty()) { DiagLog.post("airport sheet: no data for ${cat.label} (${if (r == null) "failed" else "0 rows"})"); noData = true }
        else { DiagLog.post("airport sheet rows ${cat.label} n=${r.size}"); rows = r
            PlaceSearch.showCategoryPins(r.mapNotNull { row -> val la = row.lat; val lo = row.lon
                if (la == null || lo == null) null else PlaceResult(row.id ?: "airport:${row.name}", row.name, row.subtitle, row.category, la, lo) }) }
    }
    var filter by remember(cat) { mutableStateOf<String?>(null) }
    val shown = rows?.let { list -> filter?.let { f -> list.filter { it.terminal == f } } ?: list }
    val terminals = rows?.mapNotNull { it.terminal }?.distinct()?.sorted().orEmpty()
    val showFilter = cat.subCategoryType?.contains("BUILDINGS") == true && terminals.size > 1
    val alphabetic = (shown?.size ?: 0) > LiveTune.airportIndexMinRows

    // nonModalSheet (2026-12-17) — drawn in the main screen above the place card (AirportSheetHost in MainScreen), NOT a Dialog:
    // a full-screen Dialog window took every touch, so the first map tap only closed the list and a dot needed a second tap,
    // and the Dialog window had its own nav-bar handling (grey band). Like iOS / Google-Maps-style non-modal sheets, taps
    // outside the card now reach the map (nothing here consumes them); the card consumes its own taps (clickable/draggable).
    androidx.activity.compose.BackHandler(enabled = !closing) { close() }
    // dotTapCloses — a grey dot tapped on the map selects that place (marker click -> PlaceSearch.select): remember the
    // airport + list for the place's X/Back (AirportCategoryReturn) and slide this list away so the place card shows.
    val airportPlace = remember { PlaceSearch.selectedPlace }
    LaunchedEffect(Unit) {
        snapshotFlow { PlaceSearch.selectedId }.collect { id ->
            if (id != airportPlace?.id && !closing) {
                DiagLog.post("airport sheet: map selected ${id ?: "nothing"} -> close list ${cat.label}")
                if (id != null) AirportCategoryReturn.remember(airportPlace, cat, id, d.code)
                close()
            }
        }
    }
    run {
        androidx.compose.runtime.DisposableEffect(Unit) { AirportCategoryReturn.sheetOpen = true; onDispose { AirportCategoryReturn.sheetOpen = false; PlaceSearch.clearCategoryPins() } }
        val dialogRoot = androidx.compose.ui.platform.LocalView.current.rootView
        BoxWithConstraints(Modifier.fillMaxSize().onGloballyPositioned { c ->
            val loc = IntArray(2); dialogRoot.getLocationOnScreen(loc)
            boxBottomScreen = loc[1] + c.positionInWindow().y + c.size.height
        }) {
            val statusTop = WindowInsets.statusBars.asPaddingValues().calculateTopPadding()
            val large = (maxHeight.value - (statusTop.value + CategoryCard.topInset.value)).coerceAtLeast(0f)
            val placeTop = AirportSheetAnchor.mediumTopScreenPx
            val matched = !placeTop.isNaN() && !boxBottomScreen.isNaN()
            val medium = (if (matched) (boxBottomScreen - placeTop) / density.density - LiveTune.airportSheetInsetDp
                else floor(maxHeight.value * CategoryCard.mediumFraction).toFloat()).coerceIn(0f, large)
            val anchors = DraggableAnchors {
                HomeCardDetent.Small at 0f
                HomeCardDetent.Medium at -medium * density.density
                HomeCardDetent.Large at -large * density.density
            }
            SideEffect {
                state.updateAnchors(anchors, newTarget = state.targetValue)
                // open only once the place-card height is known (or can't be: no place card geometry published)
                if (!anchorsReady && (matched || placeTop.isNaN())) { anchorsReady = true
                    DiagLog.post("airport sheet height medium=${medium.toInt()}dp matched=$matched placeTop=$placeTop boxBottom=$boxBottomScreen") }
            }
            LaunchedEffect(Unit) {
                DiagLog.post("airport sheet open ${cat.label} type=${cat.subCategoryType}")
                // wait until the Medium anchor is installed (SideEffect above) so the opening slide always runs
                snapshotFlow { if (anchorsReady) state.anchors.positionOf(HomeCardDetent.Medium) else Float.NaN }.first { !it.isNaN() }
                state.animateTo(HomeCardDetent.Medium, anim); opened = true
            }
            // categorySheetCard — floating frosted card inset from the screen edges with large round corners (iOS sim f_0050/f_0098),
            // body = the place card's own frosted glass (IosChrome Modifier.glass). Inset/corner: LiveTune.airportSheetInsetDp/CornerDp.
            // iOS top corners are tighter than the bottom ones (sim frame circle fits: top 38 pt, bottom 54 pt)
            val cardShape = RoundedCornerShape(topStart = LiveTune.airportSheetTopCornerDp.dp, topEnd = LiveTune.airportSheetTopCornerDp.dp,
                bottomStart = LiveTune.airportSheetCornerDp.dp, bottomEnd = LiveTune.airportSheetCornerDp.dp)
            Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth()
                .padding(start = LiveTune.airportSheetInsetDp.dp, end = LiveTune.airportSheetInsetDp.dp, bottom = LiveTune.airportSheetInsetDp.dp)
                // card height = -offset, re-measured every frame like the place card (no fixed-height slide)
                .layout { m, c ->
                    val h = (-(state.offset.takeIf { !it.isNaN() } ?: 0f)).roundToInt().coerceIn(0, c.maxHeight)
                    val p = m.measure(c.copy(minHeight = h, maxHeight = h)); layout(p.width, h) { p.placeRelative(0, 0) }
                }
                .glass(cardShape, fill = run {
                    // same as the place card: frosted at Medium, fading to a solid white body by Large (MainScreen glassFill)
                    val hDp = -(state.offset.takeIf { !it.isNaN() } ?: 0f) / density.density
                    val t = if (large > medium) ((hDp - medium) / (large - medium)).coerceIn(0f, 1f) else 0f
                    ChromeGlass.fill + (1f - ChromeGlass.fill) * t
                }).clickable(interactionSource = null, indication = null) {}
                .nestedScroll(nested)
                .anchoredDraggable(state = state, orientation = Orientation.Vertical, flingBehavior = fling)) {
                // sheetGrabber — the same short grey pill as the place card (HomeExtras.SheetGrabber)
                Box(Modifier.fillMaxWidth().height(22.dp)) { SheetGrabber(Modifier.align(Alignment.TopCenter)) }
                // categorySheetHeader — round gradient icon, bold title, white round X
                Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (style != null) Box(Modifier.size(LiveTune.airportGridCircleDp.dp).clip(CircleShape)
                        .background(Brush.verticalGradient(listOf(style.top, style.bottom)))) {
                        Image(painterResource(style.glyph), null, Modifier.fillMaxSize())
                    }
                    Spacer(Modifier.width(12.dp))
                    BasicText("${cat.label} at ${d.code ?: ""}".trim(), Modifier.weight(1f),
                        style = st(LiveTune.airportSheetTitleSize, weight = FontWeight.Bold), maxLines = 1, overflow = TextOverflow.Ellipsis)
                    // closeButton — the place card's grey round X (PlaceHeader CircleIconButton), iOS shows the same frosted circle
                    CircleIconButton(R.drawable.sf_xmark, "Close", close, iconHeight = 13.dp, size = 36.dp, fill = ChromeGlass.placeHeaderButtonFill)
                }
                Spacer(Modifier.height(8.dp))
                Box(Modifier.weight(1f).fillMaxWidth()) {
                    if (noData) {
                        BasicText("No Data", Modifier.align(Alignment.TopCenter).padding(top = 40.dp), style = st(15f, SheetMuted))
                    } else if (shown == null) {
                        // loadingState — small grey iOS activity spinner with "Loading..." under it, centred (sim f_0050)
                        Column(Modifier.align(Alignment.TopCenter).padding(top = 40.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                            IosSpinner(Modifier.size(20.dp)); Spacer(Modifier.height(8.dp))
                            BasicText("Loading...", style = st(15f, SheetMuted))
                        }
                    } else {
                        val listState = rememberLazyListState()
                        LazyColumn(Modifier.fillMaxSize(), state = listState,
                            contentPadding = PaddingValues(bottom = if (showFilter) 64.dp else 16.dp)) {
                            itemsIndexed(shown, key = { i, r -> "$i-${r.name}" }) { _, r ->
                                CategoryRow(r, style) {
                                    // categoryRowTap — iOS opens the place's card and the map moves to it (sim G_list_row_T1):
                                    // close this sheet, then open the place like a favourite/pinned place (camera flies there, pin + card).
                                    val la = r.lat; val lo = r.lon
                                    DiagLog.post("airport row tap ${cat.label} '${r.name}' at=$la,$lo")
                                    if (la != null && lo != null) {
                                        AirportCategoryReturn.remember(PlaceSearch.selectedPlace, cat, r.id, d.code)
                                        close()
                                        PlaceSearch.openPlace(PlaceResult(r.id ?: "airport:${r.name}", r.name, r.subtitle, r.category, la, lo))
                                    }
                                }
                            }
                        }
                        if (alphabetic) AlphabetIndex(Modifier.align(Alignment.CenterEnd)) { letter ->
                            val i = shown.indexOfFirst { it.name.firstOrNull()?.uppercaseChar()?.let { c -> if (c.isLetter()) c.toString() else "#" } == letter }
                            if (i >= 0) scope.launch { listState.scrollToItem(i) }
                        }
                        if (showFilter) FilterBar(terminals, filter, Modifier.align(Alignment.BottomCenter)) { f ->
                            DiagLog.post("airport sheet filter ${cat.label} -> ${f ?: "All"}"); filter = f
                        }
                    }
                }
            }
        }
    }
}

/** categoryRow — name, grey subtitle, rating / "No Reviews", photo or grey placeholder square at right, divider below. */
@Composable
private fun CategoryRow(r: AirportCategoryRow, style: AirportCatStyle?, onClick: () -> Unit) {
    Column(Modifier.fillMaxWidth().clickable(enabled = r.lat != null && r.lon != null, onClick = onClick).padding(start = 16.dp)) {
        Row(Modifier.fillMaxWidth().height(LiveTune.airportRowPitchDp.dp).padding(end = 22.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                BasicText(r.name, style = st(LiveTune.airportRowNameSize, weight = FontWeight.Medium), maxLines = 1, overflow = TextOverflow.Ellipsis)
                BasicText(r.subtitle, style = st(LiveTune.airportRowSubSize, SheetMuted), maxLines = 1, overflow = TextOverflow.Ellipsis)
                BasicText(r.rating ?: "No Reviews", style = st(LiveTune.airportRowSubSize, SheetMuted), maxLines = 1)
            }
            Spacer(Modifier.width(12.dp))
            val thumb = Modifier.size(LiveTune.airportThumbDp.dp).clip(RoundedCornerShape(8.dp))
            if (r.photoUrl != null) RemoteImage(r.photoUrl, thumb, ContentScale.Crop)
            // rowPlaceholder — plain light grey rounded square, no icon (iOS sim f_0098 "Terminal 4")
            else Box(thumb.background(SheetMuted.copy(alpha = 0.12f)))
        }
        Box(Modifier.fillMaxWidth().height(0.5.dp).background(SheetLine))
    }
}

/** alphabetIndex — blue A..Z # letters stacked down the right edge; tap jumps to the first row with that letter. */
@Composable
private fun AlphabetIndex(modifier: Modifier, onLetter: (String) -> Unit) {
    Column(modifier.padding(end = 2.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        (('A'..'Z').map { it.toString() } + "#").forEach { l ->
            BasicText(l, Modifier.clickable { onLetter(l) }.padding(horizontal = 4.dp), style = st(11f, SheetLink, FontWeight.SemiBold))
        }
    }
}

/** terminalFilterBar — bottom strip: "All" + one chip per terminal; the selected chip is a dark grey pill with white text. */
@Composable
private fun FilterBar(terminals: List<String>, selected: String?, modifier: Modifier, onSelect: (String?) -> Unit) {
    Row(modifier.fillMaxWidth().background(SheetFill.copy(alpha = 0.96f)).horizontalScroll(rememberScrollState())
        .navigationBarsPadding().padding(horizontal = 16.dp, vertical = 10.dp), horizontalArrangement = Arrangement.spacedBy(18.dp),
        verticalAlignment = Alignment.CenterVertically) {
        (listOf<String?>(null) + terminals).forEach { t ->
            val on = t == selected
            BasicText(t ?: "All", Modifier.clip(RoundedCornerShape(8.dp))
                .background(if (on) SheetMuted.copy(alpha = 0.8f) else Color.Transparent).clickable { onSelect(t) }
                .padding(horizontal = 10.dp, vertical = 4.dp),
                style = st(LiveTune.airportRowSubSize, if (on) Color.White else SheetMuted, if (on) FontWeight.SemiBold else FontWeight.Normal))
        }
    }
}

/** IosSpinner — iOS UIActivityIndicatorView look: 8 short grey spokes, one bright, stepping round (linear tween, no bounce). */
@Composable
private fun IosSpinner(modifier: Modifier) {
    val t = androidx.compose.animation.core.rememberInfiniteTransition(label = "spinner")
    val step by t.animateFloat(0f, 8f, androidx.compose.animation.core.infiniteRepeatable(
        tween(800, easing = androidx.compose.animation.core.LinearEasing)), label = "spinnerStep")
    androidx.compose.foundation.Canvas(modifier) {
        val c = center; val r = size.minDimension / 2; val head = step.toInt() % 8
        for (i in 0 until 8) {
            val a = Math.toRadians(i * 45.0 - 90.0); val age = (head - i + 8) % 8
            val col = SheetMuted.copy(alpha = 1f - age * 0.11f)
            drawLine(col, androidx.compose.ui.geometry.Offset(c.x + (r * 0.45f * Math.cos(a)).toFloat(), c.y + (r * 0.45f * Math.sin(a)).toFloat()),
                androidx.compose.ui.geometry.Offset(c.x + (r * Math.cos(a)).toFloat(), c.y + (r * Math.sin(a)).toFloat()),
                strokeWidth = r * 0.22f, cap = androidx.compose.ui.graphics.StrokeCap.Round)
        }
    }
}
