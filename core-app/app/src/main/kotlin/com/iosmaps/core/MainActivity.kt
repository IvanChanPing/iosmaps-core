package com.iosmaps.core

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.SharedPreferences
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.os.Build
import android.os.Bundle
import android.util.Base64
import android.view.MotionEvent
import android.view.VelocityTracker
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * MainActivity — the only screen of "iOS Maps Core" (launcher label). Compose shell only: all map work (network, decode,
 * Vulkan drawing) is native, in libiosmapscore (app/src/main/cpp). This file hosts the map surface and shows the core's status.
 * Since 2026-12-18 it also hosts the iOS Maps REA screens (search, place cards, pins, routes; ReaActivity) over the map:
 * Core's renderer draws their pins/lines (CoreMap -> NativeCore.mark*), every map touch also goes to CoreMapEvents
 * (taps/long presses; camera listeners from map frames), and the REA map wiring
 * starts once the first map frame is on screen (CoreMap camera calls need a presented frame).
 * Status: slice 1 (one Apple tile), CI-emulator checked only.
 */
class MainActivity : com.iosmaps.rea.ReaActivity() {
    // REA screens port (owner 2026-12-18): the REA map object (CoreMap) and its pin/line layer over the map surface.
    private lateinit var coreMap: com.iosmaps.rea.coremap.CoreMap
    private lateinit var coreEvents: com.iosmaps.rea.coremap.CoreMapEvents
    private var reaMapWired = false
    // Purpose: own first-window readiness before asynchronous preference composition can draw a status-only frame.
    // Invocation: onCreate -> CoreScreen -> MapSurface's UI-ready callback; close in onDestroy.
    // Contract: Activity-local gate, no renderer/cache ownership. Verification: unchanged Actions recreate captures.
    private lateinit var firstMapDraw: FirstMapDraw
    // networkWatch — tells the native core when the default network is usable (connected, or validated = DNS and internet
    // checked by the system), so a tile load that failed offline or before DNS was ready retries at once instead of
    // waiting out its back-off. Callbacks arrive on ConnectivityManager's own handler thread (one thread, so no locking);
    // only real transitions are reported (new network, or validated changing), never repeated capability updates such as
    // signal strength, so the back-off is not cut short again and again.
    private val networkWatch = object : ConnectivityManager.NetworkCallback() {
        private var lastReported: Pair<Network, Boolean>? = null
        private fun report(network: Network, validated: Boolean) {
            val key = network to validated
            if (key == lastReported) return
            lastReported = key
            NativeCore.networkChanged()
        }
        override fun onAvailable(network: Network) = report(network, false)
        override fun onCapabilitiesChanged(network: Network, capabilities: NetworkCapabilities) =
            report(network, capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED))
        override fun onLost(network: Network) {
            if (lastReported?.first == network) lastReported = null
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Built tiles live in the app's cache folder (Android may clear it when storage is low; the map then downloads again).
        NativeCore.offlineFolder(com.iosmaps.rea.OfflineMaps.folder(this).absolutePath)
        NativeCore.start(assets, Build.MODEL, if (BuildConfig.DIAG) BuildConfig.DIAG_URL else "off", BuildConfig.BUILD_ID, File(cacheDir, "tiles").absolutePath)
        com.iosmaps.rea.OfflineMaps.onOpen(this)   // its settings, updates of downloaded areas
        NativeCore.observeStatus()
        FlyoverLoader.start(applicationContext)   // item 13c-S2: idle until satellite mode plans Flyover tiles
        installJavaCrashNote()
        if (savedInstanceState == null) Thread({ reportPreviousExits() }, "exit-report").start()
        getSystemService(ConnectivityManager::class.java).registerDefaultNetworkCallback(networkWatch)
        reaInit()
        coreMap = com.iosmaps.rea.coremap.CoreMap(this)
        coreEvents = com.iosmaps.rea.coremap.CoreMapEvents(this, coreMap)
        firstMapDraw=FirstMapDraw(window.decorView)
        restoreMapLink(savedInstanceState, intent)   // retain an unconsumed Apple Maps link across recreation
        setContent {
            Box(Modifier.fillMaxSize()) {
                CoreScreen(
                    firstMapReady = { firstMapDraw.ready(); if (!reaMapWired) { reaMapWired = true; reaMapReady(coreMap) } },
                    onMapView = { mapView = it; com.iosmaps.rea.OfflineMaps.surface = java.lang.ref.WeakReference(it as android.view.SurfaceView) },
                    onMapTouch = { e, forward ->
                        if (e.actionMasked == MotionEvent.ACTION_DOWN) com.iosmaps.core.nav.NavMapLayer.userTouched()   // nav: show Recenter
                        // One-finger zoom (second tap held and dragged): the native pan is not fed, and at the end called off so nothing slides on.
                        val zooming = coreEvents.oneFingerZoom(e.actionMasked, e.y, e.pointerCount)
                        if (!zooming) forward(e)
                        else if (e.actionMasked != MotionEvent.ACTION_MOVE) MotionEvent.obtain(e).let { it.action = MotionEvent.ACTION_CANCEL; forward(it); it.recycle() }
                        if (!zooming || e.actionMasked != MotionEvent.ACTION_MOVE) coreEvents.onTouch(e.actionMasked, e.x, e.y, e.pointerCount)
                    },
                )
                // usingOfflineLabel — white capsule under the clock while only saved maps are used; not during a trip.
                val trip = com.iosmaps.core.nav.NavTrip.state.collectAsState().value
                if (trip == null || trip.trip == 0L || !trip.active || trip.ended) com.iosmaps.rea.UsingOfflineLabel(Modifier.align(Alignment.TopCenter))
                // The search card and buttons are away while the crop frame is up (alpha only: they keep their state).
                Box(Modifier.fillMaxSize().graphicsLayer { alpha = if (com.iosmaps.rea.OfflineMaps.picking) 0f else 1f }) { ReaContent() }
                com.iosmaps.rea.OfflineAreaPicker()   // the frame over the map: Profile > Offline Maps > Download New Map
                com.iosmaps.rea.OfflinePages()   // Offline Maps: list, search, one map
                UpdateDialog(this@MainActivity)   // "Build N is available" pop-up (Updater.kt)
            }
        }
    }

    // Installer ownership ends on Android's actual activity result, never on a speculative onStart.
    private val updateInstaller = registerForActivityResult(androidx.activity.result.contract.ActivityResultContracts.StartActivityForResult()) {
        Updater.installerReturned(this)
    }
    internal fun launchUpdateInstaller(intent: android.content.Intent) { updateInstaller.launch(intent) }

    override fun onNewIntent(intent: android.content.Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        openMapLink(intent)
    }

    // Retry admission follows the activity lifecycle (resumed = in front of the user), not the surface: screen-off can
    // pause the activity while its surface stays alive.
    override fun onResume() {
        super.onResume()
        NativeCore.setResumed(true)
        coreEvents.start()   // camera listeners for the REA screens while in front
    }

    override fun onStart() {
        super.onStart()
        Updater.onOpen(this)   // Check for updates: a newer GitHub build -> pop-up (Updater.kt)
        // New map data from Apple: read the update file on every open; the map renews itself, no app update needed.
        com.iosmaps.rea.flyover.FlyoverRules.onOpen(filesDir, { NativeCore.log("map update: $it") }) { r, flyoverChanged ->
            NativeCore.mapUpdate(r.tiles[1] ?: 0L, r.tiles[7] ?: 0L, r.stylesheet, flyoverChanged)
            FlyoverLoader.dropReplaced()
        }
    }

    override fun onPause() {
        NativeCore.setResumed(false)
        coreEvents.stop()
        com.iosmaps.rea.OfflineMaps.onLeave(this)
        super.onPause()
    }

    /** Memory list item 2 (2026-12-14): Android's trim signal reaches the map engine. UI_HIDDEN (20) when the app leaves
     * the screen keeps only the last view's tiles; BACKGROUND (40, still delivered on API 34+) drops all GPU tiles. The
     * native side only records the level here; its render thread frees and logs "memory trim ..." (auto-uploaded). */
    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        NativeCore.trimMemory(level)
    }

    override fun onDestroy() {
        firstMapDraw.close()
        getSystemService(ConnectivityManager::class.java).unregisterNetworkCallback(networkWatch)
        super.onDestroy()
    }

    // crashReport — on launch (background thread "exit-report"), uploads why the app's earlier runs ended, so a crash on the
    // phone reaches the developer with no user action: Android's ApplicationExitInfo (API 30+) reason/status/memory/description,
    // for a native crash (API 31+) the system crash report = tombstone protobuf, base64 in 480-char parts (decode on the box with
    // protoc + AOSP debuggerd tombstone.proto, symbolise with the release's iosmaps-core-arm64-symbols.so), for other reasons
    // the trace text (e.g. ANR thread dump), plus the Java stack saved by javaCrashNote. Each exit is reported once (newest
    // reported timestamp kept in SharedPreferences "exitinfo").
    private fun reportPreviousExits() {
        File(filesDir, JAVA_CRASH_FILE).takeIf { it.exists() }?.let { note ->
            note.readLines().take(80).forEach { NativeCore.log("javacrash $it") }
            note.delete()
        }
        val prefs = getSharedPreferences("exitinfo", MODE_PRIVATE)
        val seen = prefs.getLong("lastTimestamp", 0L)
        val exits = getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 5)
        for (exit in exits.sortedBy { it.timestamp }) {
            if (exit.timestamp <= seen) continue
            NativeCore.log("exitinfo time=${exit.timestamp} reason=${exit.reason} status=${exit.status} importance=${exit.importance} " +
                "pss=${exit.pss}kB rss=${exit.rss}kB desc=${exit.description}")
            val trace = try { exit.traceInputStream?.use { it.readBytes() } } catch (e: Exception) {
                NativeCore.log("exitinfo time=${exit.timestamp} trace unreadable: $e"); null
            } ?: continue
            if (exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE) {
                val parts = Base64.encodeToString(trace, Base64.NO_WRAP).chunked(480)
                parts.forEachIndexed { i, part -> NativeCore.log("exitinfo tombstone time=${exit.timestamp} part=${i + 1}/${parts.size} $part") }
            } else {
                String(trace).lineSequence().take(400).forEach { NativeCore.log("exitinfo trace $it") }
            }
        }
        exits.maxOfOrNull { it.timestamp }?.let { if (it > seen) prefs.edit().putLong("lastTimestamp", it).apply() }
    }

    // javaCrashNote — an uncaught Java/Kotlin exception's stack is written to files/java-crash.txt before the process dies
    // (the log upload thread cannot flush in time); reportPreviousExits uploads it on the next launch. Installed once per
    // process and chained to the previous handler, so the normal crash behaviour is unchanged.
    private fun installJavaCrashNote() {
        if (crashNoteInstalled) return
        crashNoteInstalled = true
        val dir = filesDir
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            runCatching { File(dir, JAVA_CRASH_FILE).writeText("thread=${thread.name}\n" + error.stackTraceToString()) }
            previous?.uncaughtException(thread, error)
        }
    }

    private companion object {
        const val JAVA_CRASH_FILE = "java-crash.txt"
        @Volatile var crashNoteInstalled = false
    }
}

// forwardTouch — the pointers that are still down after this event (the one lifted by ACTION_POINTER_UP is left out; UP and
// CANCEL send none), in raw view pixels, with the masked action. Nothing else happens on the UI thread.
internal fun forwardTouch(event: MotionEvent) {
    val action = event.actionMasked
    val lifted = if (action == MotionEvent.ACTION_POINTER_UP) event.actionIndex else -1
    val keep = if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) 0
               else event.pointerCount - (if (lifted >= 0) 1 else 0)
    val ids = IntArray(keep); val xs = FloatArray(keep); val ys = FloatArray(keep)
    var n = 0
    if (keep > 0) for (i in 0 until event.pointerCount) {
        if (i == lifted) continue
        ids[n] = event.getPointerId(i); xs[n] = event.getX(i); ys[n] = event.getY(i); n++
    }
    val at = if (android.os.Build.VERSION.SDK_INT >= 34) event.eventTimeNanos else event.eventTime * 1_000_000L
    NativeCore.touch(action, ids, xs, ys, at)
    trackFling(event)
}

// Fling release speed (owner 2026-12-17 "Sling velocit"): the platform VelocityTracker smooths the last touch samples
// (Android docs: addMovement each event, computeCurrentVelocity(1000) = px/s). Only a gesture that stayed one finger
// flings (OURS until the iOS capture shows otherwise); a new touch-down stops the slide natively. UI thread only.
private var velocityTracker: VelocityTracker? = null
private var gestureMaxPointers = 0
private fun trackFling(event: MotionEvent) {
    when (event.actionMasked) {
        MotionEvent.ACTION_DOWN -> { velocityTracker?.recycle(); velocityTracker = VelocityTracker.obtain(); gestureMaxPointers = 1 }
        MotionEvent.ACTION_POINTER_DOWN -> gestureMaxPointers = maxOf(gestureMaxPointers, event.pointerCount)
    }
    val tracker = velocityTracker ?: return
    tracker.addMovement(event)
    when (event.actionMasked) {
        MotionEvent.ACTION_UP -> {
            if (gestureMaxPointers == 1) {
                val id = event.getPointerId(0)
                tracker.computeCurrentVelocity(1000)
                NativeCore.fling(tracker.getXVelocity(id), tracker.getYVelocity(id))
            }
            tracker.recycle(); velocityTracker = null
        }
        MotionEvent.ACTION_CANCEL -> { tracker.recycle(); velocityTracker = null }
    }
}

@Composable
private fun CoreScreen(firstMapReady: () -> Unit, onMapView: (android.view.View) -> Unit, onMapTouch: (MotionEvent, (MotionEvent) -> Unit) -> Unit) {
    val app = LocalContext.current.applicationContext
    var preferences by remember { mutableStateOf<SharedPreferences?>(null) }
    // Purpose: restore the display-only option before the first map surface, without disk reads on the UI thread.
    // Invocation: screen creation. Contract: platform preferences own persistence; native receives only a boolean.
    // Verification: Actions toggles/recreates this screen and checks the actual switch and native draw counters.
    LaunchedEffect(app) {
        val stored = withContext(Dispatchers.IO) {
            app.getSharedPreferences("map-display", Context.MODE_PRIVATE).let { Triple(it, it.getBoolean("markings", true), it.getBoolean("oblique", false)) }
        }
        NativeCore.setMarkingsVisible(stored.second)
        MapDisplay.restorePlaceIcons(withContext(Dispatchers.IO) { stored.first.getBoolean("placeIcons", true) })
        MapDisplay.restoreBuildingLines(withContext(Dispatchers.IO) { stored.first.getBoolean("buildingLines", false) })
        MapDisplay.restoreIndoor(withContext(Dispatchers.IO) { stored.first.getBoolean("indoor", true) })
        MapDisplay.restoreHiking(withContext(Dispatchers.IO) { stored.first.getBoolean("hiking", false) })
        MapDisplay.restoreExactGlobe(withContext(Dispatchers.IO) { stored.first.getBoolean("exactGlobe", true) })
        NativeCore.setOblique(stored.third)
        NativeCore.setBuildings3d(stored.third)
        val storedSatellite = withContext(Dispatchers.IO) { stored.first.getBoolean("satellite", false) }
        NativeCore.setSatellite(storedSatellite)
        MapDisplay.restore(markings = stored.second, oblique = stored.third, satellite = storedSatellite,
            statusBox = withContext(Dispatchers.IO) { stored.first.getBoolean("statusBox", false) })
        preferences = stored.first
    }
    Box(Modifier.fillMaxSize()) {
        // mapSurface — full-screen SurfaceView; native Vulkan draws into it (render thread in core.cpp). Its touch listener
        // only forwards raw pointers (pan / pinch are recognised natively, camera.cpp).
        // Purpose: expose the map by content description; SurfaceView inherits the accessibility class android.view.View.
        // Invocation: GestureTest selects "Map" through UiAutomator. Contract: identity only; touch/surface ownership unchanged.
        // Visual: full-screen map below the status text; no visible label added. Verification: scenario 3 in core-app.yml (CI).
        if (preferences != null) AndroidView(modifier = Modifier.fillMaxSize(), factory = { context ->
            MapSurface(context,firstMapReady).apply {
                contentDescription = "Map"
                setOnTouchListener { view, event ->
                    // Every move at once instead of one bundle per refresh; navcam touch_path.rs evens them out for each picture.
                    if (event.actionMasked == MotionEvent.ACTION_DOWN) view.requestUnbufferedDispatch(event)
                    onMapTouch(event, ::forwardTouch)
                    if (event.actionMasked == MotionEvent.ACTION_UP) view.performClick(); true }
                onMapView(this)
            }
        })
        // Keep the map surface mounted while guidance owns the screen.
        val trip = com.iosmaps.core.nav.NavTrip.state.collectAsState().value
        val navigating = trip != null && trip.trip != 0L && trip.active && !trip.ended
        // Browse 3D locks pitch and heading. During guidance keep the buildings but let
        // the follow camera tilt and turn. Restore the saved browse view on End Route.
        LaunchedEffect(navigating, MapDisplay.oblique, preferences, com.iosmaps.rea.OfflineMaps.picking) {
            if (preferences != null) NativeCore.setOblique(MapDisplay.oblique && !navigating && !com.iosmaps.rea.OfflineMaps.picking)
        }
        // Turn-by-turn starts in 3D (owner 2026-12-24) unless its own Map card was set to 2D; after the trip the browse map's choice is back.
        var guided by remember { mutableStateOf(false) }
        LaunchedEffect(navigating) {
            NativeCore.setNavColours(app.getSharedPreferences(com.iosmaps.core.nav.NavTrip.SETTINGS, Context.MODE_PRIVATE).getBoolean(com.iosmaps.core.nav.NavTrip.KEY_NAV_COLORS, true))
            NativeCore.setNavLook(navigating)
            if (navigating) {
                guided = true
                NativeCore.setBuildings3d(app.getSharedPreferences(com.iosmaps.core.nav.NavTrip.SETTINGS, Context.MODE_PRIVATE).getBoolean("nav3D", true))
            } else if (guided) { guided = false; NativeCore.setBuildings3d(MapDisplay.oblique || com.iosmaps.rea.MapChromeState.buildings) }
        }
        if (navigating) return@Box
        if (MapDisplay.statusBox) CoreStatus(Modifier.align(Alignment.TopStart))   // Preferences > Map > "Status box"
        // The 3D buildings / Satellite / Lanes & crosswalks switches moved to Profile > Preferences > Map (MapDisplay.kt,
        // owner 2026-12-23 "the floating toggles, put them in the settings page").
    }
}

/** Purpose: isolate status recomposition from the native map surface.
 * Invocation: CoreScreen's top-left overlay. Contract: collects the existing conflated native event stream; no timer,
 * JNI call, or map mutation on the UI thread. Native foreground admission suppresses background publications.
 * Visual: unchanged small white 11sp text on translucent black, 40dp from top and 8dp from left.
 * Verification: Actions startup/resume screenshots and per-thread tour CPU samples. */
@Composable
private fun CoreStatus(modifier: Modifier) {
    val status by NativeCore.statusText.collectAsState()
    BasicText(
        status,
        style = TextStyle(color = Color.White, fontSize = 11.sp),
        modifier = modifier.padding(top = 40.dp, start = 8.dp)
            .background(Color(0x99000000)).padding(6.dp),
    )
}
