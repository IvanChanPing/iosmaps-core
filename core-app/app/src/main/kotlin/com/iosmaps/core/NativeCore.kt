package com.iosmaps.core

import android.content.res.AssetManager
import android.view.Surface
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlin.concurrent.thread

/** NativeCore — JNI lifecycle/input boundary and a conflated status stream; no per-frame status polling. */
object NativeCore {
    init { System.loadLibrary("iosmapscore") }

    private val statusUpdates = MutableStateFlow("iOS Maps Core — starting")
    val statusText = statusUpdates.asStateFlow()
    private var statusObserverStarted = false

    /** Purpose: deliver changed native status without main-thread JNI, periodic wakeups or Activity retention.
     * Invocation: MainActivity after start; synchronized guard keeps one observer across Activity recreation.
     * Contract: process lifetime like the native core, one latest StateFlow value, native wait releases its lock and
     * suppresses delivery while paused. A recreated screen immediately collects the retained value.
     * Verification: Actions lifecycle/tour; the named core-status thread is visible to the existing CPU sampler. */
    @Synchronized fun observeStatus() {
        if (statusObserverStarted) return
        statusObserverStarted = true
        thread(name = "core-status", isDaemon = true) {
            var previous = ""
            while (true) {
                previous = awaitStatus(previous)
                statusUpdates.value = previous
            }
        }
    }
    private external fun awaitStatus(previous: String): String

    /** SmallIssues delegates counted value policies to Rust; no Activity, network or rendering state crosses this boundary.
     * Contract: operation IDs and numeric layouts are defined in navcam/small_issues.rs; public external naming matches the JNI symbol.
     * Verification: host Rust ABI tests and Kotlin syntax; Android linking is a separate build check. */
    external fun uiPolicy(kind: Int, values: DoubleArray): DoubleArray

    /** Starts the core once per process: log upload, CA bundle from assets, then the tile load on a native thread.
     *  [tileCacheDir]: folder where built tiles are stored so they are never built twice (the app's cache folder). */
    external fun start(assets: AssetManager, device: String, diagUrl: String, buildId: String, tileCacheDir: String)
    /** Offline Maps (rea/OfflineMaps.kt), kept by navcam/src/offline.rs. [offlineFolder] before [start]; the others touch files: worker threads only.
     *  Text is UTF-8 with tabs: a plan line = file, path, bytes to download, 1 when it is here already; an area line = number, bytes, 1 when complete, name. */
    external fun offlineFolder(dir: String)
    external fun offlineRequest(south: Double, west: Double, north: Double, east: Double): ByteArray?
    external fun offlinePlan(answer: ByteArray): ByteArray?
    /** Takes in "<piece>.part" from the folder; false = it was not whole (the part is gone then). */
    external fun offlineAdopt(piece: ByteArray): Boolean
    /** [area]: its name, then one piece per line. */
    external fun offlineAreaSave(number: Long, area: ByteArray): Boolean
    external fun offlineAreas(): ByteArray?
    external fun offlineAreaRemove(number: Long): Boolean
    /** Places in the offline areas, best first: a message with one place record per field 1 (one empty record = nothing found), null = no area with search.
     *  [words]: lower case, no accents or apostrophes, spaces between; [typing]: the last word may be unfinished. */
    external fun offlineSearch(words: ByteArray, typing: Boolean, lat: Double, lon: Double, most: Int): ByteArray?
    external fun offlinePlace(id: Long): ByteArray?
    /** Only Use Offline Maps: tiles that are on the phone are not asked from Apple. */
    external fun offlineFirst(on: Boolean)
    /** Surface created or resized (SurfaceHolder.surfaceChanged). */
    external fun surface(surface: Surface, width: Int, height: Int)
    /** Surface going away; returns after the render thread released it. */
    external fun surfaceGone()
    /** Purpose: join Vulkan redraw to window synchronization without blocking UI.
     * Invocation: Callback2 after surfaceChanged; issue ticket before scheduling the waiter.
     * Contract: one temporary waiter per callback; presentation/retirement releases it, no polling.
     * Framework completion stays off UI even for a missing/failed surface: it may itself wait for a BLAST transaction.
     * Verification: Actions immediate toggle/recreate PNG gate. */
    fun redrawSurface(drawingFinished: Runnable) {
        val ticket = requestSurfaceRedraw()
        thread(name = "surface-redraw", isDaemon = true) {
            try { if (ticket != 0L) awaitSurfaceRedraw(ticket) } finally { drawingFinished.run() }
        }
    }
    private external fun requestSurfaceRedraw(): Long
    private external fun awaitSurfaceRedraw(ticket: Long)
    /** Purpose: display-only lane/crosswalk switch; no geometry or network changes.
     * Invocation: restored preferences or the labelled map control. Contract: short native event/wake only.
     * Verification: Actions real toggle clicks and submitted detail counters. */
    external fun setMarkingsVisible(visible: Boolean)
    /** The map's own place icons with their names (Preferences > Map > "Place Icons"). */
    external fun setPlaceIcons(on: Boolean)
    /** Outlines around the buildings of the flat map. */
    external fun setBuildingLines(on: Boolean)
    /** "New land position": false = the big pieces of the far zoomed-out globe as they were before 2026-12-25. */
    external fun setExactGlobe(on: Boolean)
    /** Indoor maps of airports, malls and stations (Preferences > Map > "Indoor maps"). */
    external fun setIndoor(on: Boolean)
    /** Hiking map: height lines with their numbers; feet = Apple's set of lines in feet, else in metres (Preferences > Map > "Hiking map"). */
    external fun setHiking(on: Boolean, feet: Boolean)
    /** The place whose card is open: inside one of Apple's hiking areas the hiking map shows until it is closed, as on the iPhone. NaN = none. */
    external fun setHikingPlace(lat: Double, lon: Double)
    /** UTF-8 "place\tshown floor\n", then per floor, highest first, "ordinal\tshort name\tname\n"; null = no floor button (MapFloors.kt). */
    external fun indoorFloors(): ByteArray?
    /** Every building of the place shows this floor from now on. */
    external fun setFloor(place: Long, ordinal: Int)
    /** Apple place id whose map icon hides because the selected pin stands there; 0 = none. */
    external fun setPinnedPlace(id: Long, name: String, lat: Double, lon: Double)
    /** Persisted45degree oblique view; retained geometry, labels and native input share the same camera. */
    external fun setOblique(enabled: Boolean)
    /** 3D switch: raised buildings, landmark models and (Satellite) Flyover only while on; a tilt alone stays flat. */
    external fun setBuildings3d(on: Boolean)
    /** A trip is on. With [setNavColours] the raised buildings then let the roads behind them show through (never other buildings), as in iOS. */
    external fun setNavLook(on: Boolean)
    /** Flag "Navigation Colors" (NavTrip.KEY_NAV_COLORS, on unless switched off). Off = a trip changes nothing on the map. */
    external fun setNavColours(on: Boolean)
    // Satellite map mode (Apple style-7 imagery only); restored from preferences like the 3D switch.
    external fun setSatellite(enabled: Boolean)
    /** The blue location dot: place and how far off it may be (metres). Draws from the first call until [hideUser]. */
    external fun userLocation(lat: Double, lon: Double, accuracyM: Float)
    /** Its compass wedge: degrees clockwise from true north, accuracy in degrees (< 0 = no compass, no wedge). */
    external fun userHeading(degrees: Float, accuracyDeg: Float)
    external fun hideUser()
    /** The map blurred behind pieces of the screen: {x, y, width, height, corner radius, alpha} each, in map pixels; empty = none. */
    external fun setGlass(pieces: FloatArray, saturation: Float)
    /** The phone cannot get a location any more: the dot stays where it is, grey, until the next [userLocation]. */
    external fun userLocationLost()
    /** Map Modes > Traffic: Apple's live speeds as coloured lines on the roads (not in Satellite). */
    external fun setTraffic(on: Boolean)
    /** At most this many map pictures a second; 0 = as many as the display shows. */
    external fun setMaxPictures(perSecond: Int)
    /** Map Modes > Transit: Apple's train and bus lines, side by side in their own colours. */
    external fun setTransit(on: Boolean)
    /** Flyover (item 13c-S2, FlyoverLoader background threads only). Waits up to 1 s for a plan other than [lastId];
     *  returns {planId, wanted keys packed z shl 56 or x shl 28 or y} (keys only when the plan changed). */
    external fun flyoverAwaitPlan(lastId: Long): LongArray
    /** Apple has no Flyover at this tile (every height empty). */
    external fun flyoverEmpty(z: Int, x: Int, y: Int)
    /** One decoded tile: per part verts (count * 5 floats), atlas size wh[2i], wh[2i+1] as direct RGBA8 [rgba] or direct
     *  [yPlanes] + [uvPlanes] with 6 colour floats (y offset, y scale, rv, gu, gv, bu). 1 queued, 0 upload queue full
     *  (offer again), -1 no longer wanted, -2 malformed. Blocks at most 250 ms. */
    external fun flyoverTile(z: Int, x: Int, y: Int, lat: Double, lon: Double, ground: Double, verts: Array<FloatArray>, counts: IntArray,
                             rgba: Array<java.nio.ByteBuffer?>, yPlanes: Array<java.nio.ByteBuffer?>, uvPlanes: Array<java.nio.ByteBuffer?>,
                             wh: IntArray, colour: FloatArray, splats: ByteArray, splatVerts: Int, groups: FloatArray): Int
    /** The default network became usable (MainActivity's network callback): a load waiting in its retry back-off tries now. */
    external fun networkChanged()
    /** MainActivity onResume (true) / onPause (false): network retries only start while the activity is resumed. */
    external fun setResumed(resumed: Boolean)
    /** Newest map versions from the update file (FlyoverRules.onOpen): newer than the loaded ones = the map renews itself. */
    external fun mapUpdate(street: Long, satellite: Long, stylesheet: String, flyoverChanged: Boolean)
    /** Android onTrimMemory level (20 = UI hidden, 40 = background); the render thread frees tiles, atlas and caches. */
    external fun trimMemory(level: Int)
    /** Short multi-line status for the on-screen text. */
    external fun status(): String
    /** Map-surface touch: MotionEvent.actionMasked + the pointers still down after it (raw pixels). Gestures are native. */
    external fun touch(action: Int, ids: IntArray, xs: FloatArray, ys: FloatArray, atNanos: Long)
    /** One-finger pan lifted at this speed (px/s from VelocityTracker): the map slides on and slows down natively. */
    external fun fling(vx: Float, vy: Float)
    /** One line into the core's uploaded log (crash reports from MainActivity.reportPreviousExits). Call after start(). */
    external fun log(line: String)

    // ---- Map API for the app UI (REA screens port, owner 2026-12-18: search, place cards, pins, directions) ----
    /** Animate the map to [lat]/[lon] (degrees) at [zoom] (Core zoom = Google Maps zoom numerically; < 0 keeps the
     *  zoom), [bearing]/[tilt] degrees (NaN keeps), over [seconds] (<= 0 jumps). Any finger on the map stops it. */
    external fun flyTo(lat: Double, lon: Double, zoom: Double, bearing: Double, tilt: Double, seconds: Double)
    /** [flyTo], but the point lands on screen row [row] (0 top .. 1 bottom) of the camera it ends at (nav follow camera).
     *  [glide]: 0 = plain, 1 = the move into the trip, 2 = following: while 1 still runs only its goal moves along. */
    external fun followTo(lat: Double, lon: Double, zoom: Double, bearing: Double, tilt: Double, row: Double, seconds: Double, glide: Int)
    /** The way of a trip from the car on (lat, lng pairs): the map along it is downloaded and kept, 2D and 3D, for places without signal. Empty = trip over. */
    external fun routeTiles(line: DoubleArray)
    /** Nav follow camera (nav_camera.hpp), main thread. Route: lat/lng pairs, 5 numbers per step, 4 per mark (NavModel.Route.cameraMarks). */
    external fun navCameraRoute(line: DoubleArray, steps: DoubleArray, marks: DoubleArray)
    /** One position -> {centre lat, lng, zoom, bearing, tilt, ...} for [followTo] with row 0.5; empty = no camera yet. */
    external fun navCameraUpdate(input: DoubleArray): DoubleArray
    /** Places (lat, lng pairs) of the traffic alert on screen: the camera then shows the car and them from above; empty = ordinary cameras. */
    external fun navCameraIncident(places: DoubleArray)
    /** [latLon] pairs -> [xy] pairs in map-surface pixels for the last frame on screen; NaN where not visible.
     *  Returns that frame's id (0 = no frame yet); the id changes whenever the map moves. */
    external fun project(latLon: DoubleArray, xy: FloatArray): Long
    /** Clipped line for hit testing, with NaN pairs separating disjoint runs. */
    external fun projectLine(latLon: DoubleArray, margin: Float): FloatArray
    /** Map-surface pixel -> {lat, lon} on the ground of the last frame on screen, or null (sky / no frame yet). */
    external fun unproject(x: Float, y: Float): DoubleArray?
    /** "id, lat, lon, name" on lines of UTF-8: the place icon, station dot or name under a tap; null = none. */
    external fun placeAt(x: Float, y: Float): ByteArray?
    /** "kind, last change in ms, street, details" with tabs, UTF-8: the traffic icon under a tap (kinds: mesh.hpp TrafficIncident); null = none. */
    external fun incidentAt(x: Float, y: Float): ByteArray?
    /** Map Modes > Transit: the train and bus lines under a tap, nearest first, one per row: "id, colour, badge, name, system" with tabs, UTF-8. */
    external fun transitLinesAt(x: Float, y: Float): ByteArray?
    /** The lines of the badge under a station name that a tap hits ("M15"), same rows; null = no badge there. */
    external fun transitBadgeAt(x: Float, y: Float): ByteArray?
    /** Highlights that line on the map, all others turn grey; 0 = none. False = no tile on screen has it, nothing changed. */
    external fun selectTransitLine(muid: Long): Boolean
    /** {frame id, centre lat, centre lon, zoom, bearing deg, pitch deg, width px, height px, density} of the last frame. */
    external fun mapCamera(): DoubleArray
    /** App pins / route lines, drawn by the map renderer in the same frame as the map (marks_gpu.hpp). Push only changes.
     *  [markImage]: an ARGB_8888 premultiplied bitmap's pixels for pins under [id] (false = other config); [markImageRelease]
     *  when no pin uses it. [markPin]: image [image] with its (u, v) anchor point on lat/lon, alpha, clockwise degrees, higher
     *  [z] on top. [markLine]: lat/lon pairs, width px, ARGB colour, round caps and joins. Pins draw above all lines. */
    external fun markImage(id: Int, bitmap: android.graphics.Bitmap): Boolean
    external fun markImageRelease(id: Int)
    // Nav-only depth styles. Ordinary browse marks keep their billboard and overlay defaults.
    external fun markDepth(minZoom: Float, liftPx: Float)
    fun markPin(id: Long, image: Int, lat: Double, lon: Double, u: Float, v: Float, alpha: Float, rotation: Float, z: Float,
                         ground: Boolean = false, hiddenImage: Int = 0, hiddenAlpha: Float = 1f, scale: Float = 1f, shiftY: Float = 0f) =
        nativeMarkPin(id, image, lat, lon, u, v, alpha, rotation, z, ground, hiddenImage, hiddenAlpha, scale, shiftY)
    private external fun nativeMarkPin(id: Long, image: Int, lat: Double, lon: Double, u: Float, v: Float, alpha: Float,
                                       rotation: Float, z: Float, ground: Boolean, hiddenImage: Int, hiddenAlpha: Float,
                                       scale: Float, shiftY: Float)
    /** [traffic]: slow parts of a route in Apple's colours, as class and first metre in pairs (NavModel.trafficOf); [trafficStart]: metres from the route's start to the first point. */
    fun markLine(id: Long, latLon: DoubleArray, width: Float, argb: Int, z: Float, hidden: Int = 0, traffic: IntArray? = null, trafficStart: Double = 0.0) =
        nativeMarkLine(id, latLon, width, argb, z, hidden, traffic, trafficStart)
    private external fun nativeMarkLine(id: Long, latLon: DoubleArray, width: Float, argb: Int, z: Float, hidden: Int, traffic: IntArray?, trafficStart: Double)
    /** The arrows at the turns of a trip on [line]: [spans] = metres from the route's start where the turn of each step starts and ends, in pairs (empty = none);
     *  [current] = the step being driven; [all] = every arrow, else only the next ones; [width] of the blue line and one [point] in pixels; [picture] = a
     *  markImage with the shape in its left half and the inside in its right half; [colours] = inside, edge, then both for the step being driven. */
    external fun markArrows(line: Long, spans: DoubleArray, current: Int, all: Boolean, picture: Int, width: Float, point: Float, colours: IntArray)
    external fun markRemove(id: Long)
    /** iOS Maps' routes from Apple's directions server (C++ apple_directions.cpp: iOS's own request, decoded into the compact
     *  route JSON {status, routes:[{name, label, distanceMeters, expectedTime, polyline, steps, arrival, signals ...}]}).
     *  Blocks for the network (two requests): call from a worker thread. [mode] drive | walk | cycle | transit; [course] the
     *  car's course 0..360 or -1. On failure returns {"error": "..."} (also in the core log). */
    external fun directions(fromLat: Double, fromLng: Double, toLat: Double, toLng: Double, mode: String,
                            avoidTolls: Boolean, avoidHighways: Boolean, course: Double): String
    /** The rows of the route planner from Apple (C++ apple_planner.cpp). [points] = lat, lng of the start, every stop and the end;
     *  [avoidedTransit] = 1 metro, 2 rail, 3 light rail, 4 bus, 5 ferry; [departAt] and [now] in Unix seconds, departAt 0 = leave now.
     *  Returns {status, routes:[{name, expectedTime, distanceMeters, arrives, polyline, steps, climb ...}]} or {"error": "..."}.
     *  Blocks for the network: call from a worker thread. */
    external fun plannedRoutes(points: DoubleArray, mode: String, avoidTolls: Boolean, avoidHighways: Boolean, avoidedTransit: IntArray,
                               departAt: Double, now: Double): String

    /** The drawn pieces of a dashed line, [on] metres drawn and [off] metres left out: lat/lon pairs, a pair of NaN ends each piece (Rust zilch.rs). */
    external fun routeDashes(points: DoubleArray, on: Double, off: Double): DoubleArray

    // ---- live trip (C++ nav_session.cpp, owner 2026-12-19). Only com.iosmaps.core.nav.NavTrip calls these. ----
    /** Starts a trip to [lat]/[lng] named [name] (replaces a running one); [stepsOnly] = iOS "Steps" trip, nothing spoken;
     *  [transport] 0 car, 1 on foot, 2 bike. */
    external fun navStart(lat: Double, lng: Double, name: String, stepsOnly: Boolean, transport: Int)
    /** Trip settings: avoid tolls/highways (next route request), metric spoken distances, voice level 0 all / 1 alerts / 2 none,
     *  Apple's traffic alerts by car on/off. */
    external fun navSettings(avoidTolls: Boolean, avoidHighways: Boolean, metric: Boolean, voiceLevel: Int, trafficAlerts: Boolean)
    /** One GPS fix; negative accuracy / course / courseAccuracy / speed = unknown; [timeMs] wall clock when it was taken. */
    external fun navFix(lat: Double, lng: Double, accuracy: Double, course: Double, courseAccuracy: Double, speed: Double, timeMs: Long)
    external fun navPrecise(precise: Boolean)
    external fun navServiceFailed(reason: String)
    external fun navRetry()
    /** Answer of the traffic alert's card: true = its "Yes" (drive the faster route), false = "No" or X. */
    external fun navAnswerAlert(accept: Boolean)
    external fun navSelectAlternate(index: Int)
    /** A place on the way: it becomes the next stop once Apple has a route through it. */
    external fun navAddStop(lat: Double, lng: Double, name: String)
    external fun navRemoveStop(index: Int)
    /** At a stop: drive on. Before it: leave it out. */
    external fun navNextStop()
    /** The voice could not play prompt [seq] (audio focus refused): C++ may pick that line again while its window lasts. */
    external fun navSpokenResult(seq: Long, ok: Boolean)
    external fun navEnd(why: String)
    /** Blocks until the trip state version differs from [lastVersion] (or 1 s): {"version":n,"state":{...}}. Own thread only. */
    external fun navAwaitState(lastVersion: Long): String
    /** {routeVersion, routes:[current, alternates...], voiceLines:[...]} of the running trip. */
    external fun navRoutes(): String
}
