package com.iosmaps.rea

import com.iosmaps.core.R

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PagerDefaults
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import io.github.ezoushen.blur.cmp.BlurOverlay
import io.github.ezoushen.blur.cmp.BlurOverlayConfig
import io.github.ezoushen.blur.cmp.rememberBlurOverlayState

/** Purpose: shared opening motion and selectable backdrop for the two existing photo dialogs.
 * Invocation: PhotoViewer (photo tap) and PhotoGrid (More) receive the panel modifier from this host.
 * Contract: one composition-owned Animatable; disposal cancels it, reopening creates a fresh clock.
 * No image copying, layout changes, delayed dismissal or gesture interception. Values below are tuning
 * choices, not extracted Apple constants; the saved iPhone17Pro light video at 1080–1082s establishes
 * the inset-panel growth/fade pattern, not an exact curve. Off uses the existing Dialog and allocates
 * no blur-cmp state. On uses BlurOverlay's supported single Dialog host, which captures lower windows
 * including the map; nested photo dialogs inherit its stack. Radius and panel follow the same clock.
 * The native-window alternative uses the original Dialog with an API-31 blur-behind controller;
 * system-disabled native blur retains the original dim fallback. Off creates neither controller.
 * Visual: centered panel grows from 92% to full size, fades in, and loses its temporary rounded corners.
 * Verification: Kotlin syntax/source review; compilation and actual device motion remain unverified. */
@Composable
private fun PhotoPresentationDialog(onDismissRequest: () -> Unit, content: @Composable (Modifier) -> Unit) {
    val progress = remember { Animatable(0f) }
    LaunchedEffect(Unit) { progress.animateTo(1f, tween(400, easing = FastOutSlowInEasing)) }
    val motion = Modifier.graphicsLayer {
        val p = progress.value
        scaleX = 0.92f + 0.08f * p
        scaleY = scaleX
        alpha = p
        shape = RoundedCornerShape((16f * (1f - p)).dp)
        clip = p < 1f
    }
    if (BlurPreferences.photoBackdrop && BlurPreferences.photoEngine == PhotoBackdropEngine.BlurCmp) {
        val state = rememberBlurOverlayState(BlurOverlayConfig.Default.copy(radius = 0f))
        val radius = BlurOverlayConfig.Default.radius * progress.value
        SideEffect { state.setRadius(radius) }
        BlurOverlay(state = state, modifier = Modifier.fillMaxSize(), onDismissRequest = onDismissRequest) {
            content(motion)
        }
    } else {
        Dialog(onDismissRequest = onDismissRequest,
            properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
            if (BlurPreferences.photoBackdrop && BlurPreferences.photoEngine == PhotoBackdropEngine.NativeWindow && android.os.Build.VERSION.SDK_INT >= 31) {
                NativePhotoBackdrop(BlurOverlayConfig.Default.radius * progress.value)
            }
            content(motion)
        }
    }
}

/** Purpose (user 2026-12-04 "make photos click and zoom"): tapping a place-card photo opens a black full-screen viewer.
 * Swipe sideways between the loaded photos; pinch (1x-5x) or double-tap (1x <-> 2.5x) to zoom; drag pans while zoomed; X closes.
 * Gestures: the zoom handler consumes only with two fingers or while zoomed, so a one-finger swipe at 1x still pages.
 * Pager snap uses tween(300) (no physics animation). Open/close logged to DiagLog.
 * Invocation/Visual: photo tap presents the existing viewer through PhotoPresentationDialog's inset growth/fade.
 * Contract: photo-name keys preserve the visible image through earlier-slot retries; Rust bounds pan at every zoom/resize.
 * Verification: Rust geometry tests and Kotlin syntax; Android gestures and on-device feel need runtime checks. */
@Composable
internal fun PhotoViewer(images: List<ImageBitmap>, keys: List<String>, start: Int, title: String, onClose: () -> Unit) {
    LaunchedEffect(Unit) { DiagLog.post("photo viewer open index=$start of ${images.size}") }
    PhotoPresentationDialog(onDismissRequest = { DiagLog.post("photo viewer close"); onClose() }) { motion ->
        val pager = rememberPagerState(initialPage = start.coerceIn(0, (images.size - 1).coerceAtLeast(0))) { images.size }
        var zoomed by remember { mutableStateOf(false) }
        Box(Modifier.fillMaxSize().then(motion).background(Color.Black)) {
            // Stable photo names retain the visible image when an earlier failed slot finishes loading.
            HorizontalPager(pager, Modifier.fillMaxSize(), key = { keys[it] }, userScrollEnabled = !zoomed,
                flingBehavior = PagerDefaults.flingBehavior(pager, snapAnimationSpec = tween(300, easing = FastOutSlowInEasing))) { page ->
                ZoomableImage(images[page], "Photo ${page + 1} of $title") { if (page == pager.currentPage) zoomed = it }
            }
            Box(Modifier.align(Alignment.TopEnd).statusBarsPadding().padding(16.dp).size(36.dp).clip(CircleShape)
                .background(Color.White.copy(alpha = 0.2f)).clickable { DiagLog.post("photo viewer close"); onClose() },
                contentAlignment = Alignment.Center) {
                Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(13.dp), colorFilter = ColorFilter.tint(Color.White))
            }
            if (images.size > 1) BasicText("${pager.currentPage + 1} of ${images.size}",
                Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(bottom = 16.dp),
                style = TextStyle(fontFamily = MapsTypography.family, color = Color.White.copy(alpha = 0.8f), fontSize = 15.sp))
        }
    }
}

@Composable
private fun ZoomableImage(image: ImageBitmap, description: String, onZoomChange: (Boolean) -> Unit) {
    // PhotoViewer supplies a stable identity; scale resets only for a new bitmap. ContentScale.Fit matches Rust's geometry.
    var scale by remember(image) { mutableFloatStateOf(1f) }
    var offset by remember(image) { mutableStateOf(Offset.Zero) }
    var viewport by remember { mutableStateOf(androidx.compose.ui.unit.IntSize.Zero) }
    // Rust bounds the fitted image in pixels; resize and every gesture share the same clamp.
    fun bounded(value: Offset): Offset = com.iosmaps.core.SmallIssues.pan(image.width, image.height,
        viewport.width, viewport.height, scale, value.x, value.y).let { Offset(it[0].toFloat(), it[1].toFloat()) }
    Image(image, description, contentScale = ContentScale.Fit, modifier = Modifier.fillMaxSize()
        .onSizeChanged { viewport = it; offset = bounded(offset) }
        .pointerInput(image) {
            detectTapGestures(onDoubleTap = {
                if (scale > 1f) { scale = 1f; offset = Offset.Zero } else scale = 2.5f
                offset = bounded(offset); onZoomChange(scale > 1f)
            })
        }
        .pointerInput(image) {
            awaitEachGesture {
                awaitFirstDown(requireUnconsumed = false)
                do {
                    val event = awaitPointerEvent()
                    if (event.changes.size > 1 || scale > 1f) {
                        scale = (scale * event.calculateZoom()).coerceIn(1f, 5f)
                        offset = bounded(if (scale <= 1f) Offset.Zero else offset + event.calculatePan())
                        onZoomChange(scale > 1f)
                        event.changes.forEach { if (it.positionChanged()) it.consume() }
                    }
                } while (event.changes.any { it.pressed })
            }
        }
        .graphicsLayer { scaleX = scale; scaleY = scale; translationX = offset.x; translationY = offset.y })
}

/** PhotoGrid — iOS "PhotosFeedView" opened from the photo row's More tile (user 2026-12-05: tapping a photo opens the
 * single photo, "clicking more opens a grid"). Layout from the iOS 26 sim element dump 019_G_tartine_photo_open_tree
 * (iPhone 17 Pro, 402 pt wide): hero photo full width x 400; then 3 columns of 132 pt squares at 134 pt pitch (2 pt gap)
 * in a repeating pattern: [small, 2x2 big on the right, small] / row of 3 / [2x2 big on the left, small, small] / row of 3.
 * Header (PhotoFeedHeader) stays on top of a white fade: bold 2-line title at x16 y70, "<Place> · N photos" under it,
 * 44 pt round Close at x342. iOS title is "Photos from <sources>"; Google photos here carry no source list, so it says
 * "Photos". N = photos Google returned (max 10), not the place's full count. Tap a tile -> PhotoViewer at that photo.
 * Sizes are LiveTune hooks (photoGridGapDp, photoGridHeroRatio, photoGridFadeDp). Logs "photo grid open/close/tap".
 * Invocation/Visual: More presents this same grid through PhotoPresentationDialog's inset growth/fade.
 * Contract: shared opening clock only; grid measurement, scrolling, photo tap and immediate dismissal remain unchanged.
 * Verification: opening change syntax/source checked only; compilation and on-device feel unverified. */
@Composable
internal fun PhotoGrid(slots: List<PlacePhotoSlot>, placeName: String, onClose: () -> Unit) {
    LaunchedEffect(Unit) { DiagLog.post("photo grid open n=${slots.size}") }
    var viewer by remember { mutableStateOf<Int?>(null) }
    val close = { DiagLog.post("photo grid close"); onClose() }
    PhotoPresentationDialog(onDismissRequest = close) { motion ->
        BoxWithConstraints(Modifier.fillMaxSize().then(motion).background(MapsAppearance.panel)) {
            val w = maxWidth
            val gap = LiveTune.photoGridGapDp.dp
            val u = (w - gap * 2) / 3
            val big = u * 2 + gap
            val groups = remember(slots.size) { photoGridGroups(slots.size) }
            val open: (Int) -> Unit = { DiagLog.post("photo grid tap $it"); viewer = it }
            LazyColumn(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(gap)) {
                if (slots.isNotEmpty()) item(key = "hero") { GridTile(slots[0], 0, placeName, Modifier.fillMaxWidth().height(w * LiveTune.photoGridHeroRatio), open) }
                items(groups.size) { gi ->
                    val (kind, idx) = groups[gi]
                    Row(horizontalArrangement = Arrangement.spacedBy(gap)) {
                        when (kind) {
                            0 -> { // small / small stacked on the left, big on the right
                                Column(verticalArrangement = Arrangement.spacedBy(gap)) {
                                    GridTile(slots[idx[0]], idx[0], placeName, Modifier.size(u), open)
                                    GridTile(slots[idx[2]], idx[2], placeName, Modifier.size(u), open)
                                }
                                GridTile(slots[idx[1]], idx[1], placeName, Modifier.size(big), open)
                            }
                            2 -> { // big on the left, small / small stacked on the right
                                GridTile(slots[idx[0]], idx[0], placeName, Modifier.size(big), open)
                                Column(verticalArrangement = Arrangement.spacedBy(gap)) {
                                    GridTile(slots[idx[1]], idx[1], placeName, Modifier.size(u), open)
                                    GridTile(slots[idx[2]], idx[2], placeName, Modifier.size(u), open)
                                }
                            }
                            else -> idx.forEach { GridTile(slots[it], it, placeName, Modifier.size(u), open) }
                        }
                    }
                }
            }
            Box(Modifier.fillMaxWidth().height(LiveTune.photoGridFadeDp.dp)
                .background(Brush.verticalGradient(listOf(MapsAppearance.panel.copy(alpha = 0.92f), MapsAppearance.panel.copy(alpha = 0f)))))
            Row(Modifier.fillMaxWidth().statusBarsPadding().padding(start = 16.dp, end = 16.dp, top = 8.dp)) {
                Column(Modifier.weight(1f).padding(end = 30.dp)) {
                    BasicText("Photos", style = TextStyle(fontFamily = MapsTypography.family, color = MapsAppearance.foreground,
                        fontSize = 22.sp, lineHeight = 27.sp, fontWeight = FontWeight.Bold))
                    Spacer(Modifier.height(4.dp))
                    BasicText("$placeName \u00b7 ${slots.size} photos", style = TextStyle(fontFamily = MapsTypography.family,
                        color = MapsAppearance.foreground, fontSize = 15.sp, fontWeight = FontWeight.Medium))
                }
                Box(Modifier.size(44.dp).clip(CircleShape).background(MapsAppearance.panel.copy(alpha = 0.8f))
                    .clickable(role = Role.Button, onClick = close), contentAlignment = Alignment.Center) {
                    Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(16.dp), colorFilter = ColorFilter.tint(MapsAppearance.foreground))
                }
            }
        }
    }
    viewer?.let { tapped ->
        val loaded = slots.mapIndexedNotNull { i, s -> s.image?.takeIf { s.state == PlaceLoadState.Ready }?.let { i to it } }
        if (loaded.isEmpty()) viewer = null
        else PhotoViewer(loaded.map { it.second }, loaded.map { slots[it.first].name }, loaded.indexOfFirst { it.first == tapped }.coerceAtLeast(0), placeName) { viewer = null }
    }
}

/** Groups of photo indexes after the hero: kind 0 = big right, 1 = row of 3, 2 = big left, 1 = row of 3, repeat.
 * A tail shorter than 3 becomes a plain row. */
private fun photoGridGroups(n: Int): List<Pair<Int, List<Int>>> {
    val out = ArrayList<Pair<Int, List<Int>>>()
    var i = 1; var step = 0
    while (i < n) {
        val take = minOf(3, n - i)
        val idx = (i until i + take).toList()
        val kind = if (take < 3) 1 else intArrayOf(0, 1, 2, 1)[step % 4]
        out.add(kind to idx); i += take; step++
    }
    return out
}

@Composable
private fun GridTile(slot: PlacePhotoSlot, index: Int, placeName: String, modifier: Modifier, onTap: (Int) -> Unit) {
    Box(modifier.background(ExtrasProvisional.groupColor)) {
        val img = slot.image
        if (slot.state == PlaceLoadState.Ready && img != null)
            Image(img, "Photo ${index + 1} of $placeName", contentScale = ContentScale.Crop,
                modifier = Modifier.fillMaxSize().clickable(role = Role.Image) { onTap(index) })
    }
}
