package com.iosmaps.rea

import android.content.Context
import android.graphics.BitmapFactory
import android.view.WindowManager
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.draggable
import androidx.compose.foundation.gestures.rememberDraggableState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.Delete
import androidx.compose.material.icons.outlined.Edit
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.TransformOrigin
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.ExperimentalTextApi
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontVariation
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import androidx.compose.ui.window.Popup
import androidx.compose.ui.window.PopupProperties
import com.iosmaps.core.NativeCore
import com.iosmaps.core.R
import com.iosmaps.core.SfProTracking
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.cos

/**
 * OfflinePages — the screens of Offline Maps, laid out from films of Apple's own app (iOS 26.2 simulator, 2026-12-25; films and stills in
 * agent-work/sim-art/offline-film, numbers below = film numbers). Opened by Profile > Offline Maps and by the "Using Offline Maps" label.
 * - List page: title, one row per map (picture, name, size; ring with a stop square while it loads; "Download paused" with a round arrow), the pale
 *   blue "Download New Map", the settings (Downloads menu 29, three switches). A row pulled to the left shows Rename and Delete (42, 43: that
 *   Delete does not ask).
 * - Search page over it (06, 11): "Current Location", or cities and street addresses while typing. Apple finds only cities there; an address
 *   zooms to its place and opens the frame: OWNER 2026-12-25, wanted.
 * - Map page (15): picture with "Resize", name, size, "Rename", when it was updated, "Delete Map" (asks, 25).
 * A page rises from below, the one behind it shrinks and darkens. The ways are measured in the films, the lengths come from Slow Animations (ten times
 * slower, times uneven), about half a second. The frame over the map and its panel are OfflineAreaPicker.kt, the data OfflineMaps.kt. Logs "offline ...".
 * Status 2026-12-25: driven by hand in the GitHub emulator (build 208); the movements were rebuilt after the owner's "U wron ani" and not seen since.
 */
internal val Rise = CubicBezierEasing(0.32f, 0.72f, 0f, 1f)   // pages open AND close fast first and slow at the end (films 05, 07, 16)
private const val RISE_MS = 500
private const val FALL_MS = 420

/** Colours measured in the stills by day; the dark ones follow the app's own dark sheets. */
internal object OfflineLook {
    val blue = Color(0xFF0086FE)
    val red = Color(0xFFFC353A)
    val page get() = if (MapsAppearance.night) Color(0xFF1C1C1E) else Color(0xFFF1F0F5)
    val box get() = if (MapsAppearance.night) Color(0xFF2C2C2E) else Color(0xFFFDFDFD)
    val ink get() = MapsAppearance.foreground
    val grey get() = if (MapsAppearance.night) Color(0xFF98989F) else Color(0xFF848489)
    fun pale(c: Color) = c.copy(alpha = if (MapsAppearance.night) 0.2f else 0.08f)
}

@Composable
internal fun OfflineText(text: String, size: Float, color: Color = OfflineLook.ink, weight: FontWeight = FontWeight.Normal, modifier: Modifier = Modifier,
                         lines: Int = 1, align: TextAlign = TextAlign.Unspecified) =
    BasicText(text, modifier, maxLines = lines, overflow = TextOverflow.Ellipsis, style = offlineStyle(size, color, weight).copy(textAlign = align))

/** Apple's system font with the weights of these pages, Apple's letter spacing for the size, and lines about 1.3 times the letters. */
@OptIn(ExperimentalTextApi::class)
private val OfflineFont = FontFamily(listOf(FontWeight.Normal, FontWeight.Medium, FontWeight.SemiBold, FontWeight.Bold).map {
    Font(R.font.sf_ui_original, it, variationSettings = FontVariation.Settings(FontVariation.weight(it.weight), FontVariation.Setting("opsz", 17f)))
})
internal fun offlineStyle(size: Float, color: Color, weight: FontWeight = FontWeight.Normal) = TextStyle(fontFamily = OfflineFont, fontSize = size.sp, fontWeight = weight,
    color = color, letterSpacing = SfProTracking.em(size).em, lineHeight = (size * 1.3f).sp)

private sealed interface Ask { val area: OfflineMaps.Area
    class Rename(override val area: OfflineMaps.Area) : Ask
    class Delete(override val area: OfflineMaps.Area) : Ask
}

internal fun mix(a: Float, b: Float, part: Float) = a + (b - a) * part

/** The movement when a place is chosen, in parts of the screen height, measured in Apple's film 12 (2026-12-25): the page starts above the screen and
 *  its rectangle runs to the panel's, both along one curve. The panel itself starts a little under the lower edge. */
private const val DROP_FROM = -0.855f
private const val DROP_HEIGHT = 0.98f
private const val PANEL_FROM = 1.04f

/**
 * One window for everything, so pages and panel can pass over each other as on the iPhone (films 08, 09, 12, 13, 27, 28):
 * - a place or "Resize" chosen: the map is free at once; the page gets round lower corners, drops in from the TOP, shrinks and ends inside the panel,
 *   which rises from below over it. Then the map is cut to the place and the frame closes in from the screen's edges.
 * - Cancel, Download: the map is cut back to where it was, the page rises out of the panel and the panel sinks over it (after Download: the list, fading in).
 */
@Composable
internal fun OfflinePages() {
    val maps = OfflineMaps
    SideEffect { android.util.Log.i("DBGOFF", "compose pages=${maps.pages} aside=${maps.aside}") }
    if (maps.pages.isEmpty()) return
    DisposableEffect(Unit) { android.util.Log.i("DBGOFF", "enter"); onDispose { android.util.Log.i("DBGOFF", "leave pages=${maps.pages}") } }
    val ctx = LocalContext.current; val scope = rememberCoroutineScope()
    val all = remember { Animatable(0f) }                                   // 0 = below the screen, 1 = in place
    val over = remember { Animatable(if (maps.pages.size > 1) 1f else 0f) }   // the second page over the list
    val away = remember { Animatable(0f) }                                  // 0 = pages in place, 1 = the panel in place
    var into by remember { mutableStateOf(true) }                           // direction of [away]: into the panel, or up out of it
    var fade by remember { mutableStateOf(false) }
    var framed by remember { mutableStateOf(false) }                        // the frame is up, the map under it is free
    var crop by remember { mutableStateOf<OfflineMaps.Pick?>(null) }        // stays until the panel is gone
    val frame = remember { CropFrame() }
    val before = remember { arrayOfNulls<DoubleArray>(1) }                  // where the map was
    var moving by remember { mutableStateOf(false) }
    var ask by remember { mutableStateOf<Ask?>(null) }
    val open = remember { arrayOfNulls<OfflineMaps.Area>(1) }   // stays on its page while that slides away after Delete
    val dim by animateFloatAsState(if (maps.overProfile && !maps.aside) 0f else 1f, tween(150), label = "dim")   // the profile sheet has its own
    LaunchedEffect(Unit) { maps.refresh(); android.util.Log.i("DBGOFF", "rise start"); all.animateTo(1f, tween(RISE_MS, easing = Rise)); android.util.Log.i("DBGOFF", "rise end ${all.value}") }
    LaunchedEffect(maps.pages.size) { if (maps.pages.size > 1) over.animateTo(1f, tween(RISE_MS, easing = Rise)) else over.snapTo(0f) }
    fun back() {
        android.util.Log.i("DBGOFF", "back moving=$moving pages=${maps.pages}" + " by " + Throwable().stackTrace.drop(1).take(14).joinToString(" < ") { "${it.className.substringAfterLast('.')}.${it.methodName}:${it.lineNumber}" })
        if (moving) return
        moving = true
        scope.launch {
            if (maps.pages.size > 1) over.animateTo(0f, tween(FALL_MS, easing = Rise)) else all.animateTo(0f, tween(FALL_MS, easing = Rise))
            maps.closePage(); moving = false
        }
    }
    fun putBack() { before[0]?.let { NativeCore.flyTo(it[1], it[2], it[3], it[4], it[5], 0.0) }; before[0] = null }
    /** Up out of the panel again. */
    fun rise(fading: Boolean) {
        moving = true; framed = false; into = false; fade = fading
        scope.launch { away.animateTo(0f, tween(RISE_MS, easing = Rise)); crop = null; maps.arrived(); moving = false }
    }
    fun cancel() { if (!moving) { maps.stopPicking(); putBack(); rise(false) } }
    Dialog(onDismissRequest = { android.util.Log.i("DBGOFF", "dismiss request" + " by " + Throwable().stackTrace.drop(1).take(14).joinToString(" < ") { "${it.className.substringAfterLast('.')}.${it.methodName}:${it.lineNumber}" }); if (ask != null) ask = null else if (crop != null) cancel() else back() }, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect { window?.run { setDimAmount(0f); clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND); setWindowAnimations(0) } }
        val keyboard = LocalSoftwareKeyboardController.current; val focus = LocalFocusManager.current; val density = LocalDensity.current
        val rest = WindowInsets.statusBars.getTop(density) + with(density) { 10.dp.toPx() }            // top of a page in place
        val low = WindowInsets.navigationBars.getBottom(density) + with(density) { (8.dp + PANEL_HIGH).toPx() }   // from the lower edge to the panel's top
        val choose: (OfflineMaps.Pick) -> Unit = { p ->
            android.util.Log.i("DBGOFF", "choose moving=$moving")
            if (!moving) {
                moving = true; into = true; keyboard?.hide(); focus.clearFocus()
                before[0] = NativeCore.mapCamera().takeIf { it.size > 5 && it[0] != 0.0 }
                crop = p; maps.startPicking(p)
                scope.launch { away.snapTo(0f); away.animateTo(1f, tween(RISE_MS, easing = Rise)); framed = true; moving = false }
            }
        }
        Box(Modifier.fillMaxSize().drawBehind { drawRect(Color.Black, alpha = (LiveTune.profileDimAlpha * dim * all.value * (1f - 1.4f * away.value)).coerceIn(0f, 1f)) }) {
            crop?.let { OfflineFrame(it, frame, framed) }
            Box(Modifier.fillMaxSize().graphicsLayer {
                val p = away.value
                translationY = (1f - all.value) * size.height + when { framed -> 2 * size.height; into || p == 0f -> 0f; else -> p * (size.height - low - rest) }
                alpha = if (fade && !into) ((1f - p) / 0.4f).coerceIn(0f, 1f) else 1f
            }) {
                Sheet(Modifier.graphicsLayer {
                    val s = 1f - 0.08f * over.value
                    scaleX = s; scaleY = s; transformOrigin = TransformOrigin(0.5f, 0f); translationY = -10.dp.toPx() * over.value
                    alpha = if (into && away.value > 0f) 0f else 1f
                }, shade = { 0.12f * over.value }) { ListPage(ctx, ::back) { ask = it } }
                maps.pages.getOrNull(1)?.let { page ->
                    Sheet(Modifier.graphicsLayer {
                        val p = away.value
                        if (into && p > 0f) {
                            val screen = size.height + rest
                            translationY = mix(DROP_FROM * screen, screen - low, p) - rest
                            shape = LowerCut(mix(DROP_HEIGHT * screen, low, p), 38.dp.toPx()); clip = true
                            alpha = 1f - ((p - 0.93f) / 0.07f).coerceIn(0f, 1f)
                        } else translationY = (1f - over.value) * size.height
                    }) {
                        if (page == OfflineMaps.Page.Search) SearchPage(ctx, ::back, choose)
                        else (maps.areas.firstOrNull { it.number == maps.shown }?.also { open[0] = it } ?: open[0])?.let { MapPage(ctx, it, ::back, choose) { a -> ask = a } }
                    }
                }
            }
            if (crop != null) OfflinePanel(framed, Modifier.align(Alignment.BottomCenter).graphicsLayer { translationY = (1f - away.value) * ((PANEL_FROM - 1f) * 874.dp.toPx() + low) }, ::cancel) { o ->
                if (!moving && maps.download(ctx, o, frame.pixels()) { putBack() }) rise(true)
            }
            ask?.let { q -> AskBox(ctx, q, { ask = null }) { if (maps.pages.size > 1) back() } }
        }
    }
}

/** Cuts a page off [height] pixels under its top, with round corners there and at the top. */
private class LowerCut(private val height: Float, private val corner: Float) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline =
        Outline.Rounded(RoundRect(0f, 0f, size.width, height.coerceIn(1f, size.height), CornerRadius(minOf(corner, height / 2))))
}

/** sheet — page with round upper corners that starts just under the clock; [shade] darkens it while another page lies over it. */
@Composable
private fun Sheet(modifier: Modifier, shade: () -> Float = { 0f }, content: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.fillMaxSize().statusBarsPadding().padding(top = 10.dp).then(modifier).clip(RoundedCornerShape(topStart = 38.dp, topEnd = 38.dp))
        .drawWithContent { drawContent(); val s = shade(); if (s > 0f) drawRect(Color.Black, alpha = s) }
        .background(OfflineLook.page).clickable(interactionSource = null, indication = null) {}, content = content)
}

/** closeCircle — white circle, 44 pt, soft shadow, black X. */
@Composable
private fun CloseCircle(modifier: Modifier = Modifier, onClick: () -> Unit) {
    Box(modifier.size(44.dp).shadow(6.dp, CircleShape, ambientColor = Color(0x33000000), spotColor = Color(0x33000000)).clip(CircleShape)
        .background(if (MapsAppearance.night) Color(0xFF3A3A3C) else Color(0xFFFAF9FE)).clickable(role = Role.Button, onClick = onClick), contentAlignment = Alignment.Center) {
        Image(painterResource(R.drawable.sf_xmark), "Close", Modifier.size(15.dp), colorFilter = ColorFilter.tint(OfflineLook.ink))
    }
}

/** wideButton — coloured words in the middle of a pale round-ended bar of the same colour, 52 pt high. */
@Composable
private fun WideButton(text: String, color: Color, enabled: Boolean = true, onClick: () -> Unit) {
    val c = if (enabled) color else OfflineLook.grey
    OfflineText(text, 17f, c, FontWeight.Medium, Modifier.fillMaxWidth().height(52.dp).clip(CircleShape).background(OfflineLook.pale(c))
        .clickable(enabled = enabled, role = Role.Button, onClick = onClick).wrapContentSize(Alignment.Center))
}

@Composable
private fun WhiteBox(content: @Composable ColumnScope.() -> Unit) =
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(26.dp)).background(OfflineLook.box), content = content)
@Composable
private fun Line(start: Dp = 16.dp) = Box(Modifier.padding(start = start, end = 16.dp).fillMaxWidth().height(0.75.dp).background(OfflineLook.grey.copy(alpha = 0.3f)))

/** The saved picture of an area; null = none (a map from before the pictures). */
@Composable
private fun areaPicture(ctx: Context, number: Long): ImageBitmap? = produceState<ImageBitmap?>(null, number, OfflineMaps.pictures) {
    value = withContext(Dispatchers.IO) { BitmapFactory.decodeFile(OfflineMaps.picture(ctx, number).path)?.asImageBitmap() }
}.value

/** areaImage — the area as a small map with round corners, as large as fits in [wide] x [high]; a pale green tile with a map sign when there is no picture. */
@Composable
private fun AreaImage(ctx: Context, area: OfflineMaps.Area, wide: Dp, high: Dp, corner: Dp) {
    val picture = areaPicture(ctx, area.number)
    val ratio = picture?.let { it.width.toFloat() / it.height } ?: 1f
    val w = minOf(wide, high * ratio)
    Box(Modifier.size(w, w / ratio).shadow(if (corner > 6.dp) 5.dp else 1.dp, RoundedCornerShape(corner)).clip(RoundedCornerShape(corner)).background(Color(0xFFC9E8B0)),
        contentAlignment = Alignment.Center) {
        if (picture != null) Image(picture, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
        else Image(painterResource(R.drawable.sf_map_fill), null, Modifier.size(w / 2.2f), colorFilter = ColorFilter.tint(Color.White))
    }
}

@Composable
private fun ColumnScope.ListPage(ctx: Context, close: () -> Unit, ask: (Ask) -> Unit) {
    val maps = OfflineMaps; val running = maps.progress
    Row(Modifier.fillMaxWidth().padding(start = 20.dp, end = 16.dp, top = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        OfflineText("Offline Maps", 30f, weight = FontWeight.Bold, modifier = Modifier.weight(1f))
        CloseCircle(onClick = close)
    }
    Column(Modifier.weight(1f).navigationBarsPadding().verticalScroll(rememberScrollState()).padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 24.dp)) {
        // After the last map is deleted the rows and settings fade into the empty page (film 43).
        Crossfade(maps.areas.isEmpty() && running == null, Modifier.fillMaxWidth().animateContentSize(tween(300, easing = Rise)), tween(300), label = "list") { empty -> if (empty) {
            // emptyState — grey cloud with a stroke through it, "No Offline Maps" and a grey explanation of three lines.
            Column(Modifier.fillMaxWidth().padding(top = 32.dp, bottom = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                Canvas(Modifier.padding(vertical = 4.dp).size(62.dp, 50.dp)) {   // Apple's sign: the outline of a cloud, crossed out
                    val u = size.width / 62; val grey = OfflineLook.grey; val line = Stroke(4 * u)
                    val cloud = Path().apply {   // three round heads on a flat foot
                        moveTo(14 * u, 43 * u)
                        cubicTo(6.5f * u, 43 * u, 2 * u, 38 * u, 2 * u, 32 * u); cubicTo(2 * u, 26 * u, 6 * u, 21.5f * u, 12 * u, 20.5f * u)
                        cubicTo(12.5f * u, 15.5f * u, 17 * u, 12.5f * u, 21.5f * u, 13.5f * u); cubicTo(24.5f * u, 6.5f * u, 30 * u, 3 * u, 36.5f * u, 3 * u)
                        cubicTo(46 * u, 3 * u, 52.5f * u, 10 * u, 52.5f * u, 20 * u); cubicTo(57.5f * u, 21.5f * u, 60 * u, 26 * u, 60 * u, 31 * u)
                        cubicTo(60 * u, 38 * u, 55 * u, 43 * u, 48 * u, 43 * u); close()
                    }
                    drawPath(cloud, grey, style = line)
                    drawLine(OfflineLook.page, Offset(9 * u, 4 * u), Offset(54 * u, 49 * u), 11 * u)
                    drawLine(grey, Offset(9 * u, 6 * u), Offset(52 * u, 48 * u), 4 * u, StrokeCap.Round)
                }
                OfflineText("No Offline Maps", 22f, weight = FontWeight.Bold, modifier = Modifier.padding(top = 6.dp))
                OfflineText("Search for places and get driving, biking, walking and transit directions without an internet connection.", 17f, OfflineLook.grey,
                    modifier = Modifier.padding(horizontal = 40.dp, vertical = 2.dp), lines = 5, align = TextAlign.Center)
            }
        } else {
            Column(Modifier.fillMaxWidth().padding(bottom = 16.dp).clip(RoundedCornerShape(26.dp))) {
                maps.areas.forEachIndexed { i, a -> AreaRow(ctx, a, i > 0, running, ask) }
            }
        } }
        WideButton("Download New Map", OfflineLook.blue, running == null) { maps.openSearch() }
        maps.message?.let { OfflineText(it, 15f, OfflineLook.grey, modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp), lines = 4) }
        AnimatedVisibility(maps.areas.isNotEmpty() || running != null, enter = fadeIn(tween(300)), exit = fadeOut(tween(300)) + shrinkVertically(tween(300))) { Column { Settings(ctx) } }
        OfflineText("Keep the app open while a map downloads. Satellite, directions and street addresses still need internet.", 13f, OfflineLook.grey,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 12.dp), lines = 4)
    }
}

/** areaRow — 72 pt row that can be pulled to the left; behind it a grey "Rename" and a red "Delete" pill with their words under them. */
@Composable
private fun AreaRow(ctx: Context, a: OfflineMaps.Area, line: Boolean, running: OfflineMaps.Progress?, ask: (Ask) -> Unit) {
    val maps = OfflineMaps; val scope = rememberCoroutineScope()
    val loading = running?.takeIf { it.number == a.number }
    val open = with(LocalDensity.current) { 150.dp.toPx() }
    val shift = remember(a.number) { Animatable(0f) }
    fun settle(to: Float) { scope.launch { shift.animateTo(to, tween(260, easing = Rise)) } }
    Box(Modifier.fillMaxWidth()) {
        if (shift.value < -1f) Row(Modifier.align(Alignment.CenterEnd).padding(end = 10.dp).graphicsLayer {
            val s = (-shift.value / open).coerceIn(0f, 1f); alpha = s; scaleX = 0.4f + 0.6f * s; scaleY = scaleX; transformOrigin = TransformOrigin(1f, 0.5f)
        }, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            SwipeButton("Rename", Icons.Outlined.Edit, Color(0xFF8E8D92)) { settle(0f); ask(Ask.Rename(a)) }
            SwipeButton("Delete", Icons.Outlined.Delete, OfflineLook.red) { settle(0f); maps.remove(ctx, a) }
        }
        Column(Modifier.graphicsLayer { translationX = shift.value }.background(OfflineLook.box)) {
            if (line) Line(68.dp)
            Row(Modifier.fillMaxWidth().height(72.dp)
                .draggable(rememberDraggableState { d -> scope.launch { shift.snapTo((shift.value + d).coerceIn(-open * 1.15f, 0f)) } }, Orientation.Horizontal, enabled = running == null,
                    onDragStopped = { v -> settle(if (shift.value + 0.12f * v < -open / 2) -open else 0f) })
                .clickable(enabled = loading == null, role = Role.Button) { if (shift.value < -1f) settle(0f) else maps.openMap(a) }
                .padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.width(40.dp), contentAlignment = Alignment.Center) { AreaImage(ctx, a, 40.dp, 53.dp, 5.dp) }
                Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                    OfflineText(a.name, 17f, weight = FontWeight.Medium)
                    OfflineText(when {
                        loading == null -> if (a.whole) maps.megabytes(a.bytes) else "Download paused"
                        loading.total <= 0 -> "Downloading…"
                        else -> "${maps.megabytes(loading.done)} of ${maps.megabytes(loading.total)}"
                    }, 15f, OfflineLook.grey)
                }
                if (loading != null) StopRing(if (loading.total > 0) loading.done.toFloat() / loading.total else 0f) { maps.cancel() }
                else if (!a.whole) ResumeRing(running == null) { maps.resume(ctx, a) }
                else Image(painterResource(R.drawable.sf_chevron_right), null, Modifier.height(13.dp), colorFilter = ColorFilter.tint(OfflineLook.grey.copy(alpha = 0.6f)))
            }
        }
    }
}

@Composable
private fun SwipeButton(text: String, sign: ImageVector, fill: Color, onClick: () -> Unit) {
    Column(Modifier.clickable(interactionSource = null, indication = null, role = Role.Button, onClick = onClick), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(60.dp, 44.dp).clip(CircleShape).background(fill), contentAlignment = Alignment.Center) { Image(sign, null, Modifier.size(22.dp), colorFilter = ColorFilter.tint(Color.White)) }
        OfflineText(text, 13f, OfflineLook.grey, modifier = Modifier.padding(top = 3.dp))
    }
}

/** stopRing — grey ring that fills blue clockwise as far as the download is, blue rounded square in the middle; a tap stops it. */
@Composable
private fun StopRing(part: Float, onClick: () -> Unit) {
    Canvas(Modifier.size(44.dp).clip(CircleShape).clickable(role = Role.Button, onClickLabel = "Stop", onClick = onClick)) {
        val u = size.width / 44; val at = Offset(8 * u, 8 * u); val ring = Size(28 * u, 28 * u)
        drawArc(Color(0x33787880), 0f, 360f, false, at, ring, style = Stroke(3 * u))
        drawArc(OfflineLook.blue, -90f, 360 * part.coerceIn(0f, 1f), false, at, ring, style = Stroke(3 * u, cap = StrokeCap.Round))
        drawRoundRect(OfflineLook.blue, Offset(17 * u, 17 * u), Size(10 * u, 10 * u), CornerRadius(2 * u))
    }
}
/** resumeRing — blue ring with a blue arrow down: goes on with a paused download. */
@Composable
private fun ResumeRing(enabled: Boolean, onClick: () -> Unit) {
    Canvas(Modifier.size(44.dp).clip(CircleShape).clickable(enabled = enabled, role = Role.Button, onClickLabel = "Download", onClick = onClick)) {
        val u = size.width / 44; val c = if (enabled) OfflineLook.blue else OfflineLook.grey
        drawCircle(c, 14 * u, style = Stroke(2.5f * u))
        for ((from, to) in listOf(Offset(22f, 15.5f) to Offset(22f, 28.5f), Offset(16.5f, 23f) to Offset(22f, 28.5f), Offset(27.5f, 23f) to Offset(22f, 28.5f)))
            drawLine(c, from * u, to * u, 2.3f * u, StrokeCap.Round)
    }
}

@Composable
private fun Settings(ctx: Context) {
    val maps = OfflineMaps
    var menu by remember { mutableStateOf(false) }
    OfflineText("Settings", 15f, OfflineLook.grey, FontWeight.SemiBold, Modifier.padding(top = 26.dp, bottom = 10.dp))
    WhiteBox {
        Box {
            Row(Modifier.fillMaxWidth().height(60.dp).clickable(role = Role.Button) { menu = true }.padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                Canvas(Modifier.size(30.dp)) {   // blue square with a white arrow down
                    val u = size.width / 30
                    drawRoundRect(OfflineLook.blue, cornerRadius = CornerRadius(7 * u))
                    for ((from, to) in listOf(Offset(15f, 8f) to Offset(15f, 22f), Offset(9.5f, 16.5f) to Offset(15f, 22f), Offset(20.5f, 16.5f) to Offset(15f, 22f)))
                        drawLine(Color.White, from * u, to * u, 1.8f * u, StrokeCap.Round)
                }
                OfflineText("Downloads", 17f, modifier = Modifier.weight(1f).padding(start = 10.dp))
                OfflineText(if (maps.wifiOnly) "Wi-Fi Only" else "Wi-Fi + Cellular", 17f, OfflineLook.grey)
                Canvas(Modifier.padding(start = 8.dp).size(10.dp, 16.dp)) {   // two small grey arrow heads, up and down
                    val u = size.width / 10; val c = OfflineLook.grey.copy(alpha = 0.7f)
                    for ((x, y, tip) in listOf(Triple(1f, 5.5f, 1.5f), Triple(9f, 5.5f, 1.5f), Triple(1f, 10.5f, 14.5f), Triple(9f, 10.5f, 14.5f)))
                        drawLine(c, Offset(x, y) * u, Offset(5f, tip) * u, 1.7f * u, StrokeCap.Round)
                }
            }
            if (menu) DownloadsMenu(maps.wifiOnly, { menu = false }) { maps.set(ctx, wifiOnly = it) }
        }
        Line(56.dp)
        SwitchRow("Automatic Updates", "Refreshes your maps periodically to keep them current", maps.autoUpdate) { maps.set(ctx, autoUpdate = it) }
        Line()
        SwitchRow("Optimize Storage", "Automatically remove downloaded maps you haven’t used in a while", maps.optimize) { maps.set(ctx, optimize = it) }
    }
    Spacer(Modifier.height(16.dp))
    WhiteBox {
        SwitchRow("Only Use Offline Maps", "Use downloaded maps even when you have an internet connection", maps.onlyOffline, maps.onlyOffline || maps.areas.any { it.whole }) {
            maps.set(ctx, onlyOffline = it)
        }
    }
}

/** downloadsMenu — white box of 250 pt with two choices and a check mark; grows out of its upper right corner. */
@Composable
private fun DownloadsMenu(wifiOnly: Boolean, close: () -> Unit, choose: (Boolean) -> Unit) {
    val grow = remember { Animatable(0f) }; val scope = rememberCoroutineScope()
    LaunchedEffect(Unit) { grow.animateTo(1f, tween(260, easing = Rise)) }
    fun shut(then: () -> Unit = {}) { scope.launch { grow.animateTo(0f, tween(160)); then(); close() } }
    val down = with(LocalDensity.current) { 52.dp.roundToPx() }
    Popup(Alignment.TopEnd, IntOffset(0, down), onDismissRequest = { shut() }, properties = PopupProperties(focusable = true)) {
        Column(Modifier.graphicsLayer { val s = 0.4f + 0.6f * grow.value; scaleX = s; scaleY = s; alpha = grow.value; transformOrigin = TransformOrigin(1f, 0f) }
            .padding(10.dp).shadow(14.dp, RoundedCornerShape(26.dp)).clip(RoundedCornerShape(26.dp)).background(OfflineLook.box).width(250.dp).padding(vertical = 8.dp)) {
            for ((text, wifi) in listOf("Wi-Fi Only" to true, "Wi-Fi + Cellular" to false))
                Row(Modifier.fillMaxWidth().height(42.dp).clickable(role = Role.RadioButton) { shut { choose(wifi) } }.padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    OfflineText(if (wifi == wifiOnly) "✓" else "", 17f, weight = FontWeight.SemiBold, modifier = Modifier.width(26.dp))
                    OfflineText(text, 17f)
                }
        }
    }
}

/** switchRow — title with a grey explanation under it, at the right a wide green switch with a long white knob; pale when it can't be used. */
@Composable
private fun SwitchRow(title: String, text: String, on: Boolean, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    val knob by animateDpAsState(if (on) 23.dp else 2.dp, tween(220, easing = Rise), label = "knob")
    Row(Modifier.fillMaxWidth().toggleable(value = on, enabled = enabled, role = Role.Switch, onValueChange = onChange)
        .semantics { contentDescription = title }.graphicsLayer { alpha = if (enabled) 1f else 0.5f }.padding(horizontal = 16.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(end = 14.dp)) {
            OfflineText(title, 17f)
            OfflineText(text, 15f, OfflineLook.grey, modifier = Modifier.padding(top = 3.dp), lines = 3)
        }
        Box(Modifier.size(63.dp, 28.dp).clip(CircleShape).background(if (on) Color(0xFF34C759) else Color(0x66787880)), contentAlignment = Alignment.CenterStart) {
            Box(Modifier.padding(start = knob).size(38.dp, 24.dp).clip(CircleShape).background(Color.White))
        }
    }
}

// ---- search page ----

/** OURS: a crop smaller than this (degrees, about 13 km) is of no use; Apple's own area of a street address is 1 km. */
private const val LEAST_HIGH = 0.12
private const val MOST_HIGH = 2.3
private const val MOST_WIDE = 3.8

/** [r] made large enough to crop from and small enough to download, around [at] when it has to grow. */
internal fun cropRegion(r: AppleSearch.Region, at: Pair<Double, Double>?): AppleSearch.Region {
    val high = r.north - r.south; val wide = (r.east - r.west).let { if (it < 0) it + 360 else it }
    val small = high < LEAST_HIGH
    val lat = if (small && at != null) at.first else (r.south + r.north) / 2
    val lon = if (small && at != null) at.second else r.west + wide / 2
    val h = high.coerceIn(LEAST_HIGH, MOST_HIGH)
    val w = wide.coerceIn(LEAST_HIGH / cos(Math.toRadians(lat)).coerceAtLeast(0.2), MOST_WIDE)
    return AppleSearch.Region((lat - h / 2).coerceAtLeast(-84.0), lon - w / 2, (lat + h / 2).coerceAtMost(84.0), lon + w / 2)
}

/** Where [text] is, as a start for the frame. Worker thread. [name] = the map's name; null = the town in the middle of the frame. */
private fun findPlace(text: String, name: String?): OfflineMaps.Pick? {
    val reply = AppleSearch.search(text, null, 1)
    val place = reply?.places?.firstOrNull(); val area = place?.area ?: reply?.region
    DiagLog.post("offline place found=${place != null} area=${area != null}")
    val at = place?.let { it.lat to it.lon }
    val r = area ?: at?.let { AppleSearch.Region(it.first, it.second, it.first, it.second) } ?: return null
    return OfflineMaps.Pick(cropRegion(r, at), name ?: place?.name, at)
}

@Composable
private fun ColumnScope.SearchPage(ctx: Context, close: () -> Unit, choose: (OfflineMaps.Pick) -> Unit) {
    val scope = rememberCoroutineScope(); val focus = remember { FocusRequester() }
    var text by remember { mutableStateOf("") }
    var list by remember { mutableStateOf<List<AppleSearch.Entry>>(emptyList()) }
    var listFor by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var note by remember { mutableStateOf<String?>(null) }
    val here = remember { PlaceSearch.userProvider() }
    val town by produceState<String?>(null) {
        value = here?.let { withContext(Dispatchers.IO) { try {
            @Suppress("DEPRECATION")
            android.location.Geocoder(ctx, java.util.Locale.getDefault()).getFromLocation(it.first, it.second, 1)?.firstOrNull()?.let { a -> a.locality ?: a.subAdminArea ?: a.adminArea }
        } catch (e: java.io.IOException) { DiagLog.post("offline town failed ${e.javaClass.simpleName}"); null } } }
    }
    val opened = remember { booleanArrayOf(false) }
    LaunchedEffect(OfflineMaps.aside) {   // the keyboard comes when the page has opened, and again after Cancel (film 09)
        if (OfflineMaps.aside) return@LaunchedEffect
        if (!opened[0]) { opened[0] = true; delay(RISE_MS.toLong()) }
        runCatching { focus.requestFocus() }
    }
    LaunchedEffect(text) {
        note = null
        val q = text.trim()
        if (q.isEmpty()) { list = emptyList(); listFor = ""; return@LaunchedEffect }
        delay(160)
        val near = PlaceSearch.viewport()
        val found = withContext(Dispatchers.IO) { AppleSearch.autocomplete(q, near) }
        // Cities, streets and house numbers are one kind at Apple; shops and "search nearby" are left out, as on the iPhone.
        list = found.orEmpty().filter { it.type == AppleSearch.EntryType.ADDRESS }.distinctBy { it.main to it.extra }; listFor = q
        if (found == null) note = "No connection. Check the internet and try again." else if (list.isEmpty()) note = "No Results"
    }
    fun go(query: String, name: String?) {
        if (busy) return
        busy = true; note = null
        scope.launch {
            val p = withContext(Dispatchers.IO) { findPlace(query, name) }
            busy = false
            if (p != null) choose(p) else note = "No Results"
        }
    }
    fun take(e: AppleSearch.Entry) = go(listOfNotNull(e.main, e.extra).joinToString(", "), e.main.substringBefore(','))
    /** Enter: the first suggestion when they belong to what is typed, else the words themselves. */
    fun enter() { val q = text.trim(); if (q.isNotEmpty()) { val first = list.firstOrNull(); if (first != null && listFor == q) take(first) else go(q, null) } }
    Box(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp)) {
        CloseCircle(onClick = close)
        OfflineText("Download New Map", 17f, weight = FontWeight.SemiBold, modifier = Modifier.align(Alignment.Center))
    }
    // searchField — white capsule, 44 pt: magnifier, "Search city or address", grey X while there is text.
    Row(Modifier.padding(horizontal = 16.dp, vertical = 16.dp).fillMaxWidth().height(44.dp).shadow(3.dp, CircleShape, ambientColor = Color(0x22000000), spotColor = Color(0x22000000))
        .clip(CircleShape).background(OfflineLook.box).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Image(painterResource(R.drawable.sf_magnifyingglass), null, Modifier.size(18.dp), colorFilter = ColorFilter.tint(OfflineLook.ink))
        Box(Modifier.weight(1f).padding(horizontal = 8.dp), contentAlignment = Alignment.CenterStart) {
            if (text.isEmpty()) OfflineText("Search city or address", 17f, OfflineLook.grey)
            BasicTextField(text, { text = it }, Modifier.fillMaxWidth().focusRequester(focus), singleLine = true, cursorBrush = SolidColor(OfflineLook.blue),
                textStyle = offlineStyle(17f, OfflineLook.ink),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search), keyboardActions = KeyboardActions(onSearch = { enter() }))
        }
        if (text.isNotEmpty()) Box(Modifier.size(20.dp).clip(CircleShape).background(OfflineLook.grey).clickable(role = Role.Button, onClickLabel = "Clear text") { text = "" },
            contentAlignment = Alignment.Center) { Image(painterResource(R.drawable.sf_xmark), "Clear text", Modifier.size(8.dp), colorFilter = ColorFilter.tint(OfflineLook.box)) }
    }
    Column(Modifier.weight(1f).navigationBarsPadding().imePadding().verticalScroll(rememberScrollState())) {
        if (busy) OfflineText("Searching…", 17f, OfflineLook.grey, modifier = Modifier.padding(horizontal = 20.dp, vertical = 12.dp))
        note?.let { OfflineText(it, 17f, OfflineLook.grey, modifier = Modifier.padding(horizontal = 20.dp, vertical = 12.dp), lines = 3) }
        if (text.isBlank()) here?.let { at ->
            SearchRow(R.drawable.sf_location_fill, "Current Location", town, true) {
                val around = OfflineMaps.Pick(cropRegion(AppleSearch.Region(at.first - 0.1, at.second - 0.1, at.first + 0.1, at.second + 0.1), at), town, at)
                val t = town
                if (t == null) choose(around) else if (!busy) {   // the whole town, as on the iPhone; only when it really is the one we are in
                    busy = true
                    scope.launch {
                        val near = AppleSearch.Region(at.first - 0.2, at.second - 0.2, at.first + 0.2, at.second + 0.2)
                        val area = withContext(Dispatchers.IO) { AppleSearch.search(t, near, 1)?.places?.firstOrNull()?.area }?.takeIf { at.first in it.south..it.north && at.second in it.west..it.east }
                        busy = false
                        choose(if (area != null) OfflineMaps.Pick(cropRegion(area, at), t, at) else around)
                    }
                }
            }
        }
        list.forEachIndexed { i, e -> if (i > 0) Line(); SearchRow(R.drawable.sf_magnifyingglass, e.main, e.extra, false) { take(e) } }
    }
}

/** searchRow — 72 pt: circle of 30 pt with a sign (blue arrow on grey, or white magnifier on dark grey), bold line, grey line. */
@Composable
private fun SearchRow(sign: Int, main: String, extra: String?, arrow: Boolean, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(72.dp).clickable(role = Role.Button, onClick = onClick).padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(30.dp).clip(CircleShape).background(if (arrow) OfflineLook.grey.copy(alpha = 0.25f) else OfflineLook.grey), contentAlignment = Alignment.Center) {
            Image(painterResource(sign), null, Modifier.size(14.dp), colorFilter = ColorFilter.tint(if (arrow) OfflineLook.blue else Color.White))
        }
        Column(Modifier.weight(1f).padding(start = 12.dp)) {
            OfflineText(main, 17f, weight = FontWeight.Medium)
            if (extra != null) OfflineText(extra, 15f, OfflineLook.grey)
        }
    }
}

// ---- one map ----

@Composable
private fun ColumnScope.MapPage(ctx: Context, a: OfflineMaps.Area, close: () -> Unit, choose: (OfflineMaps.Pick) -> Unit, ask: (Ask) -> Unit) {
    val free = OfflineMaps.progress == null
    Row(Modifier.fillMaxWidth().padding(end = 16.dp, top = 16.dp), horizontalArrangement = Arrangement.End) { CloseCircle(onClick = close) }
    Column(Modifier.weight(1f).navigationBarsPadding().verticalScroll(rememberScrollState()).padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 24.dp),
        horizontalAlignment = Alignment.CenterHorizontally) {
        Box {
            AreaImage(ctx, a, 288.dp, 256.dp, 14.dp)
            // resizeButton — dark see-through pill in the picture's lower right corner, two small arrows and "Resize": the frame again, around this map.
            if (a.region != null) Row(Modifier.align(Alignment.BottomEnd).padding(8.dp).height(36.dp).clip(RoundedCornerShape(9.dp)).background(Color(0xB3303034))
                .clickable(enabled = free, role = Role.Button) { choose(OfflineMaps.Pick(larger(a.region), a.name, null, a)) }.padding(horizontal = 10.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Canvas(Modifier.size(14.dp)) {
                    val u = size.width / 14
                    fun line(x: Float, y: Float, x2: Float, y2: Float) = drawLine(Color.White, Offset(x, y) * u, Offset(x2, y2) * u, 1.7f * u, StrokeCap.Round)
                    line(2f, 2f, 6f, 6f); line(2f, 2f, 5.2f, 2f); line(2f, 2f, 2f, 5.2f); line(12f, 12f, 8f, 8f); line(12f, 12f, 8.8f, 12f); line(12f, 12f, 12f, 8.8f)
                }
                OfflineText("Resize", 17f, Color.White, FontWeight.Medium, Modifier.padding(start = 6.dp))
            }
        }
        OfflineText(a.name, 22f, weight = FontWeight.Bold, modifier = Modifier.padding(top = 16.dp), align = TextAlign.Center)
        OfflineText(if (a.whole) OfflineMaps.megabytes(a.bytes) else "Download paused", 17f, OfflineLook.grey, modifier = Modifier.padding(top = 3.dp))
        OfflineText("Rename", 17f, weight = FontWeight.SemiBold, modifier = Modifier.padding(top = 5.dp).height(32.dp).clip(CircleShape).background(OfflineLook.grey.copy(alpha = 0.18f))
            .clickable(role = Role.Button) { ask(Ask.Rename(a)) }.padding(horizontal = 12.dp).wrapContentSize(Alignment.Center))
        Column(Modifier.fillMaxWidth().padding(top = 18.dp)) {
            OfflineText(android.os.Build.MODEL, 15f, OfflineLook.grey, FontWeight.Medium, Modifier.padding(bottom = 10.dp))
            WhiteBox {
                Column(Modifier.padding(horizontal = 16.dp, vertical = 12.dp)) {
                    OfflineText("Map Updated", 15f, OfflineLook.grey)
                    val now = System.currentTimeMillis()
                    OfflineText(if (now - a.number < 60_000) "Just now" else android.text.format.DateUtils.getRelativeTimeSpanString(a.number, now, android.text.format.DateUtils.MINUTE_IN_MILLIS).toString(),
                        17f, modifier = Modifier.padding(top = 2.dp))
                }
            }
            Spacer(Modifier.height(16.dp))
            WideButton("Delete Map", OfflineLook.red, free) { ask(Ask.Delete(a)) }
            OfflineMaps.message?.let { OfflineText(it, 15f, OfflineLook.grey, modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp), lines = 3) }
            OfflineText("This map may have been downloaded outside the region it depicts and isn’t intended for use in all regions. When you enter or leave the region, connect to the internet to ensure you’re using the map intended for the region you’re in.",
                13f, OfflineLook.grey, modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp), lines = 8)
        }
    }
}

/** Resize starts with room around the map, about as much as in Apple's film (27). */
private fun larger(r: AppleSearch.Region): AppleSearch.Region {
    val h = (r.north - r.south) * 0.3; val w = (r.east - r.west) * 0.3
    return cropRegion(AppleSearch.Region(r.south - h, r.west - w, r.north + h, r.east + w), null)
}

// ---- questions ----

/** askBox — light box of 320 pt in the middle: it starts a little too large, settles and fades in; it only fades out. "Rename Offline Map" with a grey
 *  field and a blue Save, or "Delete this map?" with a red Delete Map. */
@Composable
private fun AskBox(ctx: Context, q: Ask, gone: () -> Unit, deleted: () -> Unit) {
    val show = remember(q) { Animatable(0f) }; val scope = rememberCoroutineScope()
    var out by remember(q) { mutableStateOf(false) }
    var name by remember(q) { mutableStateOf(TextFieldValue(q.area.name, TextRange(q.area.name.length))) }
    val focus = remember { FocusRequester() }
    LaunchedEffect(q) { if (q is Ask.Rename) runCatching { focus.requestFocus() }; show.animateTo(1f, tween(300, easing = Rise)) }
    fun shut(then: () -> Unit = {}) { if (!out) { out = true; then(); scope.launch { show.animateTo(0f, tween(220)); gone() } } }
    fun save() { if (name.text.isNotBlank()) shut { OfflineMaps.rename(q.area, name.text) } }
    Box(Modifier.fillMaxSize().drawBehind { drawRect(Color.Black, alpha = 0.2f * show.value) }.clickable(interactionSource = null, indication = null) {}.imePadding(), contentAlignment = Alignment.Center) {
        Column(Modifier.graphicsLayer { alpha = show.value; val s = if (out) 1f else 1f + 0.1f * (1f - show.value); scaleX = s; scaleY = s }
            .width(320.dp).shadow(20.dp, RoundedCornerShape(34.dp)).clip(RoundedCornerShape(34.dp)).background(if (MapsAppearance.night) Color(0xFF2C2C2E) else Color(0xFFF2F4F6))
            .padding(16.dp)) {
            if (q is Ask.Rename) {
                OfflineText("Rename Offline Map", 17f, weight = FontWeight.SemiBold, modifier = Modifier.fillMaxWidth().padding(top = 6.dp, bottom = 16.dp), align = TextAlign.Center)
                Row(Modifier.fillMaxWidth().height(46.dp).clip(CircleShape).background(Color(0x33787880)).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    BasicTextField(name, { name = it }, Modifier.weight(1f).focusRequester(focus), singleLine = true, cursorBrush = SolidColor(OfflineLook.blue),
                        textStyle = offlineStyle(17f, OfflineLook.ink),
                        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done), keyboardActions = KeyboardActions(onDone = { save() }))
                    if (name.text.isNotEmpty()) Box(Modifier.size(20.dp).clip(CircleShape).background(OfflineLook.grey).clickable(role = Role.Button) { name = TextFieldValue("") }, contentAlignment = Alignment.Center) {
                        Image(painterResource(R.drawable.sf_xmark), "Clear text", Modifier.size(8.dp), colorFilter = ColorFilter.tint(OfflineLook.box))
                    }
                }
            } else {
                OfflineText("Delete this map?", 17f, weight = FontWeight.SemiBold, modifier = Modifier.padding(start = 14.dp, end = 14.dp, top = 6.dp))
                OfflineText("“${q.area.name}” will be removed from this device. You’ll need an internet connection to use Maps while in that area.", 17f, OfflineLook.grey,
                    modifier = Modifier.padding(horizontal = 14.dp, vertical = 7.dp), lines = 6)
            }
            Row(Modifier.padding(top = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                val grey = Color(0x33787880)
                AskButton("Cancel", grey, OfflineLook.ink, Modifier.weight(1f)) { shut() }
                if (q is Ask.Rename) AskButton("Save", OfflineLook.blue.copy(alpha = if (name.text.isBlank()) 0.4f else 1f), Color.White, Modifier.weight(1f)) { save() }
                else AskButton("Delete Map", grey, OfflineLook.red, Modifier.weight(1f)) { shut { OfflineMaps.remove(ctx, q.area); deleted() } }
            }
        }
    }
}
@Composable
private fun AskButton(text: String, fill: Color, ink: Color, modifier: Modifier, onClick: () -> Unit) =
    OfflineText(text, 17f, ink, FontWeight.Medium, modifier.height(48.dp).clip(CircleShape).background(fill).clickable(role = Role.Button, onClick = onClick).wrapContentSize(Alignment.Center))

/** usingOfflineLabel — small white capsule at the top middle of the map, "Using Offline Maps ›", while only the saved maps are used; opens the list page. */
@Composable
internal fun UsingOfflineLabel(modifier: Modifier) {
    if (!OfflineMaps.usingOffline || OfflineMaps.aside) return
    Row(modifier.statusBarsPadding().padding(top = 4.dp).height(32.dp).shadow(4.dp, CircleShape, ambientColor = Color(0x33000000), spotColor = Color(0x33000000)).clip(CircleShape)
        .background(if (MapsAppearance.night) Color(0xE62C2C2E) else Color(0xE6FFFFFF)).clickable(role = Role.Button) { OfflineMaps.openPages() }.padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically) {
        OfflineText("Using Offline Maps", 15f, weight = FontWeight.Medium)
        Image(painterResource(R.drawable.sf_chevron_right), null, Modifier.padding(start = 5.dp).height(10.dp), colorFilter = ColorFilter.tint(OfflineLook.grey))
    }
}
