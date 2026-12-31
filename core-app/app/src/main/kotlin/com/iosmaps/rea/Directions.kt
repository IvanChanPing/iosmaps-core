package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.offset
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.foundation.layout.BoxWithConstraints
import android.os.Handler
import android.os.Looper
import android.widget.Toast
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.zIndex
import androidx.lifecycle.repeatOnLifecycle
import kotlin.math.roundToInt
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONArray
import org.json.JSONObject

/**
 * Directions — the iOS Directions sheet (user template screenshot 2026-11-30): "Directions" title + X circle,
 * travel-mode segmented control (car · walk · transit · bicycle · rideshare as on the iPhone, selected = white pill),
 * From/To group (Your Location / destination / Add Stop with mic + reorder handles), then route rows
 * ("N min", "h:mm ETA · X mi", via-description) each with a green GO that starts turn-by-turn on the same map (MainActivity.startNavigation).
 *
 * Routes come from Apple's directions server for every mode (NativeCore.plannedRoutes, 2026-12-30). Rideshare has no API → message.
 * The map side (route lines, camera fit, tap-a-line-to-select) lives in MainActivity via [onRoutesChanged].
 * Logs: "dir ..." to DiagLog (imelog iosmaps-map). Icons: original CoreGlyphs @3x previews (journal).
 *
 * Stops (user 2026-11-30 "all of it"): [Directions.stops] = ordered list, Your Location first by default.
 * Add Stop opens an inline search (Places autocomplete) and appends the picked place as the new destination;
 * drag a row's three-line handle up/down to reorder; long-press a row to remove it (min two stops). Grey dots
 * join the stop icons. First = origin, last = destination, the others are stops on the way.
 * Transit takes no stops, so the sheet says so instead of requesting.
 */
data class Stop(val name: String, val placeId: String?, val uid: Long = nextStopUid++,
    val lat: Double? = null, val lon: Double? = null) // placeId null = Your Location; lat/lon = marked spot (isMarkedId)
private var nextStopUid = 1L
enum class TravelMode(val api: String?, val icon: Int, val label: String) {
    Drive("DRIVE", R.drawable.sf_car_fill, "Drive"),
    Walk("WALK", R.drawable.sf_figure_walk, "Walk"),
    Transit("TRANSIT", R.drawable.sf_tram_fill, "Transit"),
    Cycle("BICYCLE", R.drawable.sf_bicycle, "Cycle"),
    Ride(null, R.drawable.sf_figure_wave, "Ride"),
}

/** A warning about a walk or a ride. */
data class RouteWarning(val title: String, val details: String)
/** A row about a route on its card ("Tolls required", "Bike lanes and main roads"). kind = Apple's picture: 3 money, 6 bicycle, else a warning; more = it has cards to open. */
data class RouteNotice(val text: String, val kind: Int, val more: Boolean)

/** Purpose: carry each alternative's opaque Drive token with its displayed geometry.
 * Invocation: Routes parsing, route row GO. Contract: token stays in memory/NavigationRequest, never diagnostics;
 * userPosition is the request's coordinate snapshot for any reordered Your Location stop, not a new fix.
 * Absent tokens do not imply exact route parity. Verification: SDK8.1 signatures; runtime pending. */
data class RouteOption(val seconds: Long, val meters: Int, val description: String?, val points: List<Pair<Double, Double>>, val routeToken: String?, val userPosition: Pair<Double, Double>?, val steps: List<String> = emptyList(), val traffic: IntArray? = null,
    val elevation: RouteElevation? = null, /* walk and cycle: Apple's climb profile */ val arrivesAtMs: Long = 0L /* transit: Apple's arrival, 0 = now + seconds */,
    val hills: String = "" /* walk and cycle: Apple's words for the climb, when it sends any */, val transit: TransitRoute? = null,
    val notes: List<RouteNote> = emptyList() /* stairs on the way, RouteNotes.kt */, val warnings: List<RouteWarning> = emptyList(),
    val notices: List<RouteNotice> = emptyList(), val label: String = "" /* Apple's word for the route: "Fastest", "Fewer turns" */) {
    // Purpose/Invocation: compute constructs alternatives on fetch's worker before main publication.
    // Contract: immutable value geometry and cumulative distances; no native map/View access off main.
    // Verification: constructor/caller review and PSI; perf: geometry preparation span on next phone use.
    internal val geometry = RouteGeometry(points)
}

/**
 * Purpose: distinguish request outcomes without interpreting display strings as control state.
 * Invocation: fetch/close publish this value; DirectionsPresentation retains it during panel exit.
 * Contract: null messages mean idle/ready only; missing location does not diagnose denied permission.
 * Retry is available for failed/empty requests and a missing fix, never while loading or unsupported.
 * Permission recovery is explicit; loading is not an error and never requests permission automatically.
 * Visual: existing grey status line, with a blue Retry action below recoverable outcomes.
 * Verification: source review only; Android compilation and real retry/exit acceptance remain pending.
 */
enum class DirectionsStatus(val message: String?, val canRetry: Boolean = false) {
    Idle(null),
    Loading("Finding routes…"),
    LocationLoading("Finding your location…"),
    LocationPermission("Allow location access to get directions from your location"),
    NoLocation("Your location isn't available yet", true),
    Failed("Directions failed", true),
    Empty("No routes", true),
    Ready(null),
    RideUnavailable("Ride booking isn't available"),
    TransitStopsUnavailable("Stops aren't available for Transit"),
}

/**
 * Purpose: stable Directions content during exit after logical requests have been cancelled.
 * Invocation: presentation() copies live lists; close() retains the final value for the sliding panel.
 * Contract: value objects and copied lists only; no mutable state-list aliases or request ownership.
 * Visual: destination, modes, stops, search suggestions, status and route rows remain until exit completes.
 * Verification: source/syntax review only; interrupted close/reopen and rendered exit remain unverified.
 */
data class DirectionsPresentation(
    val place: PlaceResult, val mode: TravelMode, val routes: List<RouteOption>, val selected: Int,
    val status: DirectionsStatus, val stops: List<Stop>, val addingStop: Boolean, val suggestions: List<PlaceSuggestion>,
)

object Directions {
    var place by mutableStateOf<PlaceResult?>(null); private set
    var mode by mutableStateOf(TravelMode.Drive); private set
    // Mode switch keeps the previous rows on screen (dimmed, not tappable) until the new mode's routes arrive,
    // so the card does not collapse and rebuild (user 2026-12-01). routesMode = mode those rows were fetched for.
    var routesStale by mutableStateOf(false); private set
    var routesMode by mutableStateOf(TravelMode.Drive); private set
    // Now / Avoid pills (ported from applemaps-consumer-nav DirectionsSheet NowPill/AvoidPill, user 2026-12-01).
    // departAtMs = 0 means leave now. Both fetch the routes again.
    var departAtMs by mutableStateOf(0L); private set
    var avoidTolls by mutableStateOf(false); private set
    var avoidHighways by mutableStateOf(false); private set
    fun setDeparture(atMs: Long) { if (atMs != departAtMs) { departAtMs = atMs; DiagLog.post("dir depart ${if (atMs == 0L) "now" else "+" + (atMs - System.currentTimeMillis()) / 60000 + "min"}"); fetch(keepOld = true) } }
    fun setAvoid(tolls: Boolean, highways: Boolean) { if (tolls != avoidTolls || highways != avoidHighways) { avoidTolls = tolls; avoidHighways = highways; DiagLog.post("dir avoid tolls=$tolls highways=$highways"); fetch(keepOld = true) } }
    /** A kind of public transport on or off (the same switches as in Profile > Preferences). */
    fun setTransit(context: android.content.Context, key: String, on: Boolean) { RoutePrefs.setFlag(context, key, on); fetch(keepOld = true) }
    val routes = mutableStateListOf<RouteOption>()
    var selected by mutableStateOf(0); private set
    /** The stairs whose card is open (RouteNotes.kt), null = none. */
    private var note by mutableStateOf<RouteNote?>(null)
    var openNote: RouteNote?
        get() = note
        set(v) { if (v != note) { note = v; onNoteChanged() } }
    var onNoteChanged: () -> Unit = {}   // the map shows the open one large
    var status by mutableStateOf(DirectionsStatus.Idle); private set
    val stops = mutableStateListOf<Stop>()
    var addingStop by mutableStateOf(false); private set
    val stopSuggestions = mutableStateListOf<PlaceSuggestion>()
    private var suggestGen = 0
    /** MainActivity redraws route lines + camera whenever routes / selection / open state change. */
    var onRoutesChanged: () -> Unit = {}
    /** The map goes to a step of the Steps page: south, west, north, east. */
    var onShowArea: (DoubleArray) -> Unit = {}
    /** GO hand-off: MainActivity turns the shared map into turn-by-turn in place (no new screen, user 2026-12-01). */
    internal var onStartNavigation: (NavigationRequest) -> Unit = {}
    private var gen = 0
    private val main = Handler(Looper.getMainLooper())
    private var closedPresentation by mutableStateOf<DirectionsPresentation?>(null)
    private var locationOwner: Any? = null
    private var locationStatus: () -> DirectionsStatus = { DirectionsStatus.NoLocation }
    private var recoverLocation: (Boolean) -> Unit = {}

    /** Purpose: bind existing foreground location/permission recovery without retaining obsolete Activities.
     * Invocation: MainActivity onCreate/onDestroy and STARTED cache observer.
     * Contract: opaque identity protects replacement/unbind; provider reads memory only, actions run on main.
     * Verification: source ownership review; recreation/permission and real UI acceptance pending. */
    internal fun bindLocation(owner: Any, statusProvider: () -> DirectionsStatus, recovery: (Boolean) -> Unit) {
        locationOwner = owner; locationStatus = statusProvider; recoverLocation = recovery
    }
    internal fun unbindLocation(owner: Any) {
        if (locationOwner !== owner) return
        locationOwner = null; locationStatus = { DirectionsStatus.NoLocation }; recoverLocation = {}
    }
    private fun waitingForLocation() = status == DirectionsStatus.NoLocation ||
        status == DirectionsStatus.LocationLoading || status == DirectionsStatus.LocationPermission

    /** Purpose: resume one waiting origin once a fix arrives, without rerouting on every GPS update.
     * Invocation: current MainActivity's lifecycle-bound cache observation.
     * Contract: only waiting states participate; fetch synchronously leaves them before launching work.
     * Close, route errors, ready routes and unsupported modes never auto-retry.
     * Verification: source guards reviewed; delayed seed/close/reopen runtime acceptance pending. */
    internal fun locationChanged(owner: Any) {
        if (locationOwner !== owner || place == null || !waitingForLocation()) return
        if (PlaceSearch.userProvider() != null) fetch() else status = locationStatus()
    }
    /** Purpose/Visual: blue Allow location/Retry/Settings actions invoke the current Activity's existing UI flow.
     * Invocation: DirectionsPanel. Contract: closed/loading sessions reject stale taps; no background prompt.
     * Verification: source action/state guards reviewed; actual permission/settings UI acceptance pending. */
    fun requestLocationRecovery(settings: Boolean = false) {
        if (place != null && (status == DirectionsStatus.NoLocation || status == DirectionsStatus.LocationPermission)) recoverLocation(settings)
    }

    /** Purpose: supply live or retained exit content. Invocation: MainScreen composition and close().
     * Contract: copies each mutable list while open; after close returns the captured immutable presentation.
     * Verification: caller/read ordering reviewed; runtime transition acceptance pending. */
    fun presentation(): DirectionsPresentation? = place?.let {
        DirectionsPresentation(it, mode, routes.toList(), selected, status, stops.toList(), addingStop, stopSuggestions.toList())
    } ?: closedPresentation

    /** Purpose: release completed exit content. Invocation: AnimatedVisibility content disposal.
     * Contract: an interrupted exit must not clear a newly open session; logical place is authoritative.
     * Verification: source guard reviewed; rapid reopen acceptance pending. */
    fun releaseClosedPresentation() { if (place == null) closedPresentation = null }

    /** with / by: the stops and the way to travel that a link names; else from here, in the preferred way.
     * Opening owns the lookup generation so an older link cannot replace these rows. Source/PSI checked. */
    fun open(p: PlaceResult, with: List<Stop>? = null, by: TravelMode? = null) {
        linkGen++ // Ordinary navigation supersedes any linked-stop lookup still resolving.
        closedPresentation = null
        // Starting mode + Driving avoids come from Profile > Preferences (RoutePrefs, iOS sim 2026-12-05); was always Drive.
        mode = by ?: RoutePrefs.defaultMode; DiagLog.post("dir open mode=${mode.name}"); place = p
        avoidTolls = RoutePrefs.avoidTolls; avoidHighways = RoutePrefs.avoidHighways
        stops.clear(); stops.addAll(with ?: listOf(Stop("Your Location", null), Stop(p.name, p.id, lat = p.lat, lon = p.lon))); endAddStop(); fetch()
    }
    private var linkGen = 0
    /** An incoming non-trip link also supersedes any linked-stop lookup, before its sheet has opened. */
    internal fun cancelLinked() { ++linkGen }
    /** The trip of an Apple Maps link: every stop is found first (route requests need points), then the sheet opens as for a place. */
    internal fun openLinked(spots: List<MapLinks.Spot>, wanted: String?, notFound: () -> Unit) {
        val g = ++linkGen; val vp = PlaceSearch.viewport()
        Thread {
            val found = spots.map { s ->
                if (s.isUser) return@map null to Stop("Your Location", null)
                val p = s.muid?.let { AppleSearch.lookup(it) }
                    ?: s.point?.let { PlaceResult("${AppleSearch.ADDRESS_PREFIX}${it.lat},${it.lon}", s.text ?: "%.5f, %.5f".format(java.util.Locale.US, it.lat, it.lon), null, null, it.lat, it.lon) }
                    ?: s.text?.let { AppleSearch.search(it, vp, 5)?.places?.firstOrNull() }
                p to p?.let { Stop(it.name, it.id, lat = it.lat, lon = it.lon) }
            }
            main.post {
                if (!com.iosmaps.core.SmallIssues.current(g, linkGen)) return@post
                val end = found.lastOrNull()?.first; val all = found.mapNotNull { it.second }
                DiagLog.post("map link trip stops=${spots.size} found=${all.size} mode=$wanted")
                if (end == null || all.size != spots.size) { notFound(); return@post }
                open(end, all, when (wanted) { "driving" -> TravelMode.Drive; "walking" -> TravelMode.Walk; "transit" -> TravelMode.Transit; "cycling" -> TravelMode.Cycle; else -> null })
            }
        }.start()
    }
    /** Purpose: cancel logical Directions immediately while preserving its outgoing appearance.
     * Invocation: explicit Close/Back. Contract: capture before any clears; repeated close keeps that value.
     * Visual: route rows/status/stops remain during the existing slide-out, without delaying cancellation.
     * Verification: source ordering reviewed; rendered exit pending. */
    fun close() {
        linkGen++ // Closing also cancels a link that has not opened its sheet yet.
        closedPresentation = presentation()
        DiagLog.post("dir close"); gen++; place = null; departAtMs = 0L; hideStaleRoutes = false; routes.clear(); status = DirectionsStatus.Idle; endAddStop(); onRoutesChanged()
    }

    fun beginAddStop() { DiagLog.post("dir addStop begin"); openStopSheet(null, "Add Stop", false) }
    /** Stop row tapped (owner 2026-12-23 "tapping Your Location didn't let you edit that field to your own address"):
     * the Add Stop search sheet opens for that row and the pick replaces it. "Your Location" is offered when no row is it. */
    fun beginEditStop(uid: Long) {
        val i = stops.indexOfFirst { it.uid == uid }; if (i < 0) return
        DiagLog.post("dir editStop $i of ${stops.size}")
        openStopSheet(uid, when (i) { 0 -> "Change Start"; stops.lastIndex -> "Change Destination"; else -> "Change Stop" }, stops.none { it.placeId == null })
    }
    private var editingStop: Long? = null // row being replaced; null = Add Stop
    var stopSheetTitle by mutableStateOf("Add Stop"); private set
    var stopSheetOffersLocation by mutableStateOf(false); private set
    /** Grey line in the sheet: "Finding …", "No Results", "Couldn't find …". */
    var stopNote by mutableStateOf<String?>(null); private set
    private fun openStopSheet(uid: Long?, title: String, offerLocation: Boolean) {
        suggestGen++; editingStop = uid; stopSheetTitle = title; stopSheetOffersLocation = offerLocation
        stopNote = null; stopSuggestions.clear(); addingStop = true
    }
    fun endAddStop() { suggestGen++; addingStop = false; editingStop = null; stopNote = null; stopSuggestions.clear() }
    fun pickYourLocation() { if (addingStop) putStop(Stop("Your Location", null)) }
    /** A row of the sheet: find its exact point first (Apple's route request needs coordinates), then add or replace. */
    fun addStop(s: PlaceSuggestion) {
        val g = ++suggestGen
        val vp = PlaceSearch.viewport()
        stopNote = "Finding ${s.main}…"
        Thread {
            val stop = resolveStop(s, vp)
            main.post {
                if (g != suggestGen || !addingStop) return@post
                if (stop == null) { stopNote = "Couldn't find ${s.main}"; DiagLog.post("dir stop not found") } else putStop(stop)
            }
        }.start()
    }
    private fun resolveStop(s: PlaceSuggestion, vp: AppleSearch.Region?): Stop? {
        val id = s.placeId
        coordinatesOf(id)?.let { return Stop(s.main, id, lat = it.first, lon = it.second) }
        val muid = AppleSearch.muidOf(id)
        val p = if (muid != null) AppleSearch.lookup(muid) else AppleSearch.search(s.full, vp)?.places?.firstOrNull()
        return p?.let { Stop(s.main, it.id, lat = it.lat, lon = it.lon) }
    }
    private fun putStop(s: Stop) {
        val i = editingStop?.let { uid -> stops.indexOfFirst { it.uid == uid } } ?: -1
        if (i >= 0) stops[i] = s.copy(uid = stops[i].uid) else stops.add(s)
        DiagLog.post("dir stop ${if (i >= 0) "replaced $i" else "added"} n=${stops.size}"); endAddStop(); fetch()
    }
    fun removeStop(uid: Long) {
        if (stops.size <= 2) return
        stops.removeAll { it.uid == uid }; DiagLog.post("dir removeStop n=${stops.size}"); fetch()
    }
    fun moveStop(from: Int, to: Int) {
        if (from !in stops.indices || to !in stops.indices || from == to) return
        stops.add(to, stops.removeAt(from)); DiagLog.post("dir moveStop $from->$to"); fetch()
    }

    /** Add Stop / change-stop search: Apple suggestions (same source as the search box), debounced 250 ms. */
    fun suggestStops(query: String) {
        val g = ++suggestGen
        val q = query.trim()
        stopNote = null
        if (q.isEmpty()) { stopSuggestions.clear(); return }
        main.postDelayed({
            if (g != suggestGen) return@postDelayed
            val vp = PlaceSearch.viewport()
            Thread {
                val entries = AppleSearch.autocomplete(q, vp)
                val list = PlaceSearch.suggestionsOf(entries, queries = false)
                DiagLog.post("dir stop suggestions n=${list.size} ok=${entries != null}")
                main.post { if (g == suggestGen) {
                    stopSuggestions.clear(); stopSuggestions.addAll(list.take(8))
                    stopNote = if (entries == null) "Search failed" else if (list.isEmpty()) "No Results" else null
                } }
            }.start()
        }, 250)
    }

    /** Purpose/Invocation: mode-tab selection closes the Drive-only stop editor before requesting routes.
     * Contract: retained stops are preserved; autocomplete generation is invalidated, not reused by another mode.
     * Visual: original car editor returns unchanged when Drive is selected. Verification: source/syntax. */
    fun chooseMode(m: TravelMode) { if (m != mode) { endAddStop(); mode = m; DiagLog.post("dir mode ${m.name}"); fetch(keepOld = true) } }
    fun select(i: Int) { if (i in routes.indices && i != selected) { selected = i; DiagLog.post("dir select $i"); onRoutesChanged() } }

    /** Purpose: retry the current mode/stops without toggling modes. Invocation: blue Retry action.
     * Contract: main-thread state gate rejects loading, unsupported and closed sessions; fetch owns generation.
     * Verification: source paths reviewed; duplicate taps, delayed replies and close/reopen UI unverified. */
    fun retry() {
        if (place == null || !status.canRetry) return
        if (status == DirectionsStatus.NoLocation && PlaceSearch.userProvider() == null) requestLocationRecovery()
        else fetch()
    }

    /** Purpose: obtain fresh alternatives/tokens for the next trip. Invocation: navigation Activity result.
     * Contract: reuse fetch's generation, location and worker ownership; closed Directions stays closed.
     * Visual: existing Finding routes state then new choices; no automatic launch or guessed alternative.
     * Verification: Activity Result contract/source review; return/recreation UI acceptance pending. */
    /** After a trip the map draws routes once, from the fresh refetch (trace: redrawing the stale set then the fresh set = 2 draws + restarted reveal). */
    var hideStaleRoutes by mutableStateOf(false); private set
    fun navigationReturned() { if (place != null) { hideStaleRoutes = true; fetch(keepOld = true) } } // keep rows during refetch: no clear+rebuild right after X

    /** Purpose: publish typed route state through the existing request owner. Invocation: open, stops, mode, Retry.
     * Contract: loading is set before starting work; generation rejects superseded replies, including after close.
     * Missing location uses the bound cache's loading/permission/no-fix state; no service read occurs here.
     * Verification: source ordering reviewed; no Android compilation or runtime request test. */
    private fun fetch(keepOld: Boolean = false) {
        val p = place ?: return
        val g = ++gen
        val reqMode = mode
        if (keepOld && routes.isNotEmpty()) routesStale = true else { routes.clear(); selected = 0; routesStale = false; onRoutesChanged() }
        fun dropStale() { hideStaleRoutes = false; if (routesStale) { routes.clear(); selected = 0; routesStale = false; onRoutesChanged() } }
        val api = mode.api ?: run { dropStale(); status = DirectionsStatus.RideUnavailable; return }
        if (api == "TRANSIT" && stops.size > 2) { dropStale(); status = DirectionsStatus.TransitStopsUnavailable; DiagLog.post("dir transit with stops"); return }
        val snapshot = stops.toList()
        val from = PlaceSearch.userProvider()
        if (from == null && snapshot.any { it.placeId == null }) { dropStale(); status = locationStatus(); DiagLog.post("dir no location"); return }
        status = DirectionsStatus.Loading
        Thread {
            val list = compute(from, snapshot, api)
            main.post {
                if (g != gen) return@post
                routes.clear(); routes.addAll(list.orEmpty()); selected = 0; routesStale = false; routesMode = reqMode; hideStaleRoutes = false
                status = when { list == null -> DirectionsStatus.Failed; list.isEmpty() -> DirectionsStatus.Empty; else -> DirectionsStatus.Ready }
                DiagLog.post("dir routes mode=$api n=${list?.size}")
                onRoutesChanged()
            }
        }.start()
    }

    /** New departure times for the public transport rows on screen, every 30 s (DirectionsPanel; Apple's own limit in the reply, ttlSeconds). Nothing
     * moves: a row only takes the times of the same way, the others stay as they are; a failed request changes nothing. */
    internal fun refreshTransit() {
        val old = routes.toList()
        if (place == null || mode != TravelMode.Transit || status != DirectionsStatus.Ready || routesStale || departAtMs != 0L || old.isEmpty()) return
        val g = gen; val snapshot = stops.toList(); val from = PlaceSearch.userProvider()
        if (from == null && snapshot.any { it.placeId == null }) return
        Thread {
            val list = compute(from, snapshot, "TRANSIT").orEmpty()
            main.post {
                if (g != gen || routes.size != old.size) return@post
                var changed = 0
                old.forEachIndexed { i, o -> list.firstOrNull { o.transit?.sameWay(it.transit) == true && it.points == o.points }?.let { routes[i] = it; changed++ } }
                DiagLog.post("dir transit refresh rows=${old.size} new times=$changed")
                if (changed > 0) onRoutesChanged()
            }
        }.start()
    }

    /** Apple's routes for the rows (worker thread: NativeCore.plannedRoutes blocks on the network). null = the request failed.
     * Contract: every stop has a point; a later departure counts for Drive and Transit only, like the Now pill. */
    private fun compute(from: Pair<Double, Double>?, stops: List<Stop>, api: String): List<RouteOption>? {
        if (stops.size < 2) return emptyList()
        val points = stops.mapNotNull { s -> if (s.placeId == null) from else if (s.lat != null && s.lon != null) s.lat to s.lon else null }
        if (points.size != stops.size) { DiagLog.post("dir stop without a point"); return null }
        val way = when (api) { "WALK" -> "walk"; "BICYCLE" -> "cycle"; "TRANSIT" -> "transit"; else -> "drive" }
        val now = System.currentTimeMillis()
        val departAt = departAtMs.takeIf { (api == "DRIVE" || api == "TRANSIT") && it > now + 60_000 } ?: 0L
        return try {
            val j = JSONObject(com.iosmaps.core.NativeCore.plannedRoutes(points.flatMap { listOf(it.first, it.second) }.toDoubleArray(), way,
                way == "drive" && avoidTolls, way == "drive" && avoidHighways, RoutePrefs.avoidedTransit(), departAt / 1000.0, now / 1000.0))
            if (j.has("error")) { DiagLog.post("dir apple failed ${j.optString("error").take(200)}"); return null }
            val arr = j.optJSONArray("routes") ?: JSONArray()
            (0 until arr.length()).map { i -> routeOf(arr.getJSONObject(i), from) }
                .also { DiagLog.post("dir apple routes mode=$way n=${it.size} stops=${stops.size - 2} later=${departAt > 0} status=${j.optString("status")} live=${it.count { r -> r.transit?.departures?.live == true }} hills=\"${it.firstOrNull()?.hills}\"") }
        } catch (e: Exception) { DiagLog.post("dir apple failed ${e.javaClass.simpleName} ${e.message}"); null }
    }

    private fun routeOf(r: JSONObject, from: Pair<Double, Double>?): RouteOption {
        val line = r.optJSONArray("polyline") ?: JSONArray(); val steps = r.optJSONArray("steps") ?: JSONArray()
        return RouteOption(
            seconds = r.optLong("expectedTime"),
            meters = r.optDouble("distanceMeters", 0.0).toInt(),
            description = r.optString("name").takeIf { it.isNotBlank() && it != "null" },
            points = List(line.length()) { k -> line.getJSONArray(k).let { it.getDouble(0) to it.getDouble(1) } },
            routeToken = null, userPosition = from,
            steps = List(steps.length()) { k -> steps.getString(k) },
            traffic = com.iosmaps.core.nav.NavModel.trafficOf(r),
            elevation = r.optJSONObject("climb")?.let { c -> c.getJSONArray("samples").let { s -> RouteElevation(List(s.length()) { s.getDouble(it) }, c.getDouble("up"), c.optDouble("low", 0.0), c.optDouble("high", 0.0)) } },
            notes = r.optJSONArray("notes")?.let { a -> List(a.length()) { i -> a.getJSONObject(i).let { RouteNote(it.getDouble("lat"), it.getDouble("lng"), it.optInt("kind"), it.optString("title"), it.optString("text")) } } }.orEmpty(), warnings = r.optJSONArray("warnings")?.let { w -> List(w.length()) { i -> w.getJSONObject(i).let { RouteWarning(it.optString("title"), it.optString("details")) } } }.orEmpty(),
            arrivesAtMs = r.optLong("arrives") * 1000,
            notices = r.optJSONArray("notices")?.let { a -> List(a.length()) { i -> a.getJSONObject(i).let { RouteNotice(it.optString("text"), it.optInt("kind"), it.optBoolean("more")) } } }.orEmpty(), label = r.optString("label"),
            hills = r.optString("hills"), transit = r.optJSONObject("transit")?.let { TransitRoute.of(it) },
        )
    }
}

private val dirBlue = Color(0xFF0A84FF)
private val dirGray get() = MapsAppearance.secondary
private val dirGroup get() = ExtrasProvisional.groupColor // follows dark mode (user 2026-12-04)
private val dirDivider get() = MapsAppearance.divider
private val dirGreen = Color(0xFF34C759)

/** Shared route duration text for the Directions row and native on-map time label; rounding unchanged. */
internal fun durationText(s: Long): String {
    val m = ((s + 30) / 60).coerceAtLeast(1)
    return if (m < 60) "$m min" else "${m / 60} hr ${m % 60} min"
}

/**
 * Purpose: render one complete Directions presentation through the floating glass sheet's exit.
 * Invocation: MainScreen AnimatedVisibility passes live or retained presentation.
 * Contract: displayed values come only from presentation; close disables actions, scroll, text and semantics.
 * Visual: same title, mode pills, stops and route rows; closing no longer empties their content early.
 * Recoverable typed status adds blue Retry below the grey message; exit retains it but disables interaction.
 * Location permission shows Allow location / App settings; no fix also offers Location settings.
 * GO uses the existing Activity Result pattern; returning refreshes alternatives before another trip.
 * Verification: source/syntax review only; real touch/focus/accessibility and rendered acceptance pending.
 */
@Composable
internal fun DirectionsPanel(presentation: DirectionsPresentation, interactive: Boolean, modifier: Modifier) {
    val place = presentation.place
    val context = LocalContext.current
    // Every piece that changes its size does so by itself, all in the same time (dirResize); the panel is as high as its pieces.
    var stepsOf by remember { mutableStateOf<RouteOption?>(null) }
    var advisoriesOf by remember { mutableStateOf<RouteOption?>(null) }
    stepsOf?.let { opened -> val r = presentation.routes.firstOrNull { it.transit?.sameWay(opened.transit) == true } ?: opened   // with its newest times
        r.transit?.let { t -> TransitStepsSheet(t, presentation.stops.lastOrNull()?.name ?: place.name, place.address?.takeIf { presentation.stops.lastOrNull()?.placeId == place.id }) { stepsOf = null } } }
    advisoriesOf?.let { r -> TransitAdvisoriesSheet(r.transit?.incidents ?: r.warnings.map { com.example.applemaps.map.TransitIncident(it.title, null, it.details.ifBlank { null }, null, null, emptyList()) }) { advisoriesOf = null } }
    if (interactive) Directions.openNote?.let { RouteNoteSheet(it) { Directions.openNote = null } }
    val owner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    LaunchedEffect(presentation.mode, interactive, owner) {
        if (interactive && presentation.mode == TravelMode.Transit) owner.lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
            while (true) { kotlinx.coroutines.delay(30_000); Directions.refreshTransit() }
        }
    }
    Column(modifier.then(if (interactive) Modifier else Modifier.clearAndSetSemantics {}).glass(RoundedCornerShape(ChromeGlass.panelCorner), fill = 1f) /* nothing behind shows through (user 2026-11-30); at 0.97 the place card did */.padding(horizontal = 16.dp, vertical = 14.dp)) {
        // directionsTitleRow — "Directions" large bold left, grey X circle right.
        Row(verticalAlignment = Alignment.CenterVertically) {
            BasicText("Directions", Modifier.weight(1f), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
            CircleIconButton(R.drawable.sf_xmark, "Close", { if (interactive) Directions.close() }, iconHeight = 13.dp, size = 36.dp)
        }
        Spacer(Modifier.height(12.dp))
        ModeSegment(presentation.mode, interactive)
        Spacer(Modifier.height(12.dp))
        StopsGroup(presentation, interactive)
        Spacer(Modifier.height(12.dp))
        val withPills = presentation.mode == TravelMode.Drive || presentation.mode == TravelMode.Transit
        val pillsOf = remember { arrayOf(presentation.mode) }; if (withPills) pillsOf[0] = presentation.mode   // the buttons stay as they are while they go
        Unfold(withPills) {
            Row(Modifier.padding(bottom = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                NowPill(interactive)
                if (pillsOf[0] == TravelMode.Transit) PreferPill(interactive) else AvoidPill(interactive)
            }
        }
        Column(Modifier.verticalScroll(rememberScrollState(), enabled = interactive)) {
          Column(Modifier.animateContentSize(dirResize()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            presentation.status.message?.takeUnless { Directions.routesStale && presentation.status == DirectionsStatus.Loading }?.let { BasicText(it, Modifier.padding(start = 4.dp, top = 4.dp, bottom = 4.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = dirGray)) }
            if (presentation.status.canRetry) {
                // directionsRetryAction — blue text below the grey status, full-width 48 dp touch target.
                Box(Modifier.fillMaxWidth().height(48.dp).clickable(enabled = interactive, role = Role.Button) { Directions.retry() }.padding(start = 4.dp), contentAlignment = Alignment.CenterStart) {
                    BasicText("Retry", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, color = dirBlue))
                }
            }
            if (presentation.status == DirectionsStatus.LocationPermission) {
                Box(Modifier.fillMaxWidth().height(48.dp).clickable(enabled = interactive, role = Role.Button) { Directions.requestLocationRecovery() }.padding(start = 4.dp), contentAlignment = Alignment.CenterStart) {
                    BasicText("Allow location", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = dirBlue))
                }
            }
            if (presentation.status == DirectionsStatus.LocationPermission || presentation.status == DirectionsStatus.NoLocation) {
                // locationSettingsAction — blue 48 dp row opens Android's existing permission/location UI.
                Box(Modifier.fillMaxWidth().height(48.dp).clickable(enabled = interactive, role = Role.Button) { Directions.requestLocationRecovery(settings = true) }.padding(start = 4.dp), contentAlignment = Alignment.CenterStart) {
                    BasicText(if (presentation.status == DirectionsStatus.LocationPermission) "App settings" else "Location settings", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = dirBlue))
                }
            }
          }
            val stale = Directions.routesStale
            RouteSlots(presentation.routes, if (stale) Directions.routesMode else presentation.mode, stale) { i, r, mode, current ->
                RouteRow(r, mode = mode, interactive = interactive && !stale && current, selected = i == presentation.selected, onSelect = { if (interactive) Directions.select(i) },
                    onSteps = { stepsOf = r; DiagLog.post("dir steps route=$i") }, onAdvisories = { advisoriesOf = r; DiagLog.post("dir advisories n=${r.transit?.incidents?.size ?: r.warnings.size}") }, onGo = {
                    if (!interactive || Directions.place == null || Directions.mode != presentation.mode || Directions.routes.none { it === r }) return@RouteRow
                    // Purpose: GO hands off this row, not a freshly selected/default alternative.
                    // Contract: stale rows cannot launch; mode/token travel together. Unsupported modes stay
                    // on Directions. Visual: existing GO; Transit explains availability without opening Drive.
                    // Verification: all GO callers reviewed; device navigation acceptance pending.
                    if (presentation.mode == TravelMode.Transit || presentation.mode == TravelMode.Ride) {
                        Toast.makeText(context, "Turn-by-turn navigation isn't available for ${presentation.mode.label}", Toast.LENGTH_LONG).show()
                        return@RouteRow
                    }
                    DiagLog.post("dir go route=$i mode=${Directions.mode.name}")
                    // SDK starts at the phone; omit only the planned origin, preserving every later stop.
                    // Empty ID denotes a coordinate stop; parallel arrays retain the route's original fix.
                    val destinationStops = presentation.stops.drop(1)
                    val last = destinationStops.lastOrNull() ?: return@RouteRow
                    if (Directions.stops.first().placeId != null) Toast.makeText(context, "Navigation starts from your location", Toast.LENGTH_SHORT).show()
                    val lastCoordinates = com.iosmaps.core.SmallIssues.destination(last.lat, last.lon, last.placeId == null,
                        r.userPosition, last.placeId == place.id, place.lat, place.lon)
                    val multi = destinationStops.size > 1
                    Directions.onStartNavigation(NavigationRequest.forGo(last.placeId?.takeUnless(::isCoordinateId), last.name, lastCoordinates, presentation.mode, r.routeToken,
                        if (multi) destinationStops.map { it.placeId?.takeUnless(::isCoordinateId).orEmpty() } else emptyList(),
                        if (multi) destinationStops.map { it.name } else emptyList(),
                        if (multi) destinationStops.map { if (it.placeId == null) r.userPosition?.first ?: Double.NaN else it.lat ?: Double.NaN } else emptyList(),
                        if (multi) destinationStops.map { if (it.placeId == null) r.userPosition?.second ?: Double.NaN else it.lon ?: Double.NaN } else emptyList(),
                        Directions.avoidTolls, Directions.avoidHighways, routeIndex = i))
                })
            }
        }
    }
}

private fun <T> dirResize() = tween<T>(LiveTune.dirResizeMs.coerceAtLeast(0), easing = FastOutSlowInEasing)

/** The rows of the routes, one place for each: a new route fades in over the one before it while the row takes its height, a row that is
 * not needed any more closes. (The iPhone changes them at once; owner 2026-12-30: softly.) [row] gets false for a route on its way out. */
@Composable
private fun RouteSlots(routes: List<RouteOption>, mode: TravelMode, stale: Boolean, row: @Composable (Int, RouteOption, TravelMode, Boolean) -> Unit) {
    val most = remember { intArrayOf(0) }; most[0] = maxOf(most[0], routes.size)
    val pale by androidx.compose.animation.core.animateFloatAsState(if (stale) 0.45f else 1f, tween(180), label = "routePale")
    repeat(most[0]) { i -> key(i) {
        val route = routes.getOrNull(i)
        val last = remember { arrayOfNulls<Pair<RouteOption, TravelMode>>(1) }; if (route != null) last[0] = route to mode
        val open = remember { androidx.compose.animation.core.MutableTransitionState(false) }; open.targetState = route != null
        last[0]?.let { shown ->
            androidx.compose.animation.AnimatedVisibility(open, enter = androidx.compose.animation.fadeIn(dirResize()) + androidx.compose.animation.expandVertically(dirResize()),
                exit = androidx.compose.animation.fadeOut(dirResize()) + androidx.compose.animation.shrinkVertically(dirResize())) {
                androidx.compose.animation.AnimatedContent(shown, contentKey = { (r, _) -> r.transit?.let { t -> t.parts to r.points.size } ?: System.identityHashCode(r) } /* new times of the same way: no fade */, label = "routeRow",
                    transitionSpec = { androidx.compose.animation.ContentTransform(androidx.compose.animation.fadeIn(dirResize()), androidx.compose.animation.fadeOut(dirResize()),
                        sizeTransform = androidx.compose.animation.SizeTransform(clip = false) { _, _ -> dirResize() }) }) { (r, m) ->
                    androidx.compose.foundation.layout.Box(Modifier.padding(bottom = 8.dp).graphicsLayer { alpha = pale }) { row(i, r, m, r === route) }
                }
            }
        }
    } }
}

/**
 * Purpose/Visual: grey mode capsule with a white selected pill, soft shadow and existing 200 ms colour tween.
 * Invocation: DirectionsPanel passes its presentation mode, including during exit.
 * Contract: selection appearance reads the argument; only interactive taps request a live mode change.
 * Foundation selectableGroup/selectable expose mutually exclusive tabs, selected state and disabled exit state;
 * existing icon labels name each tab. Focus alone never changes mode or starts a route request.
 * Verification: source/syntax review; rendered close/reopen and input gating acceptance pending.
 */
// iPhone (UISegmentedControl in UIKit 24B156): the pill swings in with damping 0.85 and response 0.4 s. That curve as an easing over 0.6 s, where it has settled.
private const val PILL_MS = 600
private val pillBounce = androidx.compose.animation.core.Easing { t ->
    val w = 2 * Math.PI / 0.4; val z = 0.85; val wd = w * kotlin.math.sqrt(1 - z * z); val s = PILL_MS / 1000.0 * t
    if (t >= 1f) 1f else (1 - kotlin.math.exp(-z * w * s) * (kotlin.math.cos(wd * s) + z * w / wd * kotlin.math.sin(wd * s))).toFloat()
}

@Composable
private fun ModeSegment(mode: TravelMode, interactive: Boolean) {
    val modes = TravelMode.entries
    val idx = modes.indexOf(mode).coerceAtLeast(0)
    BoxWithConstraints(Modifier.fillMaxWidth().height(50.dp).clip(CircleShape).background(dirGroup).padding(4.dp)) {
        val segW = maxWidth / modes.size
        val pillX by animateDpAsState(segW * idx, tween(PILL_MS, easing = pillBounce), label = "modePill")
        // modeSelectorPill — one white capsule with a soft shadow that SLIDES under the selected mode icon (no per-tab fade).
        Box(Modifier.offset(x = pillX).width(segW).fillMaxHeight()
            .shadow(4.dp, CircleShape, clip = false, ambientColor = Color.Black.copy(alpha = 0.12f), spotColor = Color.Black.copy(alpha = 0.20f))
            .clip(CircleShape).background(MapsAppearance.panel))
        Row(Modifier.fillMaxSize().selectableGroup()) {
            modes.forEach { m ->
                val sel = m == mode
                val tint by animateColorAsState(if (sel) MapsAppearance.foreground else dirGray, tween(200), label = "modeTint")
                Box(
                    Modifier.weight(1f).fillMaxHeight().clip(CircleShape).selectable(selected = sel, enabled = interactive, role = Role.Tab) { Directions.chooseMode(m) },
                    contentAlignment = Alignment.Center,
                ) {
                    Image(painterResource(m.icon), contentDescription = m.label, modifier = Modifier.height(20.dp), colorFilter = ColorFilter.tint(tint))
                }
            }
        }
    }
}

/**
 * stopsGroup — rounded grey group: one row per stop (Your Location = blue arrow circle, last = red pin dot, middle =
 * orange dot), grey connector dots between the icons, three-line drag handle on each stop row (drag up/down to
 * reorder, the dragged row lifts above the others), long-press a row to remove it; last row = blue "Add Stop" (+ mic),
 * which turns into an inline search field with place suggestions under the group.
 * Contract: reads presentation copies through exit; interactive=false cancels gestures and gates mutations.
 * Invocation: DirectionsPanel. Verification: source/syntax only, rendered transition pending.
 */
@Composable
private fun StopsGroup(presentation: DirectionsPresentation, interactive: Boolean) {
    val rowPx = with(LocalDensity.current) { StopProvisional.rowHeight.toPx() }
    var dragIndex by remember { mutableIntStateOf(-1) }
    var dragDy by remember { mutableFloatStateOf(0f) }
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(dirGroup).animateContentSize(dirResize())) {
        val stops = presentation.stops
        stops.forEachIndexed { i, stop ->
            key(stop.uid) {
                val dragging = i == dragIndex
                StopRow(
                    icon = { StopIcon(stop, isLast = i == stops.lastIndex) },
                    text = stop.name, textColor = MapsAppearance.foreground,
                    rowModifier = Modifier
                        .zIndex(if (dragging) 1f else 0f)
                        .graphicsLayer { translationY = if (dragging) dragDy else 0f; shadowElevation = if (dragging) 8f else 0f }
                        .background(if (dragging) MapsAppearance.panel else Color.Transparent)
                        .pointerInput(stop.uid, interactive) { if (interactive) detectTapGestures(onTap = { Directions.beginEditStop(stop.uid) }, onLongPress = { Directions.removeStop(stop.uid) }) }
                        .drawBehind { connectorLine(below = i < stops.lastIndex || presentation.mode == TravelMode.Drive) },
                    handleModifier = Modifier.pointerInput(stop.uid, interactive) {
                        if (interactive) detectDragGestures(
                            onDragStart = { dragIndex = Directions.stops.indexOfFirst { it.uid == stop.uid }; dragDy = 0f },
                            onDrag = { change, amount -> change.consume(); dragDy += amount.y },
                            onDragEnd = {
                                val from = dragIndex
                                val to = (from + (dragDy / rowPx).roundToInt()).coerceIn(0, Directions.stops.lastIndex)
                                dragIndex = -1; dragDy = 0f
                                Directions.moveStop(from, to)
                            },
                            onDragCancel = { dragIndex = -1; dragDy = 0f },
                        )
                    },
                )
                Box(Modifier.fillMaxWidth().padding(start = 54.dp).height(0.5.dp).background(dirDivider))
            }
        }
        if (presentation.mode == TravelMode.Drive) StopRow(
            icon = { Image(painterResource(R.drawable.sf_plus_circle_fill), null, Modifier.size(26.dp), colorFilter = ColorFilter.tint(dirBlue)) },
            text = "Add Stop", textColor = dirBlue, mic = true, showHandle = false, onClick = { if (interactive) Directions.beginAddStop() },
        )
    }
}

/** stopRowTuning — row height (drag step) + connector-line geometry around the 26 dp icon. */
private object StopProvisional {
    val rowHeight = 54.dp
    val iconCenterX = 27.dp // 14 dp row padding + half of the 26 dp icon
    val lineWidth = 3.5.dp
    val lineGap = 5.dp // clear space between an icon edge and the line end
    val lineColor = Color(0x4D3C3C43)
}

/** connectorLine — iOS 26 look (user screenshot 2026-12-01): one solid grey rounded bar from below this row's icon to
 * just above the next row's icon (drawn past this row's bottom, across the 0.5 dp divider). Replaces the old dot pairs. */
private fun androidx.compose.ui.graphics.drawscope.DrawScope.connectorLine(below: Boolean) {
    if (!below) return
    val x = StopProvisional.iconCenterX.toPx(); val w = StopProvisional.lineWidth.toPx()
    val iconBottom = (StopProvisional.rowHeight / 2 + 13.dp).toPx()
    val nextIconTop = (StopProvisional.rowHeight + 0.5.dp + StopProvisional.rowHeight / 2 - 13.dp).toPx()
    val gap = StopProvisional.lineGap.toPx() + w / 2
    drawLine(StopProvisional.lineColor, Offset(x, iconBottom + gap), Offset(x, nextIconTop - gap), strokeWidth = w, cap = androidx.compose.ui.graphics.StrokeCap.Round)
}

/** stopIcon — blue circle + white arrow (Your Location), red circle + white dot (destination), orange circle + white dot (stop). */
@Composable
internal fun StopIcon(stop: Stop, isLast: Boolean) {
    if (stop.placeId == null) {
        Box(Modifier.size(26.dp).clip(CircleShape).background(dirBlue), contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.sf_location_fill), null, Modifier.height(13.dp), colorFilter = ColorFilter.tint(Color.White))
        }
    } else {
        Box(Modifier.size(26.dp).clip(CircleShape).background(if (isLast) Color(0xFFFF3B30) else Color(0xFFFF9500)), contentAlignment = Alignment.Center) {
            Box(Modifier.size(8.dp).clip(CircleShape).background(Color.White))
        }
    }
}

/** Purpose/Visual: Add Stop search row with grey +, text field and grey cancel X.
 * Invocation: StopsGroup, including its retained exit. Contract: close disables editing/cancel and releases focus;
 * reopening requests focus again. Verification: source/syntax only; IME and interrupted exit pending. */
@Composable
private fun StopRow(
    icon: @Composable () -> Unit, text: String, textColor: Color, mic: Boolean = false, onClick: (() -> Unit)? = null,
    showHandle: Boolean = true, rowModifier: Modifier = Modifier, handleModifier: Modifier = Modifier,
) {
    Row(
        rowModifier.fillMaxWidth().height(StopProvisional.rowHeight).then(if (onClick != null) Modifier.clickable(onClick = onClick) else Modifier).padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        icon()
        Spacer(Modifier.width(14.dp))
        BasicText(text, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = textColor))
        if (mic) {
            Image(painterResource(R.drawable.sf_microphone_fill), null, Modifier.height(18.dp), colorFilter = ColorFilter.tint(dirGray))
            Spacer(Modifier.width(16.dp))
        }
        // reorderHandle — three grey lines (line.3.horizontal); drag up/down to reorder (padded touch target).
        if (showHandle) Box(handleModifier.padding(start = 8.dp, top = 12.dp, bottom = 12.dp), contentAlignment = Alignment.Center) {
            Image(painterResource(R.drawable.sf_line_3_horizontal), null, Modifier.height(10.dp), colorFilter = ColorFilter.tint(Color(0x993C3C43)))
        }
    }
}

/** Purpose/Visual: routeRow shows duration, ETA and shared-policy distance, via-description and green GO.
 * Invocation: DirectionsPanel alternatives. Contract: numeric distanceMeters is converted only for display
 * through DistanceUnits; same units/thresholds as the place card. Selection tint/actions unchanged.
 * Verification: source/syntax review; rendered locale and route acceptance pending. */
/** Purpose/Visual: route row's blue selected fill fades over 200 ms, retaining geometry and GO.
 * Invocation: DirectionsPanel selection. Contract: explicit tween changes colour only; callbacks/data unchanged.
 * Verification: source review; Android compilation and rendered selection acceptance pending. */
@Composable
private fun CarRouteRow(r: RouteOption, selected: Boolean, onSelect: () -> Unit, onAdvisories: () -> Unit, onGo: () -> Unit) {
    val fill by animateColorAsState(if (selected) Color(0xFF007AFF) else Color.Transparent, tween(200), label = "routeSelection")   // blue as walk, transit and bike (owner 2026-12-31)
    val main = if (selected) Color.White else MapsAppearance.foreground; val grey = if (selected) Color.White.copy(alpha = 0.85f) else dirGray
    // Rust computes from the selected departure; Android supplies the existing time presentation.
    val eta = java.text.SimpleDateFormat("h:mm a", java.util.Locale.getDefault()).format(java.util.Date(
        com.iosmaps.core.SmallIssues.eta(System.currentTimeMillis(), Directions.departAtMs, r.seconds)))
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(fill)
            .clickable(onClick = onSelect).padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            BasicText(durationText(r.seconds), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 26.sp, fontWeight = FontWeight.Bold, color = main))
            BasicText("$eta ETA · ${DistanceUnits.format(r.meters.toDouble())}", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = grey))
            listOfNotNull(r.label.takeIf { it.isNotEmpty() && r.notices.none { n -> n.text.startsWith(it) } }, r.description?.let { "Via $it" }).joinToString(" · ").takeIf { it.isNotEmpty() }?.let { BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = grey)) }
            RouteNotices(r, grey, if (selected) Color.White else dirBlue, onAdvisories)
        }
        Spacer(Modifier.width(12.dp))
        Box(
            Modifier.size(width = 64.dp, height = 48.dp).clip(RoundedCornerShape(12.dp)).background(dirGreen).clickable(onClick = onGo),
            contentAlignment = Alignment.Center,
        ) { BasicText("GO", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 19.sp, fontWeight = FontWeight.Bold, color = Color.White)) }
    }
}

/** Purpose: add mode-specific cards without changing the existing car card.
 * Invocation: DirectionsPanel's retained presentation. Contract: Drive delegates to the unchanged
 * CarRouteRow body with gated callbacks; stale/closing car rows cannot launch or select. Other modes
 * receive their actual mode and gated callbacks. No inferred driving fallback.
 * Visual: car has the blue selection of the others and a green GO; Walk/Cycle add profiles, Transit has its own card and Steps page (TransitRoutes.kt).
 * Verification: baseline body comparison and syntax checks; rendered acceptance pending. */
@Composable
private fun RouteRow(r: RouteOption, mode: TravelMode, interactive: Boolean, selected: Boolean, onSelect: () -> Unit, onSteps: () -> Unit, onAdvisories: () -> Unit, onGo: () -> Unit) {
    if (r.transit != null) TransitRouteCard(r, r.transit, selected, interactive, onSelect, onSteps, onAdvisories)
    else if (mode == TravelMode.Drive) CarRouteRow(r, selected, { if (interactive) onSelect() }, { if (interactive) onAdvisories() }, { if (interactive) onGo() })
    else ModeRouteCard(r, selected, interactive, onSelect, onAdvisories, onGo)
}

/**
 * Now / Avoid pills — ported from applemaps-consumer-nav ui/DirectionsSheet.kt (NowPill, AvoidPill, AvoidRow, MenuPill;
 * user 2026-12-01 "copied from consumer map on GitHub"), restyled to the iOS 26 screenshot: filled grey capsule (dirGroup),
 * 17 sp label + small down chevron. Dialog pop = consumer AppleEasing.Overshoot cubic (y>1, tween, no physics).
 * Now: Material3 time picker, Leave Now / Set -> Directions.setDeparture (Drive + Transit).
 * Avoid: Tolls / Highways switches -> Directions.setAvoid (Drive only; GO passes them to the
 * Nav SDK fallback RoutingOptions). Verification: compile + source review; on-device look UNVERIFIED.
 */
private val pillOvershoot = androidx.compose.animation.core.CubicBezierEasing(0.25f, 0.1f, 0.25f, 1.3f)
private val pillStandard = androidx.compose.animation.core.CubicBezierEasing(0.25f, 0.1f, 0.25f, 1.0f)

@Composable
private fun DirPill(text: String, interactive: Boolean, onClick: () -> Unit) {
    Row(Modifier.height(40.dp).clip(CircleShape).background(dirGroup).clickable(enabled = interactive, role = Role.Button, onClick = onClick).padding(horizontal = 16.dp),
        verticalAlignment = Alignment.CenterVertically) {
        BasicText(text, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
        Spacer(Modifier.width(6.dp))
        Image(painterResource(R.drawable.sf_chevron_right), null, Modifier.height(11.dp).graphicsLayer { rotationZ = 90f }, colorFilter = ColorFilter.tint(dirGray))
    }
}

/** Shared pop-in dialog shell (consumer: scaleIn 200 ms overshoot from 0.92, scaleOut 150 ms standard). */
@Composable
private fun PillDialog(open: Boolean, onDismiss: () -> Unit, content: @Composable () -> Unit) {
    val vis = remember { androidx.compose.animation.core.MutableTransitionState(false) }
    vis.targetState = open
    if (vis.currentState || vis.targetState) {
        androidx.compose.ui.window.Dialog(onDismissRequest = onDismiss) {
            androidx.compose.animation.AnimatedVisibility(visibleState = vis,
                enter = androidx.compose.animation.scaleIn(tween(200, easing = pillOvershoot), initialScale = 0.92f),
                exit = androidx.compose.animation.scaleOut(tween(150, easing = pillStandard), targetScale = 0.92f)) { content() }
        }
    }
}

@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
@Composable
private fun NowPill(interactive: Boolean) {
    // Reopening retains the selected departure via Rust; Calendar/TimePicker only present and edit its local time.
    var open by remember { mutableStateOf(false) }
    val at = Directions.departAtMs
    val label = if (at == 0L) "Now" else "Depart " + java.text.SimpleDateFormat("h:mm a", java.util.Locale.getDefault()).format(java.util.Date(at))
    DirPill(label, interactive) { open = true }
    PillDialog(open, { open = false }) {
        val now = remember(at, open) { java.util.Calendar.getInstance().apply {
            timeInMillis = com.iosmaps.core.SmallIssues.departure(at, System.currentTimeMillis()) } }
        val state = androidx.compose.runtime.key(at, open) {
            androidx.compose.material3.rememberTimePickerState(now.get(java.util.Calendar.HOUR_OF_DAY), now.get(java.util.Calendar.MINUTE), false) }
        Column(Modifier.clip(RoundedCornerShape(20.dp)).background(MapsAppearance.panel).padding(20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            BasicText("Depart at", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = MapsAppearance.foreground))
            Spacer(Modifier.height(14.dp))
            androidx.compose.material3.TimePicker(state = state)
            Spacer(Modifier.height(8.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                androidx.compose.material3.TextButton(onClick = { Directions.setDeparture(0L); open = false }) { androidx.compose.material3.Text("Leave Now") }
                androidx.compose.material3.TextButton(onClick = {
                    val picked = java.util.Calendar.getInstance().apply {
                        set(java.util.Calendar.HOUR_OF_DAY, state.hour); set(java.util.Calendar.MINUTE, state.minute)
                        set(java.util.Calendar.SECOND, 0); set(java.util.Calendar.MILLISECOND, 0)
                    }
                    if (picked.timeInMillis <= System.currentTimeMillis()) picked.add(java.util.Calendar.DAY_OF_YEAR, 1)
                    Directions.setDeparture(picked.timeInMillis); open = false
                }) { androidx.compose.material3.Text("Set", fontWeight = FontWeight.SemiBold) }
            }
        }
    }
}

@Composable
private fun AvoidPill(interactive: Boolean) {
    var open by remember { mutableStateOf(false) }
    val tolls = Directions.avoidTolls; val highways = Directions.avoidHighways
    val label = when { tolls && highways -> "Avoid: Tolls, Hwys"; tolls -> "Avoid: Tolls"; highways -> "Avoid: Hwys"; else -> "Avoid" }
    DirPill(label, interactive) { open = true }
    PillDialog(open, { open = false }) {
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(if (MapsAppearance.night) MapsAppearance.panel else Color(0xFFF2F2F2)).padding(20.dp)) {
            BasicText("Avoid", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
            Spacer(Modifier.height(16.dp))
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(MapsAppearance.panel)) {
                AvoidRow("Avoid Tolls", tolls) { Directions.setAvoid(it, highways) }
                Box(Modifier.fillMaxWidth().padding(start = 16.dp).height(0.5.dp).background(dirDivider))
                AvoidRow("Avoid Highways", highways) { Directions.setAvoid(tolls, it) }
            }
            Spacer(Modifier.height(16.dp))
            Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.Center) {
                BasicText("Done", Modifier.clip(RoundedCornerShape(8.dp)).clickable { open = false }.padding(horizontal = 20.dp, vertical = 6.dp),
                    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = dirBlue))
            }
        }
    }
}

/** Public transport only: which kinds to use, the switches of Profile > Preferences > Transit. */
@Composable
private fun PreferPill(interactive: Boolean) {
    var open by remember { mutableStateOf(false) }
    val context = LocalContext.current
    DirPill("Prefer", interactive) { open = true }
    PillDialog(open, { open = false }) {
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(if (MapsAppearance.night) MapsAppearance.panel else Color(0xFFF2F2F2)).padding(20.dp)) {
            BasicText("Prefer", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
            Spacer(Modifier.height(16.dp))
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(MapsAppearance.panel)) {
                listOf("Bus" to "t_bus", "Subway & Light Rail" to "t_subway", "Commuter Rail" to "t_rail", "Ferry" to "t_ferry").forEachIndexed { i, (label, key) ->
                    if (i > 0) Box(Modifier.fillMaxWidth().padding(start = 16.dp).height(0.5.dp).background(dirDivider))
                    AvoidRow(label, RoutePrefs.flag(key)) { Directions.setTransit(context, key, it) }
                }
            }
            Spacer(Modifier.height(16.dp))
            Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.Center) {
                BasicText("Done", Modifier.clip(RoundedCornerShape(8.dp)).clickable { open = false }.padding(horizontal = 20.dp, vertical = 6.dp),
                    style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, fontWeight = FontWeight.SemiBold, color = dirBlue))
            }
        }
    }
}

@Composable
private fun AvoidRow(label: String, checked: Boolean, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 12.dp, top = 6.dp, bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        BasicText(label, Modifier.weight(1f), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
        androidx.compose.material3.Switch(checked = checked, onCheckedChange = onChange)
    }
}

/**
 * addStopSheet — iOS 26 "Add Stop" (user screenshot 2026-12-01): slides up over Directions like search. Title + grey X,
 * grey search capsule (magnifier, "Search Maps", mic), then Recents (saved place recents) or live Places suggestions while
 * typing. Tap = Directions.addStop (adds the stop, or replaces the tapped one: beginEditStop), X/Back = endAddStop.
 * Invocation: MainScreen AnimatedVisibility(Directions.addingStop). Verification: compile only; on-device look UNVERIFIED.
 */
@Composable
internal fun AddStopSheet(modifier: Modifier) {
    var text by remember { mutableStateOf("") }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    androidx.activity.compose.BackHandler(enabled = Directions.addingStop) { Directions.endAddStop() }
    Column(modifier.glass(RoundedCornerShape(ChromeGlass.panelCorner), fill = 0.97f).padding(horizontal = 16.dp, vertical = 14.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            BasicText(Directions.stopSheetTitle, Modifier.weight(1f), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = MapsAppearance.foreground))
            CircleIconButton(R.drawable.sf_xmark, "Close", { Directions.endAddStop() }, iconHeight = 13.dp, size = 36.dp)
        }
        Spacer(Modifier.height(12.dp))
        Row(Modifier.fillMaxWidth().height(40.dp).clip(RoundedCornerShape(12.dp)).background(dirGroup).padding(horizontal = 10.dp), verticalAlignment = Alignment.CenterVertically) {
            Image(painterResource(R.drawable.sf_magnifyingglass), null, Modifier.height(16.dp), colorFilter = ColorFilter.tint(dirGray))
            Spacer(Modifier.width(8.dp))
            Box(Modifier.weight(1f)) {
                if (text.isEmpty()) BasicText("Search Maps", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = dirGray))
                BasicTextField(value = text, onValueChange = { text = it; Directions.suggestStops(it) }, singleLine = true,
                    textStyle = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground),
                    cursorBrush = SolidColor(dirBlue), modifier = Modifier.fillMaxWidth().focusRequester(focus))
            }
            Image(painterResource(R.drawable.sf_microphone_fill), null, Modifier.height(18.dp), colorFilter = ColorFilter.tint(dirGray))
        }
        Spacer(Modifier.height(14.dp))
        val rows: List<Triple<PlaceSuggestion, Int, String?>> = if (text.isBlank())
            RecentSearches.items.mapNotNull { e -> e.placeId?.let { Triple(PlaceSuggestion(it, e.label, null, e.label), R.drawable.sf_magnifyingglass, null) } }
        else Directions.stopSuggestions.map { Triple(it, R.drawable.sf_location_fill, it.secondary) }
        // yourLocationRow — blue circle with a white arrow + "Your Location": puts the phone's position back into this stop.
        if (text.isBlank() && Directions.stopSheetOffersLocation) Row(Modifier.fillMaxWidth().padding(bottom = 14.dp).clip(RoundedCornerShape(20.dp)).background(dirGroup)
            .clickable { Directions.pickYourLocation() }.padding(horizontal = 14.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
            StopIcon(Stop("Your Location", null, uid = 0L), isLast = false)
            Spacer(Modifier.width(14.dp))
            BasicText("Your Location", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
        }
        // stopNote — grey status line under the field ("Finding …", "No Results", "Couldn't find …").
        Directions.stopNote?.let { BasicText(it, Modifier.padding(start = 4.dp, bottom = 10.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, color = dirGray)) }
        if (text.isBlank() && rows.isNotEmpty()) {
            BasicText("Recents", Modifier.padding(start = 4.dp, bottom = 8.dp), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, color = dirGray))
        }
        if (rows.isNotEmpty()) Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(dirGroup).verticalScroll(rememberScrollState())) {
            rows.forEachIndexed { i, (sug, icon, sub) ->
                if (i > 0) Box(Modifier.fillMaxWidth().padding(start = 58.dp).height(0.5.dp).background(dirDivider))
                Row(Modifier.fillMaxWidth().clickable { Directions.addStop(sug) }.padding(horizontal = 14.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                    Box(Modifier.size(30.dp).clip(CircleShape).background(Color(0xFF8E8E93)), contentAlignment = Alignment.Center) {
                        Image(painterResource(icon), null, Modifier.height(14.dp), colorFilter = ColorFilter.tint(Color.White))
                    }
                    Spacer(Modifier.width(14.dp))
                    Column(Modifier.weight(1f)) {
                        BasicText(sug.main, maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground))
                        sub?.let { BasicText(it, maxLines = 1, overflow = TextOverflow.Ellipsis, style = TextStyle(fontFamily = MapsTypography.family, fontSize = 14.sp, color = dirGray)) }
                    }
                }
            }
        }
    }
}
