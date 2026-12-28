package com.iosmaps.rea

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.opengl.GLSurfaceView
import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.MutableTransitionState
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.rememberTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroidSize
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import kotlin.math.abs
import kotlin.math.min

/**
 * Look Around — Apple street-level panorama, opened from the binoculars button (HomeExtras.LookAroundButton).
 * Ported 2026-11-30 from applemaps-consumer-nav (ui/LookAround.kt PanoViewer + LookAroundTileTransform,
 * ui/PanoRenderer.kt, map/AppleLookAroundClient.kt; commit 8f1cef3). Apple six-face path only.
 *
 * Flow: tap binoculars → [LookAroundState.openAt] (selected place, else map centre) → the button's circle
 * EXPANDS into a full-screen black window (user 2026-11-30: "the button had to expand and transform") while the
 * coverage lookup runs on a worker thread → once the expand has settled, the GL panorama (PanoGlView) is
 * mounted and the prefetched six HEIC faces are uploaded. Done / Back collapses the window back into the button.
 * The GL view is first mounted after expansion and then retained outside the transient clip. While closed or
 * transitioning it is paused and INVISIBLE: a SurfaceView cannot ride Compose's growing clip. Reopening the
 * same ready panorama retains its renderer, textures and camera instead of mounting/uploading again.
 * Logs: "look ..." to DiagLog (imelog iosmaps-map). Phone UI unverified until the user taps it.
 */
object LookAroundState {
    var open by mutableStateOf(false); private set
    var scene by mutableStateOf<LookAroundScene?>(null); private set
    /** Decoded six faces for [scene]; downloaded ahead of time (prefetch on place select) so opening is instant. */
    var faces by mutableStateOf<List<RawPanoFace>?>(null); private set
    var status by mutableStateOf<String?>(null); private set
    /** Window bounds of the binoculars button: the expand starts from / collapses back to this circle. */
    var sourceBounds by mutableStateOf<Rect?>(null)
    private val scope = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + Dispatchers.Main)
    private var job: kotlinx.coroutines.Job? = null
    // Point the current scene/faces were loaded for. GPS jitter of a few metres must NOT reload (user 2026-11-30:
    // "look around keeps refreshing every time I close" — log showed the same panorama re-fetched at 11/15/20 m).
    private var loadedLat = Double.NaN; private var loadedLon = Double.NaN
    private const val REUSE_METERS = 40f

    private fun near(lat: Double, lon: Double): Boolean {
        if (loadedLat.isNaN()) return false
        val d = FloatArray(1); android.location.Location.distanceBetween(lat, lon, loadedLat, loadedLon, d)
        return d[0] < REUSE_METERS
    }

    /** preDownload — called when a place is selected (PlaceSearch.select): lookup + six faces in the background. */
    fun prefetch(lat: Double, lon: Double) {
        if (com.iosmaps.core.SmallIssues.reusable(near(lat, lon), faces != null, job?.isActive == true)) return
        DiagLog.post("look prefetch lat=${"%.5f".format(lat)} lon=${"%.5f".format(lon)}")
        load(lat, lon)
    }

    /** Binoculars tap: opens the window at once; reuses the pre-downloaded panorama when it is for this point. */
    fun openAt(lat: Double, lon: Double) {
        open = true
        val reuse = near(lat, lon)
        DiagLog.post("look open lat=${"%.5f".format(lat)} lon=${"%.5f".format(lon)} preloaded=${reuse && faces != null} inFlight=${reuse && job?.isActive == true}")
        // A completed failure remains retryable at the same point; active requests are not duplicated.
        if (!com.iosmaps.core.SmallIssues.reusable(reuse, faces != null, job?.isActive == true)) load(lat, lon)
    }

    private fun load(lat: Double, lon: Double) {
        job?.cancel()
        loadedLat = lat; loadedLon = lon
        // keep showing the current panorama until a different one is ready (no "Loading" flash for the same spot)
        if (scene == null) status = "Loading Look Around…"
        job = scope.launch {
            val r = withContext(Dispatchers.IO) { runCatching { AppleLookAroundClient.lookup(lat, lon) } }
            val s = r.getOrNull()?.takeIf { it.faces.size == 6 }
            r.exceptionOrNull()?.let { DiagLog.post("look failed ${it.javaClass.simpleName} ${it.message}") }
            DiagLog.post("look scene found=${r.getOrNull() != null} faces=${r.getOrNull()?.faces?.size ?: 0} distance=${r.getOrNull()?.distanceMeters?.toInt() ?: -1}")
            if (s == null) { scene = null; faces = null; status = if (r.isFailure) "Look Around couldn't load" else "Look Around isn't available here"; return@launch }
            if (s.panoId == scene?.panoId && faces != null) { status = null; DiagLog.post("look same panorama, kept"); return@launch }
            scene = s; faces = null; status = "Loading Look Around…"
            // Status stays "Loading Look Around…" until all six faces are decoded; one retry on a failed set.
            val f = loadFaces(s.faces, PanoMath.PRELOAD_RAW_FACE_SIZE, urgent = open) ?: loadFaces(s.faces, PanoMath.PRELOAD_RAW_FACE_SIZE, urgent = open)
            faces = f
            status = if (f == null) "Look Around couldn't load" else null
            DiagLog.post("look faces ${if (f == null) "failed" else "ready"} target=${PanoMath.PRELOAD_RAW_FACE_SIZE}")
        }
    }

    /** Done / Back: collapses the window; the downloaded panorama is kept so reopening the same spot is instant. */
    fun close() { open = false; DiagLog.post("look close") }
}

/** lookAroundTiming — expand/collapse durations + Apple's ExpoOut curve (consumer-nav AppleEasing.ExpoOut). */
private object LookAroundProvisional {
    // iOS LookAroundContainerViewController animateToModeTransition: CATransaction 0.45 s, kCAMediaTimingFunctionEaseInEaseOut (REA Maps 24B156, ev ui-la-tomode/frommode/toduration).
    const val expandMs = 380   // previous speed (default; user prefers it)
    const val collapseMs = 320
    const val iosMs = 450      // LiveTune.lookAroundIosTiming = true
    val expoOut = CubicBezierEasing(0.16f, 1f, 0.3f, 1f)
    val modeEase = CubicBezierEasing(0.42f, 0f, 0.58f, 1f) // CAMediaTimingFunction easeInEaseOut control points (enter/exit only)
}

/**
 * Purpose: keep one ready panorama viewer across Done/Back and repeated binoculars taps.
 * Invocation: MainScreen's permanently mounted LookAroundOverlay; LookAroundState still owns download reuse.
 * Contract: first GL mount waits for expansion; later close/open changes native visibility, not composition
 * lifetime. A different/unavailable face set may replace the viewer. Activity disposal releases its host.
 * Visual: existing black circle-to-fullscreen reveal and Done/attribution remain; hidden viewer has no gestures.
 * Verification: cached-open/GL-upload telemetry identifies the old remount path; syntax checks only, device pending.
 */
@Composable
internal fun LookAroundOverlay() {
    BackHandler(enabled = LookAroundState.open) { LookAroundState.close() }
    val visibility = remember { MutableTransitionState(false) }
    SideEffect { visibility.targetState = LookAroundState.open }
    val settled = LookAroundState.open && visibility.isIdle && visibility.currentState && visibility.targetState
    val s = LookAroundState.scene
    val f = LookAroundState.faces
    var viewerMounted by remember { mutableStateOf(false) }
    SideEffect { if (settled && s != null && f != null) viewerMounted = true }
    // retainedPanorama — sibling of the transient reveal; never keyed on open/settled.
    if (viewerMounted && s != null && f != null) PanoViewer(s, f, visible = settled)
    LookAroundExpandTransform(visibility = visibility, sourceBounds = LookAroundState.sourceBounds) {
        val panoramaInteractive = settled && viewerMounted && s != null && f != null
        // transitionInputShield — only loading/reveal/collapse blocks the whole window. Once ready, this
        // decorative sibling has no pointer handler, so the retained panorama's drag/pinch wins hit-testing.
        // Done remains a clickable child above it; hidden native view has neither visibility nor gestures.
        val shield = if (panoramaInteractive) Modifier else Modifier.pointerInput(Unit) {
            awaitPointerEventScope { while (true) awaitPointerEvent().changes.forEach { it.consume() } }
        }
        Box(Modifier.fillMaxSize().background(if (panoramaInteractive) Color.Transparent else Color.Black).then(shield)) {
            LookAroundState.status?.let {
                BasicText(it, Modifier.align(Alignment.Center), style = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = Color.White.copy(alpha = 0.85f)))
            }
            // donePill — top-right, as in the source viewer.
            Box(
                Modifier.align(Alignment.TopEnd).statusBarsPadding().padding(20.dp)
                    .clip(RoundedCornerShape(22.dp)).background(Color(0xCC000000)) // iOS LookAroundFloatingButtons UICornerRadius fixedRadius 22 (REA ev ui-la-btn-corners)
                    .clickable { LookAroundState.close() }.padding(horizontal = 16.dp, vertical = 9.dp),
            ) { BasicText("Done", style = TextStyle(fontFamily = MapsTypography.family, fontSize = 16.sp, color = Color.White)) }
            s?.let {
                Box(
                    Modifier.align(Alignment.BottomStart).navigationBarsPadding().padding(16.dp)
                        .clip(RoundedCornerShape(8.dp)).background(Color(0x66000000)).padding(horizontal = 10.dp, vertical = 5.dp),
                ) { BasicText("Apple Maps · ${it.distanceMeters.toInt()} m", style = TextStyle(fontSize = 11.sp, color = Color.White.copy(alpha = 0.85f))) }
            }
        }
    }
}

/**
 * lookAroundExpandTransform — the window is clipped to a rounded rect that travels and grows from the button's
 * circle (radius = half its height) to the full screen; collapse runs the same path back. Content is never scaled.
 * Contract: visibility belongs to LookAroundOverlay so the retained GL sibling shares the same settle gate.
 * Only this visual/touch chrome leaves composition when closed; the panorama host does not.
 * Verification: source/syntax review; unchanged tween durations, real transition acceptance pending.
 */
@Composable
private fun LookAroundExpandTransform(visibility: MutableTransitionState<Boolean>, sourceBounds: Rect?, content: @Composable () -> Unit) {
    var root by remember { mutableStateOf<Rect?>(null) }
    val clip = remember { Path() }
    if (!visibility.currentState && !visibility.targetState) return
    val transition = rememberTransition(visibility, label = "lookAroundExpand")
    val progress = transition.animateFloat(
        transitionSpec = { if (LiveTune.lookAroundIosTiming) tween(LookAroundProvisional.iosMs, easing = LookAroundProvisional.modeEase)
            else tween(if (targetState) LookAroundProvisional.expandMs else LookAroundProvisional.collapseMs, easing = LookAroundProvisional.expoOut) },
        label = "lookAroundExpandProgress",
    ) { if (it) 1f else 0f }
    Box(
        Modifier.fillMaxSize()
            .onGloballyPositioned { root = it.boundsInWindow() }
            .drawWithContent {
                val p = progress.value
                val r = root; val src = sourceBounds
                val from = if (r != null && src != null) src.translate(-r.left, -r.top) else Rect(0f, 0f, size.width, size.height)
                val rect = Rect(
                    from.left * (1f - p), from.top * (1f - p),
                    from.right + (size.width - from.right) * p, from.bottom + (size.height - from.bottom) * p,
                )
                val radius = from.height / 2f * (1f - p)
                clip.rewind(); clip.addRoundRect(RoundRect(rect, CornerRadius(radius, radius)))
                clipPath(clip) { this@drawWithContent.drawContent() }
            },
    ) { content() }
}

/**
 * Purpose/Visual: retained GL panorama with existing drag/pinch and tweened inertia.
 * Invocation: LookAroundOverlay passes visible only at the fully expanded, open state.
 * Contract: hidden state cancels inertia and removes gesture input, but preserves remembered camera and GL host.
 * New panorama identity resets camera; faces are uploaded only when the data/renderer identity changes.
 * Verification: Kotlin syntax/static lifecycle review; hidden-touch and repeat-open device checks pending.
 */
@Composable
private fun PanoViewer(scene: LookAroundScene, faces: List<RawPanoFace>, visible: Boolean) {
    val scope = rememberCoroutineScope()
    var bearingDeg by remember(scene.panoId) { mutableFloatStateOf(0f) }
    var pitchDeg by remember(scene.panoId) { mutableFloatStateOf(0f) }
    var fovYDeg by remember(scene.panoId) { mutableFloatStateOf(65f) }
    var glView by remember { mutableStateOf<GLSurfaceView?>(null) }
    var renderer by remember { mutableStateOf<PanoGlRenderer?>(null) }
    var maxTextureSize by remember { mutableIntStateOf(0) }
    val fling = remember(scene.panoId) { Animatable(0f) }
    LaunchedEffect(visible) { if (!visible) fling.stop() }
    Box(Modifier.fillMaxSize()) {
        PanoGlView(Modifier.fillMaxSize(), visible = visible, onTextureLimitKnown = { maxTextureSize = it }) { v, r -> glView = v; renderer = r }
        if (visible) Box(
            Modifier.fillMaxSize().pointerInput(scene.panoId) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    val tracker = VelocityTracker()
                    tracker.addPosition(down.uptimeMillis, Offset.Zero)
                    var trackedPan = Offset.Zero; var slopPan = Offset.Zero; var slopZoom = 1f
                    var pastSlop = false; var multi = false; var canceled = false
                    scope.launch { fling.stop() }
                    do {
                        val event = awaitPointerEvent()
                        canceled = event.changes.any { it.isConsumed }
                        if (!canceled) {
                            val pan = event.calculatePan(); val zoom = event.calculateZoom()
                            multi = multi || event.changes.count { it.pressed } > 1
                            trackedPan += pan
                            event.changes.firstOrNull { it.pressed || it.previousPressed }?.let { tracker.addPosition(it.uptimeMillis, trackedPan) }
                            if (!pastSlop) {
                                slopPan += pan; slopZoom *= zoom
                                val zoomMotion = abs(1f - slopZoom) * event.calculateCentroidSize(useCurrent = false)
                                if (slopPan.getDistance() > viewConfiguration.touchSlop || zoomMotion > viewConfiguration.touchSlop) pastSlop = true
                            }
                            if (pastSlop && (pan != Offset.Zero || zoom != 1f)) {
                                val w = size.width.coerceAtLeast(1); val h = size.height.coerceAtLeast(1)
                                val fovX = PanoMath.fovXdeg(fovYDeg, w.toFloat() / h)
                                bearingDeg -= pan.x / w * fovX
                                pitchDeg = (pitchDeg + pan.y / h * fovYDeg).coerceIn(-85f, 85f)
                                fovYDeg = (fovYDeg / zoom).coerceIn(30f, 100f)
                                pushCamera(renderer, glView, bearingDeg, pitchDeg, fovYDeg)
                                event.changes.forEach { if (it.positionChanged()) it.consume() }
                            }
                        }
                    } while (!canceled && event.changes.any { it.pressed })
                    if (pastSlop && !canceled && !multi) {
                        val vx = tracker.calculateVelocity().x
                        val w = size.width.coerceAtLeast(1); val h = size.height.coerceAtLeast(1)
                        val target = bearingDeg - vx / w * PanoMath.fovXdeg(fovYDeg, w.toFloat() / h) * 0.35f
                        scope.launch {
                            fling.snapTo(bearingDeg)
                            fling.animateTo(target, tween(500, easing = LookAroundProvisional.expoOut)) {
                                bearingDeg = value; pushCamera(renderer, glView, bearingDeg, pitchDeg, fovYDeg)
                            }
                        }
                    }
                }
            },
        )
    }
    LaunchedEffect(scene.panoId, renderer, faces) {
        val r = renderer ?: return@LaunchedEffect
        pushCamera(r, glView, bearingDeg, pitchDeg, fovYDeg)
        r.setRawFaces(faces); glView?.requestRender()
        DiagLog.post("look gl faces set")
    }
}

private fun pushCamera(r: PanoGlRenderer?, v: GLSurfaceView?, bearingDeg: Float, pitchDeg: Float, fovYDeg: Float) {
    r ?: return
    r.yawRad = Math.toRadians(bearingDeg.toDouble()).toFloat()
    r.pitchRad = Math.toRadians(pitchDeg.toDouble()).toFloat()
    r.fovYRad = Math.toRadians(fovYDeg.toDouble()).toFloat()
    v?.requestRender()
}

/** Downloads + decodes the six Apple HEIC faces at a bounded size (source loadRawPanoFaces). null on any failure. */
/** One background-priority thread for Look Around face download + HEIC decode (user 2026-12-05: "it can load but always
 * low priority"). Trace user-20261205-0756: the place-select prefetch decoded 30 faces at 80-330 ms each on normal-priority
 * IO threads while the place card animated; THREAD_PRIORITY_BACKGROUND lets the UI/RenderThread win the CPU. */
private val lookAroundLowPriority = java.util.concurrent.Executors.newSingleThreadExecutor { r ->
    Thread({ android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND); r.run() }, "LookAroundLoad").apply { isDaemon = true }
}.asCoroutineDispatcher()

/** lookAroundParallelFaces (2026-12-06): the six faces DOWNLOAD in parallel on IO (was one after another — phone trace
 * 14:34 showed Look Around opened from the map waiting ~2 s with almost no frames drawn). Decode: background-priority
 * single thread for place-select prefetch (unchanged, keeps the card smooth); when the user has the window open and is
 * waiting ([urgent]), decode on Dispatchers.Default. Result order is still index 0..5. Log "look faces ready ... ms=". */
private suspend fun loadFaces(faces: List<LookAroundFace>, targetSize: Int, urgent: Boolean): List<RawPanoFace>? {
    val decoded = java.util.Collections.synchronizedList(mutableListOf<RawPanoFace>())
    val decodeOn = if (urgent) Dispatchers.Default else lookAroundLowPriority
    val t0 = System.nanoTime()
    return try {
        kotlinx.coroutines.coroutineScope {
            faces.sortedBy(LookAroundFace::index).map { face ->
                async(Dispatchers.IO) {
                    val body = downloadFace(face)
                    withContext(decodeOn) { decodeFace(face, body, targetSize) }.also { decoded += it }
                }
            }.map { it.await() }
        }.takeIf { it.map { f -> f.calibration.index } == (0..5).toList() }
            ?.also { DiagLog.post("look faces parallel urgent=$urgent ms=${(System.nanoTime() - t0) / 1_000_000}") }
            ?: throw java.io.IOException("Apple HEIC face set was incomplete")
    } catch (c: CancellationException) {
        synchronized(decoded) { decoded.forEach { it.bitmap.recycle() } }; throw c
    } catch (e: Exception) {
        DiagLog.post("look face ${e.javaClass.simpleName} ${e.message}")
        synchronized(decoded) { decoded.forEach { it.bitmap.recycle() } }; null
    }
}

private suspend fun downloadFace(face: LookAroundFace): ByteArray {
    currentCoroutineContext().ensureActive()
    val conn = (URL(face.url).openConnection() as HttpURLConnection).apply { connectTimeout = 12000; readTimeout = 20000; instanceFollowRedirects = true }
    val body = try { conn.inputStream.use(::readBoundedFace) } finally { conn.disconnect() }
    if (body.isEmpty()) throw java.io.IOException("Apple HEIC face was empty")
    return body
}

private fun decodeFace(face: LookAroundFace, body: ByteArray, targetSize: Int): RawPanoFace {
            val bitmap = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                ImageDecoder.decodeBitmap(ImageDecoder.createSource(ByteBuffer.wrap(body))) { decoder, info, _ ->
                    decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE // GL upload needs a readable bitmap
                    val scale = min(1f, targetSize.toFloat() / maxOf(info.size.width, info.size.height).toFloat())
                    decoder.setTargetSize((info.size.width * scale).toInt().coerceAtLeast(1), (info.size.height * scale).toInt().coerceAtLeast(1))
                }
            } else {
                val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                BitmapFactory.decodeByteArray(body, 0, body.size, bounds)
                if (bounds.outWidth <= 0 || bounds.outHeight <= 0) throw java.io.IOException("Apple HEIC bounds were invalid")
                var sample = 1
                while (maxOf(bounds.outWidth, bounds.outHeight) / (sample * 2) >= targetSize) sample *= 2
                BitmapFactory.decodeByteArray(body, 0, body.size, BitmapFactory.Options().apply { inSampleSize = sample; inPreferredConfig = Bitmap.Config.ARGB_8888 })
                    ?: throw java.io.IOException("Apple HEIC decode returned null")
            }
    return RawPanoFace(face, bitmap)
}

private fun readBoundedFace(input: java.io.InputStream): ByteArray {
    val limit = 8 * 1024 * 1024
    val out = ByteArrayOutputStream(32 * 1024); val buf = ByteArray(16 * 1024); var total = 0
    while (true) {
        val n = input.read(buf); if (n < 0) break
        total += n; if (total > limit) throw java.io.IOException("Apple HEIC face exceeded $limit bytes")
        out.write(buf, 0, n)
    }
    return out.toByteArray()
}
