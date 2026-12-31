package com.iosmaps.rea

import android.Manifest
import android.annotation.SuppressLint
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Typeface
import android.location.Location
import android.location.LocationManager
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.view.View
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.layout.onPlaced
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.google.android.gms.common.api.ResolvableApiException
import com.google.android.gms.location.LocationRequest
import com.google.android.gms.location.LocationServices
import com.google.android.gms.location.LocationSettingsRequest
import com.google.android.gms.location.Priority
import com.iosmaps.core.R
import com.iosmaps.core.BuildConfig
import com.iosmaps.rea.coremap.BitmapDescriptor
import com.iosmaps.rea.coremap.BitmapDescriptorFactory
import com.iosmaps.rea.coremap.CameraPosition
import com.iosmaps.rea.coremap.CameraUpdateFactory
import com.iosmaps.rea.coremap.CoreMap as GoogleMap
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.LatLngBounds
import com.iosmaps.rea.coremap.Marker
import com.iosmaps.rea.coremap.MarkerOptions
import com.iosmaps.rea.coremap.Polyline
import com.iosmaps.rea.coremap.PolylineOptions
import kotlin.math.roundToInt
import kotlinx.coroutines.launch

/**
 * ReaActivity — the iOS Maps REA app's home screen controller (search, place cards, pins, favourites, Home/Work, routes,
 * weather, location, map chrome), ported onto iOS Maps Core (owner 2026-12-18: "port the UI search etc from branch
 * claude/5zer-splat-shading"). Source: REA MainActivity.kt of that worktree, INCLUDING its uncommitted changes (owner
 * chose "Include its newest changes"). Core's MainActivity extends this class, hosts the Vulkan map surface, calls
 * [reaCreate] once the surface exists and puts [ReaContent] over the map.
 *
 * Changed from the REA original (everything else is the REA code as written):
 *  - Map: com.iosmaps.rea.coremap.CoreMap (imported under the REA name GoogleMap) instead of Google's map kit. Camera,
 *    pins, lines and taps go to Core (NativeCore flyTo/project/unproject); see CoreMap.kt for what it does not do.
 *  - Removed with Google's Navigation SDK (owner scope: search, place cards, directions; no turn-by-turn): NavigationView,
 *    NavigationSession/NavLayout, renderNav, guidance frame, nav night sensor, prewarm. GO only logs and shows a toast.
 *  - Removed Google-only map features: indoor floor plans, map style JSON (Transit/labels), traffic layer, map colour
 *    scheme, Flyover overlay (Core draws its own Flyover in satellite mode), map snapshots for the glass blur.
 *  - Map Modes: Satellite = Core satellite mode (NativeCore.setSatellite); others = Core's normal map.
 *  - Place flight (placeFlight): the per-frame "camera moved by another animation" check is dropped because Core's
 *    cameraPosition is the frame on screen (one frame behind moveCamera); a finger still cancels the flight.
 * Logging: REA DiagLog lines (iosmaps-map) plus "coremap ..." lines in Core's uploaded log. Status: compile-only;
 * phone UNVERIFIED.
 */
abstract class ReaActivity : ComponentActivity() {
    /** The map surface view (Core's MapSurface); set by MainActivity before [reaCreate]. */
    protected var mapView: View? = null
    protected var googleMap: GoogleMap? = null
    private var browseIdle by mutableStateOf(false)
    private var mapTilesLoaded by mutableStateOf(false)
    private var mapMoving by mutableStateOf(false)
    // GO and camera callbacks share this gate. Rotate during guidance to check that preview ETAs stay hidden.
    private fun isGuiding(trip: com.iosmaps.core.nav.NavTrip.State?) =
        trip != null && trip.trip != 0L && trip.active && !trip.ended
    private val navigating get() = isGuiding(com.iosmaps.core.nav.NavTrip.state.value)
    private val mainHandler = android.os.Handler(android.os.Looper.getMainLooper())
    private var boundsSettle: Runnable? = null
    private var mapMode by mutableStateOf(MapMode.Explore)
    private var pannedResults = false
    private var trafficOn by mutableStateOf(false)
    private var labelsOn by mutableStateOf(true)
    private var locationState by mutableStateOf(LocationState.Off)
    private var weather by mutableStateOf<WeatherNow?>(null)
    private var weatherAt: LatLng? = null
    private var weatherGeneration = 0L
    private var weatherDisposed = false
    private val userPositionCache by lazy { UserPositionCache(applicationContext) }
    private val userDot by lazy { UserDot(this, ::onUserFix) }
    private var centreOnNextFix = false   // the location button was pressed before there was a position: go there when the dot has one
    private var askingForLocation = false
    private var centreAfterSettings = false
    private val cachedUserProvider: () -> Pair<Double, Double>? = { userPositionCache.position }
    private val directionsLocationOwner = Any()
    private var returningFromLocationSettings = false
    private var resultPinMotion: ResultPinMotion? = null
    private var markedPinsChanged: (() -> Unit)? = null
    private data class RouteLabelIcon(val image: BitmapDescriptor, val width: Int, val height: Int)
    private data class RouteLabelTag(val route: RouteOption)
    private inner class RouteVisual(var route: RouteOption, val points: List<LatLng>, val casing: Polyline, val stroke: Polyline,
        val labelText: String, val transit: TransitRouteLine? = null /* drawn instead of casing and stroke, only while selected */, var notes: RouteNoteMarkers? = null /* stairs, only while selected */, var label: Marker? = null, var labelSelected: Boolean? = null) {
        val normalLabel by lazy { routeLabelIcon(labelText, false) }
        val selectedLabel by lazy { routeLabelIcon(labelText, true) }
    }
    private val routeLabelCache = HashMap<String, RouteLabelIcon>()
    private var routeLabelKey: List<Any?>? = null
    private val routeLines = mutableListOf<RouteVisual>()
    private var routesHidden = false
    private val routeMotion = RouteLineMotion { alpha -> routeLines.forEach { it.label?.alpha = alpha } }
    private var routeMotionToken = 0L
    private var styledRoute = -1
    private var routeFitPending = false
    private var routeFitSeq = 0
    private var routeFitInFlight = 0
    private var lastBottomInsetPx = 0
    private var directionsPanelBounds: Rect? = null
    private var leadingControlBounds: Rect? = null
    private var appliedMapPadding: List<Int>? = null

    private val locationPermission = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { r ->
        DiagLog.post("location permission result=$r")
        userPositionCache.refreshPermission()
        if (r.values.any { it }) onLocationTap()
    }

    /** Answer of the system's own "turn on location" window (askForLocation). */
    private val locationSwitchedOn = registerForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) { r ->
        askingForLocation = false
        DiagLog.post("location prompt answer ok=${r.resultCode == RESULT_OK} on=${locationIsOn()}")
        if (r.resultCode == RESULT_OK || locationIsOn()) { userPositionCache.refreshPermission(); centerOnUser() }
    }

    /** REA onCreate work (logging, stores, Directions binding) — call from onCreate before setContent. */
    protected fun reaInit() {
        DiagLog.enabled = BuildConfig.DIAG && getSharedPreferences("diag", MODE_PRIVATE).getBoolean("enabled", true)
        DiagLog.init(this); Outbox.kick(this)
        MapModeArt.preload(resources)
        // Owner 2026-12-18 "port it in a way that doesn't slow down": the REA app started a whole-app system trace,
        // Java method sampling and an always-on frame tracer at every launch. Here they only run when switched on
        // (hold the 3D button: MapChromeState.onPitchLongPress below).
        DiagLog.post("onCreate (iOS Maps Core host)")
        CrashTrace.install(this)
        MapsAppearance.load(this)
        BlurPreferences.load(this)
        DevFlags.load(this); RecentSearches.load(this); PlaceSearch.init(this)
        RoutePrefs.load(this)
        FavouritePlaces.load(this)
        PlaceSearch.loadMarked(this)
        HomeWorkPlaces.load(this)
        PlaceCollections.load(this)
        bindDirectionsLocation()
        Directions.onStartNavigation = { request -> startTrip(request) }
    }

    /** The map is ready: same wiring the REA app did in getMapAsync. */
    protected fun reaMapReady(map: GoogleMap) {
        DiagLog.post("core mapReady")
        googleMap = map
        map.setOnCameraMoveStartedListener { reason ->
            mapMoving = true
            JankTrace.state("camera", when (reason) { GoogleMap.OnCameraMoveStartedListener.REASON_GESTURE -> "gesture"; GoogleMap.OnCameraMoveStartedListener.REASON_API_ANIMATION -> "api"; else -> "dev" })
            if (reason == GoogleMap.OnCameraMoveStartedListener.REASON_GESTURE) cancelPlaceFlight("gesture")
            if (reason == GoogleMap.OnCameraMoveStartedListener.REASON_GESTURE && PlaceSearch.results.isNotEmpty()) { MapChromeState.showSearchHere = true; pannedResults = true }
            if (reason == GoogleMap.OnCameraMoveStartedListener.REASON_GESTURE) centreOnNextFix = false   // moved by hand: stay there
            if (reason == GoogleMap.OnCameraMoveStartedListener.REASON_GESTURE && locationState != LocationState.Off) {
                locationState = LocationState.Off
                MapChromeState.showRecenter = true
                DiagLog.post("location state -> Off (user panned)")
            }
        }
        applyMapMode()
        if (hasLocationPermission()) enableMyLocation()
        startOnUser(map)
        map.setOnCameraIdleListener {
            mapMoving = false
            JankTrace.clear("camera")
            if (placeFlight != null) return@setOnCameraIdleListener
            refreshWeather(map.cameraPosition.target); publishCamera(map)
            if (pannedResults) {
                pannedResults = false
                if (LiveTune.searchAreaAuto && PlaceSearch.results.isNotEmpty() && PlaceSearch.selectedId == null) {
                    DiagLog.post("search area auto-refresh"); MapChromeState.showSearchHere = false; PlaceSearch.searchHere()
                }
            }
            updateRouteLabels(map)
            if (PlaceSearch.selectedId == null) PlaceSearch.userProvider()?.let { (lat, lon) -> LookAroundState.prefetch(lat, lon) }
        }
        // The compass and the scale bar follow at half the map's rate on a 90 Hz screen (heat, owner 2026-12-25): every change makes Android draw the
        // window over the map again. The camera's resting place is always published in full above.
        map.setOnCameraMoveListener {
            val now = android.os.SystemClock.uptimeMillis()
            if (now - chromeAt >= 14) { chromeAt = now; publishCamera(map, moving = true) }
        }
        wireMapChrome(map)
        wirePlaceSearch(map)
        Directions.onRoutesChanged = { drawRoutes(map) }
        Directions.onNoteChanged = { updateRouteLabels(map) }
        Directions.onShowArea = { a -> showStep(map, a) }
        drawRoutes(map, viewportChanged = true)
        map.setOnPolylineClickListener { pl -> (pl.tag as? Int)?.let { Directions.select(it) } }
        map.setOnMapLoadedCallback { DiagLog.post("core map loaded (first frame)"); mapTilesLoaded = true }
        mapView?.addOnLayoutChangeListener { _, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom ->
            if (left != oldLeft || top != oldTop || right != oldRight || bottom != oldBottom) googleMap?.let { drawRoutes(it, viewportChanged = true) }
        }
        MapFloors.onChosen = { if (locationState != LocationState.Off) { locationState = LocationState.Off; MapChromeState.showRecenter = true } }
        lifecycleScope.launch { repeatOnLifecycle(Lifecycle.State.STARTED) { MapFloors.watch() } }
        lifecycleScope.launch { repeatOnLifecycle(Lifecycle.State.STARTED) {
            snapshotFlow { MapsAppearance.mode to MapsAppearance.systemNight }.collect { applyAppearance() }
        } }
        runMapLink()
    }

    // Apple Maps links (MapLinks.kt; owner 2026-12-25). A link that starts the app waits here until the map is ready.
    private var pendingLink: MapLinks.Link? = null
    private var pendingLinkText: String? = null
    private var linkSeq = 0
    /** Save only an unconsumed incoming URL. Recreation reparses it before the map-ready dispatch. */
    override fun onSaveInstanceState(outState: android.os.Bundle) {
        outState.putString("pending-map-link", pendingLinkText)
        super.onSaveInstanceState(outState)
    }
    protected fun restoreMapLink(saved: android.os.Bundle?, incoming: Intent?) {
        if (saved == null) openMapLink(incoming)
        else saved.getString("pending-map-link")?.let { openMapLink(Intent(Intent.ACTION_VIEW, android.net.Uri.parse(it))) }
    }
    /** A tapped maps.apple.com / maps.apple / maps: link, or text with such a link shared to the app. Other intents are ignored. */
    protected fun openMapLink(intent: Intent?) {
        val shared = intent?.action == Intent.ACTION_SEND
        val text = when (intent?.action) {
            Intent.ACTION_SEND -> MapLinks.find(intent.getStringExtra(Intent.EXTRA_TEXT))
            Intent.ACTION_VIEW -> intent.dataString
            else -> null
        }
        if (text == null) { if (shared) linkNote("There is no Apple Maps link in that text"); return }
        pendingLinkText = text; pendingLink = null
        Directions.cancelLinked()
        val seq = ++linkSeq
        Thread({
            val short = MapLinks.isShort(text)
            val link = (if (short) MapLinks.expand(text) else text)?.let { MapLinks.parse(it) }
            mainHandler.post {
                if (seq != linkSeq || isDestroyed) return@post
                DiagLog.post("map link shared=$shared short=$short kind=${link?.action?.javaClass?.simpleName} map=${link?.map}")   // never what is in it
                if (link == null) { pendingLinkText = null; linkNote("Couldn't open this link") } else { pendingLink = link; runMapLink() }
            }
        }, "map-link").start()
    }
    private fun linkNote(text: String) = Toast.makeText(this, text, Toast.LENGTH_SHORT).show()
    private fun runMapLink() {
        val map = googleMap ?: return; val link = pendingLink ?: return
        pendingLink = null; pendingLinkText = null
        if (navigating) { linkNote("End the route first to open a link"); return }
        if (Directions.place != null) Directions.close()
        centreOnNextFix = false; cancelPlaceFlight("link")
        when (link.map) { "explore" -> MapMode.Explore; "driving" -> MapMode.Driving; "transit" -> MapMode.Transit; "satellite", "hybrid" -> MapMode.Satellite; else -> null }
            ?.let { mapMode = it; if (it == MapMode.Driving) trafficOn = true; applyMapMode() }
        when (val a = link.action) {
            is MapLinks.Home -> Unit
            is MapLinks.MyLocation -> onLocationTap()
            is MapLinks.Place -> PlaceSearch.openLinked(this, a.spot, a.name)
            is MapLinks.Search -> {
                if (a.center != null) showLinkArea(map, a.center, a.latSpan, a.lonSpan)
                PlaceSearch.search(a.query, around = a.center?.let { c ->
                    val la = (a.latSpan ?: .05) / 2; val lo = (a.lonSpan ?: .05) / 2
                    AppleSearch.Region(c.lat - la, c.lon - lo, c.lat + la, c.lon + lo) })
            }
            is MapLinks.Trip -> Directions.openLinked(a.stops, a.mode) { linkNote("Couldn't find a place in this link") }
            // OURS: the height of the picture seen from `distance` metres, at a view angle of 30 degrees; Apple's page does not give the angle.
            is MapLinks.Frame -> showLinkArea(map, a.center, a.latSpan ?: a.distance?.let { it * .536 / 111320 }, a.lonSpan, a.zoom, a.heading, a.pitch)
        }
    }
    /** Puts the map where a link says; what the link leaves out stays as it is. */
    private fun showLinkArea(map: GoogleMap, center: MapLinks.Point?, latSpan: Double?, lonSpan: Double?, zoom: Double? = null, heading: Double? = null, pitch: Double? = null) {
        val now = map.cameraPosition; val at = center?.let { LatLng(it.lat, it.lon) } ?: now.target
        val size = resources.displayMetrics; val high = size.heightPixels / size.density; val wide = size.widthPixels / size.density
        fun log2(v: Double) = kotlin.math.ln(v) / kotlin.math.ln(2.0)
        val fits = listOfNotNull(latSpan?.let { log2(high * kotlin.math.cos(Math.toRadians(at.latitude)) * 360 / (256 * it)) }, lonSpan?.let { log2(wide * 360 / (256 * it)) })
        val z = zoom?.minus(1) ?: fits.minOrNull() ?: if (center != null) 14.0 else now.zoom.toDouble()   // the iPhone's z=N is our N-1 (measured 2026-12-21)
        locationState = LocationState.Off; MapChromeState.showRecenter = true
        val orientation = com.iosmaps.core.SmallIssues.orientation(heading, pitch, now.bearing, now.tilt)
        map.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition(at, z.toFloat().coerceIn(2f, 20f), orientation[1].toFloat(), orientation[0].toFloat())))
    }

    /** The REA home screen over the map (REA setContent minus the Navigation SDK parts). */
    @Composable
    protected fun ReaContent() {
        androidx.compose.material3.MaterialTheme(colorScheme = if (MapsAppearance.night)
            androidx.compose.material3.darkColorScheme() else androidx.compose.material3.lightColorScheme()) {
            val dbgBorn = remember { System.nanoTime() }
            val dbgOnce = remember { booleanArrayOf(false) }
            Box(Modifier.fillMaxSize().dbgMeasure("MainScreen").dbgDraw("MainScreen").onPlaced { if (!dbgOnce[0]) { dbgOnce[0] = true; FrameTrace.mark("MainScreen compose->first placed ${(System.nanoTime() - dbgBorn) / 1_000_000}ms") } }) {
                // Live trip (Directions GO): the nav screen replaces the browse chrome until End Route.
                val trip = com.iosmaps.core.nav.NavTrip.state.collectAsState().value
                val navigating = isGuiding(trip)
                // Recovery uses the existing dialog and GO permission path, after explicit user acceptance.
                // An existing navigation service owns an active trip across Activity recreation.
                var resume by remember { mutableStateOf(if (com.iosmaps.core.nav.NavService.running || pendingLinkText != null) null else com.iosmaps.core.nav.NavTrip.savedTrip(this@ReaActivity)) }
                if (!navigating) resume?.let { saved ->
                    CollectionDialog("Resume Route to ${saved.name}", { resume = null }) {
                        CollectionAction("Resume Route") {
                            val mode = when (saved.transport) { 1 -> TravelMode.Walk; 2 -> TravelMode.Cycle; else -> TravelMode.Drive }
                            val settings = getSharedPreferences(com.iosmaps.core.nav.NavTrip.SETTINGS, MODE_PRIVATE)
                            startTrip(NavigationRequest.forGo(null, saved.name, saved.lat to saved.lng, mode, null,
                                emptyList(), emptyList(), emptyList(), emptyList(),
                                settings.getBoolean(com.iosmaps.core.nav.NavTrip.KEY_AVOID_TOLLS, false),
                                settings.getBoolean(com.iosmaps.core.nav.NavTrip.KEY_AVOID_HIGHWAYS, false)), saved.stepsOnly)
                            if (hasLocationPermission()) resume = null
                        }
                        CollectionAction("Discard Route") { com.iosmaps.core.nav.NavTrip.clearSavedTrip(this@ReaActivity); resume = null }
                        CollectionAction("Later") { resume = null }
                    }
                }
                // Preview strokes and ETA bubbles must yield to the depth-tested navigation layer.
                androidx.compose.runtime.LaunchedEffect(navigating) {
                    userDot.hidden = navigating   // turn-by-turn draws its own car
                    if (navigating) { MapLine.close(); MapIncident.close() }
                    if (navigating || routesHidden) googleMap?.let { drawRoutes(it) }
                }
                // Traffic: on during a drive or a ride, never on foot (iOS), else what Map Modes says.
                val rideTraffic = navigating && trip?.transport != 1
                androidx.compose.runtime.LaunchedEffect(navigating, rideTraffic) {
                    com.iosmaps.core.NativeCore.setTraffic(if (navigating) rideTraffic && getSharedPreferences(com.iosmaps.core.nav.NavTrip.SETTINGS, MODE_PRIVATE)
                        .getBoolean(com.iosmaps.core.nav.NavTrip.KEY_TRAFFIC, true) else trafficOn)
                }
                if (navigating) com.iosmaps.core.nav.NavScreen(onEnd = { Directions.navigationReturned() })
                else DbgCompose("MainScreen") { MainScreen(
                    mapMode = mapMode,
                    locationState = locationState,
                    onMapModeSelected = { mapMode = it; if (it == MapMode.Driving) trafficOn = true; applyMapMode() },
                    onLocationTap = ::onLocationTap,
                    weather = weather,
                    onInteractionIdle = { browseIdle = it },
                    onDirectionsBounds = { bounds ->
                        if (bounds != directionsPanelBounds) {
                            directionsPanelBounds = bounds
                            boundsSettle?.let { mainHandler.removeCallbacks(it) }
                            boundsSettle = Runnable { DiagLog.post("DBG/dir bounds settled"); googleMap?.let { drawRoutes(it, viewportChanged = true) } }.also { mainHandler.postDelayed(it, LiveTune.dirBoundsSettleMs) }
                        }
                    },
                    onMapLeadingBounds = { bounds ->
                        if (bounds.right != leadingControlBounds?.right) {
                            leadingControlBounds = bounds
                            if (Directions.place == null && directionsPanelBounds == null) googleMap?.let { drawRoutes(it) }
                        }
                    },
                    trafficOn = trafficOn,
                    labelsOn = labelsOn,
                    onTrafficChange = { trafficOn = it; applyMapMode() },
                    onLabelsChange = { labelsOn = it; applyMapMode() },
                    onMapBottomInset = { dp ->
                        val d = resources.displayMetrics.density
                        lastBottomInsetPx = (dp * d).toInt()
                        if (Directions.place == null && directionsPanelBounds == null) googleMap?.let { applyMapPadding(it, homeLeadingInset(), 0, 0, lastBottomInsetPx) }
                    },
                ) {}
                    MapLineCard(Modifier.align(androidx.compose.ui.Alignment.BottomCenter))
                    MapIncidentCard(Modifier.align(androidx.compose.ui.Alignment.BottomCenter)) }
            }
        }
    }

    /** Map Modes -> iOS Maps Core: Satellite = Core satellite imagery; Explore/Transit/Driving = Core's normal map
     *  with Apple's live traffic lines when the Traffic switch is on, and the train and bus lines in Transit (the map under them does not get paler as on iOS yet; the Labels switch has no Core equivalent yet). */
    private fun applyMapMode() {
        val map = googleMap ?: return
        com.iosmaps.core.NativeCore.setSatellite(mapMode == MapMode.Satellite)
        map.mapType = if (mapMode == MapMode.Satellite) GoogleMap.MAP_TYPE_SATELLITE else GoogleMap.MAP_TYPE_NORMAL
        com.iosmaps.core.NativeCore.setTraffic(trafficOn)
        com.iosmaps.core.NativeCore.setTransit(mapMode == MapMode.Transit)
        if (mapMode != MapMode.Transit) MapLine.close()
        if (!trafficOn || mapMode == MapMode.Satellite) MapIncident.close()
        map.isTrafficEnabled = trafficOn
        applyAppearance()
        DiagLog.post("applyMapMode ${mapMode.name} satellite=${mapMode == MapMode.Satellite} traffic=$trafficOn labels=$labelsOn(no core switch)")
    }

    /** Profile appearance: the REA chrome follows MapsAppearance; Core's map has no dark style yet (stays light). */
    private fun applyAppearance() {
        MapsAppearance.navigationNight = null
    }

    // placeFlight — far-place camera flight (REA LiveTune.placeFlyArc, van Wijk & Nuij 2003 path, port of MapLibre flyTo).
    private var placeFlight: android.animation.TimeAnimator? = null
    private fun cancelPlaceFlight(why: String) {
        val a = placeFlight ?: return
        placeFlight = null; a.cancel(); JankTrace.clear("flight"); DiagLog.post("camera flight cancel why=$why")
    }
    /** The camera for one place: Apple's area for it (a shop, a park, a city), the close indoor zoom for a row of an airport list, the zoom the
     *  map has for a place tapped on it, else 16 (saved places and dropped pins have no area). */
    private fun flyToPlace(map: GoogleMap, p: PlaceResult, label: String) {
        val tapped = PlaceSearch.tappedOnMap == p.id
        PlaceSearch.tappedOnMap = null
        val at = LatLng(p.lat, p.lon); val area = p.area
        DiagLog.post("camera place $label airport=${isAirportRowId(p.id)} tapped=$tapped area=${area != null}")
        when {
            isAirportRowId(p.id) -> flyCameraTo(map, at, LiveTune.indoorPlaceZoom, label)
            tapped -> flyCameraTo(map, at, map.cameraPosition.zoom, label)
            area != null -> map.fit(LatLngBounds(LatLng(area.south, area.west), LatLng(area.north, area.east))).let { (centre, zoom) -> flyCameraTo(map, centre, zoom, label) }
            else -> flyCameraTo(map, at, 16f, label)
        }
    }
    private fun flyCameraTo(map: GoogleMap, dest: LatLng, z1: Float, label: String) {
        cancelPlaceFlight("new fly")
        val start = map.cameraPosition
        val d = FloatArray(1); android.location.Location.distanceBetween(start.target.latitude, start.target.longitude, dest.latitude, dest.longitude, d)
        if (!LiveTune.placeFlyArc || d[0] / 1000f < LiveTune.placeFlyArcMinKm) {
            DiagLog.post("camera fly $label dist=${(d[0] / 1000).toInt()}km ms=${LiveTune.placeFlyMs} ease")
            map.animateCamera(CameraUpdateFactory.newLatLngZoom(dest, z1), LiveTune.placeFlyMs, null); return
        }
        fun mx(lon: Double) = (lon + 180.0) / 360.0
        fun my(lat: Double) = 0.5 - kotlin.math.ln(kotlin.math.tan(Math.PI / 4 + Math.toRadians(lat) / 2)) / (2 * Math.PI)
        val z0 = start.zoom.toDouble()
        val w0World = 256.0 * Math.pow(2.0, z0)
        val x0 = mx(start.target.longitude); val y0 = my(start.target.latitude)
        var dx = mx(dest.longitude) - x0; if (dx > 0.5) dx -= 1.0; if (dx < -0.5) dx += 1.0
        val dy = my(dest.latitude) - y0
        val dm = resources.displayMetrics
        val w0 = maxOf(dm.widthPixels, dm.heightPixels) / dm.density.toDouble()
        val scale = Math.pow(2.0, z1 - z0); val w1 = w0 / scale
        val u1 = kotlin.math.hypot(dx, dy) * w0World
        val rho = LiveTune.placeFlyCurve.toDouble(); val rho2 = rho * rho
        fun zoomOutFactor(descent: Boolean): Double {
            val b = (w1 * w1 - w0 * w0 + (if (descent) -1 else 1) * rho2 * rho2 * u1 * u1) / (2 * (if (descent) w1 else w0) * rho2 * u1)
            return kotlin.math.ln(kotlin.math.sqrt(b * b + 1) - b)
        }
        val r0 = zoomOutFactor(false)
        val sTotal = (zoomOutFactor(true) - r0) / rho
        if (u1 < 1e-6 || !sTotal.isFinite()) { map.animateCamera(CameraUpdateFactory.newLatLngZoom(dest, z1), LiveTune.placeFlyMs, null); return }
        fun w(s: Double) = kotlin.math.cosh(r0) / kotlin.math.cosh(r0 + rho * s)
        fun u(s: Double) = w0 * ((kotlin.math.cosh(r0) * kotlin.math.tanh(r0 + rho * s) - kotlin.math.sinh(r0)) / rho2) / u1
        val durMs = (1000.0 * sTotal / LiveTune.placeFlySpeed).toLong().coerceIn(LiveTune.placeFlyMinMs, LiveTune.placeFlyMaxMs)
        val ease = android.view.animation.PathInterpolator(0.25f, 0.1f, 0.25f, 1f)
        val minZ = map.minZoomLevel.toDouble()
        val shortSide = minOf(dm.widthPixels, dm.heightPixels) / dm.density.toDouble()
        val wPeak = maxOf(w0, w1, u1 * LiveTune.placeFlyFitMargin * w0 / shortSide)
        val zPeak = (z0 - kotlin.math.ln(wPeak / w0) / kotlin.math.ln(2.0)).coerceAtLeast(minZ)
        val outZ = z0 - zPeak; val inZ = z1 - zPeak
        val tp = if (outZ + inZ > 1e-6) outZ / (outZ + inZ) else 0.5
        val panA = tp * LiveTune.placeFlyPanStart; val panB = tp + (1 - tp) * LiveTune.placeFlyPanEnd
        fun sm(x: Double): Double { val c = x.coerceIn(0.0, 1.0); return c * c * (3 - 2 * c) }
        val fit = LiveTune.placeFlyFitRoute
        DiagLog.post("camera flight $label dist=${(d[0] / 1000).toInt()}km z ${"%.1f".format(z0)}->$z1 S=${"%.2f".format(sTotal)} ms=$durMs fit=$fit peakZ=${"%.1f".format(zPeak)}")
        val anim = android.animation.TimeAnimator()
        anim.setTimeListener { a, total, _ ->
            if (placeFlight !== a) return@setTimeListener
            val k = ease.getInterpolation((total.toFloat() / durMs).coerceIn(0f, 1f)).toDouble()
            val done = total >= durMs
            val s = k * sTotal
            val t = (total.toDouble() / durMs).coerceIn(0.0, 1.0)
            val zoom = when {
                done -> z1.toDouble()
                fit -> if (t < tp) z0 - outZ * sm(t / tp) else zPeak + inZ * sm((t - tp) / (1 - tp))
                else -> (z0 + kotlin.math.ln(1.0 / w(s)) / kotlin.math.ln(2.0)).coerceAtLeast(minZ)
            }
            val f = if (done) 1.0 else if (fit) sm((t - panA) / (panB - panA)) else u(s)
            var nx = x0 + dx * f; nx -= kotlin.math.floor(nx)
            val ny = y0 + dy * f
            val lat = if (done) dest.latitude else Math.toDegrees(kotlin.math.atan(kotlin.math.sinh(Math.PI * (1 - 2 * ny))))
            val lon = if (done) dest.longitude else nx * 360.0 - 180.0
            if (done) placeFlight = null
            map.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition(LatLng(lat, lon), zoom.toFloat(), start.tilt, start.bearing)))
            if (done) { a.cancel(); JankTrace.clear("flight"); DiagLog.post("camera flight end ms=$total") }
        }
        placeFlight = anim
        JankTrace.state("flight", label)
        anim.start()
    }

    private fun wireFavouriteMarkers(map: GoogleMap) {
        val shown = HashMap<String, Marker>()
        val icon by lazy { favouriteStarIcon() }
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                snapshotFlow { if (LiveTune.favouriteMapStars) FavouritePlaces.items.toList() else emptyList() }.collect { favs ->
                    val ids = favs.map { it.id }.toSet()
                    shown.keys.filter { it !in ids }.forEach { shown.remove(it)?.remove() }
                    favs.filter { it.id !in shown }.forEach { p ->
                        map.addMarker(MarkerOptions().position(LatLng(p.lat, p.lon)).anchor(0.5f, 0.5f).icon(icon)
                            .zIndex(-1f).title(p.name)).let { m -> m.tag = p; shown[p.id] = m }
                    }
                    DiagLog.post("favourite stars shown=${shown.size}")
                }
            }
        }
    }

    /** Home and Work on the map as in Apple Maps (seen there 2026-12-28, its zoom = ours + 1): nothing when far out, a small dot from 14.6, the round icon,
     * as large as the other places' icons, from 16. While its card is open its pin stands there instead. */
    private fun wireHomeWorkMarkers(map: GoogleMap) {
        val shown = ArrayList<Pair<String, Marker>>()
        fun stepOf(zoom: Float) = if (zoom < LiveTune.homeWorkDotZoom) 0 else if (zoom < LiveTune.homeWorkIconZoom) 1 else 2
        var step = stepOf(map.cameraPosition.zoom)
        fun look(m: Marker, slot: String) {
            m.isVisible = step > 0 && (m.tag as? PlaceResult)?.id != PlaceSearch.selectedId
            if (step > 0) m.setIcon(homeWorkIcon(slot, step == 1))
        }
        homeWorkZoom = { zoom ->
            val now = stepOf(zoom)
            if (now != step) { step = now; shown.forEach { (slot, m) -> look(m, slot) }; if (shown.isNotEmpty()) DiagLog.post("home/work markers step=$now zoom=$zoom") }
        }
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                snapshotFlow { HomeWorkPlaces.home to HomeWorkPlaces.work }.collect { (home, work) ->
                    shown.forEach { it.second.remove() }; shown.clear()
                    listOfNotNull(home?.let { "home" to it }, work?.let { "work" to it }).forEach { (slot, p) ->
                        val name = if (slot == "home") "Home" else "Work"
                        map.addMarker(MarkerOptions().position(LatLng(p.lat, p.lon)).anchor(0.5f, 0.5f).icon(homeWorkIcon(slot, false))
                            .zIndex(-0.5f).title(name)).let { m -> m.tag = p.copy(name = name, address = p.address ?: p.name); shown += slot to m; look(m, slot) }
                    }
                    DiagLog.post("home/work markers shown=${shown.size} step=$step")
                }
            }
        }
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) { snapshotFlow { PlaceSearch.selectedId }.collect { shown.forEach { (slot, m) -> look(m, slot) } } }
        }
    }
    private var homeWorkZoom: (Float) -> Unit = {}
    private val homeWorkIcons = HashMap<String, BitmapDescriptor>()

    private fun homeWorkIcon(slot: String, dot: Boolean): BitmapDescriptor = homeWorkIcons.getOrPut("$slot $dot ${LiveTune.homeWorkMarkerDp}") {
        val d = resources.displayMetrics.density
        BitmapDescriptorFactory.fromBitmap(PinDiscs.saved(resources, slot, ((if (dot) 6f else LiveTune.homeWorkMarkerDp) * d).roundToInt().coerceAtLeast(8), d, !dot))
    }

    private fun favouriteStarIcon(): BitmapDescriptor {
        val d = resources.displayMetrics.density
        val px = (LiveTune.favouriteMarkerDp * d).roundToInt().coerceAtLeast(8)
        val bmp = Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp); val r = px / 2f
        val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.color = android.graphics.Color.WHITE; c.drawCircle(r, r, r, paint)
        paint.color = android.graphics.Color.rgb(0xFF, 0xCC, 0x00); c.drawCircle(r, r, r - 1.5f * d, paint)
        ContextCompat.getDrawable(this, R.drawable.sf_star_fill)?.let { star ->
            val inset = (px * 0.24f).roundToInt()
            star.setBounds(inset, inset, px - inset, px - inset)
            star.setTint(android.graphics.Color.WHITE); star.draw(c)
        }
        return BitmapDescriptorFactory.fromBitmap(bmp)
    }

    private fun wirePlaceSearch(map: GoogleMap) {
        resultPinMotion?.close()
        val pins = ResultPinMotion(map, resources.displayMetrics.density, resources).also { resultPinMotion = it }
        val dismissedPinIds = mutableSetOf<String>()
        fun showPins(places: List<PlaceResult> = PlaceSearch.results.toList(), onPublished: () -> Unit = {}) {
            pins.show(places.filterNot { isMarkedId(it.id) || it.id in dismissedPinIds } + listOfNotNull(PlaceSearch.markedPlace), onPublished)
        }
        val refreshMarkedPins: () -> Unit = { showPins() }
        markedPinsChanged = refreshMarkedPins
        PlaceSearch.onMarkedChanged = refreshMarkedPins
        PlaceSearch.areaProvider = {
            map.projection.visibleRegion.latLngBounds.let { b -> doubleArrayOf(b.southwest.latitude, b.southwest.longitude, b.northeast.latitude, b.northeast.longitude) }
        }
        PlaceSearch.biasProvider = {
            map.cameraPosition.target.takeUnless { it.latitude == 0.0 && it.longitude == 0.0 }?.let { it.latitude to it.longitude }
        }
        PlaceSearch.onCleared = { dismissedPinIds.clear(); showPins(emptyList()) }
        PlaceSearch.onPlaceDeselected = { id ->
            if (!isMarkedId(id)) dismissedPinIds += id
            showPins()
        }
        PlaceSearch.onResultsShown = { places, flyCamera ->
            dismissedPinIds.clear()
            showPins(places) { DiagLog.post("search pins=${pins.markers.size}") }
            if (flyCamera) when (places.size) {
                0 -> Unit
                1 -> flyToPlace(map, places[0], "result")
                else -> {
                    val area = PlaceSearch.resultsArea   // iOS shows the area Apple sends with the results
                    val b = area?.let { LatLngBounds(LatLng(it.south, it.west), LatLng(it.north, it.east)) }
                        ?: LatLngBounds.Builder().apply { places.forEach { include(LatLng(it.lat, it.lon)) } }.build()
                    map.animateCamera(CameraUpdateFactory.newLatLngBounds(b, if (area != null) 0 else (64 * resources.displayMetrics.density).toInt()), LiveTune.placeFlyMs, null)
                }
            }
        }
        PlaceSearch.onPlaceSelected = { p ->
            dismissedPinIds -= p.id
            showPins()
            val from = map.cameraPosition.target; val d = FloatArray(1); android.location.Location.distanceBetween(from.latitude, from.longitude, p.lat, p.lon, d)
            DiagLog.post("camera fly select dist=${(d[0] / 1000).toInt()}km ms=${LiveTune.placeFlyMs} pad=$appliedMapPadding")
            flyToPlace(map, p, "select")
            if (locationState != LocationState.Off) locationState = LocationState.Off
        }
        map.setOnMarkerClickListener { marker ->
            val routeTag = marker.tag as? RouteLabelTag
            val note = marker.tag as? RouteNote
            if (note != null) { Directions.openNote = note; DiagLog.post("dir note open kind=${note.kind}"); true } else if (routeTag != null) {
                val index = Directions.routes.indexOfFirst { it === routeTag.route }
                if (index >= 0) Directions.select(index)
                true
            } else {
                val result = marker.tag as? PlaceResult
                DiagLog.post("map marker tap tag=${marker.tag?.javaClass?.simpleName} id=${result?.id} inResults=${result != null && PlaceSearch.results.any { it.id == result.id }}")
                if (result != null) { PlaceSearch.tappedOnMap = result.id; if (PlaceSearch.results.any { it.id == result.id }) PlaceSearch.select(result) else PlaceSearch.openPlace(result); true } else false
            }
        }
        // The map's own icons, station dots and names open their place card (owner 2026-12-24), as in iOS; during a trip its card offers "Add Stop"; not in Directions.
        map.onPlaceTap = { id, name, at ->
            if (navigating) { com.iosmaps.core.nav.NavStops.fromMap(id, name, at.latitude, at.longitude); true }
            else if (Directions.place != null) false else { MapLine.close(); MapIncident.close(); PlaceSearch.openFromMap(id, name, at.latitude, at.longitude); true }
        }
        // Transit: a tap on a train or bus line highlights it and opens its card; a tap beside every line ends that.
        map.onLineTap = { x, y -> mapMode == MapMode.Transit && !navigating && Directions.place == null && MapLine.tap(x, y) }
        // A badge under a stop's name ("M15") shows that line; bus lines are drawn only this way (owner 2026-12-24).
        map.onBadgeTap = { x, y -> mapMode == MapMode.Transit && !navigating && Directions.place == null && MapLine.tapBadge(x, y) }
        // A traffic icon opens its card; a tap anywhere else closes it.
        map.onIncidentTap = { x, y -> !navigating && Directions.place == null && MapIncident.tap(x, y) }
        map.setOnMapClickListener { if (!navigating && Directions.place == null) PlaceSearch.minimizeCard() }
        map.setOnMapLongClickListener { position ->
            if (LiveTune.markMyLocation && !navigating && Directions.place == null) {
                PlaceSearch.markLocation(this, position.latitude, position.longitude)
            }
        }
        showPins()
        wireFavouriteMarkers(map)
        wireHomeWorkMarkers(map)
        LiveTrain.wire(this, map)   // moving train while a line sheet is open
    }

    private fun drawRoutes(map: GoogleMap, viewportChanged: Boolean = false) {
        val d = resources.displayMetrics.density
        if (navigating || Directions.hideStaleRoutes) {
            if (!routesHidden) {
                // Ignore pending fit callbacks so they cannot restart the preview reveal after GO.
                routeFitSeq++
                routeFitInFlight = 0
                routeMotion.clear()
                routeLines.forEach { it.casing.isVisible = false; it.stroke.isVisible = false; it.label?.isVisible = false; it.transit?.hide(); it.notes?.hide() }
                routesHidden = true
            }
            return
        }
        val rs = if (Directions.place == null) emptyList() else Directions.routes.toList()
        if (!routesHidden && rs.size == routeLines.size && rs.indices.all { rs[it] === routeLines[it].route || rs[it].transit?.sameWay(routeLines[it].route.transit) == true && rs[it].points == routeLines[it].route.points })
            rs.forEachIndexed { i, r -> routeLines[i].route = r }
        val replaced = routesHidden || rs.size != routeLines.size || rs.indices.any { rs[it] !== routeLines[it].route }
        if (replaced) {
            routeMotion.clear()
            routeFitPending = rs.isNotEmpty()
            Directions.openNote = null
            val unused = routeLines.toMutableList()
            routeLines.clear(); routesHidden = false
            styledRoute = -1
            var reused = 0
            rs.forEachIndexed { i, r ->
                val text = routeLabelText(r)
                val retained = if (r.transit != null) null else unused.firstOrNull { it.transit == null && it.route.points == r.points && it.labelText == text }
                if (retained != null) {
                    unused.remove(retained); reused++
                    retained.notes?.hide(); retained.notes = r.notes.takeIf { it.isNotEmpty() }?.let { RouteNoteMarkers(map, it, d) }
                    retained.route = r; retained.stroke.tag = i; retained.stroke.isVisible = true
                    retained.casing.isVisible = false; retained.stroke.traffic = null; retained.stroke.color = 0xFF9CC9F5.toInt(); retained.stroke.zIndex = 1f
                    retained.label?.tag = RouteLabelTag(r)
                    routeLines += retained
                    return@forEachIndexed
                }
                val points = r.geometry.points
                val casing = map.addPolyline(PolylineOptions().addAll(points).width(LiveTune.routeCasingDp * d).color(0xFF004DE9.toInt()).zIndex(2f).visible(false))
                val stroke = map.addPolyline(PolylineOptions().addAll(points).width(LiveTune.routeStrokeDp * d).color(0xFF9CC9F5.toInt()).clickable(true).zIndex(1f).visible(r.transit == null)).also { it.tag = i }
                routeLines += RouteVisual(r, points, casing, stroke, text, r.transit?.let { TransitRouteLine(map, points, it, d) }, r.notes.takeIf { it.isNotEmpty() }?.let { RouteNoteMarkers(map, it, d) })
            }
            unused.forEach { it.casing.remove(); it.stroke.remove(); it.label?.remove(); it.transit?.hide(); it.notes?.hide() }
            routeMotionToken = routeMotion.prepare(routeLines.filter { it.transit == null }.map { RouteLineMotion.Track(it.route.geometry, it.casing, it.stroke) })
            DiagLog.post("perf: route publication routes=${rs.size} reused=$reused removed=${unused.size}")
        }
        if (Directions.place == null) {
            if (directionsPanelBounds == null) applyMapPadding(map, homeLeadingInset(), 0, 0, lastBottomInsetPx)
            return
        }
        val mv = mapView ?: return
        val panel = directionsPanelBounds ?: return
        if (mv.width <= 0 || mv.height <= 0 || panel.height <= 0f) return
        val origin = IntArray(2); mv.getLocationInWindow(origin)
        val side = (24 * d).toInt(); val top = (100 * d).toInt()
        val bottom = (origin[1] + mv.height - panel.top).toInt().coerceIn(0, mv.height)
        val fitMargin = (32 * d).toInt()
        if (mv.width <= side * 2 + fitMargin * 2 || mv.height <= top + bottom + fitMargin * 2) return
        applyMapPadding(map, side, top, side, bottom)
        if (rs.isEmpty()) return
        val selected = Directions.selected.coerceIn(rs.indices)
        if (!replaced && selected == styledRoute && !viewportChanged) return
        routeLines.getOrNull(styledRoute)?.let {
            it.casing.isVisible = false; it.stroke.traffic = null; it.stroke.color = 0xFF9CC9F5.toInt(); it.stroke.zIndex = 1f
            if (selected != styledRoute) { it.transit?.hide(); it.notes?.hide(); Directions.openNote = null }
        }
        val visual = routeLines[selected]
        if (visual.transit != null) visual.transit.show(map.cameraPosition.zoom) else visual.casing.isVisible = true
        visual.notes?.show()
        visual.stroke.traffic = visual.route.traffic; visual.stroke.color = 0xFF00A1FE.toInt(); visual.stroke.zIndex = 3f
        routeMotion.refreshColors()
        styledRoute = selected
        val pts = visual.points
        if (pts.isEmpty()) return
        val projection = if (!routeFitPending) map.projection else null
        val visible = projection != null && pts.all {
            val p = projection.toScreenLocation(it)
            p.x >= side && p.x <= mv.width - side && p.y >= top && p.y <= mv.height - bottom
        }
        if (!visible) {
            val b = LatLngBounds.builder(); pts.forEach { b.include(it) }
            val token = routeMotionToken
            val fit = ++routeFitSeq; routeFitInFlight = fit
            map.animateCamera(CameraUpdateFactory.newLatLngBounds(b.build(), fitMargin), object : GoogleMap.CancelableCallback {
                override fun onFinish() { if (fit == routeFitSeq) { routeFitInFlight = 0; routeMotion.start(token) } }
                override fun onCancel() { if (fit == routeFitSeq) { routeFitInFlight = 0; routeMotion.start(token) } else DiagLog.post("route fit $fit superseded by $routeFitSeq -> reveal waits") }
            })
        } else if (routeFitInFlight == 0) routeMotion.start(routeMotionToken)
        routeFitPending = false
        updateRouteLabels(map)
        DiagLog.post("dir drawn routes=${rs.size} selected=${Directions.selected} pts=${pts.size}")
    }

    /** A tapped step of the Steps page: the map shows where it happens, above the Directions panel (the map's padding). */
    private fun showStep(map: GoogleMap, area: DoubleArray) {
        if (area.size != 4 || navigating) return
        val sw = LatLng(area[0], area[1]); val ne = LatLng(area[2], area[3])
        val wide = FloatArray(1); android.location.Location.distanceBetween(sw.latitude, sw.longitude, ne.latitude, ne.longitude, wide)
        map.animateCamera(if (wide[0] < 250f) CameraUpdateFactory.newLatLngZoom(LatLng((area[0] + area[2]) / 2, (area[1] + area[3]) / 2), 16f)
            else CameraUpdateFactory.newLatLngBounds(LatLngBounds.builder().include(sw).include(ne).build(), (32 * resources.displayMetrics.density).toInt()))
    }

    /** What stands in the bubble of a route: "$" first when it costs something, the time, and under it Apple's word for the route ("Fastest"). */
    private fun routeLabelText(r: RouteOption) = (if (r.notices.any { it.kind == 3 }) "$" else "") + durationText(r.seconds) + (if (r.label.isEmpty()) "" else "\n" + r.label)

    private fun routeLabelIcon(text: String, selected: Boolean): RouteLabelIcon {
        routeLabelCache["$text|$selected"]?.let { return it }
        val d = resources.displayMetrics.density
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textSize = 14 * resources.displayMetrics.scaledDensity
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        }
        val metrics = paint.fontMetrics
        val money = text.startsWith("$"); val lines = text.removePrefix("$").split('\n')
        val side = 12 * d + if (money) 24 * d else 0f; val line = metrics.descent - metrics.ascent
        val width = kotlin.math.ceil(lines.maxOf { paint.measureText(it) } + side + 12 * d).toInt().coerceAtLeast(1)
        val height = kotlin.math.ceil(line * lines.size + 16 * d).toInt().coerceAtLeast(1)
        val bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888).apply { density = Bitmap.DENSITY_NONE }
        val canvas = Canvas(bitmap)
        val blue = 0xFF0A84FF.toInt()
        paint.color = if (selected) blue else 0xFFFFFFFF.toInt()
        canvas.drawRoundRect(d / 2, d / 2, width - d / 2, height - d / 2, 12 * d, 12 * d, paint)
        paint.style = Paint.Style.STROKE; paint.strokeWidth = d; paint.color = blue
        canvas.drawRoundRect(d / 2, d / 2, width - d / 2, height - d / 2, 12 * d, 12 * d, paint)
        paint.style = Paint.Style.FILL; paint.color = if (selected) 0xFFFFFFFF.toInt() else blue
        lines.forEachIndexed { i, words -> paint.alpha = if (i == 0) 255 else 215; canvas.drawText(words, side, 8 * d - metrics.ascent + i * line, paint) }
        if (money) {   // green disc with a white $
            val x = 20 * d; val y = height / 2f
            paint.color = 0xFF2FA866.toInt(); canvas.drawCircle(x, y, 9 * d, paint)
            paint.color = 0xFFFFFFFF.toInt(); paint.textAlign = Paint.Align.CENTER; paint.textSize = 12 * d; paint.typeface = Typeface.DEFAULT_BOLD
            canvas.drawText("$", x, y - (paint.ascent() + paint.descent()) / 2, paint)
        }
        return RouteLabelIcon(BitmapDescriptorFactory.fromBitmap(bitmap), width, height)
            .also { if (routeLabelCache.size > 64) routeLabelCache.clear(); routeLabelCache["$text|$selected"] = it }
    }

    private fun updateRouteLabels(map: GoogleMap) {
        val mv = mapView ?: return
        val panel = directionsPanelBounds
        val padding = appliedMapPadding
        if (navigating || routesHidden || Directions.hideStaleRoutes || Directions.place == null ||
            panel == null || padding == null || routeFitPending) {
            routeLabelKey = null
            routeLines.forEach { it.label?.isVisible = false }; return
        }
        val key = listOf(map.cameraPosition, padding, panel.top, Directions.selected, mv.width, mv.height, Directions.openNote) + routeLines.map { System.identityHashCode(it) }
        if (key == routeLabelKey) return
        routeLabelKey = key
        routeLines.getOrNull(Directions.selected)?.transit?.run { zoomed(map.cameraPosition.zoom); arrange(mv.width) }
        routeLines.getOrNull(Directions.selected)?.notes?.arrange(Directions.openNote)
        val origin = IntArray(2); mv.getLocationInWindow(origin)
        val left = padding[0].toFloat(); val top = padding[1].toFloat()
        val right = (mv.width - padding[2]).toFloat()
        val bottom = minOf((mv.height - padding[3]).toFloat(), panel.top - origin[1])
        val centreX = (left + right) / 2; val centreY = (top + bottom) / 2
        val gap = 6 * resources.displayMetrics.density
        val occupied = mutableListOf<Rect>()
        // Not on the pin with its name, the start or a stairs sign, as long as the route has another place on the screen.
        val dp = resources.displayMetrics.density; val keepFree = mutableListOf<Rect>()
        routeLines.getOrNull(Directions.selected)?.let { v ->
            fun around(at: LatLng, side: Float, up: Float, down: Float) { val p = map.projection.toScreenLocation(at); keepFree += Rect(p.x - side * dp, p.y - up * dp, p.x + side * dp, p.y + down * dp) }
            v.points.lastOrNull()?.let { around(it, 36f, 96f, 26f) }; v.points.firstOrNull()?.let { around(it, 14f, 14f, 14f) }
            v.notes?.places()?.forEach { around(it, 14f, 14f, 14f) }
        }
        val projection = map.projection
        val onScreen = projection.visibleRegion.latLngBounds
        val order = routeLines.indices.sortedBy { if (it == Directions.selected) 0 else 1 }
        for (index in order) {
            val visual = routeLines[index]
            if (visual.transit != null) continue   // no minutes beside a train line, as on the iPhone
            val selected = index == Directions.selected
            val icon = if (selected) visual.selectedLabel else visual.normalLabel
            val halfWidth = icon.width / 2f + gap; val halfHeight = icon.height / 2f + gap
            var anchor: LatLng? = null
            var bounds: Rect? = null
            var best = Float.POSITIVE_INFINITY
            for (free in listOf(true, false)) { if (anchor != null) break
            for (point in visual.points) {
                if (!onScreen.contains(point)) continue
                val screen = projection.toScreenLocation(point)
                val l = screen.x - halfWidth; val r = screen.x + halfWidth
                val t = screen.y - halfHeight; val b = screen.y + halfHeight
                if (l < left || r > right || t < top || b > bottom) continue
                if (occupied.any { l < it.right && r > it.left && t < it.bottom && b > it.top }) continue
                if (free && keepFree.any { l < it.right && r > it.left && t < it.bottom && b > it.top }) continue
                val dx = screen.x - centreX; val dy = screen.y - centreY
                val score = dx * dx + dy * dy
                if (score < best) { best = score; anchor = point; bounds = Rect(l, t, r, b) }
            } }
            if (anchor == null || bounds == null) { visual.label?.isVisible = false; continue }
            occupied.add(bounds)
            val marker = visual.label ?: map.addMarker(MarkerOptions().position(anchor).anchor(0.5f, 0.5f)
                .icon(icon.image).title("${durationText(visual.route.seconds)} route")).also {
                    it.tag = RouteLabelTag(visual.route); visual.label = it
                }
            marker.position = anchor; marker.isVisible = true; marker.alpha = routeMotion.labelAlpha; marker.zIndex = if (selected) 11f else 10f
            if (visual.labelSelected != selected) { marker.setIcon(icon.image); visual.labelSelected = selected }
        }
    }

    private fun homeLeadingInset(): Int {
        val mv = mapView ?: return 0
        val bounds = leadingControlBounds ?: return 0
        if (mv.width <= 0) return 0
        val origin = IntArray(2); mv.getLocationInWindow(origin)
        return (bounds.right - origin[0] + 8 * resources.displayMetrics.density).toInt().coerceIn(0, mv.width - 1)
    }

    private fun applyMapPadding(map: GoogleMap, left: Int, top: Int, right: Int, bottom: Int) {
        val next = listOf(left, top, right, bottom)
        if (next == appliedMapPadding) return
        map.setPadding(left, top, right, bottom)
        appliedMapPadding = next
    }

    private var chromeAt = 0L
    /** moving: the heading in quarter degrees (under a quarter of a pixel at the compass needle), so tiny turns during a pinch draw nothing. */
    private fun publishCamera(map: GoogleMap, moving: Boolean = false) {
        homeWorkZoom(map.cameraPosition.zoom)
        val p = map.cameraPosition
        if (p.zoom != MapChromeState.zoom) MapChromeState.zoomTick++
        MapChromeState.bearing = if (moving) kotlin.math.round(p.bearing * 4) / 4 else p.bearing; MapChromeState.tilt = p.tilt; MapChromeState.zoom = p.zoom; MapChromeState.latitude = p.target.latitude; MapChromeState.longitude = p.target.longitude
        // 3D button only where iOS has one (core mapCamera()[9], Apple style-61 detailed-city coverage at the view centre).
        com.iosmaps.core.NativeCore.mapCamera().let { if (it.size > 9) MapChromeState.daVinciHere = it[9] > 0.5 }
    }

    private fun wireMapChrome(map: GoogleMap) {
        MapChromeState.onCompassTap = {
            map.animateCamera(CameraUpdateFactory.newCameraPosition(CameraPosition.Builder(map.cameraPosition).bearing(0f).build()))
        }
        map.isBuildingsEnabled = LiveTune.buildings3d; MapChromeState.buildings = false
        applyMapMode()
        MapChromeState.onPitchTap = {
            googleMap?.let { map ->
                val goTo3D = !MapChromeState.buildings
                applyPitch(map, goTo3D)
                com.iosmaps.core.NativeCore.setBuildings3d(goTo3D)   // Core: raised buildings/Flyover only while 3D is on
                MapChromeState.buildings = goTo3D
                LiveTune.buildings3d = goTo3D; map.isBuildingsEnabled = goTo3D
                DiagLog.post("pitch tap -> 3D=$goTo3D tilt=${map.cameraPosition.tilt} zoom=${map.cameraPosition.zoom}")
            }
        }
        MapChromeState.onRecenterTap = ::onLocationTap
        if (com.iosmaps.core.BuildConfig.DIAG) MapChromeState.onPitchLongPress = {   // not in the public release: it has no logging
            val on = !DiagLog.enabled
            if (!on) DiagLog.post("logging OFF (3D hold)")
            DiagLog.enabled = on
            getSharedPreferences("diag", MODE_PRIVATE).edit().putBoolean("enabled", on).apply()
            if (on) { DiagLog.post("logging ON (3D hold)"); FrameTrace.startAlways(window); AppTrace.start(this, "3D hold"); MethodTrace.start(this, "3D hold") }
            else FrameTrace.stopAlways(window) // per-frame trackers stop too, not just the log lines (5zer d32b003)
            Toast.makeText(this, if (on) "Logging on" else "Logging off", Toast.LENGTH_SHORT).show()
        }
        publishCamera(map)
    }

    private fun applyPitch(map: GoogleMap, to3D: Boolean) {
        map.isBuildingsEnabled = LiveTune.buildings3d
        val cur = map.cameraPosition
        val b = CameraPosition.Builder(cur).tilt(if (to3D) LiveTune.pitchTiltDeg else 0f)
        if (to3D && LiveTune.pitchMinZoom > 0f && cur.zoom < LiveTune.pitchMinZoom) b.zoom(LiveTune.pitchMinZoom)
        val update = CameraUpdateFactory.newCameraPosition(b.build())
        if (LiveTune.pitchAnimMs > 0) map.animateCamera(update, LiveTune.pitchAnimMs, null) else map.moveCamera(update)
    }

    private fun refreshWeather(t: LatLng) {
        if (weatherDisposed) return
        if (t.latitude == 0.0 && t.longitude == 0.0) return
        weatherAt?.let { p ->
            val d = FloatArray(1); Location.distanceBetween(p.latitude, p.longitude, t.latitude, t.longitude, d)
            if (d[0] < 5000f) return
        }
        weatherAt = t
        val requestGeneration = ++weatherGeneration
        DiagLog.post("weather fetch start")
        Thread {
            val w = WeatherFetch.fetch(t.latitude, t.longitude)
            DiagLog.post("weather result temp=${w?.tempDegrees} code=${w?.weatherCode} aqi=${w?.usAqi}")
            runOnUiThread {
                if (weatherDisposed || requestGeneration != weatherGeneration) return@runOnUiThread
                if (w != null) weather = w else weatherAt = null
            }
        }.start()
    }

    // Android 13+: asks once to show the navigation notification; the trip runs either way (notification hidden if refused).
    private val notificationPermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        DiagLog.post("nav notification permission granted=$ok")
    }

    /** First start: Android asks for everything the app needs in one go, one window after the other (owner 2026-12-28): location, nearby devices
     * (tunnel beacons), notifications (next turn). Only what is missing; refused = the app works on without it. */
    private val firstPermissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { r ->
        DiagLog.post("first start permissions=$r")
        if (r.isEmpty()) return@registerForActivityResult   // another window was open: asked at the next start
        getSharedPreferences("first-start", MODE_PRIVATE).edit().putBoolean("asked", true).apply()
        userPositionCache.refreshPermission()
        com.iosmaps.core.nav.TunnelBeacons.permissionAnswered()
        if (r[Manifest.permission.ACCESS_COARSE_LOCATION] == true && locationIsOn()) centerOnUser()
    }
    private fun askAtFirstStart() {
        if (getSharedPreferences("first-start", MODE_PRIVATE).getBoolean("asked", false)) return
        var ask = com.iosmaps.core.nav.TunnelBeacons.needed(this)
        if (Build.VERSION.SDK_INT >= 33 && ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            ask += Manifest.permission.POST_NOTIFICATIONS
        if (ask.isNotEmpty()) firstPermissions.launch(ask)
    }

    /** GO (Directions): the live trip runs in C++ (com.iosmaps.core.nav.NavTrip -> nav_session.cpp) and NavScreen shows over the
     * map (ReaContent). Driving, walking and cycling; needs location, asked here if missing.
     * The tapped row's index is kept so the same alternative is driven when Apple returns it again from the first GPS fix. */
    private fun startTrip(request: NavigationRequest, stepsOnly: Boolean = false) {
        DiagLog.post("nav go mode=${request.mode?.name} route=${request.routeIndex} coords=${request.hasCoordinates}")
        val transport = when (request.mode) { TravelMode.Drive -> 0; TravelMode.Walk -> 1; TravelMode.Cycle -> 2; else -> -1 }
        if (transport < 0) {
            Toast.makeText(this, "Turn-by-turn navigation isn't available for ${request.mode?.label ?: "this mode"} yet", Toast.LENGTH_LONG).show(); return
        }
        if (!request.hasCoordinates) { Toast.makeText(this, "This stop has no location for turn-by-turn", Toast.LENGTH_LONG).show(); return }
        if (!hasLocationPermission()) {
            Toast.makeText(this, "Allow location, then tap GO again", Toast.LENGTH_LONG).show()
            locationPermission.launch(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION)); return
        }
        if (android.os.Build.VERSION.SDK_INT >= 33 && ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
        com.iosmaps.core.nav.NavTrip.start(this, request.lat, request.lon, request.name, stepsOnly = stepsOnly, preferRoute = request.routeIndex, transport = transport,
            avoidTolls = request.avoidTolls, avoidHighways = request.avoidHighways)
        // The planner's stops (the last one is the destination). addStop puts a stop first, so they go in from the back.
        for (i in request.stopLats.size - 2 downTo 0)
            if (request.stopLats[i].isFinite() && request.stopLons[i].isFinite()) com.iosmaps.core.nav.NavTrip.addStop(request.stopLats[i], request.stopLons[i], request.stopNames[i])
    }

    private fun hasLocationPermission() =
        ContextCompat.checkSelfPermission(this, Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED ||
            ContextCompat.checkSelfPermission(this, Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED

    private fun bindDirectionsLocation() {
        PlaceSearch.userProvider = cachedUserProvider
        Directions.bindLocation(directionsLocationOwner, {
            when (userPositionCache.availability) {
                PositionAvailability.Inactive, PositionAvailability.Loading -> DirectionsStatus.LocationLoading
                PositionAvailability.PermissionRequired -> DirectionsStatus.LocationPermission
                PositionAvailability.Unavailable, PositionAvailability.Ready -> DirectionsStatus.NoLocation
            }
        }, { settings ->
            if (!isFinishing && !isDestroyed && lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)) {
                if (settings) {
                    val target = if (hasLocationPermission()) Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS)
                        else Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName"))
                    returningFromLocationSettings = true
                    try { startActivity(target) } catch (_: ActivityNotFoundException) {
                        returningFromLocationSettings = false
                        Toast.makeText(this, "Android Settings couldn't be opened", Toast.LENGTH_LONG).show()
                    }
                } else {
                    userPositionCache.refreshPermission()
                    Directions.locationChanged(directionsLocationOwner)
                    onLocationTap()
                }
            }
        })
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                snapshotFlow { userPositionCache.position to userPositionCache.availability }.collect {
                    Directions.locationChanged(directionsLocationOwner)
                }
            }
        }
    }

    private fun onLocationTap() {
        DiagLog.post("location tap state=${locationState.name} granted=${hasLocationPermission()}")
        when {
            !hasLocationPermission() -> locationPermission.launch(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION))
            !locationIsOn() -> askForLocation()
            else -> centerOnUser()
        }
    }

    private fun locationIsOn() = getSystemService(LocationManager::class.java).isLocationEnabled

    /** Location button with the phone's location (GPS) switched off, owner 2026-12-24: Google's own window over the app turns it on with one tap.
     * A phone without Play services, or where that window cannot help, gets Android's location settings instead. Both go on to the position. */
    private fun askForLocation() {
        if (askingForLocation) return
        askingForLocation = true
        val need = LocationSettingsRequest.Builder().setAlwaysShow(true)   // worded as "location is needed to go on"
            .addLocationRequest(LocationRequest.Builder(Priority.PRIORITY_HIGH_ACCURACY, 1000L).build()).build()
        LocationServices.getSettingsClient(this).checkLocationSettings(need).addOnCompleteListener { answer ->
            val problem = answer.exception
            DiagLog.post("location prompt check ok=${answer.isSuccessful} problem=${problem?.javaClass?.simpleName}")
            when {
                !lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED) -> { askingForLocation = false }   // the app was left meanwhile
                answer.isSuccessful -> { askingForLocation = false; centerOnUser() }
                problem is ResolvableApiException -> locationSwitchedOn.launch(IntentSenderRequest.Builder(problem.resolution).build())
                else -> {
                    askingForLocation = false; centreAfterSettings = true
                    try { startActivity(Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS)) } catch (_: ActivityNotFoundException) {
                        centreAfterSettings = false
                        Toast.makeText(this, "Android Settings couldn't be opened", Toast.LENGTH_LONG).show()
                    }
                }
            }
        }
    }

    /** Every position of the blue dot. */
    private fun onUserFix(loc: Location) {
        userPositionCache.accept(loc)
        if (centreOnNextFix) moveTo(loc)
    }

    /** The blue location dot; does nothing without the location permission. */
    private fun enableMyLocation() { googleMap?.isMyLocationEnabled = true; userDot.start() }

    @SuppressLint("MissingPermission")
    private fun centerOnUser() {
        if (!hasLocationPermission()) return
        enableMyLocation()
        val lm = getSystemService(LocationManager::class.java)
        val last = lm.getProviders(true).mapNotNull { lm.getLastKnownLocation(it) }.maxByOrNull { it.time }
        if (last != null) { moveTo(last); return }
        DiagLog.post("no last-known location: waiting for the dot")
        centreOnNextFix = true   // the dot asks for a precise position every second
    }

    @SuppressLint("MissingPermission")
    private fun startOnUser(map: GoogleMap) {
        if (!hasLocationPermission()) { DiagLog.post("start camera: no location permission (stays at default)"); return }
        val lm = getSystemService(LocationManager::class.java)
        val last = lm.getProviders(true).mapNotNull { lm.getLastKnownLocation(it) }.maxByOrNull { it.time }
        if (last == null) { DiagLog.post("start camera: no last-known fix -> centerOnUser"); centerOnUser(); return }
        userPositionCache.accept(last)
        map.moveCamera(CameraUpdateFactory.newLatLngZoom(LatLng(last.latitude, last.longitude), 15f))
        locationState = LocationState.Following
        MapChromeState.showRecenter = false
        DiagLog.post("start camera on ${last.provider} acc=${last.accuracy} ageS=${(System.currentTimeMillis() - last.time) / 1000} (instant)")
    }

    private fun moveTo(loc: Location) {
        centreOnNextFix = false
        userPositionCache.accept(loc)
        DiagLog.post("centre on ${loc.provider} acc=${loc.accuracy}")
        googleMap?.animateCamera(CameraUpdateFactory.newLatLngZoom(LatLng(loc.latitude, loc.longitude), 15f))
        locationState = LocationState.Following
        MapChromeState.showRecenter = false
    }

    override fun onStart() { super.onStart(); userPositionCache.start(); userDot.start(); askAtFirstStart() }
    override fun onResume() {
        super.onResume()
        window.decorView.post { PerfHint.start(window) }
        if (returningFromLocationSettings) { returningFromLocationSettings = false; userPositionCache.refreshPermission() }
        if (centreAfterSettings) { centreAfterSettings = false; if (locationIsOn()) { userPositionCache.refreshPermission(); centerOnUser() } }
    }
    override fun onPause() { PerfHint.stop(); super.onPause() }
    override fun onStop() { centreOnNextFix = false; routeMotion.finish(); userDot.stop(); userPositionCache.stop(); super.onStop(); DiagLog.spill() }
    override fun onDestroy() {
        routeMotion.clear()
        weatherDisposed = true
        weatherGeneration++
        if (PlaceSearch.userProvider === cachedUserProvider) PlaceSearch.userProvider = { null }
        Directions.unbindLocation(directionsLocationOwner)
        userPositionCache.close()
        if (PlaceSearch.onMarkedChanged === markedPinsChanged) PlaceSearch.onMarkedChanged = {}
        markedPinsChanged = null
        resultPinMotion?.close(); resultPinMotion = null
        super.onDestroy()
    }
    override fun onConfigurationChanged(newConfig: android.content.res.Configuration) {
        super.onConfigurationChanged(newConfig); MapsAppearance.configurationChanged(newConfig); applyAppearance()
    }
}
